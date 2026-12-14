# Runs a whole BeatStep firmware image on an emulated CPU, with just enough pretend hardware to boot it,
# press things on the panel, and see what it lights and plays.

import struct

from unicorn import UC_ARCH_ARM, UC_HOOK_CODE, UC_HOOK_MEM_READ, UC_HOOK_MEM_WRITE, UC_MODE_MCLASS, UC_MODE_THUMB, Uc
from unicorn.arm_const import UC_ARM_REG_MSP, UC_ARM_REG_PC, UC_ARM_REG_R0, UC_ARM_REG_R1, UC_CPU_ARM_CORTEX_M3

APP = 0x08002000
FLASH_SIZE = 0x10000
RAM_SIZE = 0x5000
PAGE = 0x400

# in the stock firmware
MAIN_LOOP = 0x0800B7EA
MIDI_SEND = 0x08004E2A
EVENTS = 0x200010C4
LEDS = 0x20000104
BUTTONS = 0x20000B48
MODE = 0x20000168
PLAYHEAD = 0x20000170
PERIOD = 0x200001A4

TIM1_CR1 = 0x40012C00
TIM1_CNT = 0x40012C24
ADC_CR2 = (0x40012408, 0x40012808)
FLASH_SR = 0x4002200C
FLASH_CR = 0x40022010
FLASH_AR = 0x40022014
USART1_SR = 0x40013800
USART1_DR = 0x40013804

PAD_PRESS, PAD_RELEASE, BUTTON = 4, 6, 10
PLAY, STOP, SEQ, SYNC, RECALL, STORE, SHIFT, CHAN = range(0x58, 0x60)


class BeatStep:
  def __init__(self, image, flash=None):
    self.uc = uc = Uc(UC_ARCH_ARM, UC_MODE_THUMB | UC_MODE_MCLASS)
    uc.ctl_set_cpu_model(UC_CPU_ARM_CORTEX_M3)
    uc.mem_map(0x08000000, FLASH_SIZE)
    uc.mem_map(0x20000000, RAM_SIZE)
    uc.mem_map(0x40000000, 0x30000)
    uc.mem_map(0x42000000, 0x2000000)  # bit-band
    uc.mem_map(0xE0000000, 0x100000)
    self.flash = flash if flash is not None else bytearray(b'\xff' * FLASH_SIZE)
    self.flash[APP - 0x08000000:APP - 0x08000000 + len(image)] = image
    uc.mem_write(0x08000000, bytes(self.flash))
    # RAM is full of junk at power-on
    uc.mem_write(0x20000000, b'\xa5' * RAM_SIZE)

    self.midi = []  # what the firmware sent, as 4-byte USB-MIDI events
    self.din = bytearray()  # the bytes that came out of the MIDI out
    self.erased = []
    self.programmed = []
    self.clock = 0.0

    uc.hook_add(UC_HOOK_MEM_READ, self._read, begin=0x40000000, end=0x4002FFFF)
    uc.hook_add(UC_HOOK_MEM_WRITE, self._write, begin=0x40000000, end=0x4002FFFF)
    uc.hook_add(UC_HOOK_MEM_WRITE, self._write_flash, begin=0x08000000, end=0x0800FFFF)
    uc.hook_add(UC_HOOK_CODE, self._midi_send, begin=MIDI_SEND, end=MIDI_SEND)
    uc.hook_add(UC_HOOK_CODE, self._main_loop, begin=MAIN_LOOP, end=MAIN_LOOP)

    sp, reset = struct.unpack('<II', image[:8])
    uc.reg_write(UC_ARM_REG_MSP, sp)
    self._run(reset, 200_000_000)

  # run until the start of the main loop
  def _run(self, start, most):
    self.stopped = False
    self.skip = start == MAIN_LOOP
    self.uc.emu_start(start | 1, 0, count=most)
    assert self.stopped, 'crashed or hung at 0x%x' % self.uc.reg_read(UC_ARM_REG_PC)

  def _main_loop(self, uc, address, size, data):
    if self.skip:
      self.skip = False
    else:
      self.stopped = True
      uc.emu_stop()

  # hardware

  def _read(self, uc, access, address, size, value, data):
    if address == FLASH_SR:
      uc.mem_write(address, struct.pack('<I', 0x20))  # done, no errors
    elif address == USART1_SR:
      uc.mem_write(address, struct.pack('<H', 0xC0))  # ready to send
    elif address == TIM1_CNT:
      uc.mem_write(address, struct.pack('<H', int(self.clock)))
    elif address == FLASH_CR:
      control = struct.unpack('<I', uc.mem_read(address, 4))[0]
      uc.mem_write(address, struct.pack('<I', control & ~0x40))  # the start bit clears itself
    elif address in ADC_CR2:
      config = struct.unpack('<I', uc.mem_read(address, 4))[0]
      uc.mem_write(address, struct.pack('<I', config & ~0xC))  # calibrated
    elif address == 0x40021000:
      uc.mem_write(address, struct.pack('<I', 0x03020083))  # clocks are ready
    elif address == 0x40021004:
      config = struct.unpack('<I', uc.mem_read(address, 4))[0]
      uc.mem_write(address, struct.pack('<I', (config & ~0xC) | ((config & 3) << 2)))
    elif address in (0x40011008, 0x40010808, 0x40010C08):
      uc.mem_write(address, struct.pack('<I', 0xFFFF))  # nothing on the panel is pressed

  def _write(self, uc, access, address, size, value, data):
    if address == USART1_DR:
      self.din.append(value & 0xFF)
    elif address == TIM1_CNT:
      self.clock = float(value)
    elif address == FLASH_CR and value & 0x42 == 0x42:
      page = struct.unpack('<I', uc.mem_read(FLASH_AR, 4))[0] & ~(PAGE - 1)
      self.erased.append(page)
      uc.mem_write(page, b'\xff' * PAGE)

  def _write_flash(self, uc, access, address, size, value, data):
    self.programmed.append(address)

  def _midi_send(self, uc, address, size, data):
    at, count = uc.reg_read(UC_ARM_REG_R0), uc.reg_read(UC_ARM_REG_R1)
    events = bytes(uc.mem_read(at, count))
    self.midi += [tuple(events[i:i + 4]) for i in range(0, count, 4)]

  # running

  def loop(self, times=1, clock=0.0):
    for _ in range(times):
      if self.uc.mem_read(TIM1_CR1, 1)[0] & 1:
        self.clock = (self.clock + clock) % self.word(PERIOD)
      self._run(MAIN_LOOP, 5_000_000)

  def word(self, address):
    return struct.unpack('<I', self.uc.mem_read(address, 4))[0]

  def event(self, kind, control, value=0x7F):
    self.uc.mem_write(EVENTS, struct.pack('<BxxxiBBxx', 1, kind, control, value))
    self.loop()

  def pad(self, pad):
    self.event(PAD_PRESS, 0x70 + pad)
    self.event(PAD_RELEASE, 0x70 + pad, 0)

  def press(self, button):
    self.event(BUTTON, button, 1)

  def release(self, button):
    self.event(BUTTON, button, 0)

  def tap(self, button):
    self.press(button)
    self.release(button)

  # what's happening

  def take_midi(self):
    events, self.midi = self.midi, []
    return events

  def leds(self, color):
    state = int.from_bytes(self.uc.mem_read(LEDS, 4), 'little')
    return [pad for pad in range(16) if not state >> (pad * 2 + (1 if color == 'blue' else 0)) & 1]

  def playhead(self):
    return struct.unpack('<i', self.uc.mem_read(PLAYHEAD, 4))[0]

  def read_flash(self):
    return bytearray(self.uc.mem_read(0x08000000, FLASH_SIZE))

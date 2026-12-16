#!/usr/bin/env python3
# /// script
# requires-python = ">=3.9"
# dependencies = ["unicorn>=2"]
# ///
"""Boots the firmware on an emulated STM32F103, with pretend BeatStep hardware and a pretend USB host.

  pio run -t emulate
  uv run scripts/emulate.py .pio/build/beatstep/firmware.elf

Only the hardware the firmware uses is pretend, and only as well as these tests need. It checks what the
firmware does with the hardware, it can't check that the hardware is what we think it is.
"""

import os
import struct
import sys
import unittest

from unicorn import UC_ARCH_ARM, UC_HOOK_CODE, UC_HOOK_MEM_WRITE, UC_MODE_MCLASS, UC_MODE_THUMB, Uc
from unicorn.arm_const import (
  UC_ARM_REG_LR,
  UC_ARM_REG_MSP,
  UC_ARM_REG_PC,
  UC_ARM_REG_R0,
  UC_ARM_REG_R12,
  UC_ARM_REG_SP,
  UC_ARM_REG_XPSR,
  UC_CPU_ARM_CORTEX_M3,
)

ELF = None
FLASH, FLASH_SIZE = 0x08000000, 0x10000
RAM, RAM_SIZE = 0x20000000, 0x5000
RETURN = 0x08000100  # in the (blank) bootloader: calls return here
RETURN_IRQ = 0x08000200

GPIOA, GPIOB, GPIOC, GPIOD = 0x40010800, 0x40010C00, 0x40011000, 0x40011400
LATCHES = [(GPIOB, 5), (GPIOA, 10), (GPIOA, 15), (GPIOD, 2), (GPIOB, 8)]
STORAGE = 0x0800D800
FLAG_PAGE = 0x0800FC00
CHAN, STORE, SYNC, PLAY, SHIFT, RECALL, MODE, STOP = range(8)

# USB
EPR = 0x40005C00
ISTR = 0x40005C44
DADDR = 0x40005C4C
PMA = 0x40006000
CTR_RX, DTOG_RX, STAT_RX, SETUP, CTR_TX, DTOG_TX, STAT_TX = 0x8000, 0x4000, 0x3000, 0x0800, 0x0080, 0x0040, 0x0030
TOGGLES = STAT_RX | STAT_TX | DTOG_RX | DTOG_TX
VALID, NAK = 3, 2


def elf_symbols(data):
  """Function and data symbols of a 32-bit ELF, by name."""
  (shoff,) = struct.unpack_from('<I', data, 0x20)
  shentsize, shnum = struct.unpack_from('<HH', data, 0x2E)
  sections = [struct.unpack_from('<IIIIIIIIII', data, shoff + i * shentsize) for i in range(shnum)]
  symbols = {}
  for s in sections:
    if s[1] != 2:  # SHT_SYMTAB
      continue
    strtab = sections[s[6]]
    for at in range(s[4], s[4] + s[5], 16):
      name, value, _, info = struct.unpack_from('<IIIB', data, at)
      end = data.index(b'\0', strtab[4] + name)
      symbols[data[strtab[4] + name : end].decode()] = value & ~1 if info & 0xF == 2 else value  # thumb bit
  return symbols


def elf_load(data):
  """(address, bytes) of each loadable segment, at its load address."""
  (phoff,) = struct.unpack_from('<I', data, 0x1C)
  phentsize, phnum = struct.unpack_from('<HH', data, 0x2A)
  out = []
  for i in range(phnum):
    kind, offset, _, paddr, filesz = struct.unpack_from('<IIIII', data, phoff + i * phentsize)
    if kind == 1 and filesz:
      out.append((paddr, data[offset : offset + filesz]))
  return out


class BeatStep:
  def __init__(self, flash=None):
    with open(ELF, 'rb') as f:
      elf = f.read()
    self.sym = elf_symbols(elf)
    self.uc = uc = Uc(UC_ARCH_ARM, UC_MODE_THUMB | UC_MODE_MCLASS)
    uc.ctl_set_cpu_model(UC_CPU_ARM_CORTEX_M3)
    uc.mem_map(FLASH, FLASH_SIZE)
    uc.mem_map(RAM, RAM_SIZE)
    self.regs = {}
    uc.mmio_map(0x40000000, 0x30000, self._mmio_read, None, self._mmio_write, None)
    uc.mem_map(0xE0000000, 0x100000)
    uc.mem_write(FLASH, bytes(flash) if flash else b'\xff' * FLASH_SIZE)
    # boot what gets flashed: the .led next to the ELF (the ELF is only for symbols), so packing is tested too
    led = os.path.join(os.path.dirname(ELF), 'beatstep.led')
    if os.path.exists(led):
      sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..', 'tools'))
      import beatstep

      with open(led) as f:
        uc.mem_write(FLASH + 0x2000, beatstep.read_image(beatstep.parse_frames(f.read())))
      for address, data in elf_load(elf):
        if address >= RAM:
          uc.mem_write(address, data)
    else:
      for address, data in elf_load(elf):
        uc.mem_write(address, data)
    uc.mem_write(RAM, b'\xa5' * RAM_SIZE)

    self.din = bytearray()
    self.latch = [None] * 5
    self.closed = set()  # (row, column) of the panel matrix that are closed
    self.knob_positions = {}
    self.flash_writes = set()
    self.erased = []
    self.reset = False
    self.odr = {GPIOA: 0, GPIOB: 0, GPIOC: 0, GPIOD: 0}
    self.usb_in = []  # 4-byte packets sent to the host

    uc.hook_add(UC_HOOK_MEM_WRITE, self._write_flash, begin=FLASH, end=FLASH + FLASH_SIZE - 1)
    uc.hook_add(UC_HOOK_MEM_WRITE, self._write_core, begin=0xE000ED0C, end=0xE000ED0F)
    uc.hook_add(UC_HOOK_CODE, self._stop, begin=RETURN, end=RETURN)
    uc.hook_add(UC_HOOK_CODE, self._stop, begin=self.sym['app_poll'], end=self.sym['app_poll'])

    sp, reset = struct.unpack('<II', uc.mem_read(FLASH + 0x2000, 8))
    uc.reg_write(UC_ARM_REG_MSP, sp)
    uc.reg_write(UC_ARM_REG_SP, sp)
    self.booting = True
    self._run(reset, 50_000_000)
    self.booting = False
    assert self.reset or uc.reg_read(UC_ARM_REG_PC) == self.sym['app_poll'], 'did not boot'

  # running

  def _stop(self, uc, address, size, data):
    if address == RETURN or self.booting:
      uc.emu_stop()

  def _run(self, start, budget):
    """Run from start until something stops it, firing SysTick every so often, like a real CPU would."""
    pc = start | 1
    while True:
      self.uc.emu_start(pc, 0, count=200_000)
      here = self.uc.reg_read(UC_ARM_REG_PC)
      if self.reset or here in (RETURN, self.sym['app_poll']) and (here == RETURN or self.booting):
        return
      budget -= 200_000
      assert budget > 0, f'stuck at 0x{here:08x}'
      self.interrupt('SysTick_Handler')
      self.host_poll()
      pc = here | 1

  def call(self, name, *args):
    """Call a firmware function, as an interrupt would (everything is saved and put back)."""
    regs = [self.uc.reg_read(r) for r in range(UC_ARM_REG_R0, UC_ARM_REG_R12 + 1)]
    saved = {r: self.uc.reg_read(r) for r in (UC_ARM_REG_SP, UC_ARM_REG_LR, UC_ARM_REG_PC, UC_ARM_REG_XPSR)}
    for i, a in enumerate(args):
      self.uc.reg_write(UC_ARM_REG_R0 + i, a)
    self.uc.reg_write(UC_ARM_REG_SP, (saved[UC_ARM_REG_SP] - 0x100) & ~7)
    self.uc.reg_write(UC_ARM_REG_LR, RETURN | 1)
    self.uc.emu_start(self.sym[name] | 1, 0, count=20_000_000)
    assert self.uc.reg_read(UC_ARM_REG_PC) == RETURN or self.reset, f'{name} did not return'
    for i, v in enumerate(regs):
      self.uc.reg_write(UC_ARM_REG_R0 + i, v)
    for r, v in saved.items():
      self.uc.reg_write(r, v)

  def interrupt(self, name):
    if not self.reset:
      self.call(name)

  def poll(self):
    """Once around the main loop."""
    self.uc.reg_write(UC_ARM_REG_LR, RETURN | 1)
    self._run(self.sym['app_poll'], 200_000_000)

  def ms(self, n=1):
    for _ in range(n):
      self.interrupt('SysTick_Handler')
      self.poll()
      self.host_poll()

  # pretend hardware

  def word(self, address):
    if 0x40000000 <= address < 0x40030000:
      return self.regs.get(address, 0)
    return struct.unpack('<I', self.uc.mem_read(address, 4))[0]

  def put(self, address, value):
    if 0x40000000 <= address < 0x40030000:
      self.regs[address] = value & 0xFFFFFFFF
    else:
      self.uc.mem_write(address, struct.pack('<I', value & 0xFFFFFFFF))

  def _mmio_read(self, uc, offset, size, data):
    address = 0x40000000 + offset
    word = address & ~3
    value = self._read(word)
    return (value >> (8 * (address & 3))) & ((1 << (8 * size)) - 1)

  def _mmio_write(self, uc, offset, size, value, data):
    address = 0x40000000 + offset
    word = address & ~3
    if size < 4:  # only part of the register
      shift = 8 * (address & 3)
      mask = ((1 << (8 * size)) - 1) << shift
      value = (self.regs.get(word, 0) & ~mask) | ((value << shift) & mask)
    self._write(word, value)

  def _read(self, address):
    value = self.regs.get(address, 0)
    if address == 0x40021000:  # RCC_CR: clocks are ready as soon as they're on
      ready = (1 << 1) | (1 << 17) | (1 << 25)
      value = (value & ~ready) | (value << 1 & ready)
    elif address == 0x40021004:  # RCC_CFGR: switched to the clock asked for
      value = (value & ~0xC) | ((value & 3) << 2)
    elif address == 0x40012408:  # ADC1_CR2: calibration is done
      value &= ~0xC
    elif address == 0x4002200C:  # FLASH_SR: never busy
      value = 0
    elif address == 0x40013800:  # USART1_SR: ready to send
      value = 0x80
    elif address - 0xC in self.odr:  # ODR
      value = self.odr[address - 0xC]
    elif address == GPIOC + 8:  # IDR: a column is low if it's closed in the row that's low
      rows = self.odr[GPIOB] >> 10 & 0x3F
      bits = 0xFF
      for row, column in self.closed:
        if not rows >> row & 1:
          bits &= ~(1 << column)
      value = bits << 8
    elif address == ISTR:
      value &= 0x7F00
      for ep in range(8):
        r = self.regs.get(EPR + ep * 4, 0)
        if r & (CTR_RX | CTR_TX):
          value |= 0x8000 | ep | (0x10 if r & CTR_RX else 0)
          break
    return value

  def _write(self, address, value):
    port = address & ~0x3FF
    reg = address & 0x3FF
    if port in self.odr and reg in (0x0C, 0x10, 0x14):
      before = self.odr[port]
      if reg == 0x0C:
        self.odr[port] = value & 0xFFFF
      elif reg == 0x10:
        self.odr[port] = (before | (value & 0xFFFF)) & ~(value >> 16)
      else:
        self.odr[port] = before & ~value
      for i, (p, pin) in enumerate(LATCHES):
        if p == port and not before >> pin & 1 and self.odr[port] >> pin & 1:
          self.latch[i] = self.odr[GPIOC] >> 8 & 0xFF
      return
    if address == 0x40013804:
      self.din.append(value & 0xFF)
    elif address == 0x40022010 and value & 0x42 == 0x42:  # FLASH_CR: erase a page
      page = self.regs.get(0x40022014, 0) & ~0x3FF
      self.erased.append(page)
      self.flash_writes.add(page)
      self.uc.mem_write(page, b'\xff' * 0x400)
    elif EPR <= address < EPR + 32:  # USB endpoint registers: toggle and clear-by-0 bits
      old = self.regs.get(address, 0)
      value = (value & 0x070F) | ((old ^ value) & TOGGLES) | (old & value & (CTR_RX | CTR_TX)) | (old & SETUP)
    elif address == ISTR:
      value = self.regs.get(address, 0) & value
    self.regs[address] = value

  def _write_flash(self, uc, access, address, size, value, data):
    self.flash_writes.add(address & ~0x3FF)

  def _write_core(self, uc, access, address, size, value, data):
    if value & 0xFFFF0004 == 0x05FA0004:
      self.reset = True
      uc.emu_stop()

  # panel

  def pad(self, pad, pressure):
    self.put_pad(pad, pressure)

  def put_pad(self, pad, value):
    buffer = self.word(0x40020014)  # DMA1 channel 1 memory address
    self.uc.mem_write(buffer + pad * 2, struct.pack('<H', value))

  def hit(self, pad, pressure=3000):
    self.pad(pad, pressure)
    self.ms(6)
    self.pad(pad, 0)
    self.ms(3)

  def button(self, button, down):
    if down:
      self.closed.add((5, button))
    else:
      self.closed.discard((5, button))
    self.ms(5)

  def tap(self, button):
    self.button(button, True)
    self.button(button, False)

  def _set_encoder(self, contacts, state):
    """state: bit 1 = A closed, bit 0 = B closed."""
    a, b = contacts
    self.closed -= {a, b}
    self.closed |= {c for c, bit in ((a, 2), (b, 1)) if state & bit}

  def _walk(self, contacts, state, path, bounce):
    """Go through the states in path. Each change bounces that many times first, like the real contacts
    do, then holds for 5ms. Returns where it ends up."""
    for new in path:
      for i in range(bounce * 2):
        self._set_encoder(contacts, state if i % 2 else new)
        self.ms(1)
      self._set_encoder(contacts, new)
      self.ms(5)
      state = new
    self.ms(200)  # slowly, so it doesn't speed up
    return state

  def turn_rate(self, clicks, bounce=0):
    """The LEVEL/RATE encoder: row 4, A is column 1, B is column 0."""
    self._turn(((4, 1), (4, 0)), clicks, bounce)

  def turn_knob(self, knob, clicks, bounce=0):
    """Knobs 1-16 (0-15 here): A is the even column of their pair, B the odd one."""
    row = [1, 3, 0, 2].index(knob // 4)
    pair = 3 - knob % 4
    self._turn(((row, pair * 2), (row, pair * 2 + 1)), clicks, bounce)

  def _turn(self, contacts, clicks, bounce):
    """Half a cycle a click (clockwise, A closes first), from wherever it was left."""
    position = self.knob_positions.get(contacts, 0)
    for _ in range(abs(clicks)):
      if clicks > 0:
        path = [2, 3] if position == 0 else [1, 0]
      else:
        path = [1, 3] if position == 0 else [2, 0]
      position = self._walk(contacts, position, path, bounce)
    self.knob_positions[contacts] = position

  def leds(self):
    """Lit pads as (red, blue) sets, and the button latch (0 lights)."""
    red, blue = set(), set()
    for pad in range(16):
      byte = self.latch[pad // 4]
      if not byte >> (pad % 4 * 2) & 1:
        red.add(pad)
      if not byte >> (pad % 4 * 2 + 1) & 1:
        blue.add(pad)
    return red, blue, self.latch[4]

  def take_din(self):
    for _ in range(64):  # it sends a byte each time around the main loop, while the UART is free
      self.poll()
    out, self.din = bytes(self.din), bytearray()
    return out

  # pretend USB host

  def bt(self, ep, i):
    return self.word(PMA + (ep * 8 + i * 2) * 2) & 0xFFFF

  def pma_write(self, offset, data):
    data = bytes(data) + b'\0'
    for i in range(0, len(data) - 1, 2):
      self.put(PMA + offset * 2 + i * 2, data[i] | data[i + 1] << 8)

  def pma_read(self, offset, n):
    out = bytearray()
    for i in range(0, n, 2):
      w = self.word(PMA + offset * 2 + i * 2)
      out += bytes([w & 0xFF, w >> 8 & 0xFF])
    return bytes(out[:n])

  def epr_set(self, ep, set_bits=0, stat_rx=None, stat_tx=None):
    a = EPR + ep * 4
    r = self.word(a) | set_bits
    if stat_rx is not None:
      r = (r & ~STAT_RX) | stat_rx << 12
    if stat_tx is not None:
      r = (r & ~STAT_TX) | stat_tx << 4
    self.put(a, r)

  def stat(self, ep):
    r = self.word(EPR + ep * 4)
    return r >> 12 & 3, r >> 4 & 3

  def receive(self, ep, data, setup=False):
    """The host sends a packet to an endpoint."""
    assert self.stat(ep)[0] == VALID or setup, f'endpoint {ep} is not ready to receive'
    self.pma_write(self.bt(ep, 2), data)
    self.put(PMA + (ep * 8 + 6) * 2, (self.bt(ep, 3) & 0xFC00) | len(data))
    self.epr_set(ep, CTR_RX | (SETUP if setup else 0), stat_rx=NAK)
    self.interrupt('USB_LP_IRQHandler')
    a = EPR + ep * 4
    self.put(a, self.word(a) & ~SETUP)

  def send_in(self, ep):
    """The host asks an endpoint for a packet, returns None if it NAKs."""
    if self.stat(ep)[1] != VALID:
      return None
    data = self.pma_read(self.bt(ep, 0), self.bt(ep, 1) & 0x3FF)
    self.epr_set(ep, CTR_TX, stat_tx=NAK)
    self.interrupt('USB_LP_IRQHandler')
    return data

  def control(self, request_type, request, value, index, length):
    self.receive(0, struct.pack('<BBHHH', request_type, request, value, index, length), setup=True)
    if self.stat(0)[1] == 1:
      return None  # stalled
    out = b''
    while True:
      packet = self.send_in(0)
      if packet is None:
        break
      out += packet
      if len(packet) < 64:
        break
    if request_type & 0x80:
      self.receive(0, b'')  # status stage
    return out

  def enumerate(self):
    self.reset_usb()
    self.control(0x80, 6, 0x0100, 0, 64)
    self.control(0x00, 5, 7, 0, 0)
    self.control(0x00, 9, 1, 0, 0)

  def reset_usb(self):
    self.put(ISTR, 0x0400)
    self.interrupt('USB_LP_IRQHandler')

  def host_poll(self):
    """Read whatever endpoint 1 has for the host."""
    if self.reset or self.stat(1)[1] != VALID:
      return
    data = self.send_in(1)
    if data:
      self.usb_in += [data[i : i + 4] for i in range(0, len(data), 4)]

  def midi_from_host(self, packets):
    self.receive(1, b''.join(bytes(p) for p in packets))
    self.ms(2)

  def sysex_from_host(self, data):
    packets = []
    for i in range(0, len(data), 3):
      chunk = data[i : i + 3]
      cin = 4 if i + 3 < len(data) else 4 + len(chunk)
      packets.append(bytes([cin]) + chunk + b'\0' * (3 - len(chunk)))
    for i in range(0, len(packets), 16):
      self.midi_from_host(packets[i : i + 16])

  def take_usb(self):
    out, self.usb_in = self.usb_in, []
    return out

  def take_sysex(self):
    data = b''
    for p in self.take_usb():
      cin = p[0] & 0xF
      if cin == 4:
        data += p[1:4]
      elif cin in (5, 6, 7):
        data += p[1 : 1 + cin - 4]
    return data


class FirmwareTest(unittest.TestCase):
  def setUp(self):
    self.b = BeatStep()

  def test_boots_and_sets_up_the_hardware(self):
    b = self.b
    self.assertEqual(b.word(0xE000ED08), 0x08002000)  # vector table
    self.assertEqual(b.word(0x40021004) & ~0xC, 0x1D8402)  # PLL x9 from HSE, APB1 /2, ADC /6
    self.assertEqual(b.word(GPIOC + 4), 0x88888888)
    self.assertTrue(b.odr[GPIOA] >> 8 & 1, 'USB pull-up is on')
    self.assertEqual(b.word(0x40013808), 2304)  # 31250 baud
    self.assertEqual(b.word(0x4000042C), 0xFE)  # CV PWM
    self.assertEqual(b.word(0x4000002C), 250000 // 120 - 1)  # 120 BPM

  def test_lights(self):
    b = self.b
    b.ms(2)
    red, blue, buttons = b.leds()
    self.assertEqual((red, blue), (set(), set()))
    self.assertEqual(buttons, 0xFF & ~(1 << 6))  # CNTRL/SEQ is blue

  def test_pad_toggles_a_step_and_plays_it(self):
    b = self.b
    b.ms(10)
    b.take_din()
    b.hit(2)
    self.assertEqual(b.leds()[0], {2})
    din = b.take_din()
    self.assertEqual(din[:2], bytes([0x99, 36]))
    self.assertIn(bytes([0x89, 36, 0]), din)

  def test_knobs_set_velocity(self):
    b = self.b
    b.ms(10)
    b.hit(0)  # a step to play
    b.turn_knob(0, 3, bounce=8)  # 4 a click, from 100
    b.turn_knob(0, -1, bounce=8)
    b.take_din()
    b.tap(PLAY)
    b.interrupt('TIM2_IRQHandler')
    b.ms(1)
    self.assertIn(bytes([0x99, 36, 108]), b.take_din())

  def test_play_sends_clock_and_notes(self):
    b = self.b
    b.ms(10)
    b.hit(0)
    b.take_din()
    b.tap(PLAY)
    self.assertFalse(b.leds()[2] >> 7 & 1, 'PLAY is lit')
    b.interrupt('TIM2_IRQHandler')
    b.ms(1)
    din = b.take_din()
    self.assertIn(bytes([0xFA]), din)
    self.assertIn(bytes([0xF8, 0x99, 36, 100]), din)
    self.assertTrue(b.odr[GPIOB] >> 9 & 1, 'gate is on')
    self.assertEqual(b.leds()[1], {0})  # playhead

  def test_rate_knob_changes_tempo(self):
    b = self.b
    b.ms(5)
    b.turn_rate(3)
    self.assertEqual(b.word(0x4000002C), 250000 // 123 - 1)
    b.turn_rate(-1)
    self.assertEqual(b.word(0x4000002C), 250000 // 122 - 1)
    # the real contacts bounce a lot: that mustn't count
    b.turn_rate(2, bounce=10)
    self.assertEqual(b.word(0x4000002C), 250000 // 124 - 1)
    b.turn_rate(-4, bounce=10)
    self.assertEqual(b.word(0x4000002C), 250000 // 120 - 1)

  def test_saves_and_loads_the_song(self):
    b = self.b
    b.ms(10)
    b.hit(5)
    b.ms(2100)
    self.assertIn(STORAGE, b.erased)
    self.assertEqual(b.word(STORAGE), 0x31514553)
    flash = b.uc.mem_read(FLASH, FLASH_SIZE)
    again = BeatStep(flash)
    again.ms(3)
    self.assertEqual(again.leds()[0], {5})
    # only ever writes its own storage
    self.assertEqual(b.flash_writes, {STORAGE})

  def test_usb(self):
    b = self.b
    b.reset_usb()
    device = b.control(0x80, 6, 0x0100, 0, 64)
    self.assertEqual(len(device), 18)
    self.assertEqual(struct.unpack_from('<HH', device, 8), (0x1C75, 0x0206))
    self.assertEqual(b.control(0x00, 5, 7, 0, 0), b'')
    self.assertEqual(b.word(DADDR), 0x80 | 7)
    config = b.control(0x80, 6, 0x0200, 0, 255)
    self.assertEqual(len(config), 101)
    self.assertEqual(config[2], 101)
    self.assertEqual(b.control(0x80, 6, 0x0200, 0, 9), config[:9])
    name = b.control(0x80, 6, 0x0302, 0x0409, 255)
    self.assertEqual(name[2:].decode('utf-16le'), 'Arturia BeatStep')
    self.assertIsNone(b.control(0x80, 6, 0x0600, 0, 10))  # device qualifier: stalled
    b.control(0x00, 9, 1, 0, 0)
    self.assertEqual(b.stat(1)[0], VALID)

  def test_usb_midi(self):
    b = self.b
    b.enumerate()
    b.ms(10)
    b.take_usb()
    b.hit(1)
    packets = b.take_usb()
    self.assertEqual(packets[0][:3], bytes([0x09, 0x99, 36]))
    self.assertEqual(packets[1], bytes([0x08, 0x89, 36, 0]))

    # identity, like stock but an older version
    b.sysex_from_host(bytes([0xF0, 0x7E, 0x7F, 0x06, 0x01, 0xF7]))
    self.assertEqual(b.take_sysex(), bytes.fromhex('f07e00060200206b02000600000001 00f7'.replace(' ', '')))

    # notes from the computer go out of the MIDI jack
    b.take_din()
    b.midi_from_host([bytes([0x09, 0x92, 60, 99])])
    self.assertEqual(b.take_din(), bytes([0x92, 60, 99]))

    # read flash: the start of the app is the vector table
    b.sysex_from_host(bytes([0xF0, 0x7D, 0x42, 0x53, 0x02, 0x00, 0x40, 0x00, 0x40, 0x00, 4, 0xF7]))
    reply = b.take_sysex()
    # the reply is the request, then the bytes as nibbles
    self.assertEqual(reply[:11], bytes([0xF0, 0x7D, 0x42, 0x53, 0x02, 0x00, 0x40, 0x00, 0x40, 0x00, 4]))
    self.assertEqual(len(reply), 11 + 8 + 1)
    data = reply[11:-1]
    self.assertEqual(bytes(data[i] | data[i + 1] << 4 for i in range(0, 8, 2)), bytes(b.uc.mem_read(0x08002000, 4)))

  def test_external_clock(self):
    b = self.b
    b.enumerate()
    b.ms(10)
    b.hit(0)
    b.tap(SYNC)
    b.take_din()
    b.midi_from_host([bytes([0x0F, 0xFA, 0, 0]), bytes([0x0F, 0xF8, 0, 0])])
    self.assertEqual(b.take_din(), bytes([0x99, 36, 100]))

  def test_update_request_restarts_into_the_bootloader(self):
    flash = bytearray(b'\xff' * FLASH_SIZE)
    flash[FLAG_PAGE - FLASH + 0x200 : FLAG_PAGE - FLASH + 0x204] = b'keep'
    b = BeatStep(flash)
    b.enumerate()
    b.ms(5)
    b.take_usb()
    b.sysex_from_host(bytes.fromhex('f05a576e283c4e3cf7'))
    self.assertTrue(b.reset)
    self.assertEqual(b.take_sysex(), bytes([0xF0, 0x15, 0xF7]))
    page = bytes(b.uc.mem_read(FLAG_PAGE, 0x400))
    self.assertEqual(page[:8], bytes.fromhex('555aa5aa59953aa3'))
    self.assertEqual(page[0x200:0x204], b'keep')
    self.assertFalse(b.odr[GPIOA] >> 8 & 1, 'USB pull-up is off')
    self.assertEqual(b.flash_writes, {FLAG_PAGE})

  def test_restart_request_restarts(self):
    b = BeatStep()
    b.enumerate()
    b.ms(5)
    b.take_usb()
    b.sysex_from_host(bytes([0xF0, 0x7D, 0x42, 0x53, 0x03, 0xF7]))
    self.assertTrue(b.reset)
    self.assertEqual(b.take_sysex(), bytes([0xF0, 0x7D, 0x42, 0x53, 0x03, 0xF7]))
    self.assertFalse(b.odr[GPIOA] >> 8 & 1, 'USB pull-up is off')
    self.assertEqual(b.flash_writes, set(), 'the update flag is left alone')


if __name__ == '__main__':
  ELF = sys.argv.pop(1) if len(sys.argv) > 1 else '.pio/build/beatstep/firmware.elf'
  unittest.main(verbosity=2)

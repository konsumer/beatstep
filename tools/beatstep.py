#!/usr/bin/env python3
# /// script
# requires-python = ">=3.9"
# dependencies = ["mido>=1.3", "python-rtmidi>=1.5"]
# ///
"""Read, write and flash Arturia BeatStep firmware.

  beatstep.py pack app.bin app.led     make a .led from a binary built for 0x08002000
  beatstep.py unpack app.led app.bin   get the app image (0x08002000-0x0800D7FF) out of a .led
  beatstep.py check app.led            is this .led OK to flash?
  beatstep.py flash app.led            flash it over USB, like Arturia's MIDI Control Center does
  beatstep.py monitor                  show the panel's raw buttons and knobs, with this repo's firmware
  beatstep.py restart [--update]       restart it (into update mode), with this repo's firmware
  beatstep.py read dump.bin            read flash off a BeatStep running this repo's firmware
  beatstep.py backup songs.bin         save everything it keeps (songs, and stock's memories), with this repo's firmware
  beatstep.py restore songs.bin        put a backup back, with this repo's firmware
  beatstep.py stock [file.led]         download Arturia's firmware 1.2.0.3, to go back to stock
  beatstep.py list                     list MIDI ports

Run it with `uv run tools/beatstep.py ...` (installs mido & python-rtmidi), or pip install those.
pack, unpack, check and stock don't need them. See docs/midi.md for the protocols.
"""

import argparse
import hashlib
import os
import sys
import time
import urllib.request

FLASH = 0x08000000
APP_START = 0x2000  # offsets from FLASH. The bootloader is below this, and never written
APP_END = 0xD800  # the last 2 bytes of the app are its checksum
STORAGE_END = 0xFC00  # after the app, up to the update flag: songs, and stock's memories (presets)
PAGE = 0x400
MAGIC = bytes.fromhex('6a04da31')

CMD_ERASE = 0x09
CMD_BUFFER = 0x0A
CMD_PROGRAM = 0x0B

# stock's last frame ends with these (after the last program), we don't know what they mean
TRAILER = bytes.fromhex('0def000060320e00542215a1')

STOCK_URL = 'https://www.arturia.com/api/download/products/beatstep/firmware/BeatStep_Firmware_Update_1_2_0_3.led'
STOCK_SHA = 'be53b8e88fb08920246f8a97d4c208f6ababe10c73c7c76ccfe53a30e09ac22b'


class LedError(Exception):
  pass


def sum16(data):
  return -sum(data) & 0xFFFF


# .led files


def parse_frames(text):
  """A .led is upper-case hex: frames of [u16be length][body]."""
  text = text.strip()
  try:
    raw = bytes.fromhex(text)
  except ValueError:
    raise LedError('not a .led file (it should be hex)')
  frames = []
  p = 0
  while p < len(raw):
    if p + 2 > len(raw):
      raise LedError('the file is cut short')
    length = int.from_bytes(raw[p : p + 2], 'big')
    frame = raw[p + 2 : p + 2 + length]
    if len(frame) != length:
      raise LedError('the file is cut short')
    frames.append(frame)
    p += 2 + length
  return frames


def join_frames(frames):
  return b''.join(len(f).to_bytes(2, 'big') + f for f in frames).hex().upper()


def commands(frame):
  """A frame body is [magic][commands][0x00][u16le checksum]. Yields (cmd, address, length, data)."""
  p = 4
  while p < len(frame) - 2 and frame[p] in (CMD_ERASE, CMD_BUFFER, CMD_PROGRAM):
    cmd = frame[p]
    address = int.from_bytes(frame[p + 1 : p + 4], 'big')
    length = int.from_bytes(frame[p + 4 : p + 6], 'big')
    p += 6
    data = b''
    if cmd == CMD_BUFFER:
      data = frame[p : p + length]
      p += length
    yield cmd, address, length, data


def check_frames(frames):
  """Throws unless every frame is a BeatStep frame, undamaged, and only writes the app, and all of it."""
  written = set()
  for i, f in enumerate(frames):
    if len(f) < 7 or f[:4] != MAGIC:
      raise LedError(f'frame {i + 1} is not for a BeatStep')
    if sum16(f[:-2]) != int.from_bytes(f[-2:], 'little'):
      raise LedError(f'frame {i + 1} has a bad checksum')
    for cmd, address, length, _ in commands(f):
      if cmd == CMD_BUFFER:
        if address + length > PAGE:
          raise LedError(f'frame {i + 1} writes past the end of the page buffer')
      elif address < APP_START or address + length > APP_END:
        raise LedError(f'frame {i + 1} writes outside of the app, at 0x{FLASH + address:08x}')
      else:
        written.update(range(address // PAGE, (address + length + PAGE - 1) // PAGE))
  missing = set(range(APP_START // PAGE, APP_END // PAGE)) - written
  if missing:
    raise LedError(f'the file never writes 0x{FLASH + min(missing) * PAGE:08x}, part of it is missing')


def read_image(frames):
  """What the bootloader writes: a page buffer that program commands write out (then it's blank again)."""
  image = bytearray(b'\xff' * (APP_END - APP_START))
  buffer = bytearray(b'\xff' * PAGE)
  for f in frames:
    for cmd, address, length, data in commands(f):
      at = address - APP_START
      if cmd == CMD_ERASE:
        image[at : at + length] = b'\xff' * length
      elif cmd == CMD_BUFFER:
        buffer[address : address + length] = data
      elif cmd == CMD_PROGRAM:
        image[at : at + length] = buffer[:length]
        buffer = bytearray(b'\xff' * PAGE)
  return bytes(image)


def load_led(text):
  """Frames of a .led that is OK to flash, and the app image it writes."""
  frames = parse_frames(text)
  check_frames(frames)
  image = read_image(frames)
  if sum16(image[:-2]) != int.from_bytes(image[-2:], 'little'):
    raise LedError('the firmware image has a bad checksum')
  return frames, image


def frame(*parts, trailer=b''):
  body = MAGIC + b''.join(parts) + trailer + b'\x00'
  return body + sum16(body).to_bytes(2, 'little')


def command(cmd, address, length, data=b''):
  return bytes([cmd]) + address.to_bytes(3, 'big') + length.to_bytes(2, 'big') + data


def check_app(binary):
  """Throws unless binary starts with a vector table for an app at 0x08002000: a stack pointer in RAM, and a
  reset handler in the app (in Thumb code). Catches packing the wrong file, like an ELF instead of a .bin."""
  if binary[:4] == b'\x7fELF':
    raise LedError('that is an ELF file: pack the raw binary (objcopy -O binary), built for 0x08002000')
  if len(binary) < 8:
    raise LedError('the app is too small to have a vector table')
  sp, reset = int.from_bytes(binary[0:4], 'little'), int.from_bytes(binary[4:8], 'little')
  if not 0x20000000 < sp <= 0x20005000:
    raise LedError(
      f'the app does not start with a stack pointer in RAM (it has 0x{sp:08x}): is it built for 0x08002000?'
    )
  if not (reset & 1 and FLASH + APP_START <= reset < FLASH + APP_START + len(binary)):
    raise LedError(f"the app's reset handler (0x{reset:08x}) is not in it: is it built for 0x08002000?")


def pack(binary):
  """Make .led frames for an app binary, laid out like most of stock's: for every page of the app, a frame that
  fills the page buffer, then a frame that programs it. The last page has the checksum, and its frame ends with
  stock's trailer. Every page is written (blank ones too), so nothing of the old firmware is left."""
  if len(binary) > APP_END - APP_START - 2:
    raise LedError(f'the app is {len(binary)} bytes, it has to fit in {APP_END - APP_START - 2}')
  check_app(binary)
  image = bytearray(binary) + b'\xff' * (APP_END - APP_START - len(binary))
  image[-2:] = sum16(image[:-2]).to_bytes(2, 'little')
  frames = []
  for at in range(0, len(image), PAGE):
    last = at + PAGE == len(image)
    frames.append(frame(command(CMD_BUFFER, 0, PAGE, bytes(image[at : at + PAGE]))))
    frames.append(frame(command(CMD_PROGRAM, APP_START + at, PAGE), trailer=TRAILER if last else b''))
  if read_image(frames) != bytes(image):
    raise LedError('packing went wrong: the frames do not write the image')
  check_frames(frames)
  return frames, bytes(image)


# MIDI


def midi():
  try:
    import mido
  except ImportError:
    sys.exit('This needs mido and python-rtmidi: run it with `uv run tools/beatstep.py`, or pip install them')
  return mido


def find_port(names):
  """The BeatStep (or its bootloader, "Beatstep Updater"), not a BeatStep Pro."""
  for name in names:
    if 'beatstep' in name.lower() and 'pro' not in name.lower():
      return name
  return None


class MidiIn:
  """A MIDI input that's polled, with python-rtmidi and no callback. mido's inputs always have one, and closing
  one while a message comes in can hang for good: rtmidi waits for its MIDI thread, which waits for Python."""

  def __init__(self, name, virtual=False):
    import rtmidi

    self.rt = rtmidi.MidiIn()
    if virtual:
      self.rt.open_virtual_port(name)
    else:
      self.rt.open_port(self.rt.get_ports().index(name))
    self.rt.ignore_types(sysex=False, timing=False, active_sense=True)

  def pending(self):
    """The messages that came in, as bytes."""
    while True:
      message = self.rt.get_message()
      if not message:
        return
      yield bytes(message[0])

  def close(self):
    self.rt.close_port()
    self.rt.delete()


class Device:
  """A BeatStep's MIDI ports."""

  def __init__(self, mido, in_name, out_name):
    self.name = out_name
    self.input = MidiIn(in_name)
    self.output = mido.open_output(out_name)
    self.mido = mido

  def send(self, data):
    self.output.send(self.mido.Message('sysex', data=list(data)))

  def drain(self):
    for _ in self.input.pending():
      pass

  def reply(self, seconds):
    """The next SysEx it sends (without F0 and F7), or None after that long."""
    deadline = time.time() + seconds
    while True:
      for message in self.input.pending():
        if message[0] == 0xF0 and message[-1] == 0xF7:
          return message[1:-1]
      if time.time() >= deadline:
        return None
      time.sleep(0.001)

  def close(self):
    self.input.close()
    self.output.close()


def connect(mido):
  in_name = find_port(mido.get_input_names())
  out_name = find_port(mido.get_output_names())
  if in_name and out_name:
    return Device(mido, in_name, out_name)
  return None


# flashing, see docs/midi.md

HELLO = bytes.fromhex('5a576e283c4e3c')  # asks the app to restart into the bootloader, and says hello to it
REPLUG = 0x15
NEXT = 0x1A
DONE = 0x77
FATAL = {
  0x20: 'the BeatStep says the file has a bad checksum',
  0x21: 'the BeatStep says the file is corrupted',
  0x22: 'the BeatStep says the file is corrupted',
  0x24: 'the BeatStep could not verify what it wrote',
  0x25: 'the BeatStep could not erase its flash',
}
CHUNK = 11
TRIES = 20


# start again to look for the updater (tests that use virtual ports turn this off)
RESTART_TO_LOOK = True


def connect_updater(mido):
  told = None

  def tell(message):
    nonlocal told
    if message != told:
      print(message)
    told = message

  while True:
    device = connect(mido)
    if device:
      device.drain()
      device.send(HELLO)
      reply = device.reply(1.5)
      code = reply[0] if reply else None
      if code is not None and code != REPLUG:
        return device
      device.close()
      if code == REPLUG:
        # Arturia's firmware writes its update flag every time it's asked, so ask once, then wait for it to come
        # back as the updater (a replug, or this repo's firmware restarting itself). A running process doesn't
        # see MIDI devices come and go on macOS, so this starts itself again to look.
        if not os.environ.get('BEATSTEP_REPLUG'):
          tell("Unplug the BeatStep, then plug it back in, to start updating (this repo's firmware does it by itself).")
        if not RESTART_TO_LOOK:
          gone_by = time.time() + 10
          while find_port(mido.get_output_names()) and time.time() < gone_by:
            time.sleep(0.2)
          continue
        sys.stdout.flush()
        time.sleep(3)
        os.environ['BEATSTEP_REPLUG'] = '1'
        os.execv(sys.executable, [sys.executable] + sys.argv)
      else:
        tell(f'No answer from "{device.name}". If this goes on, unplug it, and hold STOP + PLAY while plugging it in.')
    elif told is None:
      tell('Waiting for a BeatStep. Plug it in over USB.')
    time.sleep(0.5)


def send_frame(device, f):
  data = len(f).to_bytes(2, 'big') + f
  device.drain()
  for i in range(0, len(data), CHUNK):
    device.send(data[i : i + CHUNK].hex().upper().encode('ascii'))
    time.sleep(0.001)
  reply = device.reply(5 + len(data) / 1000)
  return reply[0] if reply else None


def flash(text):
  frames, _ = load_led(text)
  mido = midi()
  device = connect_updater(mido)
  print(f'Flashing "{device.name}". Do not unplug it.')
  try:
    for i, f in enumerate(frames):
      code = None
      for _ in range(TRIES):
        code = send_frame(device, f)
        if code in FATAL:
          raise LedError(f'flashing failed: {FATAL[code]}')
        if code in (NEXT, DONE):
          break
      if code not in (NEXT, DONE):
        raise LedError('flashing failed: the BeatStep stopped answering')
      if (code == DONE) != (i == len(frames) - 1):
        raise LedError(f'flashing failed: the BeatStep finished at the wrong time (frame {i + 1} of {len(frames)})')
      print(f'\r{(i + 1) * 100 // len(frames)}%', end='', flush=True)
    print()
  except LedError as e:
    raise LedError(f'{e}\nUnplug the BeatStep, hold STOP + PLAY while plugging it back in, and flash again.')
  finally:
    device.close()


# reading flash, only from this repo's firmware

SYSEX_ID = bytes([0x7D, 0x42, 0x53])
CMD_READ = 0x02
CMD_RESTART = 0x03
CMD_MONITOR = 0x04
CMD_FILL = 0x06  # not the bootloader's CMD_BUFFER
CMD_WRITE = 0x07


def address7(address):
  return bytes((address >> (7 * i)) & 0x7F for i in range(5))


def read_flash(start, length):
  mido = midi()
  device = connect(mido)
  if not device:
    raise LedError('BeatStep not found. Is it plugged in?')
  out = bytearray()
  try:
    while len(out) < length:
      address = start + len(out)
      n = min(64, length - len(out))
      request = SYSEX_ID + bytes([CMD_READ]) + address7(address) + bytes([n])
      for _ in range(5):
        device.drain()
        device.send(request)
        deadline = time.time() + 1
        reply = None
        while time.time() < deadline:  # skip anything else it sends, like monitor messages
          reply = device.reply(deadline - time.time())
          if not reply or reply[: len(request)] == request:
            break
        if reply and reply[: len(request)] == request and len(reply) == len(request) + n * 2:
          data = reply[len(request) :]
          out += bytes(data[i * 2] | data[i * 2 + 1] << 4 for i in range(n))
          break
      else:
        raise LedError("No answer. Reading only works when the BeatStep is running this repo's firmware.")
      print(f'\r{len(out) * 100 // length}%', end='', flush=True)
    print()
  finally:
    device.close()
  return bytes(out)


def backup():
  return read_flash(FLASH + APP_END, STORAGE_END - APP_END)


def ask(device, request, answer, seconds=1):
  """Send request until a reply starts with answer, and return the reply."""
  for _ in range(5):
    device.drain()
    device.send(request)
    deadline = time.time() + seconds
    while time.time() < deadline:  # skip anything else it sends, like monitor messages
      reply = device.reply(deadline - time.time())
      if not reply:
        break
      if reply[: len(answer)] == answer:
        return reply
  raise LedError("No answer. This only works when the BeatStep is running this repo's firmware (a new enough one).")


def restore(data):
  """Write a backup back, a page at a time, then restart so the firmware loads it."""
  if len(data) != STORAGE_END - APP_END:
    raise LedError(f'a backup is {STORAGE_END - APP_END} bytes, that is {len(data)}')
  mido = midi()
  device = connect(mido)
  if not device:
    raise LedError('BeatStep not found. Is it plugged in?')
  try:
    for at in range(0, len(data), PAGE):
      for offset in range(0, PAGE, 64):
        chunk = data[at + offset : at + offset + 64]
        nibbles = bytes(n for b in chunk for n in (b & 0x0F, b >> 4))
        where = bytes([CMD_FILL, offset & 0x7F, offset >> 7])
        ask(device, SYSEX_ID + where + nibbles, SYSEX_ID + where)
      request = SYSEX_ID + bytes([CMD_WRITE]) + address7(FLASH + APP_END + at)
      if ask(device, request, request, 3)[len(request)] != 1:
        raise LedError(f'The BeatStep could not write 0x{FLASH + APP_END + at:08x}')
      print(f'\r{(at + PAGE) * 100 // len(data)}%', end='', flush=True)
    print()
    device.send(SYSEX_ID + bytes([CMD_RESTART]))  # so it loads what's there now
  finally:
    device.close()


def restart(update=False):
  """Restart the BeatStep. Arturia's firmware can't restart itself: then it says to replug it."""
  mido = midi()
  device = connect(mido)
  if not device:
    raise LedError('BeatStep not found. Is it plugged in?')
  try:
    device.drain()
    device.send(HELLO if update else SYSEX_ID + bytes([CMD_RESTART]))
    reply = device.reply(1)
  finally:
    device.close()
  if update and reply and reply[0] != REPLUG:
    return 'It is already in update mode.'
  if not reply or (not update and reply != SYSEX_ID + bytes([CMD_RESTART])):
    raise LedError("No answer. Restarting only works when the BeatStep is running this repo's firmware.")
  # this repo's firmware drops off USB by itself, Arturia's waits for a replug
  gone_by = time.time() + 2
  while find_port(mido.get_output_names()):
    if time.time() > gone_by:
      return 'Unplug it, then plug it back in, to finish (its firmware cannot restart itself).'
    time.sleep(0.1)
  return 'Restarting into update mode.' if update else 'Restarting.'


# commands


def cmd_pack(args):
  with open(args.binary, 'rb') as f:
    frames, image = pack(f.read())
  with open(args.led, 'w') as f:
    f.write(join_frames(frames))
  print(f'{args.led}: {len(frames)} frames, checksum {image[-2:].hex()}')


def cmd_unpack(args):
  with open(args.led) as f:
    _, image = load_led(f.read())
  with open(args.binary, 'wb') as f:
    f.write(image)
  print(f'{args.binary}: app image for 0x{FLASH + APP_START:08x}-0x{FLASH + APP_END - 1:08x}')


def cmd_check(args):
  with open(args.led) as f:
    text = f.read()
  frames, image = load_led(text)
  used = len(image[:-2].rstrip(b'\xff'))
  stock = hashlib.sha256(text.strip().encode()).hexdigest() == STOCK_SHA
  print(f'{args.led} is OK to flash: {len(frames)} frames, about {used} bytes of app')
  if stock:
    print("It's Arturia's firmware 1.2.0.3")


def cmd_flash(args):
  with open(args.led) as f:
    flash(f.read())
  print('Done. If the BeatStep does not restart by itself, unplug it and plug it back in.')


def cmd_read(args):
  data = read_flash(int(args.start, 0), int(args.length, 0))
  with open(args.file, 'wb') as f:
    f.write(data)
  print(f'Saved {len(data)} bytes from 0x{int(args.start, 0):08x} to {args.file}')


def cmd_backup(args):
  data = backup()
  with open(args.file, 'wb') as f:
    f.write(data)
  print(f'Saved {len(data)} bytes to {args.file}. Put it back with: beatstep.py restore {args.file}')


def cmd_restore(args):
  with open(args.file, 'rb') as f:
    restore(f.read())
  print('Restored. The BeatStep restarts to load it.')


def cmd_monitor(args):
  mido = midi()
  device = connect(mido)
  if not device:
    raise LedError('BeatStep not found. Is it plugged in?')
  device.send(SYSEX_ID + bytes([CMD_MONITOR, 1]))
  print('Showing knob clicks (with --raw, the panel matrix too: rows 0-5, columns 7..0, # = closed). Ctrl-C to stop.')
  start = time.time()
  try:
    while args.seconds == 0 or time.time() - start < args.seconds:
      reply = device.reply(0.2)
      if reply and reply[:4] == SYSEX_ID + bytes([CMD_MONITOR + 1]) and len(reply) == 6:
        name = 'LEVEL/RATE' if reply[4] == 16 else f'knob {reply[4] + 1}'
        print(f'{time.time() - start:8.3f}  {name} {reply[5] - 64:+d}', flush=True)
      elif reply and reply[:4] == SYSEX_ID + bytes([CMD_MONITOR]) and len(reply) == 19 and args.raw:
        rows = [reply[4 + i * 2] | reply[5 + i * 2] << 4 for i in range(6)]
        ms = reply[16] | reply[17] << 7 | reply[18] << 14  # the BeatStep's own clock
        bits = ' '.join(''.join('#' if r >> c & 1 else '.' for c in range(7, -1, -1)) for r in rows)
        print(f'{ms / 1000:8.3f}  {bits}', flush=True)
  except KeyboardInterrupt:
    pass
  finally:
    device.send(SYSEX_ID + bytes([CMD_MONITOR, 0]))
    device.close()


def cmd_restart(args):
  print(restart(args.update))


def cmd_stock(args):
  print(f'Downloading {STOCK_URL}')
  with urllib.request.urlopen(STOCK_URL) as r:
    data = r.read()
  if hashlib.sha256(data.strip()).hexdigest() != STOCK_SHA and hashlib.sha256(data).hexdigest() != STOCK_SHA:
    raise LedError('That is not the firmware this was made for (the sha256 is different)')
  with open(args.file, 'wb') as f:
    f.write(data)
  print(f'Saved {args.file}. Flash it with: beatstep.py flash {args.file}')


def cmd_list(args):
  mido = midi()
  print('inputs:')
  for name in mido.get_input_names():
    print(f'  {name}')
  print('outputs:')
  for name in mido.get_output_names():
    print(f'  {name}')


def main(argv=None):
  parser = argparse.ArgumentParser(description=__doc__.split('\n')[0])
  sub = parser.add_subparsers(dest='command', required=True)
  p = sub.add_parser('pack', help='make a .led from an app binary')
  p.add_argument('binary')
  p.add_argument('led')
  p.set_defaults(run=cmd_pack)
  p = sub.add_parser('unpack', help='get the app image out of a .led')
  p.add_argument('led')
  p.add_argument('binary')
  p.set_defaults(run=cmd_unpack)
  p = sub.add_parser('check', help='check that a .led is OK to flash')
  p.add_argument('led')
  p.set_defaults(run=cmd_check)
  p = sub.add_parser('flash', help='flash a .led over USB')
  p.add_argument('led')
  p.set_defaults(run=cmd_flash)
  p = sub.add_parser('read', help="read flash (needs this repo's firmware)")
  p.add_argument('file')
  p.add_argument('--start', default='0x08000000', help='address (default: start of flash, the bootloader)')
  p.add_argument('--length', default='0x10000', help='bytes (default: all 64KB)')
  p.set_defaults(run=cmd_read)
  p = sub.add_parser('backup', help="save songs and stock's memories to a file (needs this repo's firmware)")
  p.add_argument('file')
  p.set_defaults(run=cmd_backup)
  p = sub.add_parser('restore', help="put a backup back (needs this repo's firmware)")
  p.add_argument('file')
  p.set_defaults(run=cmd_restore)
  p = sub.add_parser('monitor', help="show the panel's raw buttons and knobs (needs this repo's firmware)")
  p.add_argument('--seconds', type=float, default=0, help='stop after this long (default: Ctrl-C)')
  p.add_argument('--raw', action='store_true', help='also show the raw matrix whenever it changes')
  p.set_defaults(run=cmd_monitor)
  p = sub.add_parser('restart', help="restart the BeatStep (needs this repo's firmware)")
  p.add_argument('--update', action='store_true', help="restart into Arturia's bootloader, ready to flash")
  p.set_defaults(run=cmd_restart)
  p = sub.add_parser('stock', help="download Arturia's firmware 1.2.0.3")
  p.add_argument('file', nargs='?', default='beatstep-1.2.0.3.led')
  p.set_defaults(run=cmd_stock)
  p = sub.add_parser('list', help='list MIDI ports')
  p.set_defaults(run=cmd_list)
  args = parser.parse_args(argv)
  try:
    args.run(args)
  except (LedError, OSError) as e:
    sys.exit(str(e))
  except KeyboardInterrupt:
    sys.exit(1)


if __name__ == '__main__':
  main()

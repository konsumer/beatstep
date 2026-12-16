#!/usr/bin/env python3
# /// script
# requires-python = ">=3.9"
# dependencies = ["mido>=1.3", "python-rtmidi>=1.5"]
# ///
"""Tests for beatstep.py: uv run tools/test_beatstep.py

The flashing test uses virtual MIDI ports (mac & linux), with a pretend BeatStep on them. Unplug any real one first.
"""

import os
import queue
import sys
import threading
import time
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import beatstep as bs  # noqa: E402

STOCK = os.environ.get('BEATSTEP_STOCK')  # path to Arturia's 1.2.0.3 .led, for the tests that compare with it


def app(size):
  """A fake app: a vector table (stack pointer, reset handler) then filler."""
  head = (0x20005000).to_bytes(4, 'little') + (0x08002009).to_bytes(4, 'little')
  return (head + bytes((i * 7 + 3) & 0xFF for i in range(size)))[:size]


class LedTest(unittest.TestCase):
  def test_pack_unpack(self):
    for size in (12, 1000, 1024, 5000, bs.APP_END - bs.APP_START - 2):
      frames, image = bs.pack(app(size))
      text = bs.join_frames(frames)
      frames2, image2 = bs.load_led(text)
      self.assertEqual(image, image2)
      self.assertEqual(image[:size], app(size))
      self.assertEqual(image[size:-2], b'\xff' * (len(image) - size - 2))
      self.assertEqual(bs.sum16(image[:-2]), int.from_bytes(image[-2:], 'little'))

  def test_refuses_what_is_not_an_app(self):
    with self.assertRaisesRegex(bs.LedError, 'ELF'):
      bs.pack(b'\x7fELF' + app(1000)[4:])
    with self.assertRaisesRegex(bs.LedError, 'stack pointer'):
      bs.pack(b'\x00' * 1000)
    with self.assertRaisesRegex(bs.LedError, 'reset handler'):
      bs.pack(app(8)[:4] + (0x08000101).to_bytes(4, 'little') + b'\x00' * 100)

  def test_layout_is_like_stock(self):
    frames, _ = bs.pack(app(3000))
    self.assertEqual(len(frames), 2 * (bs.APP_END - bs.APP_START) // bs.PAGE)
    for f in frames[:-1]:
      self.assertIn(len(f), (1037, 13))  # the only sizes stock uses, but for its last frame
    self.assertTrue(frames[-1][:-3].endswith(bs.TRAILER))

  def test_too_big(self):
    with self.assertRaises(bs.LedError):
      bs.pack(app(bs.APP_END - bs.APP_START))

  def test_refuses_bad_files(self):
    frames, _ = bs.pack(app(100))
    text = bs.join_frames(frames)
    with self.assertRaisesRegex(bs.LedError, 'hex'):
      bs.load_led('hello')
    with self.assertRaisesRegex(bs.LedError, 'cut short'):
      bs.load_led(text[:-10])
    broken = bytearray(frames[0])
    broken[100] ^= 1
    with self.assertRaisesRegex(bs.LedError, 'checksum'):
      bs.load_led(bs.join_frames([bytes(broken)] + frames[1:]))
    # a frame that writes the bootloader, even with a good checksum
    evil = bs.frame(bs.command(bs.CMD_PROGRAM, 0x0000, bs.PAGE))
    with self.assertRaisesRegex(bs.LedError, 'outside of the app'):
      bs.load_led(bs.join_frames([frames[0], evil] + frames[2:]))
    # whole frames missing, even of blank pages
    with self.assertRaisesRegex(bs.LedError, 'missing'):
      bs.load_led(bs.join_frames(frames[:2] + frames[4:]))

  @unittest.skipUnless(STOCK, "set BEATSTEP_STOCK to a copy of Arturia's firmware (beatstep.py stock)")
  def test_stock(self):
    with open(STOCK) as f:
      text = f.read()
    frames, image = bs.load_led(text)
    repacked, image2 = bs.pack(image.rstrip(b'\xff')[:-2].ljust(len(image) - 2, b'\xff').rstrip(b'\xff'))
    self.assertEqual(image, image2)
    # every frame is the same as stock's, but the end, where stock erases the blank pages instead
    self.assertEqual(repacked[:83], frames[:83])


class PretendBeatStep:
  """Answers like the app at first (asks for a replug), then like the bootloader."""

  def __init__(self, mido):
    self.mido = mido
    self.image = bytearray(b'\xff' * (bs.APP_END - bs.APP_START))
    self.frames = 0
    self.hex = b''
    self.ports = []
    self.events = queue.Queue()
    self.plug('Arturia BeatStep', self.app)

  def plug(self, name, handler):
    bs.RESTART_TO_LOOK = False
    self.unplug()
    out = self.mido.open_output(name, virtual=True)
    self.ports = [out, self.mido.open_input(name, virtual=True, callback=lambda m: handler(m, out))]

  def unplug(self):
    for p in self.ports:
      p.close()
    self.ports = []

  def app(self, message, out):
    if message.type == 'sysex' and bytes(message.data) == bs.HELLO:
      out.send(self.mido.Message('sysex', data=[bs.REPLUG]))
      threading.Timer(0.2, lambda: self.plug('Beatstep Updater', self.bootloader)).start()

  def bootloader(self, message, out):
    if message.type != 'sysex':
      return
    data = bytes(message.data)
    if data == bs.HELLO:
      out.send(self.mido.Message('sysex', data=[0x00]))
      return
    self.hex += data
    raw = bytes.fromhex(self.hex.decode())
    if len(raw) >= 2 and len(raw) == 2 + int.from_bytes(raw[:2], 'big'):
      f = raw[2:]
      self.hex = b''
      self.frames += 1
      if bs.sum16(f[:-2]) != int.from_bytes(f[-2:], 'little'):
        out.send(self.mido.Message('sysex', data=[0x20]))
        return
      self.buffer = getattr(self, 'buffer', bytearray(b'\xff' * bs.PAGE))
      done = False
      for cmd, address, length, payload in bs.commands(f):
        if cmd == bs.CMD_BUFFER:
          self.buffer[address : address + length] = payload
        elif cmd == bs.CMD_PROGRAM:
          self.image[address - bs.APP_START : address - bs.APP_START + length] = self.buffer[:length]
          self.buffer = bytearray(b'\xff' * bs.PAGE)
          done = address == bs.APP_END - bs.PAGE
      out.send(self.mido.Message('sysex', data=[bs.DONE if done else bs.NEXT]))


class FlashTest(unittest.TestCase):
  def test_flash(self):
    try:
      import mido

      mido.get_input_names()
    except Exception as e:
      self.skipTest(f'no MIDI: {e}')
    if bs.find_port(mido.get_input_names()):
      self.skipTest('a BeatStep is plugged in')
    device = PretendBeatStep(mido)
    time.sleep(0.2)
    try:
      frames, image = bs.pack(app(3000))
      bs.flash(bs.join_frames(frames))
      self.assertEqual(bytes(device.image), image)
      self.assertEqual(device.frames, len(frames))
    finally:
      device.unplug()


class PretendFirmware:
  """Answers reading and writing storage, like this repo's firmware."""

  def __init__(self, mido):
    self.mido = mido
    self.flash = bytearray(b'\xff' * 0x10000)
    self.page = bytearray(b'\xff' * bs.PAGE)
    self.restarted = False
    bs.RESTART_TO_LOOK = False
    out = mido.open_output('Arturia BeatStep', virtual=True)
    self.ports = [out, mido.open_input('Arturia BeatStep', virtual=True, callback=lambda m: self.got(m, out))]

  def unplug(self):
    for p in self.ports:
      p.close()

  def got(self, message, out):
    d = bytes(message.data) if message.type == 'sysex' else b''
    if d[:3] != bs.SYSEX_ID:
      return
    address = sum(d[4 + i] << (7 * i) for i in range(5)) if len(d) >= 9 else 0
    if d[3] == bs.CMD_READ:
      data = self.flash[address - bs.FLASH : address - bs.FLASH + d[9]]
      out.send(self.mido.Message('sysex', data=d + bytes(n for b in data for n in (b & 0x0F, b >> 4))))
    elif d[3] == bs.CMD_FILL:
      offset = d[4] | d[5] << 7
      data = bytes(d[6 + i] | d[7 + i] << 4 for i in range(0, len(d) - 6, 2))
      self.page[offset : offset + len(data)] = data
      out.send(self.mido.Message('sysex', data=d[:6]))
    elif d[3] == bs.CMD_WRITE:
      self.flash[address - bs.FLASH : address - bs.FLASH + bs.PAGE] = self.page
      self.page = bytearray(b'\xff' * bs.PAGE)
      out.send(self.mido.Message('sysex', data=d + b'\x01'))
    elif d[3] == bs.CMD_RESTART:
      self.restarted = True


class BackupTest(unittest.TestCase):
  def test_backup_and_restore(self):
    try:
      import mido

      mido.get_input_names()
    except Exception as e:
      self.skipTest(f'no MIDI: {e}')
    if bs.find_port(mido.get_input_names()):
      self.skipTest('a BeatStep is plugged in')
    device = PretendFirmware(mido)
    time.sleep(0.2)
    try:
      songs = bytes((i * 13 + 5) & 0xFF for i in range(bs.STORAGE_END - bs.APP_END))
      device.flash[bs.APP_END : bs.STORAGE_END] = songs
      self.assertEqual(bs.backup(), songs)
      device.flash[bs.APP_END : bs.STORAGE_END] = b'\xff' * len(songs)
      bs.restore(songs)
      self.assertEqual(bytes(device.flash[bs.APP_END : bs.STORAGE_END]), songs)
      self.assertEqual(device.flash[bs.STORAGE_END :], b'\xff' * (0x10000 - bs.STORAGE_END))
      time.sleep(0.2)
      self.assertTrue(device.restarted)
      with self.assertRaises(bs.LedError):
        bs.restore(songs[:100])
    finally:
      device.unplug()


if __name__ == '__main__':
  unittest.main(verbosity=2)

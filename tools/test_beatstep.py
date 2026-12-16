#!/usr/bin/env python3
# /// script
# requires-python = ">=3.9"
# dependencies = ["mido>=1.3", "python-rtmidi>=1.5"]
# ///
"""Tests for beatstep.py: uv run tools/test_beatstep.py

The flashing test uses virtual MIDI ports (mac & linux), with a pretend BeatStep on them. Unplug any real one first.
"""

import io
import os
import queue
import sys
import threading
import time
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import beatstep as bs  # noqa: E402
import songs  # noqa: E402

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


class SongsTest(unittest.TestCase):
  def setUp(self):
    try:
      import mido
    except ImportError:
      self.skipTest('needs mido')
    self.mido = mido

  def midi(self, hits, tpb=480):
    """A MIDI file of (16th notes from the start, note, velocity)."""
    mido = self.mido
    mid = mido.MidiFile(ticks_per_beat=tpb)
    track = mido.MidiTrack()
    now = 0
    for at, note, velocity in sorted(hits):
      tick = round(at * tpb / 4)
      track.append(mido.Message('note_on', channel=9, note=note, velocity=velocity, time=tick - now))
      track.append(mido.Message('note_off', channel=9, note=note, time=0))
      now = tick
    mid.tracks.append(track)
    out = io.BytesIO()
    mid.save(file=out)
    return out.getvalue()

  def test_track_bytes(self):
    t = songs.Track(42, 0x8421, [i % 8 for i in range(16)], [i % 4 for i in range(16)])
    self.assertEqual(len(t.pack()), 15)
    again = songs.Track.unpack(t.pack())
    self.assertEqual((again.note, again.steps, again.levels, again.ratchets), (t.note, t.steps, t.levels, t.ratchets))

  def test_midi_to_steps(self):
    data = self.midi(
      [(0, 36, 100), (8, 36, 127), (2, 42, 90), (2.5, 42, 60), (4, 42, 80), (4 + 1 / 3, 42, 80), (4 + 2 / 3, 42, 80)]
      + [(16, 36, 100), (12.1, 38, 30)]
    )
    beat, later = songs.beat_from_midi(self.mido, data)
    self.assertEqual(later, 1)  # the second bar
    kick, hat, snare = beat[36], beat[42], beat[38]
    self.assertEqual(kick.steps, 1 | 1 << 8)
    self.assertEqual((kick.levels[0], kick.levels[8]), (4, 7))
    self.assertEqual(hat.steps, 1 << 2 | 1 << 4)
    self.assertEqual((songs.HITS[hat.ratchets[2]], songs.HITS[hat.ratchets[4]]), (2, 3))
    self.assertEqual(hat.levels[2], 3)  # the loudest hit in the step: 90 is nearest 84
    self.assertEqual(snare.steps, 1 << 12)  # a little late still counts
    self.assertEqual(snare.levels[12], 0)

  def test_midi_round_trip(self):
    tracks = [songs.Track(36 + t) for t in range(16)]
    tracks[0] = songs.Track(36, 0x0101, [7] + [4] * 15, [0] * 16)
    tracks[6] = songs.Track(42, 0xAAAA, [2] * 16, [i % 4 for i in range(16)])
    beat, later = songs.beat_from_midi(self.mido, songs.midi_from_pattern(self.mido, tracks))
    self.assertEqual(later, 0)
    self.assertEqual(sorted(beat), [36, 42])
    for t in (0, 6):
      b, want = beat[tracks[t].note], tracks[t]
      self.assertEqual(b.steps, want.steps)
      on = [s for s in range(16) if want.steps >> s & 1]
      self.assertEqual([b.levels[s] for s in on], [want.levels[s] for s in on])
      self.assertEqual([b.ratchets[s] for s in on], [want.ratchets[s] for s in on])

  def test_place(self):
    song = [[songs.Track(36 + t) for t in range(16)] for _ in range(16)]
    song[3][15] = songs.Track(51, 1)  # track 16 is used in pattern 4
    beat = {36: songs.Track(36, 1), 38: songs.Track(38, 2), 82: songs.Track(82, 4), 56: songs.Track(56, 8)}
    tracks, where = songs.place(beat, song, 0)
    self.assertEqual(where, {36: 0, 38: 2, 56: 1, 82: 3})  # new notes go on the first tracks that are free
    self.assertEqual([t.note for t in tracks[:4]], [36, 56, 38, 82])
    self.assertEqual(tracks[2].steps, 2)
    self.assertEqual(tracks[5].steps, 0)  # the rest of the pattern is cleared
    # a track used only in the pattern being replaced is free
    song[2][0] = songs.Track(36, 1)
    song[0][1] = songs.Track(37, 1)
    self.assertEqual(songs.place({90: songs.Track(90, 1)}, song, 0)[1], {90: 1})
    for t in range(16):
      song[5][t] = songs.Track(36 + t, 1)
    with self.assertRaises(bs.LedError):
      songs.place({90: songs.Track(90, 1)}, song, 0)


class Ports:
  """Virtual MIDI ports named like a BeatStep, answered from a thread that polls them. (A callback can hang for
  good when the port closes as a message comes in.)"""

  def __init__(self, mido, name, handler):
    self.output = mido.open_output(name, virtual=True)
    self.input = bs.MidiIn(name, virtual=True)
    self.mido = mido
    self.running = True
    self.thread = threading.Thread(target=self._poll, args=(handler,), daemon=True)
    self.thread.start()

  def _poll(self, handler):
    while self.running:
      for message in self.input.pending():
        handler(self.mido.Message.from_bytes(message), self.output)
      time.sleep(0.001)

  def close(self):
    self.running = False
    if threading.current_thread() is not self.thread:
      self.thread.join()
    self.input.close()
    self.output.close()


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
    self.ports = [Ports(self.mido, name, handler)]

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
    self.tracks = [[songs.Track(36 + t).pack() for t in range(16)] for _ in range(16)]
    bs.RESTART_TO_LOOK = False
    self.ports = [Ports(mido, 'Arturia BeatStep', self.got)]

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
    elif d[3] == songs.CMD_TRACK_GET:
      out.send(self.mido.Message('sysex', data=d + songs.request(0, 0, 0, self.tracks[d[4]][d[5]])[6:]))
    elif d[3] == songs.CMD_TRACK_SET:
      self.tracks[d[4]][d[5]] = bytes(d[6 + i] | d[7 + i] << 4 for i in range(0, len(d) - 6, 2))
      out.send(self.mido.Message('sysex', data=d[:6]))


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


class PushTest(unittest.TestCase):
  def test_push_and_pull(self):
    try:
      import mido

      mido.get_input_names()
    except Exception as e:
      self.skipTest(f'no MIDI: {e}')
    if bs.find_port(mido.get_input_names()):
      self.skipTest('a BeatStep is plugged in')
    device = PretendFirmware(mido)
    time.sleep(0.2)
    folder = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '.test-songs')
    os.makedirs(folder, exist_ok=True)
    try:
      tracks = [songs.Track(36 + t) for t in range(16)]
      tracks[0] = songs.Track(36, 0x1111)
      tracks[1] = songs.Track(56, 0x0F00, ratchets=[3] * 16)  # a note no track plays
      beat = os.path.join(folder, 'beat.mid')
      with open(beat, 'wb') as f:
        f.write(songs.midi_from_pattern(mido, tracks))
      songs.main(['push', '3', beat, beat])
      for p in (2, 3):
        on = songs.Track.unpack(device.tracks[p][1])
        self.assertEqual((on.note, on.steps, on.ratchets[8]), (56, 0x0F00, 3))
        self.assertEqual(songs.Track.unpack(device.tracks[p][0]).steps, 0x1111)
      back = os.path.join(folder, 'back.mid')
      songs.main(['pull', '3', back])
      with open(back, 'rb') as f:
        self.assertEqual(sorted(songs.beat_from_midi(mido, f.read())[0]), [36, 56])
    finally:
      device.unplug()
      for name in os.listdir(folder):
        os.remove(os.path.join(folder, name))
      os.rmdir(folder)


if __name__ == '__main__':
  unittest.main(verbosity=2)

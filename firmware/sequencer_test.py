# Runs the patched firmware on an emulated BeatStep. Build it first: npm run firmware:sequencer

import os
import unittest

from emulator import BeatStep, CHAN, LEDS, MODE, PAGE, PAD_PRESS, PAD_RELEASE, PERIOD, PLAY, RECALL, SEQ, SHIFT, STOP, STORE

BUILD = os.path.join(os.path.dirname(os.path.abspath(__file__)), 'build')
SONG = 0xFA00  # in flash
STEP = 150  # clock ticks in a 1/16 step
SAVE_LOOPS = 10050  # the loop counts as 1/5ms, and it saves after 2s


def build(name):
  with open(os.path.join(BUILD, name), 'rb') as f:
    return f.read()


STOCK = build('stock-1.2.0.3.image.bin')
PATCHED = build('sequencer.image.bin')


def notes(events, kind):
  return [note - 0x24 for _, status, note, _ in events if status >> 4 == kind]


class SequencerTest(unittest.TestCase):
  def start(self, flash=None):
    b = BeatStep(PATCHED, flash)
    b.tap(SEQ)
    self.assertEqual(b.word(MODE), 1)
    return b

  def hold(self, b, button, pad):
    b.press(button)
    b.pad(pad)
    b.release(button)

  # press PLAY for some steps, returns what started in each, as [(step, tracks)]
  def play(self, b, steps):
    b.loop(300)
    b.take_midi()
    b.tap(PLAY)
    out = []
    for _ in range(steps * STEP // 10):
      on = notes(b.take_midi(), 9)
      if on:
        out.append((b.playhead(), on))
      b.loop(clock=10)
    return out

  def test_only_changes_calls_and_blank_space(self):
    blank = 0x0800CA60 - 0x08002000
    changed = {i & ~3 for i in range(blank) if STOCK[i] != PATCHED[i]}
    self.assertLessEqual(len(changed), 9 * 2)
    self.assertEqual(STOCK[-PAGE:-2], PATCHED[-PAGE:-2])

  def test_toggles_steps(self):
    b = self.start()
    self.assertEqual(b.leds('blue'), [])
    for pad in (0, 4, 15):
      b.pad(pad)
    self.assertEqual(b.leds('blue'), [0, 4, 15])
    b.pad(4)
    self.assertEqual(b.leds('blue'), [0, 15])

  def test_previews_a_step_when_stopped(self):
    b = self.start()
    b.pad(3)
    self.assertEqual(notes(b.take_midi(), 9), [0])
    b.loop(200)
    self.assertEqual(b.take_midi(), [])
    b.loop(100)
    self.assertEqual(notes(b.take_midi(), 8), [0])
    b.pad(3)
    self.assertEqual(b.take_midi(), [])

  def test_tracks(self):
    b = self.start()
    b.pad(0)
    b.press(CHAN)
    self.assertEqual(b.leds('blue'), [0])
    b.pad(5)
    self.assertEqual(b.leds('blue'), [5])
    b.release(CHAN)
    self.assertEqual(b.leds('blue'), [])
    b.pad(8)
    self.hold(b, CHAN, 0)
    self.assertEqual(b.leds('blue'), [0])
    self.assertEqual(self.play(b, 16), [(0, [0]), (8, [5])])

  def test_patterns(self):
    b = self.start()
    b.pad(0)
    b.press(RECALL)
    self.assertEqual(b.leds('blue'), [0])
    b.pad(9)
    self.assertEqual(b.leds('blue'), [9])
    b.release(RECALL)
    self.assertEqual(b.leds('blue'), [])
    b.pad(2)
    # copy pattern 10 to 12, and change the copy
    self.hold(b, STORE, 11)
    self.assertEqual(b.leds('blue'), [2])
    b.pad(3)
    self.assertEqual(b.leds('blue'), [2, 3])
    self.hold(b, RECALL, 9)
    self.assertEqual(b.leds('blue'), [2])
    self.hold(b, RECALL, 0)
    self.assertEqual(b.leds('blue'), [0])

  def test_plays_in_time_and_loops(self):
    b = self.start()
    for pad in (0, 4, 8, 12):
      b.pad(pad)
    self.hold(b, CHAN, 2)
    for pad in (4, 12, 15):
      b.pad(pad)
    bar = [(0, [0]), (4, [0, 2]), (8, [0]), (12, [0, 2]), (15, [2])]
    self.assertEqual(self.play(b, 32), bar * 2)
    self.assertEqual(b.word(PERIOD), 16 * STEP)

  def test_shows_the_playhead(self):
    b = self.start()
    b.pad(1)
    b.tap(PLAY)
    b.loop(1)
    for step in range(16):
      b.loop(STEP // 10 // 2, clock=10)
      self.assertEqual(b.leds('red'), [step])
      self.assertEqual(b.leds('blue'), [1])
      b.loop(STEP // 10 - STEP // 10 // 2, clock=10)
    b.tap(STOP)
    self.assertEqual(b.leds('red'), [])
    self.assertEqual(b.leds('blue'), [1])

  def test_every_note_stops(self):
    b = self.start()
    for track in range(0, 16, 3):
      self.hold(b, CHAN, track)
      for pad in (track, (track + 1) % 16, 7):
        b.pad(pad)
    b.loop(300)
    b.take_midi()
    b.tap(PLAY)
    b.loop(STEP // 10 * 7 + 5, clock=10)
    b.tap(STOP)
    b.loop(5)
    events = b.take_midi()
    self.assertGreater(len(notes(events, 9)), 10)
    sounding = set()
    for _, status, note, _ in events:
      if status >> 4 == 9:
        self.assertNotIn(note, sounding)
        sounding.add(note)
      elif status >> 4 == 8:
        sounding.remove(note)
    self.assertEqual(sounding, set())

  def test_all_tracks_at_once_reach_the_midi_out(self):
    b = self.start()
    for track in range(16):
      self.hold(b, CHAN, track)
      b.pad(0)
      b.pad(1)
    b.loop(300)
    b.din.clear()
    b.take_midi()
    b.tap(PLAY)
    b.loop(STEP // 10 * 2 + 8, clock=10)
    b.loop(100)
    sent = b''.join(bytes(e[1:]) for e in b.take_midi())
    self.assertEqual(len(sent), 16 * 4 * 3)
    # after the "play" message that stock sends, and with its clock in between
    self.assertEqual(bytes(b.din).replace(b'\xf8', b'').split(b'\xf7')[-1], sent)

  def test_saves_when_stopped(self):
    b = self.start()
    before = b.read_flash()
    b.erased.clear()
    b.programmed.clear()
    self.hold(b, CHAN, 4)
    b.pad(6)
    self.hold(b, STORE, 15)
    b.tap(PLAY)
    b.loop(SAVE_LOOPS)
    self.assertEqual(b.erased, [], 'it must not write flash while playing')
    b.tap(STOP)
    b.loop(SAVE_LOOPS)
    self.assertEqual(b.erased, [0x0800F800])
    self.assertEqual(b.leds('red'), [], 'it said that saving failed')
    self.assertEqual((min(b.programmed), max(b.programmed)), (0x0800F800, 0x0800FBFE))
    flash = b.read_flash()
    self.assertEqual(flash[:SONG], before[:SONG], 'it changed the app or a memory')
    self.assertEqual(flash[SONG + 512:], before[SONG + 512:], 'it wrote past the song')
    b.loop(SAVE_LOOPS)
    self.assertEqual(len(b.erased), 1, 'it should only save once')

    # toggling something twice isn't a change
    b.pad(1)
    b.pad(1)
    b.loop(SAVE_LOOPS)
    self.assertEqual(len(b.erased), 1)

    b = self.start(flash)
    self.assertEqual(b.leds('blue'), [])
    self.hold(b, CHAN, 4)
    self.assertEqual(b.leds('blue'), [6])
    self.hold(b, RECALL, 15)
    self.assertEqual(b.leds('blue'), [6])
    self.hold(b, RECALL, 1)
    self.assertEqual(b.leds('blue'), [])

  def test_shift_still_changes_the_step_size(self):
    b = self.start()
    self.hold(b, SHIFT, 12)
    b.pad(0)
    b.tap(PLAY)
    b.loop(1)
    self.assertEqual(b.word(PERIOD), 16 * 600)

  def test_only_uses_its_own_ram(self):
    b = self.start()
    for track in range(16):
      self.hold(b, CHAN, track)
      b.pad(track)
    self.play(b, 16)
    # nothing used what's above the patch, which starts where stock's RAM ends
    above = bytes(b.uc.mem_read(0x20002800, 0x2800))
    self.assertEqual(above, b'\xa5' * len(above))

  # press the same things on both. Not PLAY, because that does sound different
  def test_cntrl_mode_is_still_stock(self):
    def run(image):
      b = BeatStep(image)
      out = []
      for button in (None, CHAN, SHIFT, STORE, RECALL):
        if button:
          b.press(button)
        for pad in range(16):
          b.event(PAD_PRESS, 0x70 + pad, 90)
          out.append(bytes(b.uc.mem_read(LEDS, 6)))
          b.event(PAD_RELEASE, 0x70 + pad, 0)
          out.append(bytes(b.uc.mem_read(LEDS, 6)))
        for knob in range(17):
          b.event(7, 0x20 + knob, 1)
          b.event(8, 0x20 + knob, 2)
        if button:
          b.release(button)
        out.append(bytes(b.uc.mem_read(LEDS, 6)))
        out.append(b.take_midi())
      out.append(bytes(b.din))
      out.append(b.read_flash()[0xD800:])
      return out

    self.assertEqual(run(STOCK), run(PATCHED))


if __name__ == '__main__':
  unittest.main()

#!/usr/bin/env python3
# /// script
# requires-python = ">=3.9"
# dependencies = ["unicorn>=2"]
# ///
"""The sequencer on an emulated BeatStep: pio run -t emulate (see lib/beatstep/scripts/emulator.py)."""

import os
import struct
import sys
import unittest

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'lib', 'beatstep', 'scripts'))
import emulator  # noqa: E402
from emulator import (  # noqa: E402
  BeatStep,
  DADDR,
  FLAG_PAGE,
  FLASH,
  FLASH_SIZE,
  GPIOA,
  GPIOB,
  GPIOC,
  MODE,
  PLAY,
  SHIFT,
  STORAGE,
  SYNC,
  VALID,
)
from emulator import BootTest  # noqa: E402, F401  the SDK's own tests run too

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..', 'tools'))
import songs  # noqa: E402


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
    b.ms(70)  # the preview lasts half a step
    din = b.take_din()
    self.assertEqual(din[:2], bytes([0x99, 36]))
    self.assertIn(bytes([0x89, 36, 0]), din)

  def test_knob_sets_the_steps_velocity(self):
    b = self.b
    b.ms(10)
    b.hit(0)  # a step to play
    b.turn_knob(0, 3, bounce=8)  # a level a click, from 4 (100)
    b.turn_knob(0, -1, bounce=8)
    b.ms(200)
    self.assertIn(bytes([0x99, 36, 120]), b.take_din())  # the preview
    b.tap(PLAY)
    b.interrupt('TIM2_IRQHandler')
    b.ms(1)
    self.assertIn(bytes([0x99, 36, 120]), b.take_din())

  def test_shift_knob_sets_a_ratchet(self):
    b = self.b
    b.ms(10)
    b.hit(0)
    b.ms(200)
    b.take_din()
    b.button(SHIFT, True)
    b.turn_knob(0, 3, bounce=8)  # 6 hits
    b.ms(200)
    b.take_din()
    b.turn_knob(0, 1, bounce=8)  # it's at the most, but you still hear it
    b.button(SHIFT, False)
    b.ms(200)
    self.assertEqual(b.take_din().count(bytes([0x99, 36, 100])), 6)  # the preview
    b.tap(PLAY)
    for _ in range(6):
      b.interrupt('TIM2_IRQHandler')
      b.ms(1)
    self.assertEqual(b.take_din().count(bytes([0x99, 36, 100])), 6)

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

  def test_knobs_send_cc_in_cntrl_mode(self):
    b = self.b
    b.ms(10)
    b.tap(MODE)
    b.take_din()
    b.turn_knob(15, 2, bounce=8)
    self.assertEqual(b.take_din(), bytes([0xB9, 35, 1, 0xB9, 35, 2]))

  def test_fast_turns(self):
    """A real knob turned fast, recorded: every click counts, and none go the wrong way."""
    with open(os.path.join(os.path.dirname(os.path.abspath(__file__)), 'knob-fast.txt')) as f:
      turns = [
        [tuple(map(int, line.split())) for line in part.splitlines() if line and not line.startswith('#')]
        for part in f.read().split('\n\n')
      ]
    b = self.b
    b.enumerate()
    b.ms(10)
    b.sysex_from_host(bytes([0xF0, 0x7D, 0x42, 0x53, 0x04, 1, 0xF7]))  # monitor: it sends each knob click
    clicks = []
    for trace in turns[:2]:
      b.take_usb()
      b.replay_knob(0, trace)
      data = b.take_sysex()
      knob = bytes([0xF0, 0x7D, 0x42, 0x53, 0x05, 0])  # F0 7D 42 53 05 knob clicks+64 F7
      clicks.append([data[i + 6] - 64 for i in range(len(data) - 7) if data[i : i + 6] == knob])
    cw = [sum(c for c in turn if c > 0) for turn in clicks]
    ccw = [-sum(c for c in turn if c < 0) for turn in clicks]
    self.assertGreater(cw[0], 40)
    self.assertEqual(ccw[0], 0)
    self.assertEqual(cw[1], 0)
    self.assertGreater(ccw[1], 40)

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
    self.assertEqual(b.word(STORAGE), 0x32514553)
    flash = b.uc.mem_read(FLASH, FLASH_SIZE)
    again = BeatStep(flash)
    again.ms(3)
    self.assertEqual(again.leds()[0], {5})
    # only ever writes its own storage
    self.assertEqual(b.flash_writes, {STORAGE + i * 0x400 for i in range(4)})

  def test_computer_gets_and_sets_tracks(self):
    b = self.b
    b.enumerate()
    b.ms(10)
    track = songs.Track(40, 0b1000000100000001, [4] * 8 + [7] + [4] * 7, [0] * 15 + [1])  # steps 1, 9, 16
    b.take_usb()
    b.sysex_from_host(b'\xf0' + songs.request(songs.CMD_TRACK_SET, 0, 0, track.pack()) + b'\xf7')
    self.assertEqual(b.take_sysex(), b'\xf0' + songs.request(songs.CMD_TRACK_SET, 0, 0) + b'\xf7')
    self.assertEqual(b.leds()[0], {0, 8, 15})
    ask = songs.request(songs.CMD_TRACK_GET, 0, 0)
    b.sysex_from_host(b'\xf0' + ask + b'\xf7')
    reply = b.take_sysex()[1 + len(ask) : -1]
    self.assertEqual(bytes(reply[i] | reply[i + 1] << 4 for i in range(0, len(reply), 2)), track.pack())
    # bad levels are refused
    bad = bytearray(track.pack())
    bad[3] = 0xF0
    b.sysex_from_host(b'\xf0' + songs.request(songs.CMD_TRACK_SET, 0, 1, bad) + b'\xf7')
    b.take_usb()
    b.sysex_from_host(b'\xf0' + songs.request(songs.CMD_TRACK_GET, 0, 1) + b'\xf7')
    self.assertEqual(songs.Track.unpack(bytes(r | s << 4 for r, s in zip(*[iter(b.take_sysex()[7:-1])] * 2))).note, 37)
    # it plays it
    b.take_din()
    b.tap(PLAY)
    hits = []
    for _ in range(16 * 6):
      b.interrupt('TIM2_IRQHandler')
      b.ms(1)
      din = b.take_din()
      hits += [din[i + 1 : i + 3] for i in range(len(din) - 2) if din[i] == 0x99]
    self.assertEqual(hits, [bytes([40, 100]), bytes([40, 127]), bytes([40, 100]), bytes([40, 100])])
    # and saves it, the way songs.py reads backups
    b.tap(PLAY)
    b.ms(2100)
    song = songs.song_from_backup(bytes(b.uc.mem_read(STORAGE, 0x2400)))
    self.assertEqual(song[0][0].pack(), track.pack())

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
    b.ms(70)
    packets = b.take_usb()
    self.assertEqual(packets[0][:3], bytes([0x09, 0x99, 36]))
    self.assertEqual(packets[1], bytes([0x08, 0x89, 36, 0]))

    # identity, like stock but an older version
    b.sysex_from_host(bytes([0xF0, 0x7E, 0x7F, 0x06, 0x01, 0xF7]))
    self.assertEqual(b.take_sysex(), bytes.fromhex('f07e00060200206b02000600000005 00f7'.replace(' ', '')))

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
  emulator.main()

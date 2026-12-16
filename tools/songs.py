#!/usr/bin/env python3
# /// script
# requires-python = ">=3.9"
# dependencies = ["mido>=1.3", "python-rtmidi>=1.5"]
# ///
"""Put beats on this repo's sequencer, a pattern at a time, as MIDI files, and get them back off it.

  songs.py push 5 beat.mid [more.mid ...]   put a 1-bar MIDI drum loop on pattern 5 (and the next ones, for more)
  songs.py pull 5 beat.mid                  save pattern 5 as a MIDI file
  songs.py show [songs.bin]                 the patterns on the BeatStep, or in a backup from beatstep.py backup

Files can be URLs, like the beats from Pocket Operations in https://github.com/konsumer/pocketopweb/tree/main/midi
push and pull need the sequencer running, version 0.4 or later. See docs/midi.md.
"""

import argparse
import io
import os
import struct
import sys
import urllib.request

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import beatstep as bs  # noqa: E402

PATTERNS = TRACKS = STEPS = 16
LEVELS = (24, 44, 64, 84, 100, 112, 120, 127)  # velocity of each level, as in firmware/src/sequencer/seq.c
DEFAULT_LEVEL = 4
HITS = (1, 2, 3, 6)  # hits in a step, for each ratchet
TICKS = 6  # MIDI clocks in a step

CMD_TRACK_GET = 0x10
CMD_TRACK_SET = 0x11


class Track:
  """One track of one pattern: its note (the same in every pattern), and each step's on/off, level and ratchet."""

  def __init__(self, note, steps=0, levels=None, ratchets=None):
    self.note = note
    self.steps = steps
    self.levels = list(levels or [DEFAULT_LEVEL] * STEPS)
    self.ratchets = list(ratchets or [0] * STEPS)

  def pack(self):
    """As the sequencer gets and sets it: note, steps (little-endian), levels (4 bits each), ratchets (2 bits)."""
    lv, r = self.levels, self.ratchets
    return (
      bytes([self.note])
      + struct.pack('<H', self.steps)
      + bytes(lv[i] | lv[i + 1] << 4 for i in range(0, STEPS, 2))
      + bytes(r[i] | r[i + 1] << 2 | r[i + 2] << 4 | r[i + 3] << 6 for i in range(0, STEPS, 4))
    )

  @classmethod
  def unpack(cls, data):
    return cls(
      data[0],
      struct.unpack_from('<H', data, 1)[0],
      [data[3 + i // 2] >> (i % 2 * 4) & 0x0F for i in range(STEPS)],
      [data[11 + i // 4] >> (i % 4 * 2) & 3 for i in range(STEPS)],
    )

  def row(self):
    out = ''
    for s in range(STEPS):
      hits = HITS[self.ratchets[s]]
      on = self.steps >> s & 1
      out += (str(hits) if hits > 1 else 'X' if self.levels[s] > DEFAULT_LEVEL else 'x') if on else '.'
    return out


# MIDI files


def load(source):
  if source.startswith(('http://', 'https://')):
    with urllib.request.urlopen(source) as r:
      return r.read()
  with open(source, 'rb') as f:
    return f.read()


def beat_from_midi(mido, data):
  """The notes in the first bar of a MIDI file, on the step grid: {note: (steps, levels, ratchets)}. Hits closer
  together than a step become a ratchet. Notes after the first bar are left out; returns how many."""
  mid = mido.MidiFile(file=io.BytesIO(data))
  hits = {}  # note: {step: [max velocity, clock positions in the step]}
  later = 0
  for track in mid.tracks:
    tick = 0
    for message in track:
      tick += message.time
      if message.type != 'note_on' or message.velocity == 0:
        continue
      clock = round(tick * 24 / mid.ticks_per_beat)
      step, at = divmod(clock, TICKS)
      if step >= STEPS:
        later += 1
        continue
      h = hits.setdefault(message.note, {}).setdefault(step, [0, set()])
      h[0] = max(h[0], message.velocity)
      h[1].add(at)
  beat = {}
  for note, steps in hits.items():
    t = Track(note)
    for step, (velocity, at) in steps.items():
      t.steps |= 1 << step
      t.levels[step] = min(range(len(LEVELS)), key=lambda level: abs(LEVELS[level] - velocity))
      t.ratchets[step] = next(r for r, n in enumerate(HITS) if all(a % (TICKS // n) == 0 for a in at))
    beat[note] = t
  return beat, later


def midi_from_pattern(mido, tracks, channel=9):
  """A 1-bar MIDI file of a pattern: each hit half as long as the time to the next one."""
  mid = mido.MidiFile(ticks_per_beat=96)
  per_clock = mid.ticks_per_beat // 24
  events = []
  for t in tracks:
    for s in range(STEPS):
      if t.steps >> s & 1:
        n = HITS[t.ratchets[s]]
        every = TICKS // n * per_clock
        for i in range(n):
          at = s * TICKS * per_clock + i * every
          events.append((at, 1, mido.Message('note_on', channel=channel, note=t.note, velocity=LEVELS[t.levels[s]])))
          events.append((at + every // 2, 0, mido.Message('note_off', channel=channel, note=t.note)))
  track = mido.MidiTrack()
  now = 0
  for at, _, message in sorted(events, key=lambda e: (e[0], e[1])):
    track.append(message.copy(time=at - now))
    now = at
  track.append(mido.MetaMessage('end_of_track', time=STEPS * TICKS * per_clock - now))
  mid.tracks.append(track)
  out = io.BytesIO()
  mid.save(file=out)
  return out.getvalue()


def place(beat, song, pattern):
  """The pattern's tracks with the beat on them. A note goes on the track that plays it, or else on a track that's
  empty in every pattern (which then plays it). song is every pattern's tracks."""
  notes = [song[pattern][t].note for t in range(TRACKS)]
  used = [any(song[p][t].steps for p in range(PATTERNS) if p != pattern) for t in range(TRACKS)]
  out = [Track(notes[t]) for t in range(TRACKS)]
  where = {}
  for note in sorted(beat):
    if note in notes:
      where[note] = notes.index(note)
  for note in sorted(beat):
    if note not in where:
      free = [t for t in range(TRACKS) if not used[t] and t not in where.values()]
      if not free:
        raise bs.LedError(f'No track for note {note}: every track plays another note, in another pattern')
      where[note] = free[0]
  for note, t in where.items():
    out[t] = beat[note]
  return out, where


# the BeatStep


def request(cmd, pattern, track, data=b''):
  return bs.SYSEX_ID + bytes([cmd, pattern, track]) + bytes(n for b in data for n in (b & 0x0F, b >> 4))


def get_pattern(device, pattern):
  tracks = []
  for t in range(TRACKS):
    ask = request(CMD_TRACK_GET, pattern, t)
    reply = bs.ask(device, ask, ask)[len(ask) :]  # (mido leaves out F0 and F7)
    tracks.append(Track.unpack(bytes(reply[i] | reply[i + 1] << 4 for i in range(0, len(reply), 2))))
  return tracks


def get_song(device):
  return [get_pattern(device, p) for p in range(PATTERNS)]


def set_pattern(device, pattern, tracks):
  for t, track in enumerate(tracks):
    bs.ask(device, request(CMD_TRACK_SET, pattern, t, track.pack()), request(CMD_TRACK_SET, pattern, t))


def connected():
  mido = bs.midi()
  device = bs.connect(mido)
  if not device:
    raise bs.LedError('BeatStep not found. Is it plugged in?')
  return mido, device


def pattern_number(text):
  n = int(text)
  if not 1 <= n <= PATTERNS:
    raise argparse.ArgumentTypeError('patterns are 1-16')
  return n - 1


# reading backups (beatstep.py backup) and flash dumps (beatstep.py read)

MAGIC = 0x32514553  # "SEQ2", firmware/src/sequencer/main.c
SONG_SIZE = 3608
SLOT_SIZE = 4096


def fnv(data):
  h = 2166136261
  for b in data:
    h = ((h ^ b) * 16777619) & 0xFFFFFFFF
  return h


def song_from_backup(data):
  """Every pattern's tracks in the newest song in a backup, or None."""
  if len(data) == 0x10000:
    data = data[bs.APP_END : bs.STORAGE_END]
  best = None
  for slot in range(2):
    r = data[slot * SLOT_SIZE :]
    magic, count = struct.unpack_from('<II', r)
    end = 8 + SONG_SIZE
    if magic == MAGIC and struct.unpack_from('<I', r, end)[0] == fnv(r[:end]) and (not best or count > best[0]):
      best = (count, r[8:end])
  if not best:
    return None
  g = best[1]
  song = []
  for p in range(PATTERNS):
    tracks = []
    for t in range(TRACKS):
      i = p * TRACKS + t
      tracks.append(
        Track.unpack(bytes([g[3584 + t]]) + g[p * 32 + t * 2 :][:2] + g[512 + i * 8 :][:8] + g[2560 + i * 4 :][:4])
      )
    song.append(tracks)
  return song


# commands


def cmd_push(args):
  mido, device = connected()
  try:
    song = get_song(device)
    for i, source in enumerate(args.files):
      pattern = args.pattern + i
      if pattern >= PATTERNS:
        raise bs.LedError(f'Out of patterns: {source} would go past pattern 16')
      beat, later = beat_from_midi(mido, load(source))
      tracks, where = place(beat, song, pattern)
      set_pattern(device, pattern, tracks)
      song[pattern] = tracks
      for other in song:  # every pattern shares the tracks' notes
        for t in range(TRACKS):
          other[t].note = tracks[t].note
      on = ', '.join(f'note {n} on track {t + 1}' for n, t in sorted(where.items(), key=lambda w: w[1]))
      print(f'Pattern {pattern + 1}: {os.path.basename(source)}: {on or "nothing"}')
      if later:
        print(f'  left out {later} notes after the first bar')
  finally:
    device.close()


def cmd_pull(args):
  mido, device = connected()
  try:
    tracks = get_pattern(device, args.pattern)
  finally:
    device.close()
  with open(args.file, 'wb') as f:
    f.write(midi_from_pattern(mido, tracks))
  print(f'Saved pattern {args.pattern + 1} to {args.file}')


def cmd_show(args):
  if args.file:
    with open(args.file, 'rb') as f:
      song = song_from_backup(f.read())
    if not song:
      sys.exit('No song in that (it needs one saved by the sequencer, version 0.3 or later)')
  else:
    _, device = connected()
    try:
      song = get_song(device)
    finally:
      device.close()
  for p in range(PATTERNS):
    if not any(t.steps for t in song[p]):
      continue
    print(f'pattern {p + 1}')
    for t, track in enumerate(song[p]):
      if track.steps:
        print(f'  track {t + 1:2} note {track.note:3}  {track.row()}')
  print('x: a hit, X: louder than the middle, 2/3/6: a ratchet')


def main(argv=None):
  parser = argparse.ArgumentParser(description=__doc__.split('\n')[0])
  sub = parser.add_subparsers(dest='command', required=True)
  p = sub.add_parser('push', help='put MIDI files on patterns')
  p.add_argument('pattern', type=pattern_number, help='1-16')
  p.add_argument('files', nargs='+', help='1-bar MIDI drum loops (files or URLs), one a pattern')
  p.set_defaults(run=cmd_push)
  p = sub.add_parser('pull', help='save a pattern as a MIDI file')
  p.add_argument('pattern', type=pattern_number, help='1-16')
  p.add_argument('file')
  p.set_defaults(run=cmd_pull)
  p = sub.add_parser('show', help='show the patterns on the BeatStep, or in a backup')
  p.add_argument('file', nargs='?')
  p.set_defaults(run=cmd_show)
  args = parser.parse_args(argv)
  try:
    args.run(args)
  except (bs.LedError, OSError) as e:
    sys.exit(str(e))
  except KeyboardInterrupt:
    sys.exit(1)


if __name__ == '__main__':
  main()

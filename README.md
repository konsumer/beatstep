# BeatStep

New firmware for the original Arturia BeatStep, that makes it a drum sequencer you can use without a computer.

- 16 patterns of 16 drum tracks, with 16 steps each
- each step has its own velocity and ratchet (2, 3 or 6 quick hits), and you hear every change as you make it
- plays your drum machine or synth over USB or the MIDI out jack, and sends MIDI clock
- can follow MIDI clock from your computer instead
- keeps your patterns when you turn it off
- you can always go back to Arturia's firmware

## Installing

1. Download `beatstep.led` from the [latest release](https://github.com/konsumer/beatstep/releases/latest).
2. Quit anything that's using the BeatStep (your DAW, MIDI Control Center, ...).
3. Flash it, either way:
   - with [uv](https://docs.astral.sh/uv/) installed, run `uv run https://raw.githubusercontent.com/konsumer/beatstep/master/tools/beatstep.py flash beatstep.led`, and follow what it says
   - or with Arturia's MIDI Control Center, the way you'd update Arturia's firmware from a file (this should work, but we haven't tried it)

It saves songs where Arturia's firmware keeps its memories (presets). If you care about those, save them with MIDI Control Center first.

If it doesn't start afterwards, or flashing was interrupted: unplug the BeatStep, hold `STOP` + `PLAY` while you plug it back in, and flash again.

## Playing

Each pad is a step (a 1/16 note) of the current track. Track 1 plays note 36 (C1, a kick in General MIDI drums), track 2 plays 37, and so on, on MIDI channel 10 to start with.

Each knob is for the pad under it. You hear what you change as you turn it, so there's nothing to remember. In `CNTRL` mode, the knobs send CCs instead (`STOP` + knob still sets notes).

| control        | what                                                                                                                                      |
| -------------- | ----------------------------------------------------------------------------------------------------------------------------------------- |
| pad            | turn a step on or off (you hear it when it goes on)                                                                                       |
| knob           | that step's velocity: right is louder. Steps start in the middle (velocity 100)                                                           |
| `SHIFT` + knob | that step's ratchet: 1, 2, 3 or 6 hits in the step                                                                                        |
| `STOP` + knob  | that track's note (while `STOP` is held, the pads are tracks)                                                                             |
| `STOP` + pad   | pick the track                                                                                                                            |
| `SHIFT` + pad  | pick the pattern                                                                                                                          |
| `CHAN` + pad   | pick the MIDI channel                                                                                                                     |
| `STORE` + pad  | copy this pattern to that one, and go to it                                                                                               |
| `RECALL` + pad | clear that track in this pattern                                                                                                          |
| `PLAY`         | play / pause                                                                                                                              |
| `STOP`         | stop, and go back to the start                                                                                                            |
| `EXT SYNC`     | follow MIDI clock (and start/stop) from your computer, instead of its own tempo                                                           |
| `CNTRL/SEQ`    | blue: pads edit steps. Red: pads play their track, and knobs send CC 20-35 (knob 1 is CC 20), so you can play along and play with effects |
| LEVEL/RATE     | tempo, 30-300 BPM. Turn it quickly to change it faster                                                                                    |

The pads show the current track: red steps are on, and the blue one is playing (pink is both). A step with a ratchet flickers as it plays. Turning a step off makes it blank again (middle velocity, no ratchet), and so does clearing a track. While you hold `STOP`, `SHIFT`, `CHAN` or `STORE`, the one that's picked is blue. While you hold `RECALL`, the tracks that have steps in this pattern are red.

The Gate out jack pulses on every step while it plays, to keep analog gear in time.

It saves 2 seconds after you change something, but only while it's stopped. So stop it before you unplug it.

It also passes notes from your computer through to the MIDI out jack, so it works as a USB-MIDI interface. See [docs/midi.md](docs/midi.md#this-repos-firmware) for everything it sends and listens to.

### Loading beats

Put any 1-bar MIDI drum loop on a pattern, from a file or a URL, while it's plugged in (even while it plays):

```sh
uv run https://raw.githubusercontent.com/konsumer/beatstep/master/tools/songs.py push 5 beat.mid
```

That replaces pattern 5. With more files, they go on patterns 5, 6, 7, and so on. Each note goes on the track that plays it, or else on a track that no other pattern uses (which then plays that note). Hits are rounded to steps, louder hits get a higher velocity, and hits closer together than a step become a ratchet.

There are hundreds of beats to start with in [pocketopweb](https://github.com/konsumer/pocketopweb/tree/main/midi), from [Pocket Operations](https://shittyrecording.studio/), a great free book of drum patterns ([go get it](https://shittyrecording.studio/)). Push one straight from there:

```sh
uv run https://raw.githubusercontent.com/konsumer/beatstep/master/tools/songs.py push 1 https://raw.githubusercontent.com/konsumer/pocketopweb/main/midi/060_BOOM_BAP.mid
```

`songs.py pull 5 beat.mid` saves pattern 5 as a MIDI file, and `songs.py show` shows every pattern on it.

### Backing up

```sh
uv run https://raw.githubusercontent.com/konsumer/beatstep/master/tools/beatstep.py backup songs.bin
uv run https://raw.githubusercontent.com/konsumer/beatstep/master/tools/beatstep.py restore songs.bin
```

A backup is everything the BeatStep keeps after its firmware, as it is: your songs, and Arturia's memories if they're still there. So it doesn't depend on the version, and restoring it brings back exactly what was there. Both need this firmware running, so back up Arturia's memories after flashing it, but before you change anything.

## Going back to Arturia's firmware

```sh
uv run https://raw.githubusercontent.com/konsumer/beatstep/master/tools/beatstep.py stock
uv run https://raw.githubusercontent.com/konsumer/beatstep/master/tools/beatstep.py flash beatstep-1.2.0.3.led
```

The first one downloads Arturia's firmware 1.2.0.3 from Arturia. MIDI Control Center can also do it, the way you'd normally update the BeatStep. Afterwards, set up its memories again (or restore a backup you made before changing anything, then flash Arturia's firmware).

## Development

| where                                                    | what                                                                     |
| -------------------------------------------------------- | ------------------------------------------------------------------------ |
| [firmware/](firmware/README.md)                          | the firmware: building, testing, debugging, and how the code is laid out |
| [firmware/lib/beatstep](firmware/lib/beatstep/README.md) | the SDK, to make your own firmware                                       |
| [examples/hello](examples/hello)                         | the smallest useful firmware made with the SDK                           |
| [tools/beatstep.py](tools/beatstep.py)                   | read, write, check and flash `.led` firmware files                       |
| [tools/songs.py](tools/songs.py)                         | put MIDI beats on the sequencer's patterns, and get them back            |
| [docs/midi.md](docs/midi.md)                             | MIDI: Arturia's SysEx (settings, LEDs), updating, `.led` files, and ours |
| [docs/hardware.md](docs/hardware.md)                     | what's wired to what: pads, knobs, buttons, LEDs, CV/Gate, flash         |

The firmware is a [PlatformIO](https://platformio.org/) project:

```sh
cd firmware
pio run               # build it
pio run -t upload     # put it on the BeatStep, over USB
```

### tools/beatstep.py

Use it with [uv](https://docs.astral.sh/uv/), or Python 3 with `pip install mido python-rtmidi`.

```sh
uv run tools/beatstep.py flash some.led         # flash a .led, like Arturia's MIDI Control Center
uv run tools/beatstep.py check some.led         # is it OK to flash?
uv run tools/beatstep.py unpack some.led app.bin
uv run tools/beatstep.py pack app.bin some.led  # app.bin is built for 0x08002000
uv run tools/beatstep.py read dump.bin          # read the flash (needs this repo's firmware running)
uv run tools/beatstep.py backup songs.bin       # save the storage (songs, Arturia's memories), and put it back
uv run tools/beatstep.py restore songs.bin
uv run tools/songs.py push 5 beat.mid           # put a MIDI drum loop on pattern 5 (needs the sequencer running)
uv run tools/songs.py pull 5 beat.mid           # save pattern 5 as MIDI
uv run tools/songs.py show [songs.bin]          # the patterns on it, or in a backup
uv run tools/beatstep.py restart [--update]     # restart it, or into the updater (this repo's firmware)
uv run tools/beatstep.py monitor [--raw]        # show knob clicks, or the raw panel matrix (this repo's firmware)
uv run tools/beatstep.py stock                  # download Arturia's firmware 1.2.0.3, to go back
uv run tools/beatstep.py list                   # MIDI ports
```

It never writes Arturia's bootloader, and refuses `.led` files that would. So whatever you flash, you can flash something else after, the same way.

Tests: `uv run tools/test_beatstep.py`. The flashing test needs a Mac or Linux (virtual MIDI ports). Set `BEATSTEP_STOCK` to a copy of Arturia's `.led` to also compare against it.

### History

This started as a sequencer that ran on a computer, and talked to the BeatStep over MIDI:

[![the computer-based sequencer](http://img.youtube.com/vi/WsXOr8mA1gY/0.jpg)](https://www.youtube.com/watch?v=WsXOr8mA1gY "See the computer-based version this grew out of")

## Thanks

- [This blog post](https://www.untergeek.de/2014/11/taming-arturias-beatstep-sysex-codes-for-programming-via-ipad/), for working out the SysEx.
- [doctea's firmware fixes](https://github.com/doctea/original-beatstep-firmware-fixes), for notes on Arturia's firmware, and showing that custom `.led` files flash fine on real hardware.
- [Pocket Operations](https://shittyrecording.studio/), for so many beats to start with.

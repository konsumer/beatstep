# BeatStep sequencer firmware

Firmware for the original Arturia BeatStep, written from scratch, that makes it a 16 pattern x 16 track drum sequencer that doesn't need a computer. It replaces Arturia's app, but not their bootloader, so you can always flash something else (like Arturia's firmware) the same way as before.

**Not tried on a real BeatStep yet.** It's tested on this computer, and in an emulator with pretend hardware. See [hardware.md](../docs/hardware.md) for what we're not sure of.

## Build & flash

It's a [PlatformIO](https://platformio.org/) project: open this folder in VS Code with the PlatformIO extension, or use `pio` (`pip install platformio`). It downloads the compiler, and the Python packages it needs, by itself.

```sh
pio run                 # build .pio/build/beatstep/beatstep.led
pio run -t upload       # flash it over USB, no programmer needed
pio test -e native      # run the sequencer tests on this computer
pio run -t emulate      # boot it on an emulated BeatStep, and test it with pretend hardware
pio debug               # debug it over SWD, with an ST-Link on JP1
```

Flashing works the same as with Arturia's MIDI Control Center: it asks the BeatStep to restart into its bootloader, then sends the file. Quit anything else that's using the BeatStep first.

To go back to Arturia's firmware:

```sh
uv run ../tools/beatstep.py stock beatstep-1.2.0.3.led
uv run ../tools/beatstep.py flash beatstep-1.2.0.3.led
```

If it doesn't start, or flashing was interrupted: unplug it, hold `STOP` + `PLAY` while plugging it back in, and flash again.

Songs are saved where Arturia's firmware keeps its first 4 memories, so if you care about those, back them up with MIDI Control Center first. After going back to stock, set those memories up again.

## Playing it

Steps are 1/16 notes. Track 1 plays note 36 (C1, a kick in General MIDI drums), track 2 plays 37, and so on, on MIDI channel 10 to start with. Notes go out over USB and the MIDI out jack, along with MIDI clock.

| control        | what                                                                           |
| -------------- | ------------------------------------------------------------------------------ |
| pad            | turn a step of the current track on or off (you hear it when it goes on)       |
| `STOP` + pad   | pick the track                                                                 |
| `SHIFT` + pad  | pick the pattern                                                               |
| `CHAN` + pad   | pick the MIDI channel                                                          |
| `STORE` + pad  | copy this pattern to that one, and go to it                                    |
| `RECALL` + pad | clear that track in this pattern                                               |
| `PLAY`         | play / pause                                                                   |
| `STOP`         | stop, and go back to the start                                                 |
| `EXT SYNC`     | follow MIDI clock from USB (and its start/stop) instead of its own             |
| `CNTRL/SEQ`    | blue (SEQ): pads edit steps. Red (CNTRL): pads play their track, to play along |
| knobs 1-16     | velocity of each track                                                         |
| LEVEL/RATE     | tempo (30-300 BPM), faster when you turn it quickly                            |

The pads show the current track: red steps are on, the blue one is playing (pink: both). While you hold `STOP`, `SHIFT`, `CHAN` or `STORE`, the pad of what's picked is blue. While you hold `RECALL`, tracks with steps in this pattern are red.

The Gate out jack pulses on every step while it plays.

It saves 2 seconds after you change something, but only while it's stopped (saving pauses everything for a moment). So stop it before you unplug it.

This is like `beatstep seq`, the computer-based sequencer this repo used to have, but its controls are a little different, because it doesn't need `CNTRL` mode for anything else.

## Code

| file                 | what                                                                             |
| -------------------- | -------------------------------------------------------------------------------- |
| `src/seq.c`          | the sequencer. It doesn't touch hardware, so `test/test_seq` runs it here        |
| `src/main.c`         | ties it to the hardware: panel, pads, MIDI, saving, SysEx                        |
| `src/board.c`        | the hardware: clock, panel scan, pads, LEDs, MIDI out, CV/Gate, flash            |
| `src/usb_midi.c`     | USB-MIDI device                                                                  |
| `src/startup.c`      | vector table, and start-up                                                       |
| `link.ld`            | where things go: the app starts at `0x08002000`, after Arturia's bootloader      |
| `scripts/emulate.py` | boots the image on an emulated chip, with pretend panel, pads, LEDs and USB host |
| `scripts/pio.py`     | packs the `.led` after each build, and flashes it with `tools/beatstep.py`       |

`board.h` is a small API for the hardware, if you'd rather make something else than a drum sequencer.

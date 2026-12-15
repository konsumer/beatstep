# BeatStep

Custom firmware, and tools, for the original Arturia BeatStep.

The BeatStep is a really nice-feeling controller, that's pretty cheap. Arturia's firmware is OK, but a bit wonky for sequencing drum patterns. This repo has firmware written from scratch that makes it a standalone drum sequencer (no computer needed), a Python tool to flash it (or anything else) the same way Arturia's software does, and notes on the hardware and the MIDI protocol.

[![new beatstep sequencer](http://img.youtube.com/vi/WsXOr8mA1gY/0.jpg)](https://www.youtube.com/watch?v=WsXOr8mA1gY "See the computer-based version this grew out of")

| where                                  | what                                                                     |
| -------------------------------------- | ------------------------------------------------------------------------ |
| [firmware/](firmware/README.md)        | the sequencer firmware: how to build, flash and play it                  |
| [tools/beatstep.py](tools/beatstep.py) | read, write, check and flash `.led` firmware files                       |
| [docs/midi.md](docs/midi.md)           | MIDI: Arturia's SysEx (settings, LEDs), updating, `.led` files, and ours |
| [docs/hardware.md](docs/hardware.md)   | what's wired to what: pads, knobs, buttons, LEDs, CV/Gate, flash         |

**The firmware hasn't been tried on a real BeatStep yet**, only in an emulator.

## Quick start

The firmware is a [PlatformIO](https://platformio.org/) project (install the VS Code extension, or `pip install platformio`). It downloads the compiler itself.

```sh
cd firmware
pio run               # build it
pio run -t upload     # put it on the BeatStep, over USB
```

## tools/beatstep.py

Use it with [uv](https://docs.astral.sh/uv/), or Python 3 with `pip install mido python-rtmidi`.

```sh
uv run tools/beatstep.py flash some.led       # flash a .led, like Arturia's MIDI Control Center
uv run tools/beatstep.py check some.led       # is it OK to flash?
uv run tools/beatstep.py unpack some.led app.bin
uv run tools/beatstep.py pack app.bin some.led  # app.bin is built for 0x08002000
uv run tools/beatstep.py read dump.bin        # read the flash (needs this repo's firmware running)
uv run tools/beatstep.py stock                # download Arturia's firmware 1.2.0.3, to go back
uv run tools/beatstep.py list                 # MIDI ports
```

It never writes Arturia's bootloader, and refuses `.led` files that would. So whatever you flash, you can flash something else after, the same way. If something goes wrong: unplug the BeatStep, hold `STOP` + `PLAY` while plugging it back in, and flash again.

Tests: `uv run tools/test_beatstep.py`. The flashing test needs a Mac or Linux (virtual MIDI ports). Set `BEATSTEP_STOCK` to a copy of Arturia's `.led` to also compare against it.

## Thanks

- [This blog post](https://www.untergeek.de/2014/11/taming-arturias-beatstep-sysex-codes-for-programming-via-ipad/), for working out the SysEx.
- [doctea's firmware fixes](https://github.com/doctea/original-beatstep-firmware-fixes), for notes on Arturia's firmware, and showing that custom `.led` files flash fine on real hardware.

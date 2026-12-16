# BeatStep sequencer firmware

Firmware for the original Arturia BeatStep, written from scratch, that makes it a drum sequencer that doesn't need a computer. It replaces Arturia's app, but not their bootloader, so you can always flash something else (like Arturia's firmware) the same way as before.

It's made with the BeatStep SDK in [lib/beatstep](lib/beatstep/README.md), which you can use to make your own firmware.

## Build & flash

It's a [PlatformIO](https://platformio.org/) project: open this folder in VS Code with the PlatformIO extension, or use `pio` (`pip install platformio`). It downloads the compiler, and the Python packages it needs, by itself.

```sh
pio run                 # build .pio/build/beatstep/beatstep.led
pio run -t upload       # flash it over USB, no programmer needed
pio test -e native      # run the sequencer tests on this computer
pio run -t emulate      # boot it on an emulated BeatStep, and test it with pretend hardware
pio run -e hwtest -t upload  # flash a hardware test instead: lights what you press, sends MIDI for everything
pio debug               # debug it over SWD, with an ST-Link on JP1
```

Flashing works the same as with Arturia's MIDI Control Center: it asks the BeatStep to restart into its bootloader, then sends the file. Quit anything else that's using the BeatStep first. See the [main README](../README.md) for how to play it, and how to go back to Arturia's firmware.

## Code

| file                          | what                                                                                    |
| ----------------------------- | --------------------------------------------------------------------------------------- |
| `src/sequencer/seq.c`         | the sequencer. It doesn't touch hardware, so `test/test_seq` runs it here               |
| `src/sequencer/main.c`        | ties it to the BeatStep, with the SDK                                                   |
| `src/hwtest/main.c`           | the hardware test (`-e hwtest`): each part on its own, with start-up stages lit on pads |
| `test/emulate.py`             | the sequencer's tests on an emulated BeatStep                                           |
| `lib/beatstep/`               | the [SDK](lib/beatstep/README.md)                                                       |
| `lib/beatstep/src/board.c`    | the hardware: clock, panel scan, pads, LEDs, MIDI out, CV/Gate, flash                   |
| `lib/beatstep/src/beatstep.c` | the main loop: USB-MIDI, the SysEx it answers itself, panel and pads                    |
| `lib/beatstep/src/usb_midi.c` | USB-MIDI device                                                                         |
| `lib/beatstep/src/startup.c`  | vector table, and start-up                                                              |
| `lib/beatstep/link.ld`        | where things go: the app starts at `0x08002000`, after Arturia's bootloader             |
| `lib/beatstep/scripts/`       | the build (packing the `.led`, flashing) and the emulator                               |

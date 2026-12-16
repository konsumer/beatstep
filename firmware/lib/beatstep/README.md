# BeatStep SDK

Write your own firmware for the original Arturia BeatStep, in plain C. It replaces Arturia's app, but not their bootloader, so whatever you write can always be flashed over USB again, and Arturia's firmware put back, the same way as Arturia's own updates. No programmer, no opening the case.

The [sequencer](../../src/sequencer) and the [hardware test](../../src/hwtest) are made with it, and so is [examples/hello](../../../examples/hello), the smallest useful one.

## A firmware of your own

It's a [PlatformIO](https://platformio.org/) library. Make a project with a `platformio.ini` like this:

```ini
[env:myfirmware]
platform = ststm32
board = genericSTM32F103R8
lib_deps = https://github.com/konsumer/beatstep.git
```

and a `src/main.c`:

```c
#include "beatstep.h"

static Leds leds;

// once around the main loop (not inlined, so the emulator can tell when it's done a pass)
__attribute__((noinline)) void app_poll(void) {
  BeatStepEvents e;
  if (!beatstep_poll(&e)) {
    return;
  }
  // once a millisecond: e.panel has buttons and knobs, e.pads has pad hits
  for (int i = 0; i < PADS; i++) {
    if (e.pads.hit >> i & 1) {
      const uint8_t note[] = {0x90, 36 + i, e.pads.velocity[i]};
      midi_send(note, 3);
    }
  }
  leds.blue = pads_down();
  board_leds(&leds);
}

int main(void) {
  beatstep_init(0, 1);  // your firmware's version
  for (;;) {
    app_poll();
  }
}
```

Then:

```sh
pio run -t upload    # build it, and flash it over USB
pio run -t emulate   # check it boots, on an emulated BeatStep
```

The library sets up the rest: no framework, its own start-up code and linker script, a `.led` (Arturia's firmware file format) after every build, and flashing with [tools/beatstep.py](../../../tools/beatstep.py).

## What's in it

| header       | what                                                                                                                  |
| ------------ | --------------------------------------------------------------------------------------------------------------------- |
| `beatstep.h` | `beatstep_init`, `beatstep_poll` (panel, pads and MIDI, once a ms), `midi_send`, and the `app_` functions for MIDI in |
| `board.h`    | the hardware: buttons, knobs, LEDs, pad pressure, MIDI out jack, CV/Gate, a 24 PPQN clock, flash, restarting          |
| `pads.h`     | pad hits with velocity (`beatstep_poll` does it for you)                                                              |
| `storage.h`  | saving: one record of up to 4084 bytes, kept safe from losing power while saving                                      |
| `usb_midi.h` | USB-MIDI packets, if you'd rather not use `midi_send` and `app_midi`                                                  |

[docs/hardware.md](../../../docs/hardware.md) says what's wired to what, and [docs/midi.md](../../../docs/midi.md) has the MIDI.

MIDI from the computer goes to these, if you define them: `app_midi` (notes, CC, and so on: if you don't define it, they go out of the MIDI out jack), `app_realtime` (clock, start, stop), `app_sysex`, and `app_save` (save what isn't saved yet, before the SDK restarts for an update).

## What it does for you

`beatstep_poll` answers the SysEx in [docs/midi.md](../../../docs/midi.md#this-repos-firmware) by itself:

- the update request, the same as Arturia's firmware does, so `pio run -t upload`, `tools/beatstep.py flash`, and Arturia's MIDI Control Center can always flash it, without holding any buttons
- identity, with your version, as `major.minor.0.0`. Arturia's software takes that as older than its own, so it offers to put its firmware back
- restart, read memory (`tools/beatstep.py read`, handy for debugging), and monitor (`tools/beatstep.py monitor`, shows the knobs and the raw panel)

Keep your loop quick, so it gets called often: the knobs are read in `beatstep_poll` too, and need it every 100µs or so. Don't wait for things in a loop of your own.

## Testing

`pio run -t emulate` boots your firmware on an emulated chip, with a pretend panel, pads, LEDs, MIDI out and USB host, and checks it answers over USB and flashes again. For tests of your own, put them in `test/emulate.py` in your project: see the [sequencer's](../../test/emulate.py), and [emulator.py](scripts/emulator.py) for what the pretend BeatStep can do (press buttons, hit pads, turn knobs, look at LEDs and MIDI).

If you keep the parts that don't touch hardware in their own file, you can test them on your computer with `pio test` too, like the sequencer does with `seq.c`.

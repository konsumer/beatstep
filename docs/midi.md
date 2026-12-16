# BeatStep MIDI

What goes over MIDI to and from an original BeatStep: with Arturia's firmware (1.2.0.3), while updating it, and with the firmware in this repo.

SysEx is written with its `F0` and `F7`. All numbers are hex.

## USB

Both firmwares show up as a class-compliant USB-MIDI device (no driver needed), with one MIDI in and one MIDI out:

| what             | value                         |
| ---------------- | ----------------------------- |
| vendor / product | `1C75` / `0206`               |
| name             | `Arturia BeatStep`            |
| bootloader name  | reportedly `Beatstep Updater` |

Ours uses the same IDs and name on purpose, so anything that updates a BeatStep finds it.

## Arturia's firmware

### Controls

Each control has an ID, used by the SysEx below.

| control     | ID        |
| ----------- | --------- |
| knobs 1-16  | `20`-`2F` |
| LEVEL/RATE  | `30`      |
| pads 1-16   | `70`-`7F` |
| `PLAY`      | `58`      |
| `STOP`      | `59`      |
| `CNTRL/SEQ` | `5A`      |
| `EXT SYNC`  | `5B`      |
| `RECALL`    | `5C`      |
| `STORE`     | `5D`      |
| `SHIFT`     | `5E`      |
| `CHAN`      | `5F`      |

### Settings

Every setting is a parameter `pp` of a control `cc`.

| message                               | what                                                                                              |
| ------------------------------------- | ------------------------------------------------------------------------------------------------- |
| `F0 00 20 6B 7F 42 02 00 pp cc vv F7` | set parameter `pp` of control `cc` to `vv`                                                        |
| `F0 00 20 6B 7F 42 01 00 pp cc F7`    | ask for it. It answers with the "set" message above, holding the value                            |
| `F0 00 20 6B 7F 42 05 mm F7`          | load memory `mm` (1-16). There's no answer                                                        |
| `F0 00 20 6B 7F 42 06 mm F7`          | store the current settings in memory `mm` (1-16). It can't hear MIDI for a moment while it writes |

The firmware can lose SysEx that arrives too close together, especially in the same USB packet. Leave a ms or two between messages, and read settings back to check them.

#### Lighting things up

Parameter `10` is the LED of a pad or button: `F0 00 20 6B 7F 42 02 00 10 cc vv F7`.

| `vv` | color       |
| ---- | ----------- |
| `00` | off         |
| `01` | red         |
| `10` | blue        |
| `11` | pink (both) |

For example, pad 1 blue: `F0 00 20 6B 7F 42 02 00 10 70 10 F7`. `PLAY` lit: `F0 00 20 6B 7F 42 02 00 10 58 10 F7`. This works in `CNTRL` mode. In `SEQ` mode, the sequencer draws over the pads.

#### Pads, knobs and buttons

| `pp` | what                                                                                       |
| ---- | ------------------------------------------------------------------------------------------ |
| `01` | mode: `00` off, `01` silent, `07` MMC, `08` CC, `09` note, `0B` program change             |
| `02` | MIDI channel (0-15), _probably_ `41` for the global channel                                |
| `03` | note or CC number                                                                          |
| `04` | low value (off)                                                                            |
| `05` | high value (on)                                                                            |
| `06` | behavior: `00` toggle, `01` gate (for knobs, _probably_ `00` absolute, `01`-`03` relative) |

Changing a control's mode resets its behavior, so set `01` before `06`.

#### Global and sequencer

These are what `beatstep backup` used to read. Names marked _probably_ are from what the values look like, not from testing each one.

| `pp` | `cc`       | what                                                                                                                                                                                                                                                                                   |
| ---- | ---------- | -------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `40` | `06`       | global MIDI channel                                                                                                                                                                                                                                                                    |
| `40` | `05`       | _unknown_                                                                                                                                                                                                                                                                              |
| `41` | `03`, `04` | knob acceleration (`00` slow, `01` medium, `02` fast), pad velocity curve (`00` linear, `01` log, `02` exp, `03` full), _probably_ in that order                                                                                                                                       |
| `50` | `01`-`0C`  | sequencer: _probably_ `01` channel, `02` transpose, `03` scale, `04` direction (`00` forward, `01` reverse, `02` alternating, `03` random), `05` step size (`00` 1/4, `01` 1/8, `02` 1/16, `03` 1/32), `06` length, `07` swing, `08` gate, `09` legato (`00` off, `01` on, `02` reset) |
| `52` | `00`-`0F`  | note of each sequencer step                                                                                                                                                                                                                                                            |
| `53` | `00`-`0F`  | each step on (`7F`) or off, _probably_                                                                                                                                                                                                                                                 |

Scales: `00` chromatic, `01` major, `02` minor, `03` dorian, `04` mixolydian, `05` harmonic minor, `06` blues, `07` user.

[This blog post](https://www.untergeek.de/2014/11/taming-arturias-beatstep-sysex-codes-for-programming-via-ipad/) is where most of this was first worked out.

### Identity

`F0 7E 7F 06 01 F7` (the standard identity request) gets `F0 7E 00 06 02 00 20 6B 02 00 06 00 03 00 02 01 F7`: Arturia (`00 20 6B`), family `02 00`, model `06 00`, version 1.2.0.3 (last part first).

## Updating

This is the same for both firmwares, and it's what `tools/beatstep.py flash` and Arturia's MIDI Control Center do.

1. Send `F0 5A 57 6E 28 3C 4E 3C F7` to the app. It answers `F0 15 F7`, which means "replug me". Stock then waits for you to unplug it and plug it back in. Ours restarts by itself.
2. Now the bootloader is running, as its own MIDI device. Send it the same message. Any answer other than `15` means it's ready.
3. Send each frame of the `.led` file, as below. Wait for an answer after each one.

| answer                                 | what                                                 |
| -------------------------------------- | ---------------------------------------------------- |
| `F0 1A F7`                             | OK, send the next frame                              |
| `F0 77 F7`                             | that was the last frame, it's done                   |
| `20`                                   | bad checksum (fatal)                                 |
| `21`, `22`                             | the file is corrupted (fatal)                        |
| `24`                                   | it couldn't verify what it wrote (fatal)             |
| `25`                                   | it couldn't erase its flash (fatal)                  |
| anything else, or 5 seconds of nothing | send that frame again (`beatstep.py` tries 20 times) |

To send a frame: take its 2-byte length (big-endian) followed by the frame, as upper-case ASCII hex. Send that 22 characters (11 bytes) per SysEx, 1ms apart. For example, the bytes `04 0D 6A` go as `F0 30 34 30 44 36 41 F7`.

If it's interrupted, the app may be half-written. Unplug it, hold `STOP` + `PLAY` while plugging it in to get the bootloader, and flash again.

### .led files

A `.led` file is upper-case hex text, and nothing else. Decoded, it's a list of frames, each `[length: 2 bytes, big-endian][frame]`. A frame is:

```
6A 04 DA 31     magic
commands...
00              end
cs cs           checksum: -(sum of every byte before it) & FFFF, little-endian
```

The bootloader has a 1KB page buffer. Addresses are offsets from `08000000`, 3 bytes, big-endian. Lengths are 2 bytes, big-endian.

| command               | what                                                                               |
| --------------------- | ---------------------------------------------------------------------------------- |
| `09 aaaaaa nnnn`      | erase flash                                                                        |
| `0A oooooo nnnn data` | put `data` in the page buffer at offset `o`                                        |
| `0B aaaaaa nnnn`      | write the page buffer to flash at `a`. After that the buffer is blank (`FF`) again |

Stock's last frame ends with `0D EF 00 00 60 32 0E 00 54 22 15 A1` after its last command. We don't know what those mean. They don't depend on what's in the image, so `beatstep.py pack` adds them as they are.

Stock's file has a frame that fills the buffer, then a frame that writes it, for each page with code in. Then a last frame erases the blank pages and writes the checksum. `beatstep.py pack` does the same for every page, blank ones too: when it packs stock's own image, all but the last of the frames come out the same as Arturia's. The image is `08002000`-`0800D7FF`, and its last 2 bytes are a checksum: `-(sum of all the other bytes) & FFFF`, little-endian. `beatstep.py` refuses any file that writes outside of that, or leaves part of it unwritten.

## This repo's firmware

The sequencer. The SysEx below (update, identity, version, read, restart, monitor) is answered by the [SDK](../firmware/lib/beatstep/README.md), so any firmware made with it answers it too, with its own version.

### What it sends

Over USB and the MIDI out jack:

| what                                                                      | when                                                                                                      |
| ------------------------------------------------------------------------- | --------------------------------------------------------------------------------------------------------- |
| note on/off, each track's note (`36` + track to start with, C1 = track 1) | steps, on the channel you pick (default 10), with each step's velocity and ratchet                        |
| note on/off                                                               | when you turn a step on, or change it with a knob (to hear it), or press a pad in `CNTRL` mode            |
| CC 20-35 (knobs 1-16), 0-127                                              | in `CNTRL` mode, when you turn a knob (on the notes' channel, starting at 0, further when turned quickly) |
| clock (`F8`)                                                              | 24 a beat, all the time, unless it's following `EXT SYNC`                                                 |
| start `FA`, continue `FB`, stop `FC`                                      | `PLAY` and `STOP`, unless it's following `EXT SYNC`                                                       |

### What it does with what it gets

From USB (there's no MIDI in jack):

| message                                   | what                                                                                                                                                                                                                                                                                                                                                                             |
| ----------------------------------------- | -------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| clock, start, continue, stop              | follows them while `EXT SYNC` is on                                                                                                                                                                                                                                                                                                                                              |
| notes, CC, and the other channel messages | sends them out of the MIDI out jack (so it's a USB-MIDI interface too)                                                                                                                                                                                                                                                                                                           |
| `F0 5A 57 6E 28 3C 4E 3C F7`              | get ready for an update, as above                                                                                                                                                                                                                                                                                                                                                |
| `F0 7E 7F 06 01 F7`                       | identity: like stock's, but with this firmware's version (0.5.0.0), so Arturia's software offers to update it                                                                                                                                                                                                                                                                    |
| `F0 7D 42 53 01 F7`                       | version: answers `F0 7D 42 53 01 major minor F7`                                                                                                                                                                                                                                                                                                                                 |
| `F0 7D 42 53 02 a0 a1 a2 a3 a4 nn F7`     | read `nn` (1-64) bytes of flash or RAM at address `a` (7 bits in each byte, `a0` first). Answers with the request (without its `F7`), then 2 bytes for each byte read (low 4 bits first), then `F7`                                                                                                                                                                              |
| `F0 7D 42 53 03 F7`                       | restart. Answers `F0 7D 42 53 03 F7` first (to restart into the updater, send the update message above)                                                                                                                                                                                                                                                                          |
| `F0 7D 42 53 04 on F7`                    | monitor the panel (`on` 1) or stop (0). While on, it sends `F0 7D 42 53 05 kk cc F7` for each knob `kk` (0-15, LEVEL/RATE is 16) turned `cc - 64` clicks (+ is clockwise), and `F0 7D 42 53 04 [6 rows as 2 nibbles each, low first] [its ms clock, 3 x 7 bits] F7` whenever the raw panel matrix changes                                                                        |
| `F0 7D 42 53 06 o0 o1 [data] F7`          | put bytes in a 1KB page buffer at offset `o` (7 bits in each byte, `o0` first), 2 bytes for each byte (low 4 bits first), up to 64 bytes. Answers `F0 7D 42 53 06 o0 o1 F7`                                                                                                                                                                                                      |
| `F0 7D 42 53 07 a0 a1 a2 a3 a4 F7`        | write the page buffer to the flash page at `a`, which has to be storage (`0800D800`-`0800FBFF`), then blank the buffer. Answers the request (without its `F7`), then `01` if it wrote it, `00` if not, then `F7`. After this, the firmware doesn't save until it restarts, so it can't write over what you put there                                                             |
| `F0 7D 42 53 10 pp tt F7`                 | the sequencer: get track `tt` (0-15) of pattern `pp` (0-15). Answers `F0 7D 42 53 10 pp tt` then 15 bytes as nibbles (low 4 bits first), then `F7`. The bytes: the track's note (every pattern shares it), its steps (2 bytes, little-endian, a bit each), each step's velocity level (0-7, 4 bits each, 8 bytes), and ratchet (0-3 for 1, 2, 3 or 6 hits, 2 bits each, 4 bytes) |
| `F0 7D 42 53 11 pp tt [nibbles] F7`       | the sequencer: set a track of a pattern, the same bytes as above. Answers `F0 7D 42 53 11 pp tt F7`. It saves it like any change                                                                                                                                                                                                                                                 |

`7D` is the SysEx ID for non-commercial use, and `42 53` is "BS". The SDK answers `01`-`0F` itself, and passes `10`-`7F` to the firmware (`app_sysex`). Getting and setting tracks is what `songs.py push`, `pull` and `show` use. Reading is what `beatstep.py read` and `backup` use, writing is `beatstep.py restore` (then it restarts it, so the firmware loads what's there now), restarting is `beatstep.py restart`, and monitoring is `beatstep.py monitor`. It reads the whole 64KB by default, which includes Arturia's bootloader and the saved songs.

It ignores Arturia's settings SysEx, so the LEDs belong to the sequencer.

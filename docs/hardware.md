# BeatStep hardware

How the original Arturia BeatStep is wired up, as far as its firmware tells us. This was found by disassembling Arturia's firmware 1.2.0.3 and running it in an emulator. Nobody has checked it with a meter, so anything marked **unverified** is our best reading of the code.

## Chip

STM32F103 (Cortex-M3), 64KB flash, 20KB RAM, in a 64-pin package (it has PD2). There is an SWD header (`JP1`) on the board. Our firmware keeps SWD on, so you can still use it to recover the board.

| what     | how                                                                            |
| -------- | ------------------------------------------------------------------------------ |
| clock    | 8MHz crystal, PLL x9: 72MHz core, 36MHz APB1, 72MHz APB2. Flash: 2 wait states |
| USB      | 48MHz (PLL / 1.5). PA8 high turns on the D+ pull-up (connected)                |
| SysTick  | stock: 10kHz. Ours: 1kHz                                                       |
| JTAG/SWD | stock and ours keep SWD, and free the JTAG-only pins (`AFIO_MAPR` SWJ = 010)   |

## Flash

| address                   | what                                                                                                                                                                          |
| ------------------------- | ----------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `0x08000000`-`0x08001FFF` | Arturia's bootloader. `.led` files can't write here, and neither does our firmware                                                                                            |
| `0x08002000`-`0x0800D7FD` | the app. Its vector table is at `0x08002000`                                                                                                                                  |
| `0x0800D7FE`              | app checksum: `-sum(bytes 0x08002000..0x0800D7FD) & 0xFFFF`, little-endian                                                                                                    |
| `0x0800D800`-`0x0800F9FF` | stock: 17 memories (presets) of 512 bytes                                                                                                                                     |
| `0x0800FA00`-`0x0800FBFF` | stock never uses this                                                                                                                                                         |
| `0x0800D800`-`0x0800FBFF` | ours: songs in 2 slots of 4KB, written in turn (`0x0800D800`, `0x0800E800`), then the last crash at `0x0800F800`. `beatstep.py backup` and `restore` read and write all of it |
| `0x0800FC00`              | the update flag, see below. Only write this the way stock does                                                                                                                |

Flash pages are 1KB.

### Update mode

When the app gets the SysEx `F0 5A 57 6E 28 3C 4E 3C F7`, stock writes `55 5A A5 AA 59 95 3A A3` at `0x0800FC00` and answers `F0 15 F7`. On the next start, the bootloader sees that and waits for an update instead of starting the app. Our firmware does the same, except it keeps the rest of the page as it was, and restarts itself so you don't have to replug it. See [midi.md](midi.md#updating) for the rest.

Holding `STOP` + `PLAY` while plugging it in starts the bootloader too, which works even if the app is broken.

The bootloader only starts an app whose first word (the initial stack pointer) it likes. Stock's is `0x20001DB8`, and the bootloader stays dark with no USB if it's `0x20005000` (the top of RAM). So ours starts with `0x20001DB8` too, and its reset handler sets the real stack pointer.

## Panel

A matrix of 6 rows by 8 columns. The firmware pulls one row low at a time (the others high), waits a few µs, and reads the columns, which read low when closed. The columns are pulled up.

| row | pin    | columns (PC8 = bit 0 ... PC15 = bit 7)                                                               |
| --- | ------ | ---------------------------------------------------------------------------------------------------- |
| 0   | `PB10` | 4 encoders, 2 bits each (A = even bit, B = odd bit)                                                  |
| 1   | `PB11` | 4 encoders                                                                                           |
| 2   | `PB12` | 4 encoders                                                                                           |
| 3   | `PB13` | 4 encoders                                                                                           |
| 4   | `PB14` | the LEVEL/RATE encoder: A = bit 1, B = bit 0 (swapped)                                               |
| 5   | `PB15` | buttons: 0 `CHAN`, 1 `STORE`, 2 `EXT SYNC`, 3 `PLAY`, 4 `SHIFT`, 5 `RECALL`, 6 `CNTRL/SEQ`, 7 `STOP` |

Encoders: in row `r` (0-3), the pair of bits `p` (0-3) is knob `[1, 3, 0, 2][r] * 4 + 3 - p` (0-15). Stock calls knob `n` control `0x20 + n`, and LEVEL/RATE `0x30`. Knob 0 is the top left one, then left to right along the top row (0-7), then along the bottom row (8-15), all checked on a real one.

Take A and B as 1 when closed. Turning clockwise, A closes first: A B goes `00`, `10`, `11`, `01`, `00`. They have no detents. Their contacts are very noisy, measured on a real one:

- a closed contact keeps reading open for a moment, never the other way around: for up to a few ms on LEVEL/RATE, and sometimes over 10ms on the small knobs, but mostly 1-2ms, often both contacts at once
- turned fast, a small knob's states last 3ms or more (about 10ms a click)
- the contacts can stay closed only briefly, so reading them once a ms misses steps

Stock reads them on every pass of its main loop, and counts a click when A changes while B is 0. That didn't work well on ours. Ours reads them as often as it can (about every 80µs), counts a contact as closed once it reads closed twice, but as open only once it has read open for 5ms (LEVEL/RATE) or 2ms (the small knobs). A jump of both contacts at once is ignored, so a dropout always undoes itself. Then every step of the cycle counts, 2 steps make a click, and a click the other way within 40ms of one is ignored, as noise. `firmware/test/knob-fast.txt` is a real knob turned fast, which the emulator tests play back.

The columns share pins with the LED data bus, see below. So after writing LEDs, put the pins back to inputs with pull-ups before scanning.

## Pads

Each pad is a pressure sensor on its own ADC input. Stock has ADC1 scan all 16, with DMA1 channel 1 copying the results to RAM. Pad `n` is in scan rank `n`, which is ADC channel `15 - n`:

| pad | 0     | 1     | 2     | 3     | 4     | 5     | 6     | 7     | 8     | 9     | 10    | 11    | 12    | 13    | 14    | 15    |
| --- | ----- | ----- | ----- | ----- | ----- | ----- | ----- | ----- | ----- | ----- | ----- | ----- | ----- | ----- | ----- | ----- |
| pin | `PC5` | `PC4` | `PC3` | `PC2` | `PC1` | `PC0` | `PB1` | `PB0` | `PA7` | `PA6` | `PA5` | `PA4` | `PA3` | `PA2` | `PA1` | `PA0` |

Stock calls pad `n` control `0x70 + n`. Pressing makes the reading go up. Stock counts it as a hit at a threshold + 16 and lets go below threshold - 64. The threshold is per pad, and comes from calibration (default 1024 of 4095). Ours measures each pad at rest instead, see `PAD_PRESS` in `firmware/src/main.c`. **Unverified**: which pad is which on the panel. We assume 0-7 is the top row, left to right.

## LEDs

5 octal latches (probably 74HC574) share a data bus on `PC8`-`PC15`. Each has its own clock pin. To write one: set `PC8`-`PC15` to outputs, put the byte on them, take its clock pin low then high (it latches on the rising edge), then set the pins back to inputs. A `0` bit lights the LED.

| latch | clock  | bits                                                                                                      |
| ----- | ------ | --------------------------------------------------------------------------------------------------------- |
| 0     | `PB5`  | pads 0-3                                                                                                  |
| 1     | `PA10` | pads 4-7                                                                                                  |
| 2     | `PA15` | pads 8-11                                                                                                 |
| 3     | `PD2`  | pads 12-15                                                                                                |
| 4     | `PB8`  | 0 `SHIFT`, 1 `CHAN`, 2 `STORE`, 3 `RECALL`, 4 `EXT SYNC`, 5 `CNTRL/SEQ` red, 6 `CNTRL/SEQ` blue, 7 `PLAY` |

In latches 0-3, pad `n` uses bit `(n % 4) * 2` for red and the next bit for blue. Both on is pink. `STOP` has no LED.

## MIDI out

`USART1` TX on `PA9`, 31250 baud (`BRR` = 2304). There's no MIDI in jack: `PA10`, which would be RX, is a latch clock.

## CV and Gate out

| what | how                                                                                                                                                              |
| ---- | ---------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| CV   | `TIM3` (fully remapped) PWM on `PC6` (CH1) and `PC7` (CH2), period 255. CH1 is the high byte of a 16-bit value, CH2 the low byte, and the analog side mixes them |
| Gate | `PB9`, high is on                                                                                                                                                |

Stock sets the CV for a note as `(note - 12) * 700` (or `note * 700` below 12), so 700 is a semitone and 8400 is an octave (probably 1V). It has a calibration that scales this. **Unverified**: the actual voltages. Our sequencer pulses Gate on every step while it plays, and doesn't use CV yet (see `board_cv()`).

## Other pins

| pin                        | what                                                                                  |
| -------------------------- | ------------------------------------------------------------------------------------- |
| `PA11`, `PA12`             | USB D-, D+                                                                            |
| `PA13`, `PA14`             | SWD                                                                                   |
| `PB2`                      | stock sets it high at startup and leaves it. We do the same. **Unknown** what it does |
| `PB3`, `PB4`, `PB6`, `PB7` | outputs in stock, but we never saw it use them. **Unknown**                           |

## Timers in stock

| timer  | what                                     |
| ------ | ---------------------------------------- |
| `TIM1` | sequencer position                       |
| `TIM2` | ticks for the external MIDI clock        |
| `TIM3` | CV PWM                                   |
| `TIM4` | running, period 25. **Unknown** what for |

Ours uses `TIM2` for its clock (24 per beat), and `TIM3` for CV.

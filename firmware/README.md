# BeatStep firmware

Work towards running the sequencer on the BeatStep itself, by patching the stock firmware. Everything here is for the **original BeatStep, firmware 1.2.0.3 only**.

Arturia's firmware isn't in this repo. The build downloads it and checks its sha256.

```bash
npm run firmware:stock   # download & verify firmware/build/stock-1.2.0.3.led
npm run firmware:probe   # build firmware/build/probe.led
npx beatstep backup my-beatstep.json
npx beatstep flash firmware/build/probe.led
```

Run `npm install` first. Building a patch also needs LLVM with lld (`brew install llvm lld`). It all needs Node 18+.

## Flashing

`beatstep flash` does the same as Arturia's MIDI Control Center, so you don't need it. Quit anything else that is using the BeatStep, run it, and follow the prompts: it asks you to unplug the BeatStep and plug it back in once. After that prompt, the BeatStep probably stays in update mode until something is flashed.

It refuses files that are damaged, or that write outside of the app. To go back to stock, flash `firmware/build/stock-1.2.0.3.led`.

If the BeatStep doesn't start, or flashing was interrupted, unplug it, hold `STOP` + `PLAY` while plugging it back in, and flash again. That should work even with a broken app, but we haven't tried it.

The flasher is tested against a pretend BeatStep (`npm run firmware:test`), but not yet on a real one.

## probe

A first test, not yet tried on hardware. In `CNTRL` mode, pads 1-15 toggle their blue LED. Pad 16 turns blue if the flash we want to save songs in is blank, or red if it isn't. Pads don't send MIDI in `CNTRL` mode while it's installed.

## Notes

Found by disassembling 1.2.0.3, with help from [doctea's notes](https://github.com/doctea/original-beatstep-firmware-fixes/blob/main/docs/FIRMWARE_NOTES.md).

| address      | what                                                                                       |
| ------------ | ------------------------------------------------------------------------------------------ |
| `0x08005BA4` | handles queued panel events: `int32 type, uint8 id, uint8 value`. Queue is at `0x200010C4` |
| `0x08007CA0` | pad events in `CNTRL` mode, called only from `0x08005C0A`                                  |
| `0x080084A0` | pad events in `SEQ` mode                                                                   |
| `0x080027A8` | button events                                                                              |
| `0x20000168` | mode: 0 = `CNTRL`, 1 = `SEQ`                                                               |
| `0x08006DD8` | set LED: `(led, color, on)`, color 0 = red, 2 = blue, 3 = both                             |
| `0x08004E2A` | send 4-byte USB-MIDI events to USB and the MIDI out: `(events, bytes)`                     |
| `0x08004FD4` | save the 512 bytes at `0x200004C8` to a 512-aligned flash address                          |

Event types: 4 = pad press, 5 = pad pressure, 6 = pad release, 7/8 = knob, 10 = button (value 0 = release). Pad ids are `0x70`-`0x7F`, button ids are the ones in `src/BeatStep.js`.

### Flash

| address      | what                                                                      |
| ------------ | ------------------------------------------------------------------------- |
| `0x08000000` | bootloader (not in the update file)                                       |
| `0x08002000` | app, checksum in the last 2 bytes                                         |
| `0x0800D800` | 17 memories, 512 bytes each                                               |
| `0x0800FA00` | 512 bytes the app never uses: room for 16 patterns x 16 tracks x 16 steps |
| `0x0800FC00` | **never write here**: update-mode flag                                    |

### Updating

All of this is SysEx (`F0 ... F7`). It comes from the firmware, and from the `midiplus` updater in MIDI Control Center 1.2.2.

1. Send `5A 57 6E 28 3C 4E 3C`. The app writes a magic value to `0x0800FC00` (`0x0800271C`, called from the USB interrupt) and answers `15`, which means "replug me".
2. After a replug the bootloader runs instead, as a MIDI device that is reportedly called "Beatstep Updater". Send the same message again. Any answer other than `15` means it's ready.
3. Send each frame of the `.led`, with its 2-byte length, as upper-case ASCII hex. Each SysEx holds up to 11 bytes (22 characters), 1ms apart.
4. Wait for an answer after each frame: `1A` is next, `77` is finished, `20`-`22`, `24` and `25` are fatal. Anything else, or 5 seconds of nothing, means send that frame again (up to 20 times).

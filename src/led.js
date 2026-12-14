// Read and write Arturia's .led firmware files

// the app lives in flash between these, the last 2 bytes are a checksum
export const APP_START = 0x2000
export const APP_END = 0xd800
export const FLASH = 0x08000000

const MAGIC = 0x6a04da31

const CMD_ERASE = 0x09
const CMD_BUFFER = 0x0a
const CMD_PROGRAM = 0x0b

export const sum16 = (bytes) => -bytes.reduce((a, b) => a + b, 0) & 0xffff

// a .led is hex text: frames of [u16be length][body], where body is
// [4 byte magic][commands][u16le checksum]
export function parseFrames(hex) {
  const raw = Buffer.from(hex, 'hex')
  const frames = []
  for (let p = 0; p < raw.length;) {
    const length = raw.readUInt16BE(p)
    frames.push(Buffer.from(raw.subarray(p + 2, p + 2 + length)))
    p += 2 + length
  }
  return frames
}

export function joinFrames(frames) {
  const out = frames.flatMap((f) => {
    const length = Buffer.alloc(2)
    length.writeUInt16BE(f.length)
    return [length, f]
  })
  return Buffer.concat(out).toString('hex').toUpperCase()
}

// the erase/buffer/program commands in a frame, p is where a command's data starts
function commands(frame) {
  const out = []
  let p = 4
  while (p < frame.length - 2) {
    const cmd = frame[p]
    if (cmd !== CMD_ERASE && cmd !== CMD_BUFFER && cmd !== CMD_PROGRAM) break
    const address = frame.readUIntBE(p + 1, 3)
    const length = frame.readUInt16BE(p + 4)
    p += 6
    out.push({ frame, cmd, p, address, length })
    if (cmd === CMD_BUFFER) p += length
  }
  return out
}

// where every byte of the image is stored: calls back with (frame, offset in frame, flash address, length)
function walk(frames, onData) {
  let pending = []
  for (const c of frames.flatMap(commands)) {
    if (c.cmd === CMD_BUFFER) pending.push(c)
    if (c.cmd === CMD_PROGRAM) {
      for (const d of pending) onData(d.frame, d.p, c.address + d.address, d.length)
      pending = []
    }
  }
}

export function readImage(frames) {
  const image = Buffer.alloc(APP_END - APP_START, 0xff)
  walk(frames, (frame, p, address, length) => frame.copy(image, address - APP_START, p, p + length))
  return image
}

// same frames & commands as stock, only the data in them changes
export function writeImage(frames, image) {
  walk(frames, (frame, p, address, length) => image.copy(frame, p, address - APP_START, address - APP_START + length))
  for (const f of frames) f.writeUInt16LE(sum16(f.subarray(0, -2)), f.length - 2)
}

// Stock doesn't send the blank pages at the end of the app, so writeImage can't put anything in them.
// This makes frames that send every page before `end`, using the same commands & sizes as stock:
// a page is a frame that programs the last page & erases this one, then a frame with its data.
// Others have flashed files like this to a real BeatStep: https://github.com/doctea/original-beatstep-firmware-fixes
export function extendFrames(frames, end) {
  const PAGE = 0x400
  const last = frames.at(-1)
  const all = commands(last)
  const trailer = last.subarray(all.at(-1).p, -2)
  const sent = all.filter((c) => c.cmd === CMD_PROGRAM).map((c) => c.address)
  const [done, partial] = sent
  const checksumPage = APP_END - PAGE
  if (sent.length !== 3 || sent[2] !== checksumPage || partial !== done + PAGE) throw new Error('This is not laid out like the stock firmware')
  if (end > FLASH + checksumPage) throw new Error('There is no room for this: the last page is only for the checksum')

  const command = (cmd, address, length) => {
    const out = Buffer.alloc(6 + (cmd === CMD_BUFFER ? length : 0))
    out[0] = cmd
    out.writeUIntBE(address, 1, 3)
    out.writeUInt16BE(length, 4)
    return out
  }
  const frame = (...parts) => Buffer.concat([last.subarray(0, 4), ...parts, Buffer.alloc(2)])
  const nothing = Buffer.alloc(1)

  const out = frames.slice(0, -1)
  let page = done
  while (page + PAGE < end - FLASH) {
    out.push(frame(command(CMD_PROGRAM, page, PAGE), command(CMD_ERASE, page + PAGE, PAGE), nothing))
    out.push(frame(command(CMD_BUFFER, 0, PAGE), nothing))
    page += PAGE
  }
  const blank = []
  for (let p = page + PAGE; p < APP_END; p += PAGE) blank.push(command(CMD_ERASE, p, PAGE))
  out.push(frame(command(CMD_PROGRAM, page, PAGE), ...blank, command(CMD_BUFFER, PAGE - 2, 2), command(CMD_PROGRAM, checksumPage, PAGE), trailer))
  return out
}

// throws unless this is a complete, undamaged BeatStep image that only touches the app, so never the bootloader
export function checkLed(hex) {
  if (!/^([0-9a-f]{2})+$/i.test(hex)) throw new Error('Not a .led file')
  const frames = parseFrames(hex)
  if (joinFrames(frames) !== hex.toUpperCase()) throw new Error('The file is cut short or damaged')
  frames.forEach((f, i) => {
    if (f.length < 7 || f.readUInt32BE(0) !== MAGIC) throw new Error(`Frame ${i + 1} is not for a BeatStep`)
    if (sum16(f.subarray(0, -2)) !== f.readUInt16LE(f.length - 2)) throw new Error(`Frame ${i + 1} has a bad checksum`)
  })
  const seen = new Uint8Array(APP_END - APP_START)
  const inApp = (address, length) => address >= APP_START && address + length <= APP_END
  for (const { cmd, address, length } of frames.flatMap(commands)) {
    if (cmd !== CMD_BUFFER && !inApp(address, length)) throw new Error(`The file writes outside of the app, at 0x${address.toString(16)}`)
    if (cmd === CMD_PROGRAM) seen.fill(1, address - APP_START, address - APP_START + length)
  }
  if (!seen[0] || !seen[seen.length - 1]) throw new Error('The file is not a whole firmware image')
  const image = readImage(frames)
  if (sum16(image.subarray(0, -2)) !== image.readUInt16LE(image.length - 2)) throw new Error('The firmware image has a bad checksum')
  return frames
}

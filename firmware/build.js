// Download Arturia's stock firmware, and (optionally) patch C code into it
//
//   node firmware/build.js                  just download + verify the stock file
//   node firmware/build.js firmware/probe.c compile a patch into build/probe.led
//
// Each patch has a linker script next to it. In there, `patch_start` is where the code goes, and
// `hook_<address> = function` makes the stock `bl` instruction at that address call our function.

import { createHash } from 'node:crypto'
import { execFileSync } from 'node:child_process'
import { existsSync, mkdirSync, readFileSync, writeFileSync } from 'node:fs'
import { basename, dirname, join } from 'node:path'
import { fileURLToPath } from 'node:url'
import { APP_START, FLASH, checkLed, extendFrames, joinFrames, readImage, sum16, writeImage } from '../src/led.js'

const URL_STOCK = 'https://www.arturia.com/api/download/products/beatstep/firmware/BeatStep_Firmware_Update_1_2_0_3.led'
const SHA_STOCK = 'be53b8e88fb08920246f8a97d4c208f6ababe10c73c7c76ccfe53a30e09ac22b'

// where stock's code ends, the rest of the app is blank
const STOCK_END = 0x0800ca60

const here = dirname(fileURLToPath(import.meta.url))
const build = join(here, 'build')
const stockFile = join(build, 'stock-1.2.0.3.led')

async function getStock() {
  if (!existsSync(stockFile)) {
    console.log(`Downloading ${URL_STOCK}`)
    const res = await fetch(URL_STOCK)
    if (!res.ok) throw new Error(`Download failed: ${res.status}`)
    mkdirSync(build, { recursive: true })
    writeFileSync(stockFile, Buffer.from(await res.arrayBuffer()))
  }
  const data = readFileSync(stockFile)
  const sha = createHash('sha256').update(data).digest('hex')
  if (sha !== SHA_STOCK) throw new Error(`${stockFile} is not stock 1.2.0.3 (sha256 ${sha})`)
  return data.toString('ascii').trim()
}

function llvm(tool) {
  const dirs = ['/opt/homebrew/opt', '/usr/local/opt'].flatMap((d) => ['llvm', 'lld', 'llvm@22', 'lld@22'].map((v) => `${d}/${v}/bin`))
  const dir = dirs.find((d) => existsSync(join(d, tool)))
  return dir ? join(dir, tool) : tool
}

function compile(source) {
  const name = basename(source, '.c')
  const [obj, elf, bin] = ['o', 'elf', 'bin'].map((e) => join(build, `${name}.${e}`))
  const run = (tool, ...args) => execFileSync(llvm(tool), args, { stdio: ['ignore', 'pipe', 'inherit'] }).toString()
  run('clang', '--target=thumbv7m-none-eabi', '-mcpu=cortex-m3', '-mthumb', '-Os', '-Wall', '-Werror', '-ffreestanding', '-fno-builtin', '-fno-pic', '-fno-unwind-tables', '-c', source, '-o', obj)
  run('ld.lld', '-T', source.replace(/\.c$/, '.ld'), obj, '-o', elf)
  run('llvm-objcopy', '-O', 'binary', '--only-section=.patch', elf, bin)
  const symbols = [...run('llvm-nm', elf).matchAll(/^([0-9a-f]+) \w (\w+)$/gm)].map(([, value, symbol]) => [symbol, parseInt(value, 16) & ~1])
  const hooks = symbols.filter(([symbol]) => symbol.startsWith('hook_')).map(([symbol, target]) => ({ address: parseInt(symbol.slice(5), 16), target }))
  return { address: Object.fromEntries(symbols).patch_start, code: readFileSync(bin), hooks }
}

// the thumb-2 instruction to call target from address
function bl(address, target) {
  const offset = target - (address + 4)
  const s = offset < 0 ? 1 : 0
  const j = (bit) => ((offset >> bit) & 1) ^ s ^ 1
  const out = Buffer.alloc(4)
  out.writeUInt16LE(0xf000 | (s << 10) | ((offset >> 12) & 0x3ff), 0)
  out.writeUInt16LE(0xd000 | (j(23) << 13) | (j(22) << 11) | ((offset >> 1) & 0x7ff), 2)
  return out
}

const stock = await getStock()
console.log(`Stock firmware OK: ${stockFile}`)

const source = process.argv[2]
if (source) {
  let frames = checkLed(stock)
  const image = readImage(frames)
  writeFileSync(stockFile.replace(/\.led$/, '.image.bin'), image)

  const { address, code, hooks } = compile(source)
  const at = (a) => a - FLASH - APP_START
  for (const hook of hooks) {
    const isBl = (image.readUInt16LE(at(hook.address)) & 0xf800) === 0xf000 && (image.readUInt16LE(at(hook.address) + 2) & 0xd000) === 0xd000
    if (!isBl) throw new Error(`There is no bl to hook at 0x${hook.address.toString(16)}`)
    bl(hook.address, hook.target).copy(image, at(hook.address))
  }
  code.copy(image, at(address))
  if (address + code.length > STOCK_END) frames = extendFrames(frames, address + code.length)
  image.writeUInt16LE(sum16(image.subarray(0, -2)), image.length - 2)
  writeImage(frames, image)

  const led = joinFrames(frames)
  if (!readImage(checkLed(led)).equals(image)) throw new Error('Packed file does not match the image')
  const out = join(build, `${basename(source, '.c')}.led`)
  writeFileSync(out, led)
  writeFileSync(out.replace(/\.led$/, '.image.bin'), image)
  console.log(`Patched ${hooks.length} calls, and ${code.length} bytes at 0x${address.toString(16).padStart(8, '0')}: ${out}`)
}

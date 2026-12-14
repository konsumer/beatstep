// Download Arturia's stock firmware, and (optionally) patch C code into it
//
//   node firmware/build.js                  just download + verify the stock file
//   node firmware/build.js firmware/probe.c compile a patch into build/probe.led

import { createHash } from 'node:crypto'
import { execFileSync } from 'node:child_process'
import { existsSync, mkdirSync, readFileSync, writeFileSync } from 'node:fs'
import { basename, dirname, join } from 'node:path'
import { fileURLToPath } from 'node:url'
import { APP_START, FLASH, checkLed, joinFrames, readImage, sum16, writeImage } from '../src/led.js'

const URL_STOCK = 'https://www.arturia.com/api/download/products/beatstep/firmware/BeatStep_Firmware_Update_1_2_0_3.led'
const SHA_STOCK = 'be53b8e88fb08920246f8a97d4c208f6ababe10c73c7c76ccfe53a30e09ac22b'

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
  run('clang', '--target=thumbv7m-none-eabi', '-mcpu=cortex-m3', '-mthumb', '-Os', '-Wall', '-Werror', '-ffreestanding', '-fno-pic', '-fno-unwind-tables', '-c', source, '-o', obj)
  run('ld.lld', '-T', source.replace(/\.c$/, '.ld'), obj, '-o', elf)
  run('llvm-objcopy', '-O', 'binary', '--only-section=.patch', elf, bin)
  const entry = run('llvm-nm', elf).match(/^([0-9a-f]+) \w patch_entry$/m)
  return { address: parseInt(entry[1], 16) & ~1, code: readFileSync(bin) }
}

const stock = await getStock()
console.log(`Stock firmware OK: ${stockFile}`)

const source = process.argv[2]
if (source) {
  const frames = checkLed(stock)
  const image = readImage(frames)

  const { address, code } = compile(source)
  code.copy(image, address - FLASH - APP_START)
  image.writeUInt16LE(sum16(image.subarray(0, -2)), image.length - 2)
  writeImage(frames, image)

  const led = joinFrames(frames)
  if (!readImage(checkLed(led)).equals(image)) throw new Error('Packed file does not match the image')
  const out = join(build, `${basename(source, '.c')}.led`)
  writeFileSync(out, led)
  writeFileSync(out.replace(/\.led$/, '.image.bin'), image)
  console.log(`Patched ${code.length} bytes at 0x${address.toString(16).padStart(8, '0')}: ${out}`)
}

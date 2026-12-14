// Flashes a pretend BeatStep over virtual MIDI ports (mac & linux). Unplug any real BeatStep first.

import assert from 'node:assert/strict'
import { readFileSync } from 'node:fs'
import { test } from 'node:test'
import easymidi from 'easymidi'
import { flash } from '../src/flash.js'
import { FLASH, checkLed, extendFrames, joinFrames, readImage, sum16, writeImage } from '../src/led.js'

const led = readFileSync(new URL('./build/stock-1.2.0.3.led', import.meta.url), 'ascii').trim()
const HELLO = '5a576e283c4e3c'

const options = { timeout: 60000, skip: easymidi.getInputs().some((n) => /beatstep/i.test(n)) && 'a BeatStep is plugged in' }

// starts in the normal firmware, then comes back as the updater. `replyTo` can change the answer to a frame.
function pretendBeatStep(replyTo = () => {}) {
  const device = { flash: Buffer.alloc(0xd800, 0xff), frames: 0 }
  let ports = []
  const unplug = () => {
    for (const p of ports) p.close()
    ports = []
  }
  // easymidi won't send SysEx this short, so use the port inside it
  const plug = (name, onSysex) => {
    const output = new easymidi.Output(name, true)
    const input = new easymidi.Input(name, true)
    input.on('sysex', ({ bytes }) => onSysex(Buffer.from(bytes.slice(1, -1)), (code) => output._output.sendMessage([0xf0, code, 0xf7])))
    ports = [input, output]
  }

  let received = Buffer.alloc(0)
  let buffer = Buffer.alloc(0x400, 0xff)
  const updater = (data, reply) => {
    if (data.toString('hex') === HELLO) return reply(0x1a)
    assert.ok(data.length <= 22)
    received = Buffer.concat([received, Buffer.from(data.toString('ascii'), 'hex')])
    if (received.length < 2 || received.length < received.readUInt16BE(0) + 2) return
    const frame = received.subarray(2)
    received = Buffer.alloc(0)
    const override = replyTo(device.frames)
    if (override) return reply(override)
    device.frames++
    let p = 4
    while (p < frame.length - 2) {
      const cmd = frame[p]
      if (cmd === 0x0d) return reply(0x77)
      if (cmd < 0x09 || cmd > 0x0b) break
      const address = frame.readUIntBE(p + 1, 3)
      const length = frame.readUInt16BE(p + 4)
      p += 6
      if (cmd === 0x09) device.flash.fill(0xff, address, address + length)
      if (cmd === 0x0a) p += frame.copy(buffer, address, p, p + length)
      if (cmd === 0x0b) {
        buffer.copy(device.flash, address, 0, length)
        buffer = Buffer.alloc(0x400, 0xff)
      }
    }
    reply(0x1a)
  }

  plug('Arturia BeatStep', (data, reply) => {
    assert.equal(data.toString('hex'), HELLO)
    reply(0x15)
    setTimeout(unplug, 300)
    setTimeout(() => plug('Beatstep Updater', updater), 900)
  })
  return { device, unplug }
}

test('flashes the whole image, and retries a refused frame', options, async () => {
  let refused = false
  const { device, unplug } = pretendBeatStep((n) => {
    if (n === 5 && !refused) return (refused = true) && 0x30
  })
  const logs = []
  let progress = 0
  await flash(led, { log: (m) => logs.push(m), progress: (p) => (progress = p) })
  unplug()
  assert.ok(refused)
  assert.equal(progress, 1)
  assert.ok(logs.some((l) => l.startsWith('Unplug')))
  assert.ok(device.flash.subarray(0x2000).equals(readImage(checkLed(led))))
})

// put something in the pages that stock leaves blank
function bigLed(end) {
  const image = readImage(checkLed(led))
  for (let a = 0x0800ca60; a < end; a++) image[a - FLASH - 0x2000] = a % 251
  image.writeUInt16LE(sum16(image.subarray(0, -2)), image.length - 2)
  const frames = extendFrames(checkLed(led), end)
  writeImage(frames, image)
  return { image, frames, led: joinFrames(frames) }
}

test('can send the pages that stock leaves blank', () => {
  for (const end of [0x0800ca61, 0x0800cc00, 0x0800cc01, 0x0800d000, 0x0800d400]) {
    const big = bigLed(end)
    assert.ok(readImage(checkLed(big.led)).equals(big.image))
    assert.equal(Math.max(...big.frames.map((f) => f.length)), 1037) // same as stock
  }
  assert.throws(() => extendFrames(checkLed(led), 0x0800d401), /no room/)
})

test('flashes pages that stock leaves blank', options, async () => {
  const { device, unplug } = pretendBeatStep()
  const big = bigLed(0x0800d400)
  await flash(big.led, { log: () => {} })
  unplug()
  assert.ok(device.flash.subarray(0x2000).equals(big.image))
})

test('stops on a fatal answer', options, async () => {
  const { device, unplug } = pretendBeatStep((n) => n === 3 && 0x25)
  await assert.rejects(flash(led, { log: () => {} }), /could not erase/)
  unplug()
  assert.equal(device.frames, 3)
})

test('refuses bad files before touching the BeatStep', async () => {
  const opts = { log: () => assert.fail('should not connect') }
  const flip = (i) => led.slice(0, i) + (led[i] === '0' ? '1' : '0') + led.slice(i + 1)
  await assert.rejects(flash('hello', opts), /Not a .led/)
  await assert.rejects(flash(led.slice(0, -100), opts), /damaged/)
  await assert.rejects(flash(flip(1000), opts), /checksum/)
  await assert.rejects(flash(led.slice(0, (1039 + 15) * 2), opts), /whole firmware/)

  // a valid frame aimed at the bootloader
  const frame = Buffer.from('000d6a04da310b000000040000007800', 'hex').subarray(0, 15)
  frame.writeUInt16LE(-frame.subarray(2, 13).reduce((a, b) => a + b, 0) & 0xffff, 13)
  await assert.rejects(flash(frame.toString('hex'), opts), /outside of the app/)
})

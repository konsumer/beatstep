// Flash a .led onto the BeatStep over MIDI, without Arturia's MIDI Control Center

import { setTimeout as sleep } from 'node:timers/promises'
import easymidi from 'easymidi'
import { checkLed } from './led.js'

// this both asks the app to go into update mode, and says hello to the updater
const HELLO = [0x5a, 0x57, 0x6e, 0x28, 0x3c, 0x4e, 0x3c]

// the first byte of every reply
const REPLUG = 0x15
const NEXT = 0x1a
const DONE = 0x77
const FATAL = {
  0x20: 'the BeatStep says the file has a bad checksum',
  0x21: 'the BeatStep says the file is corrupted',
  0x22: 'the BeatStep says the file is corrupted',
  0x24: 'the BeatStep could not verify what it wrote',
  0x25: 'the BeatStep could not erase its flash'
}

const CHUNK = 11
const TRIES = 20
const REPLY_TIMEOUT = 5000

// the updater has its own name ("Beatstep Updater"). The Pro is a different device.
const findPort = (names) => names.find((n) => /beatstep/i.test(n) && !/pro/i.test(n))

function connect() {
  const inName = findPort(easymidi.getInputs())
  const outName = findPort(easymidi.getOutputs())
  if (!inName || !outName) return
  const input = new easymidi.Input(inName)
  const output = new easymidi.Output(outName)
  let onReply = () => {}
  input.on('sysex', ({ bytes }) => onReply(bytes[1]))
  return {
    name: outName,
    send: (data) => output.send('sysex', [0xf0, ...data, 0xf7]),
    // call before sending, so a fast reply isn't missed. Resolves to undefined on timeout.
    reply: (ms) =>
      new Promise((resolve) => {
        const timer = setTimeout(resolve, ms)
        onReply = (code) => {
          clearTimeout(timer)
          resolve(code)
        }
      }),
    close: () => {
      input.close()
      output.close()
    }
  }
}

// get a connection to the updater, asking for a replug if the normal firmware is running
async function connectUpdater(log) {
  let told = ''
  const tell = (message) => {
    if (told !== message) log(message)
    told = message
  }
  for (;;) {
    const device = connect()
    if (device) {
      const reply = device.reply(1500)
      device.send(HELLO)
      const code = await reply
      if (code !== undefined && code !== REPLUG) return device
      device.close()
      if (code === REPLUG) tell('Unplug the BeatStep, then plug it back in.')
      else tell(`No answer from "${device.name}" yet. If this doesn't change, unplug it, then hold STOP + PLAY while plugging it back in.`)
    } else if (!told) {
      tell('Waiting for a BeatStep. Plug it in over USB.')
    }
    await sleep(500)
  }
}

async function sendFrame(device, frame) {
  const data = Buffer.concat([Buffer.from([frame.length >> 8, frame.length & 0xff]), frame])
  const reply = device.reply(REPLY_TIMEOUT + data.length)
  for (let i = 0; i < data.length; i += CHUNK) {
    const hex = data
      .subarray(i, i + CHUNK)
      .toString('hex')
      .toUpperCase()
    device.send(Buffer.from(hex, 'ascii'))
    await sleep(1)
  }
  return reply
}

export async function flash(led, { log = console.log, progress = () => {} } = {}) {
  const frames = checkLed(led.trim())
  const device = await connectUpdater(log)
  log(`Flashing "${device.name}". Do not unplug it.`)
  try {
    for (const [i, frame] of frames.entries()) {
      let code
      for (let tries = 0; tries < TRIES; tries++) {
        code = await sendFrame(device, frame)
        if (FATAL[code]) throw new Error(`Flashing failed: ${FATAL[code]}`)
        if (code === NEXT || code === DONE) break
      }
      if (code !== NEXT && code !== DONE) throw new Error('Flashing failed: the BeatStep stopped answering')
      const last = i === frames.length - 1
      if ((code === DONE) !== last) throw new Error(`Flashing failed: the BeatStep finished at the wrong time (frame ${i + 1} of ${frames.length})`)
      progress((i + 1) / frames.length)
    }
  } catch (e) {
    e.started = true // the old firmware may be part-erased
    throw e
  } finally {
    device.close()
  }
}

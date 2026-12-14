// Read everything off of the BeatStep, and put it back

import { sleep } from './BeatStep.js'

const range = (first, last) => [...Array(last - first + 1)].map((v, i) => first + i)

const MEMORIES = range(1, 16)

// every setting that is stored in a memory, as [param, controls].
// These go in this order, because changing a control's mode (1) resets its behavior (6)
const SETTINGS = [...range(1, 6).map((pp) => [pp, [...range(0x70, 0x7f), ...range(0x20, 0x30), 0x58, 0x59]]), [0x40, [5, 6]], [0x41, [3, 4]], [0x50, range(1, 12)], [0x52, range(0, 15)], [0x53, range(0, 15)]]

const COUNT = SETTINGS.reduce((n, [, controls]) => n + controls.length, 0)

// the current settings, named like they are in Arturia's .beatstep files
export async function readSettings(beatstep, progress = () => {}) {
  const out = {}
  let n = 0
  for (const [pp, controls] of SETTINGS) {
    for (const cc of controls) {
      out[`${cc}_${pp}`] = await beatstep.get(pp, cc)
      progress(++n / COUNT)
    }
  }
  return out
}

const different = (a, b) => Object.keys(a).filter((k) => a[k] !== b[k])

// change the current settings. The stock firmware can lose SysEx, so this checks, and sends anything wrong again.
// Returns the names of settings it couldn't change.
async function writeSettings(beatstep, settings, progress) {
  let wrong = Object.keys(settings)
  for (let tries = 0; tries < 5 && wrong.length; tries++) {
    for (const k of wrong) {
      const [cc, pp] = k.split('_').map(Number)
      // it ignores the global channel if it's the same as the last one sent, even when a recall changed it since
      if (k === '6_64') {
        await beatstep.set(pp, cc, settings[k] ^ 1)
        await sleep(0.002)
      }
      await beatstep.set(pp, cc, settings[k])
      // messages that share a USB packet are the ones that get lost
      await sleep(0.002)
    }
    wrong = different(settings, await readSettings(beatstep, progress))
  }
  return wrong
}

// what's in the memories, and the current settings (which might not be stored in one).
// Reading a memory means loading it, so the current settings are put back after: `problems` lists any that weren't.
export async function backup(beatstep, progress = () => {}) {
  const step = (i) => (p) => progress((i + p) / (MEMORIES.length + 1))
  const current = await readSettings(beatstep, step(0))
  const memories = []
  let problems
  try {
    for (const m of MEMORIES) {
      await beatstep.recall(m)
      memories.push(await readSettings(beatstep, step(m)))
    }
  } finally {
    problems = await writeSettings(beatstep, current)
  }
  return { data: { device: 'BeatStep', current, memories }, problems }
}

export function checkBackup(data) {
  const complete = (s) =>
    s &&
    SETTINGS.every(([pp, controls]) =>
      controls.every((cc) => {
        const v = s[`${cc}_${pp}`]
        return Number.isInteger(v) && v >= 0 && v <= 127
      })
    )
  if (data?.device !== 'BeatStep' || data.memories?.length !== MEMORIES.length || ![data.current, ...data.memories].every(complete)) {
    throw new Error('Not a complete BeatStep backup')
  }
}

// replaces all 16 memories. Each one is read back after it's stored, returns a list of anything that is still different.
export async function restore(beatstep, data, progress = () => {}) {
  checkBackup(data)
  const problems = []
  for (const [i, settings] of data.memories.entries()) {
    const half = (n) => (p) => progress((i + (n + p) / 2) / MEMORIES.length)
    let wrong
    for (let tries = 0; tries < 3; tries++) {
      await writeSettings(beatstep, settings, half(0))
      await beatstep.store(i + 1)
      await beatstep.recall(i + 1)
      wrong = different(settings, await readSettings(beatstep, half(1)))
      if (!wrong.length) break
    }
    problems.push(...wrong.map((k) => `memory ${i + 1}: ${k}`))
  }
  problems.push(...(await writeSettings(beatstep, data.current)).map((k) => `current: ${k}`))
  return problems
}

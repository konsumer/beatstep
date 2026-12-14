#!/usr/bin/env node

import { getInputs, getOutputs } from 'easymidi'
import yargs from 'yargs'
import { hideBin } from 'yargs/helpers'
import { promises as fs } from 'fs'
import findConfig from 'find-config'

import { backup, checkBackup, restore } from './backup.js'
import { BeatStep } from './BeatStep.js'
import { flash } from './flash.js'
import sequencer from './sequencer.js'

const inputs = getInputs()
const outputs = getOutputs()

// options for commands that need to hear back from the BeatStep
const ports = y => y
  .option('input', {
    alias: 'i',
    description: 'MIDI input ID number (use `beatstep list`)',
    type: 'number',
    default: inputs.indexOf(inputs.find(d => d.includes('Arturia BeatStep'))) + 1
  })
  .option('output', {
    alias: 'o',
    description: 'MIDI output ID number (use `beatstep list`)',
    type: 'number',
    default: outputs.indexOf(outputs.find(d => d.includes('Arturia BeatStep'))) + 1
  })

const showProgress = p => process.stdout.write(`\r${Math.round(p * 100)}%${p === 1 ? '\n' : ''}`)

// run something with a connected BeatStep, then exit
async function withBeatStep (input, output, run) {
  try {
    if (!inputs[input - 1] || !outputs[output - 1]) {
      throw new Error('BeatStep not found. Is it plugged in?')
    }
    const beatstep = new BeatStep(inputs[input - 1], outputs[output - 1])
    await run(beatstep)
    beatstep.close()
    process.exit(0)
  } catch (e) {
    console.error(`\n${e.message}`)
    process.exit(1)
  }
}

yargs(hideBin(process.argv))
  .command('load <file>', 'Load a .beatstep preset file',
    y => {
      y
        .option('output', {
          alias: 'o',
          description: 'MIDI input ID number (use `beatstep list`)',
          type: 'number',
          default: outputs.indexOf(outputs.find(d => d.includes('Arturia BeatStep'))) + 1
        })
    },
    async ({ output, file }) => {
      const beatstep = new BeatStep(undefined, outputs[output - 1])
      await beatstep.setPresets(JSON.parse(await fs.readFile(file)))
    }
  )
  .command('save <file>', 'Save the current settings to a .beatstep preset file',
    y => ports(y),
    async ({ input, output, file }) => {
      await withBeatStep(input, output, async beatstep => {
        await fs.writeFile(file, JSON.stringify(await beatstep.getPresets(), null, 2))
      })
    }
  )
  .command('backup <file>', 'Save all 16 memories and the current settings to a file',
    y => ports(y),
    async ({ input, output, file }) => {
      await withBeatStep(input, output, async beatstep => {
        // wx: don't replace an older backup
        const out = await fs.open(file, 'wx')
        try {
          const { data, problems } = await backup(beatstep, showProgress)
          await out.writeFile(JSON.stringify(data, null, 2))
          if (problems.length) {
            console.log(`The backup is fine, but these current settings (control_param) changed on the BeatStep: ${problems.join(', ')}`)
          }
        } catch (e) {
          await fs.unlink(file)
          throw e
        } finally {
          await out.close()
        }
        console.log(`Saved ${file}`)
      })
    }
  )
  .command('restore <file>', 'Replace all 16 memories and the current settings with a backup',
    y => ports(y),
    async ({ input, output, file }) => {
      await withBeatStep(input, output, async beatstep => {
        const data = JSON.parse(await fs.readFile(file))
        checkBackup(data)
        const problems = await restore(beatstep, data, showProgress)
        if (problems.length) {
          throw new Error(`These settings (control_param) did not restore:\n${problems.join('\n')}`)
        }
        console.log('Restored and checked all 16 memories')
      })
    }
  )
  .command('flash <file>', 'Flash a .led firmware file',
    y => {},
    async ({ file }) => {
      try {
        await flash(await fs.readFile(file, 'ascii'), {
          progress: showProgress
        })
        console.log('Done. If the BeatStep does not restart by itself, unplug it and plug it back in.')
        process.exit(0)
      } catch (e) {
        console.error(`\n${e.message}`)
        if (e.started) console.error('Unplug the BeatStep, hold STOP + PLAY while plugging it back in, and flash again.')
        process.exit(1)
      }
    }
  )
  .command('list', 'List MIDI devices',
    y => {},
    args => {
      console.log('INPUTS:')
      inputs.forEach((d, i) => {
        console.log(`  ${i + 1}: ${d}`)
      })
      console.log('OUTPUTS:')
      outputs.forEach((d, i) => {
        console.log(`  ${i + 1}: ${d}`)
      })
    }
  )
  .command('seq', 'Start sequencer', y => {
    y
      .option('input', {
        alias: 'i',
        description: 'MIDI input ID number (use `beatstep list`)',
        type: 'number',
        default: inputs.indexOf(inputs.find(d => d.includes('Arturia BeatStep'))) + 1
      })
      .option('output', {
        alias: 'o',
        description: 'MIDI input ID number (use `beatstep list`)',
        type: 'number',
        default: outputs.indexOf(outputs.find(d => d.includes('Arturia BeatStep'))) + 1
      })
      .option('name', {
        alias: 'n',
        description: 'Name for the virtual-device',
        type: 'string',
        default: 'Extended BeatStep'
      })
      .option('channel', {
        alias: 'c',
        description: 'The channel to send notes & CCs on',
        default: 0
      })
      .option('song', {
        alias: 's',
        description: 'The filename of the song to use',
        default: findConfig('beatstep-song.json') || `${process.env.HOME}/.config/beatstep-song.json`
      })
  }, ({ input, output, name, channel, song }) => {
    sequencer(inputs[input - 1], outputs[output - 1], name, channel, song)
  })
  .demandCommand()
  .argv

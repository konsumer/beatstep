# PlatformIO: packs the firmware into a .led, flashes it with tools/beatstep.py, and adds `pio run -t emulate`

import os
import subprocess

Import('env')  # noqa: F821

TOOL = os.path.join(env.subst('$PROJECT_DIR'), '..', 'tools', 'beatstep.py')  # noqa: F821
LED = '$BUILD_DIR/beatstep.led'


def need(*packages):
  """Install Python packages in PlatformIO's own Python, the first time they're needed."""
  names = ', '.join(package for _, package in packages)

  def install(target, source, env):
    python = env.subst('$PYTHONEXE')
    for module, package in packages:
      if subprocess.call([python, '-c', f'import {module}'], stderr=subprocess.DEVNULL):
        print(f'Installing {package}')
        subprocess.check_call([python, '-m', 'pip', 'install', '-q', package])

  return env.VerboseAction(install, f'Checking for {names}')  # noqa: F821


# a .led after every build
env.AddPostAction(  # noqa: F821
  '$BUILD_DIR/${PROGNAME}.bin',
  env.VerboseAction(f'"$PYTHONEXE" "{TOOL}" pack $TARGET {LED}', f'Packing {LED}'),  # noqa: F821
)

# flash it, like Arturia's MIDI Control Center does
env.Replace(UPLOADCMD=f'"$PYTHONEXE" "{TOOL}" flash {LED}')  # noqa: F821
env.AddPreAction('upload', need(('mido', 'mido'), ('rtmidi', 'python-rtmidi')))  # noqa: F821

env.AddCustomTarget(  # noqa: F821
  name='emulate',
  dependencies='$BUILD_DIR/${PROGNAME}.elf',
  actions=[need(('unicorn', 'unicorn')), '"$PYTHONEXE" "$PROJECT_DIR/scripts/emulate.py" $SOURCE'],
  title='Emulate',
  description='Boot the firmware on an emulated BeatStep, and test it',
)

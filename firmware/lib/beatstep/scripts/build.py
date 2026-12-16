# PlatformIO, for any firmware that uses this library: sets up the build (no framework, our own startup code
# and linker script, the app's place in flash), packs a .led after each build, flashes it over USB with
# tools/beatstep.py (`pio run -t upload`), and adds `pio run -t emulate`.

import os
import subprocess

Import('env')  # noqa: F821  this library's environment

project = DefaultEnvironment()  # noqa: F821  the firmware's
if project.get('PIOPLATFORM') != 'ststm32':  # like tests on this computer (native)
  Return()  # noqa: F821
SCRIPTS = Dir('.').srcnode().abspath  # noqa: F821
LIB = os.path.dirname(SCRIPTS)
TOOL = os.path.normpath(os.path.join(LIB, '..', '..', '..', 'tools', 'beatstep.py'))
LED = '$BUILD_DIR/beatstep.led'

# plain C with our own startup code: the app goes after Arturia's bootloader, and has 0x08002000-0x0800D7FD
FLAGS = ['-Os', '-std=c11', '-Wall', '-Wextra', '-ffreestanding', '-fno-builtin']
for e in (env, project):  # noqa: F821
  e.Append(CCFLAGS=FLAGS[:1] + FLAGS[2:], CFLAGS=FLAGS[1:2])
  e.Replace(LDSCRIPT_PATH=os.path.join(LIB, 'link.ld'))
project.BoardConfig().update('upload.maximum_size', 47102)
project.BoardConfig().update('upload.maximum_ram_size', 20480)


def need(*packages):
  """Install Python packages in PlatformIO's own Python, the first time they're needed."""
  names = ', '.join(package for _, package in packages)

  def install(target, source, env):
    python = env.subst('$PYTHONEXE')
    for module, package in packages:
      if subprocess.call([python, '-c', f'import {module}'], stderr=subprocess.DEVNULL):
        print(f'Installing {package}')
        subprocess.check_call([python, '-m', 'pip', 'install', '-q', package])

  return project.VerboseAction(install, f'Checking for {names}')


# a .led after every build: its own target (a post-action on the .bin only ran on clean builds)
led = project.Command(
  LED,
  '$BUILD_DIR/${PROGNAME}.bin',
  project.VerboseAction(f'"$PYTHONEXE" "{TOOL}" pack $SOURCE $TARGET', f'Packing {LED}'),
)
project.Depends(led, TOOL)
project.Alias('buildprog', led)

# flash it, like Arturia's MIDI Control Center does
project.Replace(UPLOAD_PROTOCOL='custom', UPLOADCMD=f'"$PYTHONEXE" "{TOOL}" flash {LED}')
project.AddPreAction('upload', need(('mido', 'mido'), ('rtmidi', 'python-rtmidi')))
project.Depends('upload', led)

# the firmware's own emulator tests if it has them (test/emulate.py), else just check that it boots
tests = os.path.join(project.subst('$PROJECT_DIR'), 'test', 'emulate.py')
if not os.path.exists(tests):
  tests = os.path.join(SCRIPTS, 'emulator.py')
project.AddCustomTarget(
  name='emulate',
  dependencies=LED,
  actions=[
    need(('unicorn', 'unicorn')),
    f'"$PYTHONEXE" "{tests}" $BUILD_DIR/${{PROGNAME}}.elf',
  ],
  title='Emulate',
  description='Boot the firmware on an emulated BeatStep, and test it',
)

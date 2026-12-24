#!/usr/bin/env python3
"""Build the boot image for the live window (runner/live/nbt_live.ifs) from tests/live.sh + emu/ifs_extra.
Run emu/make_extra.sh first.  Then start NBTemu-Live.bat on Windows."""
import os, subprocess, sys
ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
out = os.path.join(ROOT, 'runner', 'live', 'nbt_live.ifs')
os.makedirs(os.path.dirname(out), exist_ok=True)
env = dict(os.environ, NBT_CPUS=os.environ.get('NBT_CPUS', '2'), NBT_EXTRA=os.path.join(ROOT, 'emu', 'ifs_extra'))
subprocess.check_call([sys.executable, os.path.join(ROOT, 'tools', 'build', 'img_shell.py'), out,
                       os.path.join(ROOT, 'tests', 'live.sh')], env=env, cwd=os.path.join(ROOT, 'tools', 'build'),
                      stdout=subprocess.DEVNULL)
print('built', out, os.path.getsize(out), 'bytes')

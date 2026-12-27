#!/usr/bin/env python3
"""Run against a clean firmware checkout: python3 tests/run.py /path/to/firmware."""
from pathlib import Path
import subprocess,sys,tempfile
here=Path(__file__).resolve().parent
firmware=Path(sys.argv[1]).resolve()
with tempfile.TemporaryDirectory() as out:
    exe=Path(out)/'nearby-host'
    subprocess.run(['gcc','-std=c11','-Wall','-Wextra','-Werror','-DREMOTE_ENABLE=1',
        '-ffunction-sections','-fdata-sections','-fsanitize=address,undefined',
        '-I'+str(firmware/'src'),str(here/'protocol_host.c'),str(here.parent/'skip.c'),
        '-Wl,--gc-sections','-o',str(exe)],check=True)
    subprocess.run([str(exe)],check=True)

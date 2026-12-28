#!/usr/bin/env python3
"""Run against a clean firmware checkout: python3 aprs/tests/run.py /path/to/firmware."""
from pathlib import Path
import subprocess, sys, tempfile
here = Path(__file__).resolve().parent
app = here.parent
firmware = Path(sys.argv[1]).resolve()
with tempfile.TemporaryDirectory() as out:
    exe = Path(out) / 'aprs-pkt-host'
    subprocess.run(['gcc', '-std=c11', '-Wall', '-Wextra', '-Werror',
        '-ffunction-sections', '-fdata-sections', '-fsanitize=address,undefined',
        '-I' + str(firmware / 'src'), '-I' + str(app),
        str(here / 'aprs_pkt_host.c'), str(app / 'aprs_pkt.c'),
        str(firmware / 'src' / 'radio' / 'ax25.c'),
        '-Wl,--gc-sections', '-o', str(exe)], check=True)
    subprocess.run([str(exe)], check=True)

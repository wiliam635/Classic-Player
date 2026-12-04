#!/usr/bin/env python3
"""Keep the complete log and expose the first actionable failures as annotations."""
from pathlib import Path
import re
import subprocess
import sys
base = Path(__file__).resolve().parent
with (base / 'build.log').open('w') as log:
    process = subprocess.Popen(['bash', str(base / 'build-ci.sh')], stdout=subprocess.PIPE,
                               stderr=subprocess.STDOUT, text=True)
    for line in process.stdout:
        log.write(line)
        log.flush()
        print(line, end='', flush=True)
    status = process.wait()
if status:
    lines = (base / 'build.log').read_text().splitlines()
    errors = [i for i, line in enumerate(lines) if re.search(r'fatal error:|\berror:|CMake Error|FAILED:|FAILURE:|Could not|Error:|error \w+', line, re.I)]
    shown = set()
    for i in (errors[:12] if errors else [max(0, len(lines) - 12)]):
        for line in lines[i:i+4]:
            if line in shown:
                continue
            shown.add(line)
            escaped = line.replace('%', '%25').replace('\r', '%0D').replace('\n', '%0A')
            print('::error::' + escaped)
    print('::error::Android prototype build failed; see annotations above and build diagnostics artifact.')
sys.exit(status)

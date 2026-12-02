#!/usr/bin/env python3
"""Compile an isolated AAP pulse simulator; never modify its source checkout."""
import os
import hashlib
import pathlib
import re
import shlex
import subprocess
import sys
import tempfile

here = pathlib.Path(__file__).resolve().parent
source = pathlib.Path(os.environ.get('AAP_PDP6_SOURCE', str(here.parent / 'pdp6'))).resolve()
out = pathlib.Path(sys.argv[1]).resolve()
build = pathlib.Path(tempfile.mkdtemp(prefix='pdp6-aap-build-v1-',
                                     dir=os.environ.get('TMPDIR') or str(pathlib.Path.home() / 'tmp')))
core = (source / 'emu/apr.c').read_text()
assert core.startswith('#include "pdp6.h"\n')
core = core.removeprefix('#include "pdp6.h"\n')
# Add one observer to both dispatch sites. Fail closed on source drift.
core, n = re.subn(r'(\t+)p = apr->pulse;\n',
                 r'\1p = apr->pulse;\n\1if (p && !batch_pulse(apr, p->p)) goto batch_done;\n', core)
assert n == 2, 'AAP pulse-dispatch source changed'
anchor = '\tapr->c = apr->n;\n\ttracestate(apr);'
assert core.count(anchor) == 1, 'AAP state-commit source changed'
core = core.replace(anchor, 'batch_done:\n' + anchor)
(build / 'apr-batch-core-v1.c').write_text(core)
cc = shlex.split(os.environ.get('CC', 'cc'))
# Bind comparisons to the actual adapter, generated CPU core and source
# inputs, not merely a Git revision which might hide a dirty checkout.
model = hashlib.sha256()
for path in [build / 'apr-batch-core-v1.c',
             here / 'pdp6-aap-batch-v1.c', here / 'p10run-batch-v1.h',
             source / 'emu/mem.c', source / 'emu/threading.c',
             source / 'tools/pdp6common.c'] + sorted((source / 'emu').glob('*.h')):
    model.update(path.read_bytes())
model_id = model.hexdigest()
model.update(b"\0interleave-all-pairs-v1")
interleave_id = model.hexdigest()
cmd = cc + ['-DP10PERF_MODEL_ID=\"' + model_id + '\"',
            '-DP10PERF_INTERLEAVE_ID=\"' + interleave_id + '\"', '-std=c99', '-D_DEFAULT_SOURCE', '-O2', '-Wno-parentheses',
            '-ffunction-sections', '-fdata-sections', '-I' + str(build),
            '-I' + str(source / 'emu'), '-I' + str(here),
            str(here / 'pdp6-aap-batch-v1.c'), str(source / 'emu/mem.c'),
            str(source / 'emu/threading.c'), str(source / 'tools/pdp6common.c'),
            '-Wl,--gc-sections', '-lpthread', '-lm', '-o', str(out)]
print('AAP source: ' + str(source), file=sys.stderr)
print('Build directory: ' + str(build), file=sys.stderr)
subprocess.run(cmd, check=True)

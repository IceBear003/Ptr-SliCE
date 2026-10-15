"""Actual undrained functional callback must fail before writes /invalidations."""
import csv
import json
from pathlib import Path
import subprocess
import sys
ROOT=Path(__file__).resolve().parents[1]
out=ROOT/'results/coherent-functional-undrained';log=ROOT/'results/coherent-functional-undrained.log'
with log.open('w') as stream:
    done=subprocess.run([sys.argv[1],'-d',str(out),str(ROOT/'configs/ruby_native_llc_probe.py'),
        '--coherent-functional','--functional-without-drain','--mem-size','1MiB'],
        cwd=ROOT,stdout=stream,stderr=subprocess.STDOUT)
text=log.read_text()
assert done.returncode!=0 and 'Coherent functional access requires drain before debug operation' in text
assert 'PACT_COHERENT_FUNCTIONAL_RESULT' not in text and 'PACT_NATIVE_LLC completed tick=' not in text
paths=list(out.glob('*.coherent-functional.csv'));assert len(paths)==1
with paths[0].open() as stream:events=list(csv.DictReader(stream))
assert not [r for r in events if r['phase'] in ('memory-written','target-released')]
print(json.dumps({'status':'passed','exit_code':done.returncode,'actual_undrained_callback_rejected':True,
    'no_functional_memory_write_or_invalidation':True,'scope':'drain-only guard, not arbitrary concurrent functional support'}))

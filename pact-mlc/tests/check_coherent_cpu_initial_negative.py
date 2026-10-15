"""Actual ELF loader must reject a missing directory binding, not dereference null."""
import csv
import json
from pathlib import Path
import subprocess
import sys

root=Path(__file__).resolve().parents[1]
binary=Path(sys.argv[1]).resolve();out=root/'results/coherent-cpu-init-negative'
log=root/'results/coherent-cpu-init-negative-gem5.log'
with log.open('w') as stream:
    run=subprocess.run([str(binary),'-d',str(out),str(root/'configs/cpu_coherent.py'),
        '--binary',str(root/'results/cpu_probe'),'--diagnostic-late-binding'],
        cwd=root,stdout=stream,stderr=subprocess.STDOUT,timeout=30)
text=log.read_text()
assert run.returncode==-6,(run.returncode,text[-2000:])
assert 'Bind actual functional controller/peers BEFORE initial ELF or fixture loading' in text
assert 'PACT_COHERENT_CPU_RESULT' not in text
assert not (out/'coherent-cpu-result.json').exists()
assert not (out/'program.out').read_text()
files=list(out.glob('*.commands.csv'))+list(out.glob('*.requests.csv'))+list(out.glob('*.gate.csv'))
assert len(files)==3,files
for file in files:
    with file.open() as f:assert not list(csv.DictReader(f)),('unbound initial load changed timing state',file)
print(json.dumps({'status':'passed','expected_exit':run.returncode,
    'rejected_before_any_timing_or_array_command':True,
    'scope':'actual cold ELF load without real directory binding is fail-closed'}))

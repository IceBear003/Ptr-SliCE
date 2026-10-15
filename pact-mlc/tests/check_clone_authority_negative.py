"""Missing/revoked fresh-clone authority must not relax in-flight debug guards."""
import csv
import json
from pathlib import Path
import subprocess
import sys

root=Path(__file__).resolve().parents[1];binary=Path(sys.argv[1]).resolve()
results=[]
for name,elf,options in [('missing','cpu_shared',['--diagnostic-no-clone-authority']),
                         ('revoked','cpu_shared_revoked',[])]:
    out=root/('results/clone-authority-'+name);log=root/('results/clone-authority-'+name+'-gem5.log')
    with log.open('w') as stream:
        run=subprocess.run([str(binary),'-d',str(out),str(root/'configs/cpu_coherent.py'),
            '--binary',str(root/'results'/elf),'--workload','shared','--num-cpus','2',*options],
            cwd=root,stdout=stream,stderr=subprocess.STDOUT,timeout=30)
    text=log.read_text()
    assert run.returncode==-6 and 'Coherent functional access requires drain before debug operation' in text,(name,run.returncode,text[-2000:])
    assert 'PACT_COHERENT_CPU_RESULT' not in text and not (out/'coherent-cpu-result.json').exists()
    files=list(out.glob('*.coherent-functional.csv'));assert len(files)==1
    with files[0].open() as stream:assert not any(r['phase']=='fresh-clone-init' for r in csv.DictReader(stream))
    if name=='revoked':
        with (out/'system.workload.clone-initialization.csv').open() as stream:
            trace=list(csv.DictReader(stream))
        assert len(trace)==1 and trace[0]['phase']=='begin','revoked authority was silently reopened'
    results.append({'case':name,'expected_exit':run.returncode,'unauthorized_init_lines':0})
print(json.dumps({'status':'passed','cases':results,
    'scope':'real clone without valid virgin-page authority is rejected; no general in-flight functional write permission'}))

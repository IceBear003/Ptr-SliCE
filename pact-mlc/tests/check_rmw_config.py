"""Reject zero ALU duration and a changed duration at checkpoint restoration."""
import json
from pathlib import Path
import subprocess
import sys

ROOT=Path(__file__).resolve().parents[1]
binary=Path(sys.argv[1]).resolve() if len(sys.argv)>1 else ROOT/'gem5/build/PACT/gem5.opt'
cases=[('zero',['configs/rmw_burst.py','--rmw-cycles','0'],'Pact RMW ALU latency must be positive'),
       ('checkpoint',['configs/checkpoint_probe.py','--checkpoint','results/checkpoint-delta',
                      '--checkpoint-at','12','--restore','--rmw-cycles','3'],'Checkpoint RMW latency differs')]
checked=[]
for name,arguments,expected in cases:
    out=ROOT/'results'/('rmw-invalid-'+name)
    result=subprocess.run([str(binary),'-d',str(out),*arguments],cwd=ROOT,
        capture_output=True,text=True,timeout=30)
    output=result.stdout+result.stderr
    assert result.returncode!=0 and expected in output,(name,result.returncode,output[-4000:])
    assert 'PACT_RMW_BURST_RESULT' not in output and 'PACT_CHECKPOINT' not in output
    checked.append({'case':name,'returncode':result.returncode,'rejection':expected})
print(json.dumps({'status':'passed','cases':checked,'scope':'configuration rejection; no in-flight snapshot claim'},indent=2))

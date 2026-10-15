"""Fail-stop on stale owner identity /held ECC /malformed actual backing ACK."""
import csv
import json
from pathlib import Path
import resource
import subprocess
import sys

ROOT=Path(__file__).resolve().parents[1]
binary=Path(sys.argv[1]) if len(sys.argv)>1 else ROOT/'gem5/build/PACT_RUBY_X86/gem5.opt'
cases={'token':(-6,'Stale native retirement slot /token'),
       'source':(-6,'Unexpected native exclusive-owner reply'),
       'duplicate':(-6,'Unexpected native exclusive-owner reply'),
       'double':(1,'uncorrectable ECC'),
       'command':(-6,'Stale /malformed /failed backing response'),
       'address':(-6,'Stale /malformed /failed backing response'),
       'error':(-6,'Stale /malformed /failed backing response')}
def suppress_core():resource.setrlimit(resource.RLIMIT_CORE,(0,0))
results=[]
for case,(code,reason) in cases.items():
    out=ROOT/'results'/('retirement-negative-'+case)
    process=subprocess.run([str(binary),'-d',str(out),
        str(ROOT/'configs/retirement_probe.py'),'--negative',case],cwd=ROOT,
        stdout=subprocess.PIPE,stderr=subprocess.STDOUT,text=True,timeout=60,preexec_fn=suppress_core)
    (ROOT/'results'/('retirement-negative-'+case+'.log')).write_text(process.stdout)
    assert process.returncode==code,(case,process.returncode,process.stdout[-3000:])
    assert reason.lower() in process.stdout.lower(),(case,reason,process.stdout[-3000:])
    with (out/'system.mlc.retirement.csv').open() as stream:rows=list(csv.DictReader(stream))
    begins=[r for r in rows if r['phase']=='begin' and r['target']=='8192']
    assert len(begins)==2,(case,begins)
    slot,token=begins[0]['transaction'],begins[0]['token']
    assert not any(r['phase']=='destroy-authorized' and r['transaction']==slot and r['token']==token for r in rows)
    with (out/'system.mlc.commands.csv').open() as stream:commands=list(csv.DictReader(stream))
    assert not any(r['transaction']==slot and int(r['origin_tick'])==int(token)-1 and
                   int(r['operation']) in (2,3,4,5) for r in commands),(case,'destructive command before rejected reply')
    results.append({'case':case,'exit':code,'reason':reason,'no_destructive_command':True})
print(json.dumps({'status':'passed','cases':results,'scope':'expected native simulator fail-stop, not hardware recovery'},indent=2))

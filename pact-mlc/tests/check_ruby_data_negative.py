import csv
import json
from pathlib import Path
import resource
import subprocess
ROOT=Path(__file__).resolve().parents[1]
cases={'early':(-6,'Ruby consumed MLC data before actual completion'),
       'token':(-6,'No matching MLC interface address / token'),
       'address':(-6,'Invalid PactRubyData full-line operation'),
       'dirty':(-6,'Invalid PactRubyData full-line operation'),
       'read-command':(-6,'MLC reply command does not match submitted operation'),
       'write-command':(-6,'MLC reply command does not match submitted operation'),
       # C++ codec runtime_error crosses the simulate Python binding as a
       # RuntimeError and exits 1, whereas panic() deliberately raises SIGABRT.
       'double':(1,'uncorrectable ECC')}
results=[]
def suppress_core_dump():
    # These aborts are deliberate fail-stop fixtures, not unexpected crashes.
    # Apply only to each child; do not change the user's shell / global limit.
    resource.setrlimit(resource.RLIMIT_CORE,(0,0))
for name,(expected_exit,reason) in cases.items():
    output=ROOT/'results'/('ruby-data-negative-'+name)
    process=subprocess.run([str(ROOT/'gem5/build/PACT_RUBY_X86/gem5.opt'),'-d',str(output),
        str(ROOT/'configs/ruby_data_probe.py'),'--negative',name],cwd=ROOT,text=True,stdout=subprocess.PIPE,stderr=subprocess.STDOUT,timeout=60,
        preexec_fn=suppress_core_dump)
    (ROOT/'results'/('ruby-data-negative-'+name+'.log')).write_text(process.stdout)
    assert process.returncode==expected_exit,(name,process.returncode,expected_exit,process.stdout[-3000:])
    assert reason.lower() in process.stdout.lower(),(name,reason,process.stdout[-3000:])
    if name in ('read-command','write-command'):
        # The corrupted real response must fail before done / ready, and a bad
        # write ACK must not trigger the otherwise mandatory readback.
        rows=list(csv.DictReader((output/'system.data.store.csv').open()))
        issue='issue-read' if name=='read-command' else 'issue-write'
        assert [row['phase'] for row in rows]==['submit',issue],(name,rows)
    results.append({'case':name,'exit':process.returncode,'reason':reason})
print(json.dumps({'status':'passed','cases':results,'scope':'expected simulator fail-stop, not hardware recovery'},indent=2))

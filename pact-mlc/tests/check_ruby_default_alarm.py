"""Preserve the pinned eight-source 50k watchdog failure as diagnostic evidence."""
import json
from pathlib import Path
import resource
import subprocess

ROOT=Path(__file__).resolve().parents[1]
def no_core():resource.setrlimit(resource.RLIMIT_CORE,(0,0))
process=subprocess.run([str(ROOT/'gem5/build/PACT_RUBY_X86/gem5.opt'),
    '-d',str(ROOT/'results/ruby-baseline-8-default-alarm'),
    str(ROOT/'gem5/configs/example/ruby_random_test.py'),
    '--num-cpus','8','--num-l2caches','1','--maxloads','1000','--mem-size','1MiB',
    '--sys-clock','1GHz','--ruby-clock','1GHz','--abs-max-tick','5000000'],
    cwd=ROOT,text=True,stdout=subprocess.PIPE,stderr=subprocess.STDOUT,timeout=60,
    preexec_fn=no_core)
(ROOT/'results/ruby-baseline-8-default-alarm.log').write_text(process.stdout)
assert process.returncode==-6,(process.returncode,process.stdout[-3000:])
assert 'Possible deadlock detected' in process.stdout
print(json.dumps({'status':'passed','expected_reference_alarm_exit':process.returncode,
    'scope':'reproduces original 50k alarm, NOT a successful reference run'},indent=2))

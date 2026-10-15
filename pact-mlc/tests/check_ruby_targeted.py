"""Archive independently checked current Ruby API evidence, not a full regression."""
from datetime import datetime,timezone
import json
from pathlib import Path
import subprocess
import sys

ROOT=Path(__file__).resolve().parents[1]
sys.path.insert(0,str(ROOT/'scripts'))
from fingerprints import verify_native_build
from test import source_fingerprint

before=source_fingerprint();identity=verify_native_build('PACT_RUBY_X86')
checks=[]
def check(name,arguments):
    result=subprocess.run([sys.executable,*arguments],cwd=ROOT,text=True,
        stdout=subprocess.PIPE,stderr=subprocess.STDOUT,timeout=60)
    (ROOT/'results'/('ruby-targeted-'+name+'.log')).write_text(result.stdout)
    if result.returncode:raise RuntimeError(name+' failed: '+result.stdout[-3000:])
    checks.append({'name':name,'result':json.loads(result.stdout),
        'log':'results/ruby-targeted-'+name+'.log'})
for name,suffix in [('hybrid',''),('pair','-pair'),('fractional','-fractional')]:
    directory='results/ruby-data'+suffix+'-current'
    log='results/gem5-ruby-data'+suffix+'-current.log'
    check('data-'+name,['tests/check_ruby_data.py',directory,log])
    check('trace-'+name,['tests/check_trace.py',directory])
check('negative',['tests/check_ruby_data_negative.py'])
check('baseline-two',['tests/check_ruby_baseline.py','results/ruby-baseline-2-current',
    'results/gem5-ruby-baseline-2-current.log','2','50000'])
check('baseline-eight',['tests/check_ruby_baseline.py','results/ruby-baseline-8-bounded-current',
    'results/gem5-ruby-baseline-8-bounded-current.log','8','100000'])
check('original-alarm',['tests/check_ruby_default_alarm.py'])
check('alarm-progress',['tests/check_ruby_watchdog.py','results/ruby-baseline-8-default-alarm.log',
    'results/ruby-baseline-8-bounded-current','results/gem5-ruby-baseline-8-bounded-current.log'])
assert before==source_fingerprint(),'sources changed during targeted checking'
summary={'status':'passed','timestamp_utc':datetime.now(timezone.utc).isoformat(),
    'source_fingerprint':before,'ruby_build_identity':identity,'checks':checks,
    'scope':'targeted Ruby DataBlock adapter / actual native MLC paths and stock SRAM MESI reference; NOT full native / RTL / x86 regression or new coherent MLC LLC'}
(ROOT/'results/ruby-interface-targeted-summary.json').write_text(json.dumps(summary,ensure_ascii=False,indent=2)+'\n')
print(json.dumps({'status':summary['status'],'checks':len(checks),
    'source_fingerprint':before,'summary':'results/ruby-interface-targeted-summary.json',
    'scope':summary['scope']},indent=2))

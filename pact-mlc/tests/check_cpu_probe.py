#!/usr/bin/env python3
"""Independent guest/native output and actual cache execution evidence."""
import argparse
import csv
import json
from pathlib import Path
import subprocess
from cpu_golden import golden,shared_golden
p=argparse.ArgumentParser()
p.add_argument('target',type=Path)
p.add_argument('--native',action='store_true')
p.add_argument('--shared',action='store_true')
a=p.parse_args()
expected=shared_golden() if a.shared else golden()
if a.native:
    run=subprocess.run([str(a.target.resolve())],capture_output=True,text=True,timeout=30)
    assert run.returncode==0 and run.stdout==expected and not run.stderr,run
    print(json.dumps({'status':'passed','scope':'native ELF vs independent Python bytes','output':expected.strip()}))
else:
    result=json.loads((a.target/'cpu-result.json').read_text())
    assert result['status']=='passed' and result['exit_code']==0
    assert (a.target/'program.out').read_text()==expected,'guest checksum / stdout mismatch'
    assert not (a.target/'program.err').read_text(),'unexpected guest stderr'
    stats={}
    for line in (a.target/'stats.txt').read_text().splitlines():
        fields=line.split()
        if len(fields)>1:
            try:stats[fields[0]]=float(fields[1])
            except ValueError:pass
    def value(name):return stats['system.mlc.'+name]
    for name in ('reads','writes','hardReads','hardWrites','softWrites','backingReads','backingWrites','partialMerges'):
        assert value(name)>0,('did not execute real cache path',name)
    assert value('invalidWrites')==0
    assert value('invalidAtomicRequests')==0
    with (a.target/'system.mlc.requests.csv').open() as f:
        permission=[row for row in csv.DictReader(f) if row['permission_rmw']=='1']
    assert permission and all(row['action'] in ('read-hit','read-miss') for row in permission),\
        'actual non-locked inc did not execute its permission-checked read'
    assert value('functionalReads')>=value('functionalReadHits')>0,'guest syscall did not read encoded cache data'
    with (a.target/'system.mlc.functional.csv').open() as f:
        functional=list(csv.DictReader(f))
    hits=[r for r in functional if int(r['tick'])>0 and r['write']=='0' and r['action']=='hit']
    assert hits,'no runtime functional read-hit evidence'
    assert sum(r['write']=='0' for r in functional)==value('functionalReads')
    assert sum(r['write']=='0' and r['action']=='hit' for r in functional)==value('functionalReadHits')
    if result['pair_only']:
        for name in ('predictorQueries','predictorTraining','predictorSweeps','sharing','deltaSuccess','deltaFail'):
            assert value(name)==0,('pair-only unexpectedly enabled hybrid policy',name)
    if not result['delta']:
        assert value('deltaSuccess')==value('deltaFail')==0,'no-delta still attempted patch'
    assert stats['simInsts']>0,'no CPU instructions executed'
    print(json.dumps({'status':'passed','output':expected.strip(),'sim_instructions':stats['simInsts'],
        'end_tick':result['end_tick'],'cache_reads':value('reads'),'cache_writes':value('writes'),
        'dirty_writebacks':value('backingWrites'),'actual_backing_reads':value('backingReads'),
        'partial_merges':value('partialMerges'),'runtime_functional_read_hits':len(hits),
        'nonlocked_rmw_permission_reads':len(permission),
        'scope':'single actual CPU; not Ruby or SPEC'},indent=2))

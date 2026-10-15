"""Actual drain/functional/resume bytes and native/protocol invalidation audit."""
import configparser
import csv
import json
from pathlib import Path
import re
import sys
from trace_config import native_object

out=Path(sys.argv[1]);log=Path(sys.argv[2]).read_text()
assert 'PACT_NATIVE_LLC completed tick=' in log and 'drained after tester stopped issuing' in log
def result(label):
    match=re.search(label+r' (\{[^\n]+\})',log);assert match,label
    data=json.loads(match.group(1));assert data['status']=='passed';return data
functional=result('PACT_COHERENT_FUNCTIONAL_RESULT')
timing=result('PACT_COHERENT_TRAINER_RESULT')
assert functional['reads']==8 and functional['writes']==4 and functional['byte_comparisons']==512
cfg=configparser.ConfigParser(interpolation=None);cfg.read(out/'config.ini')
assert cfg['system.cpu']['functional_probe']=='true'
native=native_object(cfg)
gate=next(s for s in cfg.sections() if cfg[s].get('type')=='PactSliccGate')
peers=[s for s in cfg.sections() if cfg[s].get('type') in
       ('PACT_MLC_NATIVE_L1Cache_Controller','PACT_MLC_NATIVE_Directory_Controller')]
assert len(peers)==3 and all(cfg[s]['mlc_gate']==gate for s in peers)
def rows(name):
    with (out/name).open() as stream:return list(csv.DictReader(stream))
events=rows(gate+'.coherent-functional.csv')
assert len([r for r in events if r['phase']=='write-noop' and r['address']=='64'])==1
for address in ('0','4352','64'):
    sent=[i for i,r in enumerate(events) if r['phase']=='memory-written' and r['address']==address]
    release=[i for i,r in enumerate(events) if r['phase']=='target-released' and r['address']==address]
    assert len(sent)==len(release)==1 and sent[0]<release[0]
assert [r for r in events if r['phase']=='encoded-read' and r['address']=='64'], 'no actual physical-array functional read'
native_events=rows(native+'.functional.csv')
released=[r for r in native_events if r['action']=='coherent-release']
assert len(released)==3 and {r['address'] for r in released}=={'0','4352','64'}
reads=rows('system.cpu.cpu-training.csv')
replies=[r for r in reads if r['phase']=='response']
assert len(replies)==timing['completed']==38
assert {int(r['job']) for r in replies}==set(range(38))
last=max(int(r['tick']) for r in released)
post=[r for r in replies if int(r['tick'])>last]
assert len(post)==13 and {r['address'] for r in post}>={'0','4352','64','4096','4160'}
commands=rows(native+'.commands.csv')
for address in ('0','4352','64'):
    assert [r for r in commands if r['address']==address and r['operation'] in ('2','3') and int(r['tick'])>last], ('no real encoded refill',address)
assert all(int(r['tick']) not in {int(e['tick']) for e in released} for r in commands
           if r['operation'] in ('2','3')), 'functional debug fabricated timed program'
print(json.dumps({'status':'passed','functional':functional,'timing_operations':len(replies),
    'post_debug_timing_reads':len(post),'actual_encoded_source':True,
    'full_latest_memory_write_before_target_release':True,'all_private_and_directory_peers_bound':True,
    'zero_enable_no_release':True,'timed_refills_of_all_modified_lines':True,
    'scope':'actual drained debug operations, masked/empty/zero enables, stale private-owner source, real timing refills; NOT in-flight functional or checkpoint support'},indent=2))

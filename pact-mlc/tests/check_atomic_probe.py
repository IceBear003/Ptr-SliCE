"""Correlate actual RMW applications, backing packets and physical commands.

The independently computed byte/old-value oracle is inside PactAtomicTester;
this script also proves failed hit CAS and rejected requests issue no stores.
"""
from collections import Counter,defaultdict
import configparser
import csv
import json
from pathlib import Path
import sys
from check_rmw_port import check as check_port

root=Path(sys.argv[1])
log=Path(sys.argv[2]).read_text()
records=[line.removeprefix('PACT_ATOMIC_RESULT ') for line in log.splitlines()
         if line.startswith('PACT_ATOMIC_RESULT ')]
assert len(records)==1,records
oracle=json.loads(records[0])
assert oracle['status']=='passed' and oracle['operations']==589
assert oracle['contended_amos']==128 and oracle['response_holds']>=100
assert oracle['rejected']==8 and oracle['amo_calls']>128
def rows(suffix):
    with (root/('system.mlc.'+suffix+'.csv')).open() as f:return list(csv.DictReader(f))
requests,backing,commands,rmw=map(rows,('requests','backing','commands','rmw'))
def key(row):return int(row['transaction']),int(row['origin_tick'])
by_key={key(row):row for row in requests}
assert len(by_key)==len(requests)==oracle['operations']
physical,memory=defaultdict(list),defaultdict(list)
for row in commands:assert key(row) in by_key;physical[key(row)].append(row)
for row in backing:assert key(row) in by_key;memory[key(row)].append(row)
applied={key(row):row for row in rmw}
assert len(applied)==len(rmw)
assert len(rmw)==sum(row['action'].startswith('rmw-') for row in requests)
assert sum(row['updated']=='1' for row in rmw)==oracle['rmw_updates']
assert sum(row['updated']=='0' for row in rmw)==oracle['cas_failures']
assert sum(row['kind']=='amo' for row in rmw)==oracle['amo_calls']
invalid=0;failed_hits=0;rmw_misses=0;full_swap_misses=0
slot_origins=defaultdict(list)
for request in requests:slot_origins[int(request['transaction'])].append(int(request['origin_tick']))
for origins in slot_origins.values():origins.sort()
with (root/'system.mlc.predictor.csv').open() as f:predictions=list(csv.DictReader(f))
for request in requests:
    k=key(request);action=request['action'];fills=[p for p in memory[k] if p['fill']=='1']
    if action=='invalid-atomic':
        invalid+=1;assert not physical[k] and not memory[k] and k not in applied,request
    elif action.startswith('rmw-'):
        event=applied[k];assert int(event['address'])==int(request['address'])
        if action=='rmw-miss':
            rmw_misses+=1;assert len(fills)==1,request
            assert int(fills[0]['tick'])<int(event['tick'])
            if int(request['size'])==64:full_swap_misses+=1
        else:
            assert not fills and physical[k] and int(physical[k][0]['operation']) in (0,1),request
            assert int(event['tick'])>=int(physical[k][0]['tick'])+1000,'RMW computation precedes ECC/read completion'
            if event['updated']=='0':
                failed_hits+=1
                ops=[int(row['operation']) for row in physical[k]]
                assert sum(op in (0,1) for op in ops)==1 and ops.count(7)==1,physical[k]
                assert all(op in (0,1,7,8,9,13) for op in ops),physical[k]
                assert sum(op in (8,9) for op in ops)<=1 and ops.count(13)==ops.count(9),physical[k]
                origins=slot_origins[k[0]];i=origins.index(k[1]);end=origins[i+1] if i+1<len(origins) else 1<<63
                assert not any(row['phase']=='issue' and row['kind']=='0' and int(row['token'])==k[0]
                               and k[1]<=int(row['cycle'])*500<end for row in predictions),request
    else:assert k not in applied,request
assert invalid==oracle['rejected'] and failed_hits>=2 and rmw_misses>10 and full_swap_misses==1
permission=[row for row in requests if row['permission_rmw']=='1']
assert len(permission)==1 and permission[0]['action'] in ('read-hit','read-miss'),permission
# Address 384 was installed by a failed CAS, then forced out and refetched
# before any successful update. It must not generate a dirty writeback.
first_update=min(int(row['tick']) for row in rmw if int(row['address'])&~63==384 and row['updated']=='1')
early=[row for row in backing if int(row['address'])==384 and int(row['tick'])<first_update]
assert sum(row['fill']=='1' for row in early)>=2 and not any(row['fill']=='0' for row in early),early
stats={}
for line in (root/'stats.txt').read_text().splitlines():
    fields=line.split()
    if len(fields)>1 and fields[0].startswith('system.mlc.'):
        try:stats[fields[0].removeprefix('system.mlc.')]=float(fields[1])
        except ValueError:pass
for name,expected in [('rmwRequests',oracle['rmw_attempts']),('rmwUpdates',oracle['rmw_updates']),
                      ('rmwFailedCompare',oracle['cas_failures']),('invalidAtomicRequests',oracle['rejected'])]:
    assert stats[name]==expected,(name,stats[name],expected)
assert stats['backingWrites']>0 and stats['retries']>0
config=configparser.ConfigParser();config.read(root/'config.ini')
direct=config['system.tester']['single_port']=='true'
if direct:
    assert config['system.mlc']['cpu_side']=='system.tester.port0'
    assert stats['responseBlockedEvents']==oracle['response_holds'],stats['responseBlockedEvents']
print(json.dumps({'status':'passed','oracle':oracle,'rmw_misses':rmw_misses,'rmw_port':check_port(root),
                  'failed_hit_cas_without_program_or_query':failed_hits,
                  'clean_failed_cas_eviction_verified':True,'rejected_without_commands':invalid,
                  'direct_cache_response_backpressure':direct,
                  'actual_cache_response_rejections':stats['responseBlockedEvents'],
                  'actions':Counter(row['action'] for row in requests),
                  'scope':'timing SwapReq / AMO, two packet sources; not CPU LL/SC or Ruby coherence'},indent=2))

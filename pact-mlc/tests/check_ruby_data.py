"""Independent interface lifetime / packet / MLC trace correlation."""
import csv
from collections import defaultdict,deque
import json
from pathlib import Path
import sys
root=Path(sys.argv[1]);log=Path(sys.argv[2]).read_text()
outputs=[json.loads(s.split(' ',1)[1]) for s in log.splitlines() if s.startswith('PACT_RUBY_DATA_RESULT ')]
assert len(outputs)==1 and outputs[0]['status']=='passed'
result=outputs[0];assert result['operations']==244 and result['peak_frames']==8 and result['corrected']==576
assert result['port_retries']>0 and result['denied']>=237
assert 237<=result['consumer_wakeups']<=244
with (root/'system.data.store.csv').open() as f:rows=list(csv.DictReader(f))
jobs={};active={};max_active=0
for row in rows:
    slot,token,address,tick=map(int,(row['slot'],row['token'],row['address'],row['tick']))
    key=(slot,token);phase=row['phase'];assert tick%500==0
    if phase=='submit':
        assert slot not in active and address not in active.values() and key not in jobs
        active[slot]=address;max_active=max(max_active,len(active))
        jobs[key]=[row]
    else:
        assert active.get(slot)==address and key in jobs
        jobs[key].append(row)
        if phase=='retire':del active[slot]
assert not active and len(jobs)==244 and max_active==8
for history in jobs.values():
    first=history[0];write=first['write']=='1'
    phases=['submit','issue-write','done-write','issue-read','done-read','ready','retire'] if write else [
        'submit','issue-read','done-read','ready','retire']
    assert [r['phase'] for r in history]==phases
    for field in ('address','token','slot','write','semantic_update','data_dirty'):
        assert len({r[field] for r in history})==1
    times=[int(r['tick']) for r in history];assert times==sorted(times)
    assert times[-2]>=times[-3]+500,'read result exposed before one-cycle protected capture'
    assert times[-1]>=times[-2]
by_token={int(history[0]['token']):history for history in jobs.values()}
with (root/'system.tester.wake.csv').open() as f:wakes=list(csv.DictReader(f))
assert len(wakes)==result['consumer_wakeups']
sequential=[row for row in wakes if row['phase']=='sequential']
burst=[row for row in wakes if row['phase']=='burst']
assert len(sequential)==236 and 1<=len(burst)<=8
assert {int(row['token']) for row in sequential}==set(range(1,237))
for row in sequential:
    history=by_token[int(row['token'])];tick=int(row['tick'])
    assert row['address']==history[0]['address'] and row['ready_count']=='1'
    assert tick%500==0 and tick>=int(history[-2]['tick'])+500
    assert tick==int(history[-1]['tick']),'sequential job advanced by polling, not actual Consumer callback'
burst_ready=[int(by_token[token][-2]['tick']) for token in range(237,245)]
for row in burst:
    tick=int(row['tick']);count=int(row['ready_count'])
    assert tick%500==0 and tick>=min(burst_ready)+500
    # Same-edge Ready/callback ordering is not encoded by the CSV clock alone.
    assert sum(t<tick for t in burst_ready)<=count<=sum(t<=tick for t in burst_ready)
assert min(int(by_token[token][-1]['tick']) for token in range(237,245))>=max(burst_ready)+500
with (root/'system.mlc.requests.csv').open() as f:requests=list(csv.DictReader(f))
write_rows=[r for r in requests if r['action'].startswith('full-')]
assert len(write_rows)==116 # 64 clean fills +8 dirty returns +4 updates +32 rewrites +8 burst
assert sum(r['semantic_update']=='0' and r['data_dirty']=='1' for r in write_rows)==8
assert sum(r['semantic_update']=='1' and r['data_dirty']=='1' for r in write_rows)==12
assert sum(r['semantic_update']=='0' and r['data_dirty']=='0' for r in write_rows)==96
assert len(requests)==360 # each write must really read back, plus128 explicit reads
# Native arrival may include XBar transport delay. Lookup waits can reorder
# different addresses; only the same-address order is guaranteed by this API.
# Match every issued packet once, with exact command, flags and causal time.
issues=[r for r in rows if r['phase'] in ('issue-write','issue-read')]
assert len(issues)==len(requests)
pending_issues=defaultdict(deque)
for row in issues:pending_issues[row['address']].append(row)
reordered=sum(sent['address']!=received['address'] for sent,received in zip(issues,requests))
for received in requests:
    assert pending_issues[received['address']],'native lookup has no matching issued packet'
    sent=pending_issues[received['address']].popleft()
    assert sent['address']==received['address'] and int(received['origin_tick'])>=int(sent['tick'])
    assert received['size']=='64' and received['permission_rmw']=='0'
    if sent['phase']=='issue-write':
        assert received['action'].startswith('full-')
        assert sent['semantic_update']==received['semantic_update'] and sent['data_dirty']==received['data_dirty']
    else:
        assert received['action'].startswith('read-')
        assert received['semantic_update']==received['data_dirty']=='0'
assert not any(pending_issues.values()),'issued packet missing a native lookup'
with (root/'system.mlc.backing.csv').open() as f:backing=list(csv.DictReader(f))
clean_end=int(next(h[-1]['tick'] for h in jobs.values() if h[0]['token']=='64'))
assert not any(r['fill']=='0' and int(r['tick'])<=clean_end for r in backing),'clean fill treated as dirty write'
assert any(r['fill']=='0' for r in backing),'dirty non-semantic returns never took writeback responsibility'
print(json.dumps({'status':'passed','oracle':result,'interface_jobs':len(jobs),'native_packets':len(requests),
    'clean_fill_without_dirty_wb':True,'dirty_owner_return_without_update':8,
    'actual_write_then_actual_readback':116,
    'actual_ruby_consumer_wakeups':len(wakes),'polling_used_for_positive_completion':False,
    'per_address_packet_correlation':True,'cross_address_lookup_reorder_positions':reordered,
    'scope':'Ruby DataBlock adapter and actual MLC paths; NOT a Ruby LLC coherence controller'},indent=2))

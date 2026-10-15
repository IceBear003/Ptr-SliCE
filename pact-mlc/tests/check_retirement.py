"""Independent real-native retirement /memory-ACK /TBE causality checks."""
import configparser
import csv
import json
from pathlib import Path
import sys

root=Path(sys.argv[1]);log=Path(sys.argv[2]).read_text()
results=[json.loads(s.split(' ',1)[1]) for s in log.splitlines() if s.startswith('PACT_RETIREMENT_RESULT ')]
assert len(results)==1 and results[0]['status']=='passed'
result=results[0]
config=configparser.ConfigParser();config.read(root/'config.ini')
pair=config['system.tester']['pair_only']=='true'
assert result['max_victims']==(1 if pair else 2)
assert result['preflight_rejects']>0 and result['older_victim_read_progress']
assert result['unrelated_read_while_wb_ack_held'] and result['owner_replies']==1
assert result['main_completed']==(5 if pair else 11)
assert result['native_requests']==result['main_completed']+2
def rows(name):
    with (root/name).open() as stream:return list(csv.DictReader(stream))
native=rows('system.mlc.retirement.csv')
peer=rows('system.tester.retirement-peer.csv')
starts=[r for r in native if r['phase']=='begin' and r['target']=='8192']
assert len(starts)==(1 if pair else 2)
key=(starts[0]['transaction'],starts[0]['token'])
assert all((r['transaction'],r['token'])==key for r in starts)
group=[r for r in native if (r['transaction'],r['token'])==key]
local=64 if pair else 4224
assert [(int(r['victim']),int(r['source']),int(r['dirty'])) for r in starts]==(
    [(0,1,0)] if pair else [(0,1,0),(4224,8,1)])
def one(phase):
    found=[r for r in group if r['phase']==phase]
    assert len(found)==1,(phase,found)
    return found[0]
arrival=one('owner-arrival');captured=one('owner-captured');ready=one('replies-ready')
assert arrival['victim']==captured['victim']=='0' and arrival['source']==captured['source']=='1'
assert captured['dirty']=='1' and int(captured['tick'])==int(arrival['tick'])+500
acks=[r for r in group if r['phase']=='ack']
assert {(int(r['victim']),int(r['source'])) for r in acks}==(set() if pair else {(4224,3),(4224,5)})
assert int(ready['tick'])>=max([int(captured['tick']),*[int(r['tick']) for r in acks]])+500
granted=one('destroy-authorized')
handoffs=[r for r in group if r['phase']=='dirty-handoff']
assert {int(r['victim']) for r in handoffs}==({0} if pair else {0,4224})
assert int(granted['tick'])>=max(int(r['tick']) for r in handoffs)
probe=[r for r in peer if r['phase']=='older-read-complete'];assert len(probe)==1
# The old read response/release and a later replan may share one edge. Exact
# sub-event order is not encoded across these two CSVs; Native/peer assertions
# additionally require completed probe data before accepting the grant.
assert int(probe[0]['tick'])<=int(starts[0]['tick'])
rejections=[r for r in group if r['phase']=='preflight-rejected']
assert len(rejections)==result['preflight_rejects'] and all(int(r['tick'])<int(starts[0]['tick']) for r in rejections)
held=[r for r in peer if r['phase']=='wb-ack-held'];assert len(held)==1
progress=[r for r in peer if r['phase']=='unrelated-read-complete'];assert len(progress)==1
hold_tick=int(held[0]['tick']);hold_address=held[0]['address']
responses=[r for r in peer if r['phase']=='backing-response' and r['address']==hold_address and int(r['tick'])>hold_tick]
assert responses and int(responses[0]['tick'])==hold_tick+80*500
assert hold_tick<int(progress[0]['tick'])<int(responses[0]['tick'])
assert int(granted['tick'])>=int(responses[0]['tick'])
owner_tbe=[r for r in rows('system.mlc.tbe.csv') if r['phase']=='done' and r['transaction']==key[0]
           and int(r['origin_tick'])==int(key[1])-1 and r['source']=='3']
assert [int(r['kind']) for r in owner_tbe]==[6,7]
assert all(r['source_address']=='0' and r['purpose']=='1' for r in owner_tbe)
assert int(owner_tbe[0]['start'])*500>=int(captured['tick'])+500
assert int(owner_tbe[1]['start'])>=int(owner_tbe[0]['done'])
senses=[r for r in rows('system.mlc.tbe.csv') if r['phase']=='done' and r['kind']=='4'
        and r['transaction']==key[0] and int(r['origin_tick'])==int(key[1])-1]
assert not any(r['source_address']=='0' for r in senses),'remote victim illegally used stale local sense'
assert {int(r['source_address']) for r in senses}==(set() if pair else {4224})
for r in rows('system.mlc.commands.csv'):
    if r['transaction']!=key[0] or int(r['origin_tick'])!=int(key[1])-1:continue
    if int(r['operation']) in (2,3,4,5):
        issue=int(r['tick'])-int(r['duration_cycles'])*500
        assert issue>=int(granted['tick']),('destructive command before latest/ACK/handoff',r)
print(json.dumps({'status':'passed','oracle':result,'owner_capture_cycles':1,'held_wb_ack_cycles':80,
 'all_or_none_reject_then_older_victim_read':True,'protected_owner_image_write_read':True,
 'remote_victim_local_sense_skipped':True,'destroy_after_every_dirty_handoff':True,
 'scope':'actual native gate with simulated permission peer; NOT Ruby/SLICC protocol, functional/checkpoint or NoC escape proof'},indent=2))

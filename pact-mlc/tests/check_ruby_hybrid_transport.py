"""Real NoC/native victim handoffs, not a permission-peer mock."""
import argparse
import configparser
import csv
import json
from pathlib import Path
import re
from collections import defaultdict
from trace_config import native_object

parser=argparse.ArgumentParser(description=__doc__)
parser.add_argument('output',type=Path)
parser.add_argument('log',type=Path)
parser.add_argument('--require-shared',action='store_true',
    help='Require the ordinary coherent trainer to form H/S and recall dirty S before H write')
parser.add_argument('--require-two-victims',action='store_true')
parser.add_argument('--require-finite',type=int,default=0,
    help='Require actual finite protocol/link/router buffers of this size, not only a network default')
args=parser.parse_args()
out = args.output
log = args.log.read_text()
assert 'PACT_NATIVE_LLC completed tick=' in log and 'drained after tester stopped issuing' in log
cfg = configparser.ConfigParser(interpolation=None);cfg.read(out/'config.ini')
native = native_object(cfg)
assert cfg[native]['protocol_store'] == cfg[native]['hybrid'] == cfg[native]['predictor'] == 'true'
gate = next(name for name in cfg.sections() if cfg[name].get('type') == 'PactSliccGate')
assert cfg[native]['mem_side'] == gate+'.backing'

def rows(name):
    with (out/name).open() as stream: return list(csv.DictReader(stream))

peer = rows(gate+'.native-victim-peer.csv')
events = rows(native+'.retirement.csv')
backing = rows(native+'.backing.csv')
commands = rows(native+'.commands.csv')
groups = defaultdict(list)
for r in events: groups[(r['transaction'], r['token'])].append(r)
peer_groups = defaultdict(list)
for r in peer: peer_groups[(r['slot'],r['token'])].append(r)
command_groups = defaultdict(list)
for r in commands: command_groups[(r['transaction'],str(int(r['origin_tick'])+1))].append(r)
granted = 0;max_victims=0;owners=owner_clean=acks=dirty=clean=0
for (slot, token), history in groups.items():
    begin = [r for r in history if r['phase'] == 'begin']
    if not begin: continue
    granted += 1;max_victims=max(max_victims,len(begin))
    assert 1 <= len(begin) <= 2
    protocol = peer_groups[(slot,token)]
    grant = [r for r in protocol if r['phase'] == 'preflight-granted']
    destroyed = [r for r in history if r['phase'] == 'destroy-authorized']
    assert len(grant) == len(destroyed) == 1
    addresses = {r['victim'] for r in begin}
    for address in addresses:
        p = [r for r in protocol if r['address'] == address]
        sent = [r for r in p if r['phase'] in ('dirty-data-enqueued','clean-notify-enqueued')]
        done = [r for r in p if r['phase'] == 'directory-ack']
        removed = [r for r in p if r['phase'] == 'tag-removed']
        assert len(sent) == len(done) == len(removed) == 1
        assert int(done[0]['tick']) > int(sent[0]['tick'])
        assert int(destroyed[0]['tick']) >= int(done[0]['tick'])
        assert int(removed[0]['tick']) >= int(destroyed[0]['tick'])+500
        phase = 'dirty-handoff' if sent[0]['phase'] == 'dirty-data-enqueued' else 'clean-notification'
        handoff = [r for r in history if r['phase'] == phase and r['victim'] == address]
        assert len(handoff) == 1 and handoff[0]['tick'] == done[0]['tick']
        if phase == 'dirty-handoff': dirty += 1
        else: clean += 1
        captured = [r for r in history if r['phase'] == 'owner-captured' and r['victim'] == address]
        incoming = [r for r in p if r['phase'] == 'owner-data']
        assert len(captured) == len(incoming)
        if incoming:
            owners += 1
            assert int(captured[0]['tick']) == int(incoming[0]['tick'])+500
        clean_ack=[r for r in p if r['phase']=='owner-clean-ack']
        native_clean=[r for r in history if r['phase']=='owner-clean-ack' and r['victim']==address]
        assert {(r['tick'],r['source']) for r in clean_ack}=={(r['tick'],r['source']) for r in native_clean}
        assert not (incoming and clean_ack)
        owner_clean+=len(clean_ack)
        a = [r for r in p if r['phase'] == 'sharer-ack']
        native_a = [r for r in history if r['phase'] == 'ack' and r['victim'] == address]
        assert {(r['tick'],r['source']) for r in a} == {(r['tick'],r['source']) for r in native_a}
        acks += len(a)
    for r in command_groups[(slot,token)]:
        if int(r['operation']) in (2,3,4,5):
            assert int(r['tick'])-int(r['duration_cycles'])*500 >= int(destroyed[0]['tick'])
assert granted > 0, 'hybrid run never exercised native physical-victim transport'
assert not [r for r in backing if r['fill'] == '1'], 'native silently fetched behind Ruby'
assert sum(r.get('control')=='1' for r in backing) == clean
assert sum(r.get('control')=='0' and r['fill']=='0' for r in backing) == dirty
coverage={}
if args.require_finite:
    buffers=[name for name in cfg.sections() if cfg[name].get('type') in ('MessageBuffer','SwitchPortBuffer')]
    assert buffers and cfg['system.ruby.network']['type']=='SimpleNetwork'
    assert int(cfg['system.ruby.network']['buffer_size'])==args.require_finite
    for name in buffers:
        expected=32 if name.endswith('.nativeCommands') else args.require_finite
        assert int(cfg[name]['buffer_size'])==expected,('unbounded /wrong-size actual buffer',name,cfg[name]['buffer_size'])
    assert 'PACT_FINITE_BUFFERS count='+str(len(buffers))+' capacity='+str(args.require_finite) in log
    sequencers=[name for name in cfg.sections() if cfg[name].get('type')=='RubySequencer']
    assert sequencers and all(int(cfg[name]['max_outstanding_requests'])==args.require_finite for name in sequencers)
    coverage.update(finite_protocol_and_router_buffers=len(buffers),ordinary_buffer_capacity=args.require_finite)
if cfg['system.cpu']['type']=='PactCoherentTrainer':
    match=re.search(r'PACT_COHERENT_TRAINER_RESULT (\{[^\n]+\})',log)
    assert match,'missing actual CPU/Ruby byte oracle result'
    oracle=json.loads(match.group(1));assert oracle['status']=='passed'
    cpu=rows('system.cpu.cpu-training.csv')
    replies=[r for r in cpu if r['phase']=='response']
    assert len(replies)==oracle['completed']>0
    assert {int(r['job']) for r in replies}==set(range(oracle['completed']))
    reads=sum(r['write']=='0' for r in replies)
    coverage.update(cpu_operations=oracle['completed'],cpu_oracle_checks=oracle['checks'],
                    cpu_read_replies=reads,cpu_byte_comparisons=64*reads)
else:
    assert not args.require_shared,'shared-path coverage requires the ordinary coherent trainer'
    coverage['ruby_check_threshold']=int(cfg['system.cpu']['checks_to_complete'])
if args.require_shared or args.require_two_victims:
    stats={m.group(1):int(m.group(2)) for m in re.finditer(
        r'^'+re.escape(native)+r'\.(sharing|strictExits)\s+(\d+)\s',
        (out/'stats.txt').read_text(),re.MULTILINE)}
    assert stats.get('sharing',0)>0,('no real H/S path',stats)
    hard=[r for r in commands if r['address']=='0' and r['operation']=='2']
    soft=[r for r in commands if r['address']=='4352' and r['operation']=='3']
    assert hard and soft,'missing actual H(A) or S(B) program'
    first=hard[0];share=soft[0]
    assert all(first[k]==share[k] for k in ('bank','set','tile')),'H/S did not share a physical tile'
    assert int(first['tick'])<int(share['tick'])
    coverage.update(real_shared_tile=True,**stats)
if args.require_shared:
    assert stats.get('strictExits',0)>0,('no H-update sibling exit',stats)
    exits=[r for r in events if r['phase']=='begin' and r['target']=='0' and r['victim']=='4352']
    assert exits,'H update never retired its independent S owner'
    e=exits[0];history=groups[(e['transaction'],e['token'])]
    actual=peer_groups[(e['transaction'],e['token'])]
    data=[r for r in actual if r['phase']=='owner-data' and r['address']=='4352']
    assert len(data)==1 and data[0]['source']=='0','expected real dirty B owner, not local shadow'
    destroy=next(r for r in history if r['phase']=='destroy-authorized')
    updates=[r for r in command_groups[(e['transaction'],e['token'])]
             if r['address']=='0' and r['operation']=='2']
    assert updates and all(int(r['tick'])-int(r['duration_cycles'])*500>=int(destroy['tick']) for r in updates)
    coverage['dirty_s_owner_recalled_before_h_write']=True
if args.require_two_victims:
    assert max_victims==2,'no actual coherent two-victim retirement'
    assert cfg['system.cpu']['type']=='PactCoherentTrainer' and cfg['system.cpu']['two_victims']=='true'
    double=[(key,history) for key,history in groups.items()
            if {(r['target'],r['victim']) for r in history if r['phase']=='begin'}==
                {('16384','0'),('16384','4352')}]
    assert len(double)==1,'missing expected ordinary-traffic two-owner replacement'
    key,history=double[0];actual=peer_groups[key]
    replies={r['address']:r['source'] for r in actual if r['phase']=='owner-data'}
    assert replies=={'0':'1','4352':'0'},('latest H/S not recalled from distinct real owners',replies)
    assert {r['victim'] for r in history if r['phase']=='owner-captured'}=={'0','4352'}
    assert {r['victim'] for r in history if r['phase']=='owner-image-read'}=={'0','4352'}
    assert {r['victim'] for r in history if r['phase']=='dirty-handoff'}=={'0','4352'}
    destroy=next(r for r in history if r['phase']=='destroy-authorized')
    programs=[r for r in command_groups[key] if r['address']=='16384' and r['operation']=='2']
    assert programs and all(int(r['tick'])-int(r['duration_cycles'])*500>=int(destroy['tick']) for r in programs)
    coverage.update(two_distinct_dirty_owners_recalled=True,two_images_protected_and_tbe_read=True,
                    two_directory_acks_before_replacement_program=True)
# Stable payload must be absent even when extra logical tags are enabled.
root=Path(__file__).resolve().parents[1]
entry=(root/'gem5/build/PACT_RUBY_X86/mem/ruby/protocol/PACT_MLC_NATIVE/L2Cache_Entry.hh').read_text()
assert 'm_DataBlk' not in entry
print(json.dumps({'status':'passed',**coverage,
    'physical_retirements':granted,'max_victims':max_victims,'owner_data_replies':owners,
    'exclusive_clean_acks':owner_clean,
    'sharer_acks':acks,'dirty_directory_handoffs':dirty,'clean_directory_notifications':clean,
    'no_native_backing_reads':True,'no_resident_l2_data_block':True,
    'scope':'actual coherent victim transport; shared/two-owner claims require their explicit coverage fields; finite-buffer execution is not formal deadlock freedom, full RTL or SPEC proof'},indent=2))

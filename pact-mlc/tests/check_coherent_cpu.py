"""Actual CPU, independent guest bytes, real hierarchy and native causality."""
import argparse
from collections import Counter,defaultdict
import configparser
import csv
import json
from pathlib import Path
import re
from cpu_golden import golden,shared_golden

def size_bytes(value):
    match=re.fullmatch(r'(\d+)(B|KiB|MiB)',str(value))
    if not match:raise ValueError('Unsupported diagnostic size: '+str(value))
    return int(match[1])*{'B':1,'KiB':1024,'MiB':1024**2}[match[2]]

p=argparse.ArgumentParser(description=__doc__)
p.add_argument('output',type=Path)
p.add_argument('log',type=Path)
p.add_argument('--require-hs',action='store_true',help='Require genuine committed H/S and protocol-safe sibling exit')
a=p.parse_args();out=a.output
result=json.loads((out/'coherent-cpu-result.json').read_text())
assert result['status']=='passed' and result['exit_code']==0
shared=result.get('workload','single')=='shared';cores=2 if shared else 1
expected=shared_golden() if shared else golden()
assert result['cpu']=='X86TimingSimpleCPU' and result['cores']==cores and result['l1'] and result['ruby']
assert (out/'program.out').read_text()==expected,'guest bytes do not match independent Python golden'
assert not (out/'program.err').read_text(),'unexpected guest stderr'
log=a.log.read_text()
match=re.search(r'PACT_COHERENT_CPU_RESULT (\{[^\n]+\})',log)
assert match and json.loads(match.group(1))==result,'exit result/log mismatch'
cfg=configparser.ConfigParser(interpolation=None);cfg.read(out/'config.ini')
cpu=result['cpu_name'];seq=result['sequencer']
cpus=result.get('cpu_names',[cpu]);sequencers=result.get('sequencers',[seq])
assert len(cpus)==len(sequencers)==cores and len(set(cpus))==len(set(sequencers))==cores
# X86TimingSimpleCPU is a Python specialization of this C++ SimObject type.
assert sum(cfg[s].get('type')=='X86ISA' for s in cfg.sections())==cores
assert not any(cfg[s].get('type') in ('RubyTester','PactCoherentTrainer') for s in cfg.sections())
for cpu_name,seq_name in zip(cpus,sequencers):
    assert cfg[cpu_name]['type']=='BaseTimingSimpleCPU'
    assert cfg[cpu_name]['icache_port'].startswith(seq_name+'.in_ports[')
    assert cfg[cpu_name]['dcache_port'].startswith(seq_name+'.in_ports[')
    assert cfg[seq_name]['type']=='RubySequencer'
    assert cfg[seq_name]['using_ruby_tester']==cfg[seq_name]['no_retry_on_stall']=='false'
if shared:assert cfg[cpus[0]]['workload']==cfg[cpus[1]]['workload'],'not one shared process for clone'
assert cfg['system']['system_port'].startswith('system.sys_port_proxy.in_ports[')
assert not any(cfg[s].get('type')=='NoncoherentXBar' for s in cfg.sections())
native_policy=result['policy']!='reference'
protocol='PACT_MLC_NATIVE' if native_policy else 'MESI_Two_Level'
controllers={role:[s for s in cfg.sections() if cfg[s].get('type')==protocol+'_'+role+'_Controller']
    for role in ('L1Cache','L2Cache','Directory')}
assert len(controllers['L1Cache'])==cores and len(controllers['L2Cache'])==len(controllers['Directory'])==1,controllers
l2=controllers['L2Cache'][0]
assert {cfg[l1]['sequencer'] for l1 in controllers['L1Cache']}==set(sequencers)
for l1 in controllers['L1Cache']:
    for cache,size,assoc in [('L1Dcache',result['l1d_size'],result['l1d_assoc']),
                             ('L1Icache',result['l1i_size'],result['l1i_assoc'])]:
        section=cfg[l1][cache]
        assert int(cfg[section]['size'])==size_bytes(size)
        assert int(cfg[section]['assoc'])==assoc
tag_cache=cfg[l2]['L2cache']
assert int(cfg[tag_cache]['size'])==64*result['l2_logical_tags']
assert int(cfg[tag_cache]['assoc'])==result['native_ways']+result['extra_tags']
stats={}
for line in (out/'stats.txt').read_text().splitlines():
    fields=line.split()
    if len(fields)>1:
        try:stats[fields[0]]=float(fields[1])
        except ValueError:pass
assert stats['simInsts']>10000 and stats[cpu+'.numCycles']>0
for cpu_name in cpus:assert stats[cpu_name+'.commitStats0.numInsts']>1000
assert stats['simTicks']==result['end_tick']
summary={'status':'passed','policy':result['policy'],'cores':cores,'output':expected.strip(),
    'per_cpu_instructions':[stats[c+'.commitStats0.numInsts'] for c in cpus],
    'sim_instructions':stats['simInsts'],'cpu_cycles':stats[cpu+'.numCycles'],
    'end_tick':result['end_tick'],'physical_llc_bytes':result['physical_llc_bytes'],
    'l2_logical_tags':result['l2_logical_tags'],'actual_private_l1_and_ruby':True}
finite=result['finite_buffers']
if finite:
    assert cfg['system.ruby.network']['type']=='SimpleNetwork'
    assert int(cfg['system.ruby.network']['buffer_size'])==finite
    buffers=[s for s in cfg.sections() if cfg[s].get('type') in ('MessageBuffer','SwitchPortBuffer')]
    for s in buffers:assert int(cfg[s]['buffer_size'])==(32 if s.endswith('.nativeCommands') else finite),(s,cfg[s]['buffer_size'])
    assert all(int(cfg[s]['max_outstanding_requests'])==finite for s in sequencers)
    summary['finite_message_buffers']=len(buffers)
if native_policy:
    native=result['native_cache'];gate=cfg[l2]['mlc_gate'];endpoint=cfg[gate]['store']
    assert cfg[gate]['bind_functional_at_init']=='true'
    assert cfg[native]['type']=='PactMlcCache' and cfg[native]['protocol_store']=='true'
    assert cfg[native]['mem_side']==gate+'.backing'
    assert cfg[endpoint]['port']==native+'.cpu_side'
    for name,want in [('banks',result['native_banks']),('sets_per_bank',result['native_sets']),
        ('ways',result['native_ways']),('extra_tags',result['extra_tags'])]:
        assert int(cfg[native][name])==want
    assert cfg[native]['hybrid']==cfg[native]['predictor']==('true' if result['policy']=='hybrid' else 'false')
    assert cfg[native]['delta']==('true' if result['delta'] else 'false')
    assert cfg['system.ruby.network']['number_of_virtual_networks']=='4'
    escape_input=cfg[l2]['nativeReplies']
    assert cfg[escape_input]['in_port'].startswith('system.ruby.network.out_port[')
    for l1 in controllers['L1Cache']:
        assert cfg[cfg[l1]['nativeEscapeFromL1']]['out_port'].startswith('system.ruby.network.in_port[')
    directory=controllers['Directory'][0]
    assert cfg[cfg[directory]['nativeEscapeFromDir']]['out_port'].startswith('system.ruby.network.in_port[')
    root=Path(__file__).resolve().parents[1]
    generated=root/'gem5/build/PACT_RUBY_X86/mem/ruby/protocol/PACT_MLC_NATIVE/L2Cache_Entry.hh'
    assert 'm_DataBlk' not in generated.read_text(),'resident logical LLC data shadow'
    def rows(path):
        with (out/path).open() as f:return list(csv.DictReader(f))
    gates=rows(gate+'.gate.csv');stores=rows(endpoint+'.store.csv')
    assert sum(r['phase']=='bind' for r in gates)==sum(r['phase']=='bind-queues' for r in gates)==1
    key=lambda r:(r['address'],r['token'])
    submitted={};consumed={};groups=defaultdict(list);gate_groups=defaultdict(list);live=set();peak=0
    for r in stores:groups[key(r)].append(r)
    for r in gates:
        gate_groups[key(r)].append(r)
        if r['phase']=='submit':
            assert key(r) not in submitted;submitted[key(r)]=r;live.add(key(r));peak=max(peak,len(live))
        if r['phase']=='consume':
            assert key(r) in live;live.remove(key(r));consumed[key(r)]=r
    assert submitted and not live and submitted.keys()==consumed.keys() and peak<=8
    kinds=Counter(r['kind'] for r in submitted.values())
    assert kinds['0']>0 and kinds['1']>0,'need demand LLC hit AND real write/readback, not only install'
    phases={'0':['submit','issue-read','done-read','ready','retire'],
            '1':['submit','issue-write','done-write','issue-read','done-read','ready','retire'],
            '2':['submit-release','issue-release','done-release','ready','retire']}
    for k,r in submitted.items():
        history=groups[k];assert [x['phase'] for x in history]==phases[r['kind']],(r,history)
        ready=next(x for x in history if x['phase']=='ready')
        assert int(consumed[k]['tick'])>=int(ready['tick'])
        assert history[-1]['tick']==consumed[k]['tick']
        if r['kind']=='2':
            assert any(x['phase']=='release-authorized' for x in gate_groups[k])
            assert any(x['phase']=='release-native-ack' for x in gate_groups[k])
    requests=rows(native+'.requests.csv');commands=rows(native+'.commands.csv');backing=rows(native+'.backing.csv')
    assert not any(r['action']=='read-miss' for r in requests),'native bypass behind protocol'
    assert not any(r['fill']=='1' for r in backing),'native fetched backing memory behind Ruby'
    for name in ('reads','writes','hardReads','hardWrites','softWrites'):
        assert stats[native+'.'+name]>0,(name,'path not executed')
    assert stats[native+'.backingReads']==0 and stats[native+'.invalidWrites']==0
    if not result['delta']:assert stats[native+'.deltaSuccess']==stats[native+'.deltaFail']==0
    if result['policy']=='pair':
        for name in ('predictorQueries','predictorTraining','predictorSweeps','sharing','deltaSuccess','deltaFail'):
            assert stats[native+'.'+name]==0,name
    seen_banks={int(r['bank']) for r in commands}
    assert seen_banks==set(range(result['native_banks'])),('physical bank mapping not exercised',seen_banks)
    retirement=rows(native+'.retirement.csv');peer=rows(gate+'.native-victim-peer.csv')
    escaped=[r for r in peer if r['phase']=='escape-arrival']
    required_returns=sum(r['phase'] in ('directory-ack','owner-data','owner-clean-ack','sharer-ack') for r in peer)
    assert len(escaped)==required_returns,'native completion bypassed its actual escape virtual network'
    summary.update(native_escape_returns=len(escaped),virtual_networks=4)
    if shared:
        source_counts=Counter(r['source'] for r in peer if r['phase']=='owner-data')
        summary['private_data_by_cpu']=dict(source_counts)
        if result['policy']=='hybrid':assert source_counts['0']>0 and source_counts['1']>0,'did not recall newest data from BOTH actual CPUs'
        clone=list(csv.DictReader((out/'system.workload.clone-initialization.csv').open()))
        assert len(clone)==2 and clone[0]['phase']=='begin' and clone[1]['phase']=='end'
        assert clone[0]['tick']==clone[1]['tick'] and clone[0]['floor']==clone[1]['floor']
        floor=int(clone[0]['floor']);ceiling=int(clone[1]['ceiling']);assert floor<ceiling
        fresh=[r for r in rows(gate+'.coherent-functional.csv') if r['phase']=='fresh-clone-init']
        assert fresh and all(r['tick']==clone[0]['tick'] and floor<=int(r['address'])<=ceiling-64 for r in fresh)
        summary.update(fresh_clone_init_lines=len(fresh),fresh_clone_floor=floor,fresh_clone_ceiling=ceiling)
    retiring=defaultdict(list);peers=defaultdict(list)
    command_groups=defaultdict(list)
    for r in retirement:retiring[(r['transaction'],r['token'])].append(r)
    for r in peer:peers[(r['slot'],r['token'])].append(r)
    for r in commands:command_groups[(r['transaction'],str(int(r['origin_tick'])+1))].append(r)
    victim_count=0
    for k,history in retiring.items():
        begins=[r for r in history if r['phase']=='begin']
        if not begins:continue
        destroy=[r for r in history if r['phase']=='destroy-authorized'];assert len(destroy)==1
        for v in begins:
            same=[r for r in peers[k] if r['address']==v['victim']]
            sent=[r for r in same if r['phase'] in ('dirty-data-enqueued','clean-notify-enqueued')]
            ack=[r for r in same if r['phase']=='directory-ack'];removed=[r for r in same if r['phase']=='tag-removed']
            assert len(sent)==len(ack)==len(removed)==1
            assert int(sent[0]['tick'])<int(ack[0]['tick'])<=int(destroy[0]['tick'])
            assert int(removed[0]['tick'])>=int(destroy[0]['tick'])+500
            captured=[r for r in history if r['victim']==v['victim'] and r['phase']=='owner-captured']
            received=[r for r in same if r['phase']=='owner-data']
            assert len(captured)==len(received)
            for x,y in zip(captured,received):assert int(x['tick'])==int(y['tick'])+500
            hints=[r for r in history if r['victim']==v['victim'] and r['phase']=='private-write-training']
            expected_hints=[r for r in captured if r['dirty']=='1'] if result['policy']=='hybrid' else []
            assert len(hints)==len(expected_hints),'missing or fabricated private dirty-owner prediction feedback'
            for hint,capture in zip(hints,expected_hints):
                assert all(hint[field]==capture[field] for field in ('tick','source','dirty'))
            victim_count+=1
        for r in command_groups[k]:
            if int(r['operation']) in (2,3,4,5):
                assert int(r['tick'])-500*int(r['duration_cycles'])>=int(destroy[0]['tick']),\
                    ('physical destruction before actual directory responsibility',r,destroy)
    summary.update(native_demand_reads=kinds['0'],native_write_readbacks=kinds['1'],
        directory_driven_releases=kinds['2'],native_retired_victims=victim_count,
        private_owner_data=sum(r['phase']=='owner-data' for r in peer),
        no_resident_llc_data_shadow=True,peak_gate_transactions=peak,
        sharing=stats[native+'.sharing'],strict_exits=stats[native+'.strictExits'],
        delta_success=stats[native+'.deltaSuccess'],native_partial_merges=stats[native+'.partialMerges'],
        actual_physical_banks=sorted(seen_banks))
    if a.require_hs:
        assert shared and result['policy']=='hybrid'
        previous={};shared_modes=[];drop_exits=[]
        for r in commands:
            tile_key=(r['bank'],r['set'],r['tile'])
            before=previous.get(tile_key)
            if r['operation']=='5' and r['mode']=='4':
                assert r['main_valid']==r['side_valid']=='1' and r['main_owner']!=r['side_owner']
                if before and before['mode']=='2':
                    assert before['main_owner']==r['main_owner'] and before['side_valid']=='0'
                    shared_modes.append(r)
            if r['operation']=='4' and before and before['mode']=='4':
                assert r['mode']=='2' and r['main_owner']==before['main_owner'] and r['side_valid']=='0'
                drop_exits.append((r,before))
            previous[tile_key]=r
        assert shared_modes and drop_exits,'no actual H→HS commit / HS→H STRICT drop evidence'
        matched=0;soft_only=0
        for drop,before in drop_exits:
            k=(drop['transaction'],str(int(drop['origin_tick'])+1))
            history=retiring[k];victim=before['side_owner']
            assert any(r['phase']=='begin' and r['target']==before['main_owner'] and r['victim']==victim for r in history)
            destroy=next(r for r in history if r['phase']=='destroy-authorized')
            assert int(drop['tick'])-500*int(drop['duration_cycles'])>=int(destroy['tick'])
            hard=[r for r in command_groups[k] if r['operation']=='2' and r['address']==before['main_owner']]
            soft=[r for r in command_groups[k] if r['operation']=='3' and r['address']==before['main_owner']]
            assert hard or soft,'drop did not lead to an actual target program'
            assert all(int(r['tick'])-500*int(r['duration_cycles'])>=int(drop['tick']) for r in hard+soft)
            commits=[r for r in command_groups[k] if r['operation']=='5' and r['address']==before['main_owner']]
            assert len(commits)==1
            if hard:
                assert commits[0]['mode'] in ('1','2')
                matched+=1
            else:
                assert commits[0]['mode']=='3' and commits[0]['side_valid']=='0'
                soft_only+=1
        assert matched>0,'no actual STRICT sibling exit followed by H programming'
        assert stats[native+'.sharing']>0 and stats[native+'.strictExits']>0
        summary.update(actual_hs_commits=len(shared_modes),actual_strict_hs_drops=matched,
            actual_hs_to_soft_only_drops=soft_only,
            hs_examples=[{k:r[k] for k in ('tick','bank','set','tile','main_owner','side_owner')} for r in shared_modes[:4]])
else:
    assert result['native_cache'] is None and result['extra_tags']==0
    assert not any(cfg[s].get('type')=='PactMlcCache' for s in cfg.sections())
summary['scope']='actual x86 single/clone shared CPU/L1/Ruby execution, independent bytes and native causality; not SPEC benefit or full RTL transport'
print(json.dumps(summary,indent=2))

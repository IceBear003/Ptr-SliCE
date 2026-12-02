"""Existing ordinary CPU restore probe; one actual shared native LLC bank."""
from pathlib import Path
import argparse,hashlib,json,sys
import m5
from m5.defines import buildEnv
from m5.objects import *
ROOT=Path(__file__).resolve().parents[1]
sys.path.insert(0,str(ROOT/'gem5/configs'))
from common import Options
from ruby import Ruby
from native_factory import install,bind
buildEnv['PROTOCOL']='MESI_Three_Level'
p=argparse.ArgumentParser();Options.addNoISAOptions(p);Ruby.define_options(p)
p.add_argument('--fixture',type=Path,required=True)
p.add_argument('--retention',choices=['e','r'],required=True)
p.add_argument('--restore-dirty-only',action='store_true')
p.set_defaults(protocol='MESI_Three_Level',num_cpus=2,num_l2caches=1,num_dirs=1,num_clusters=1,
    mem_size='1MiB',mem_type='SimpleMemory',sys_clock='3GHz',ruby_clock='3GHz',
    l0i_size='256B',l0i_assoc=2,l0d_size='128B',l0d_assoc=1,l1d_size='256B',l1d_assoc=2,enable_prefetch=False)
a=p.parse_args();a.cpu_type='TimingSimpleCPU';assert a.num_cpus==2 and a.num_l2caches==a.num_dirs==1
if a.restore_dirty_only and a.retention != 'r':
    p.error('--restore-dirty-only requires --retention r')
fixture=json.loads(a.fixture.read_text());assert fixture['status']=='prepared' and len(fixture['jobs'])==33
bindings=[];install(a,bindings,sets=4,ways=4,extra=4,restore=a.retention=='r')
tester=PactCoherentTrainer(restore_probe=True)
s=System(cpu=tester,mem_ranges=[AddrRange(a.mem_size)],cache_line_size=64,mem_mode='timing')
s.voltage_domain=VoltageDomain(voltage=a.sys_voltage);s.clk_domain=SrcClockDomain(clock=a.sys_clock,voltage_domain=s.voltage_domain)
Ruby.create_system(a,False,s,cpus=[tester]*2)
for memory in s.mem_ctrls:memory.latency='30ns'
s.ruby.clk_domain=SrcClockDomain(clock=a.ruby_clock,voltage_domain=s.voltage_domain)
s.ruby.network.buffer_size=4;s.ruby.randomization=False
for obj in s.descendants():
    kind=type(obj).__name__
    if kind.endswith('L0Cache_Controller'):obj.mandatory_queue_latency=4;obj.number_of_TBEs=8
    if kind.endswith('L1Cache_Controller'):obj.l1_request_latency=9;obj.l1_response_latency=9;obj.number_of_TBEs=8
    if kind.endswith('L2Cache_Controller'):
        obj.l2_response_latency=40;obj.number_of_TBEs=8
        obj.L2cache.replacement_policy=PactGroupedLRU(sets=4,ways=8,reference_oracle=True)
    if isinstance(obj,MessageBuffer):obj.buffer_size=32 if any(obj is c.nativeCommands for _,c in bindings) else 4
for gate,ctrl in bindings:
    gate.serialize_native_sets=True;gate.admission_victim_head_escape=True
    gate.cache.implicit32=True
    gate.cache.restore_dirty_only=a.restore_dirty_only
    gate.cache.read_soft=6;gate.cache.read_hard=12;gate.cache.write_hard=30;gate.cache.write_soft=12
for port in s.ruby._cpu_ports:
    port.max_outstanding_requests=16;port.no_retry_on_stall=False;port.using_ruby_tester=False;tester.ports=port.in_ports
root=Root(full_system=False,system=s);m5.ticks.setGlobalFrequency('1ps');m5.instantiate();bind(s,bindings)
tester.bindFunctionalGate(bindings[0][0].getCCObject())
out=Path(m5.options.outdir);events=[]
def simulate(label,expected,ticks=2000000000):
    e=m5.simulate(ticks);row=dict(phase=label,tick=m5.curTick(),cause=e.getCause(),code=e.getCode());events.append(row)
    print('RESTORE_EVENT '+json.dumps(row),flush=True);assert row['cause']==expected and row['code']==0,row
simulate('CPU-work-complete','PACT coherent training oracle passed');work_end=m5.curTick()
simulate('fixed-settle','simulate() limit reached',2500000);m5.drain();settle_end=m5.curTick()
m5.stats.dump();(out/'work-stats.txt').write_bytes((out/'stats.txt').read_bytes())
start=m5.curTick();bindings[0][0].cache.startFlush();simulate('paid-flush','PACT timed cache flush complete');m5.drain()
flush_end=m5.curTick();assert tester.verifyFlushedMemory()==12
actual={}
for row in fixture['final_lines']:
    data=bindings[0][0].maintenanceMemoryHex(row['address']);assert data==row['hex'],(row['address'],data,row['hex']);actual[str(row['address'])]=data
(out/'verified-ram.json').write_text(json.dumps(actual,indent=2,sort_keys=True)+'\n');m5.stats.dump()
result=dict(status='passed',kind='directed_two_core_R_E_coverage',retention=a.retention,restore_dirty_only=a.restore_dirty_only,
    cores=2,LLC_banks=1,sets_per_bank=4,ways=4,extra_tags=4,physical_payload_B=1024,logical_tag_capacity_B=2048,
    CPU_jobs=33,CPU_reads=27,CPU_writes=6,final_RAM_lines=12,CPU_work_end_tick=work_end,
    fixed_settle_ticks=2500000,settle_end_tick=settle_end,flush_start_tick=start,flush_end_tick=flush_end,
    events=events,fixture_sha256=hashlib.sha256(a.fixture.read_bytes()).hexdigest(),SOTA_claim=False,
    scope='Existing C++ ordinary CPU requests; actual latest dirty/clean sibling recall,optional native R and paid RAW fallback. Explicit fixed settle and final native flush included. Small geometry correctness/path coverage,not application or SOTA.')
(out/'result.json').write_text(json.dumps(result,indent=2)+'\n');print('RESTORE_RESULT '+json.dumps(result),flush=True)

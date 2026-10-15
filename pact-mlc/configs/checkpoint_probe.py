"""Save/continue or restore the SAME timing workload, with independent data."""
import argparse
import json
import csv
from pathlib import Path
import m5
from m5.objects import *
p=argparse.ArgumentParser()
p.add_argument('--checkpoint',required=True)
p.add_argument('--restore',action='store_true')
p.add_argument('--checkpoint-at',type=int,default=12)
p.add_argument('--sources',type=int,default=1)
p.add_argument('--operations',type=int,default=2000)
p.add_argument('--inflight',action='store_true')
p.add_argument('--memory-latency',default='30ns')
p.add_argument('--rmw-cycles',type=int,default=1)
a=p.parse_args()
s=System();s.clk_domain=SrcClockDomain(clock='2GHz',voltage_domain=VoltageDomain())
s.mem_mode='timing';s.mem_ranges=[AddrRange(f'{max(16,a.sources)}MiB')];s.cache_line_size=64
s.memory=SimpleMemory(range=s.mem_ranges[0],latency=a.memory_latency)
s.front=NoncoherentXBar(width=32,frontend_latency=1,forward_latency=1,response_latency=1)
s.mlc=PactMlcCache(banks=8,sets_per_bank=4,ways=16,extra_tags=4,rmw_cycles=a.rmw_cycles)
s.testers=[PactTester(operations=a.operations,base_addr=i*1024*1024,seed=20261013+i,
    directed=not a.inflight,checkpoint_fixture=not a.inflight,
    checkpoint_at=0 if a.inflight else a.checkpoint_at) for i in range(a.sources)]
for t in s.testers:t.port=s.front.cpu_side_ports
s.system_port=s.front.cpu_side_ports;s.mlc.cpu_side=s.front.mem_side_ports;s.mlc.mem_side=s.memory.port
root=Root(full_system=False,system=s)
m5.instantiate(a.checkpoint if a.restore else None)
before=m5.curTick()
if not a.restore:
    event=m5.simulate(10000 if a.inflight else 100000000)
    if not a.inflight and event.getCause()!='PactTester checkpoint barrier':
        raise RuntimeError('Checkpoint barrier not reached: '+event.getCause())
    before=m5.curTick()
    m5.checkpoint(a.checkpoint)
    positions={}
    for suffix in ('commands','requests','backing','predictor','pipeline','tbe'):
        files=list(Path(m5.options.outdir).glob('*.'+suffix+'.csv'))
        if len(files)!=1:raise RuntimeError('Missing checkpoint trace')
        with files[0].open() as stream:positions[suffix]=sum(1 for _ in csv.DictReader(stream))
    Path(a.checkpoint,'checkpoint-positions.json').write_text(json.dumps(positions,indent=2)+'\n')
    if a.inflight and m5.curTick()<=before:
        raise RuntimeError('In-flight checkpoint falsely drained without waiting')
checkpoint_tick=m5.curTick()
checked=sum(t.verifyCheckpointData() for t in s.testers)
if not checked:raise RuntimeError('No independent saved data to verify')
# ROI counter reset must clear BOTH gem5 Scalars and manager/predictor metrics.
m5.stats.reset()
for _ in range(a.sources):
    event=m5.simulate(100000000000)
    if event.getCause()!='PactTester oracle passed':raise RuntimeError('Checkpoint continuation failed: '+event.getCause())
result={'status':'passed','restore':a.restore,'sources':a.sources,'operations':a.operations*a.sources,
        'before_drain_tick':before,'checkpoint_tick':checkpoint_tick,'end_tick':m5.curTick(),
        'verified_saved_lines':checked}
Path(m5.options.outdir,'checkpoint-result.json').write_text(json.dumps(result,indent=2)+'\n')
print('PACT_CHECKPOINT '+json.dumps(result))

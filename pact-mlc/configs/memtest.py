import argparse
import m5
from m5.objects import *

p=argparse.ArgumentParser()
p.add_argument('--loads',type=int,default=10000)
p.add_argument('--pair-only',action='store_true')
p.add_argument('--no-delta',action='store_true')
p.add_argument('--sets',type=int,default=4)
p.add_argument('--writes',type=int,default=50)
a=p.parse_args()
system=System()
system.clk_domain=SrcClockDomain(clock='2GHz',voltage_domain=VoltageDomain())
system.mem_mode='timing'
system.mem_ranges=[AddrRange('16MiB')]
system.cache_line_size=64
system.memory=SimpleMemory(range=system.mem_ranges[0],latency='30ns',bandwidth='12.8GiB/s')
system.mlc=PactMlcCache(banks=8,sets_per_bank=a.sets,ways=16,extra_tags=4,
    hybrid=not a.pair_only,delta=not a.no_delta)
system.tester=MemTest(size=65536,max_loads=a.loads,percent_reads=100-a.writes,
    percent_functional=0,percent_uncacheable=0,percent_atomic=0,progress_interval=1000)
system.front=NoncoherentXBar(width=32,frontend_latency=1,forward_latency=1,response_latency=1)
system.tester.port=system.front.cpu_side_ports
system.mlc.cpu_side=system.front.mem_side_ports
system.mlc.mem_side=system.memory.port
system.system_port=system.front.cpu_side_ports
root=Root(full_system=False,system=system)
m5.instantiate()
event=m5.simulate(100000000000)
print(f'PACT_EXIT tick={m5.curTick()} cause={event.getCause()}')
if 'maximum number of loads' not in event.getCause():
    raise RuntimeError('MemTest did not complete its validation workload')

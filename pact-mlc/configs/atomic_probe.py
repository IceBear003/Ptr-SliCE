"""Single-packet RMW semantics, two contending sources and response backpressure."""
import argparse
import m5
from m5.objects import *

p=argparse.ArgumentParser()
p.add_argument('--pair-only',action='store_true')
p.add_argument('--no-delta',action='store_true')
p.add_argument('--memory-latency',default='30ns')
p.add_argument('--direct',action='store_true',help='Multiplex both streams directly onto cache; no front response queue')
p.add_argument('--rmw-cycles',type=int,default=1)
a=p.parse_args()
s=System()
s.clk_domain=SrcClockDomain(clock='2GHz',voltage_domain=VoltageDomain())
s.mem_mode='timing';s.mem_ranges=[AddrRange('1MiB')];s.cache_line_size=64
s.memory=SimpleMemory(range=s.mem_ranges[0],latency=a.memory_latency)
s.mlc=PactMlcCache(banks=1,sets_per_bank=1,ways=2,extra_tags=1,
                    hybrid=not a.pair_only,delta=not a.pair_only and not a.no_delta,rmw_cycles=a.rmw_cycles)
s.tester=PactAtomicTester(single_port=a.direct)
if a.direct:
    s.tester.port0=s.mlc.cpu_side
    s.back=NoncoherentXBar(width=32,frontend_latency=1,forward_latency=1,response_latency=1)
    s.system_port=s.back.cpu_side_ports;s.mlc.mem_side=s.back.cpu_side_ports
    s.back.mem_side_ports=s.memory.port
else:
    s.front=NoncoherentXBar(width=32,frontend_latency=1,forward_latency=1,response_latency=1)
    s.tester.port0=s.front.cpu_side_ports;s.tester.port1=s.front.cpu_side_ports
    s.system_port=s.front.cpu_side_ports;s.mlc.cpu_side=s.front.mem_side_ports
    s.mlc.mem_side=s.memory.port
root=Root(full_system=False,system=s)
m5.instantiate()
event=m5.simulate(100000000)
if event.getCause()!='PactAtomicTester passed':
    raise RuntimeError('Atomic probe incomplete: '+event.getCause())
m5.stats.dump()
print('PACT_ATOMIC_PROBE tick='+str(m5.curTick())+' passed')

"""Bounded same-edge backing responses for per-bank RMW contention, not DRAM."""
import argparse
import m5
from m5.objects import *

p=argparse.ArgumentParser()
p.add_argument('--rmw-cycles',type=int,default=1)
a=p.parse_args()
s=System()
s.clk_domain=SrcClockDomain(clock='2GHz',voltage_domain=VoltageDomain())
s.mem_mode='timing';s.mem_ranges=[AddrRange('1MiB')];s.cache_line_size=64
# System registration endpoint; all actual test misses go to tester.memory.
s.system_memory=SimpleMemory(range=s.mem_ranges[0]);s.system_port=s.system_memory.port
s.mlc=PactMlcCache(banks=2,sets_per_bank=8,ways=2,extra_tags=1,
    hybrid=False,delta=False,predictor=False,rmw_cycles=a.rmw_cycles)
s.tester=PactAtomicTester(burst_probe=True,single_port=True)
s.tester.port0=s.mlc.cpu_side;s.mlc.mem_side=s.tester.memory
root=Root(full_system=False,system=s)
m5.instantiate()
event=m5.simulate(100000000)
if event.getCause()!='Pact RMW burst passed':
    raise RuntimeError('RMW burst did not complete: '+event.getCause())
m5.stats.dump()
print('PACT_RMW_BURST completed tick='+str(m5.curTick()))

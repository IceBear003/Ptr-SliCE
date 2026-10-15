"""Real encoded-store victim gate with simulated owner/permission transport."""
import argparse
import m5
from m5.objects import *

p=argparse.ArgumentParser()
p.add_argument('--pair-only',action='store_true')
p.add_argument('--owner-first',action='store_true')
p.add_argument('--fault-bit',type=int,default=-1)
p.add_argument('--negative',default='')
a=p.parse_args()
s=System()
s.clk_domain=SrcClockDomain(clock='2GHz',voltage_domain=VoltageDomain())
s.mem_mode='timing';s.mem_ranges=[AddrRange('1MiB')];s.cache_line_size=64
s.system_memory=SimpleMemory(range=s.mem_ranges[0]);s.system_port=s.system_memory.port
s.mlc=PactMlcCache(banks=1,sets_per_bank=1,ways=2 if a.pair_only else 4,
    extra_tags=1,hybrid=not a.pair_only,delta=True,predictor=not a.pair_only)
s.tester=PactRetirementTester(cache=s.mlc,pair_only=a.pair_only,owner_first=a.owner_first,
    fault_bit=a.fault_bit,negative=a.negative)
s.tester.port=s.mlc.cpu_side;s.mlc.mem_side=s.tester.memory
root=Root(full_system=False,system=s)
m5.ticks.setGlobalFrequency('1ps')
m5.instantiate()
event=m5.simulate(500*100000)
if event.getCause()!='PACT native retirement oracle passed':
    raise RuntimeError('Native retirement probe did not complete: '+event.getCause())
m5.stats.dump()
print('PACT_RETIREMENT completed tick='+str(m5.curTick()))

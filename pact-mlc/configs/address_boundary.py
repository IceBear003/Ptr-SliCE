"""Exercise the highest supported PA bit and reject truncation above PA48."""
import argparse
import m5
from m5.objects import *
p=argparse.ArgumentParser();p.add_argument('--bit',type=int,choices=[47,48],required=True);a=p.parse_args()
base=1<<a.bit
s=System();s.clk_domain=SrcClockDomain(clock='2GHz',voltage_domain=VoltageDomain())
s.mem_mode='timing';s.cache_line_size=64;s.mem_ranges=[AddrRange(start=base,size='1MiB')]
s.memory=SimpleMemory(range=s.mem_ranges[0],latency='30ns')
s.front=NoncoherentXBar(width=32,frontend_latency=1,forward_latency=1,response_latency=1)
s.mlc=PactMlcCache(banks=2,sets_per_bank=8,ways=2,extra_tags=1)
s.tester=PactTester(base_addr=base,operations=64,directed=False)
s.tester.port=s.front.cpu_side_ports;s.system_port=s.front.cpu_side_ports
s.mlc.cpu_side=s.front.mem_side_ports;s.mlc.mem_side=s.memory.port
root=Root(full_system=False,system=s);m5.instantiate()
event=m5.simulate(100000000)
if event.getCause()!='PactTester oracle passed':raise RuntimeError(event.getCause())
m5.stats.dump();print('PACT_ADDRESS_BOUNDARY passed bit='+str(a.bit))

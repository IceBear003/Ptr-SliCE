"""Ruby DataBlock API -> real native MLC; NOT yet a coherent LLC controller."""
import argparse
import m5
from m5.objects import *
p=argparse.ArgumentParser();p.add_argument('--pair-only',action='store_true')
p.add_argument('--memory-latency',default='30ns');p.add_argument('--negative',default='')
p.add_argument('--max-cycles',type=int,default=1_000_000)
a=p.parse_args()
if a.max_cycles<=0:p.error('--max-cycles must be positive')
system=System();system.mem_mode='timing';system.mem_ranges=[AddrRange('1MiB')]
system.voltage_domain=VoltageDomain();system.clk_domain=SrcClockDomain(clock='2GHz',voltage_domain=system.voltage_domain)
system.front=NoncoherentXBar(width=32,frontend_latency=1,forward_latency=1,response_latency=1)
system.back=NoncoherentXBar(width=32,frontend_latency=1,forward_latency=1,response_latency=1)
system.mlc=PactMlcCache(banks=2,sets_per_bank=2,ways=2,extra_tags=1,hybrid=not a.pair_only)
system.memory=SimpleMemory(range=system.mem_ranges[0],latency=a.memory_latency)
system.data=PactRubyData(slots=8)
system.data.port=system.front.cpu_side_ports;system.front.mem_side_ports=system.mlc.cpu_side
system.mlc.mem_side=system.back.cpu_side_ports;system.back.mem_side_ports=system.memory.port
system.system_port=system.back.cpu_side_ports
system.tester=PactRubyDataTester(endpoint=system.data,negative=a.negative)
root=Root(full_system=False,system=system)
# Explicit resolution and a finite watchdog: a missing asynchronous Consumer
# completion must fail this fixture, not leave an unbounded simulator running.
m5.ticks.setGlobalFrequency('1ps');m5.instantiate()
event=m5.simulate(500*a.max_cycles)
if a.negative:raise RuntimeError('Expected negative interface operation did not fail')
if event.getCause()!='PACT Ruby data interface oracle passed':raise RuntimeError(event.getCause())

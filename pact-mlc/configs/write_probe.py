"""Actual gem5 directed packet-byte-enable and no-read-on-full-miss probe."""
import argparse
import m5
from m5.objects import *

p = argparse.ArgumentParser()
p.add_argument('--hybrid', action='store_true')
p.add_argument('--memory-latency', default='30ns')
a = p.parse_args()
s = System()
s.clk_domain = SrcClockDomain(clock='2GHz', voltage_domain=VoltageDomain())
s.mem_mode = 'timing'
s.mem_ranges = [AddrRange('1MiB')]
s.cache_line_size = 64
s.memory = SimpleMemory(range=s.mem_ranges[0], latency=a.memory_latency)
s.front = NoncoherentXBar(width=32, frontend_latency=1, forward_latency=1, response_latency=1)
s.mlc = PactMlcCache(banks=1, sets_per_bank=2, ways=8, extra_tags=4,
                    hybrid=a.hybrid, delta=a.hybrid)
s.tester = PactTester(write_probe=True)
s.tester.port = s.front.cpu_side_ports
s.system_port = s.front.cpu_side_ports
s.mlc.cpu_side = s.front.mem_side_ports
s.mlc.mem_side = s.memory.port
root = Root(full_system=False, system=s)
m5.instantiate()
event = m5.simulate(100000000)
if event.getCause() != 'PactTester write-probe passed':
    raise RuntimeError('Directed write probe incomplete: ' + event.getCause())
print(f'PACT_WRITE_PROBE tick={m5.curTick()} operations=46 hybrid={a.hybrid} passed')

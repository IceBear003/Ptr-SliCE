"""Directory release with a real independent WB port, NOT Ruby coherence."""
import argparse
import m5
from m5.objects import *

p = argparse.ArgumentParser()
p.add_argument('--pair-only', action='store_true')
p.add_argument('--release-side', action='store_true')
p.add_argument('--negative', default='')
a = p.parse_args()
s = System()
s.clk_domain = SrcClockDomain(clock='2GHz', voltage_domain=VoltageDomain())
s.mem_mode = 'timing'
s.mem_ranges = [AddrRange('1MiB')]
s.cache_line_size = 64
s.system_memory = SimpleMemory(range=s.mem_ranges[0])
s.system_port = s.system_memory.port
s.mlc = PactMlcCache(banks=1, sets_per_bank=1, ways=2 if a.pair_only else 4,
    extra_tags=1, hybrid=not a.pair_only, delta=True, predictor=not a.pair_only)
s.tester = PactReleaseTester(cache=s.mlc, pair_only=a.pair_only,
    release_side=a.release_side, negative=a.negative)
s.bus = NoncoherentXBar(width=64, frontend_latency=1, forward_latency=1, response_latency=1)
s.tester.port = s.mlc.cpu_side
s.mlc.mem_side = s.bus.cpu_side_ports
s.tester.handoff = s.bus.cpu_side_ports
s.bus.mem_side_ports = s.tester.memory
root = Root(full_system=False, system=s)
m5.ticks.setGlobalFrequency('1ps')
m5.instantiate()
event = m5.simulate(500 * 100000)
if event.getCause() != 'PACT native release oracle passed':
    raise RuntimeError('Native release probe did not complete: ' + event.getCause())
m5.stats.dump()
print('PACT_RELEASE completed tick=' + str(m5.curTick()))

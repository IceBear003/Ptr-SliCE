import argparse
import m5
from m5.objects import *
p=argparse.ArgumentParser()
p.add_argument('--operations',type=int,default=20000)
p.add_argument('--pair-only',action='store_true')
p.add_argument('--no-delta',action='store_true')
p.add_argument('--ideal-predictor',action='store_true',help='Functional-policy ablation; not a hardware timing result')
p.add_argument('--no-predictor',action='store_true',help='Disable prediction queries, training and sampling, not just port timing')
p.add_argument('--sources',type=int,default=1)
p.add_argument('--same-bank',action='store_true')
p.add_argument('--tbes',type=int,default=8)
p.add_argument('--reserved-tbes',type=int,default=2)
p.add_argument('--exits',type=int,default=4)
p.add_argument('--memory-latency',default='30ns')
p.add_argument('--sample-fault',choices=['none','single','double'],default='none')
a=p.parse_args()
s=System()
s.clk_domain=SrcClockDomain(clock='2GHz',voltage_domain=VoltageDomain())
s.mem_mode='timing';s.mem_ranges=[AddrRange(f'{max(16,a.sources)}MiB')];s.cache_line_size=64
s.memory=SimpleMemory(range=s.mem_ranges[0],latency=a.memory_latency)
s.front=NoncoherentXBar(width=32,frontend_latency=1,forward_latency=1,response_latency=1)
s.mlc=PactMlcCache(banks=8,sets_per_bank=4,ways=16,extra_tags=4,
    hybrid=not a.pair_only,delta=not a.no_delta,predictor=not a.no_predictor,
    predictor_timing=not a.ideal_predictor,tbes_per_bank=a.tbes,
    reserved_tbes=a.reserved_tbes,exit_buffers_per_bank=a.exits,
    sample_fault_bits=[] if a.sample_fault=='none' else [0] if a.sample_fault=='single' else [0,1])
s.testers=[PactTester(operations=a.operations,base_addr=i*1024*1024,seed=20261013+i,
                     directed=a.sources==1,address_stride=8 if a.same_bank else 1)
           for i in range(a.sources)]
for tester in s.testers:tester.port=s.front.cpu_side_ports
s.system_port=s.front.cpu_side_ports
s.mlc.cpu_side=s.front.mem_side_ports;s.mlc.mem_side=s.memory.port
root=Root(full_system=False,system=s)
m5.instantiate()
for completed in range(a.sources):
    event=m5.simulate(100000000000)
    if event.getCause()!='PactTester oracle passed':raise RuntimeError('Oracle workload incomplete')
print(f'PACT_ORACLE tick={m5.curTick()} sources={a.sources} operations={a.operations*a.sources} passed')

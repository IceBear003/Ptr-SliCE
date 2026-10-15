"""Actual x86 TimingSimpleCPU through the same independently written cache.

This single-core port/data test intentionally has no L1/Ruby/coherence. Its
timing and IPC are not representative of a real LLC hierarchy or SPEC.
"""
import argparse
import json
from pathlib import Path
import m5
from m5.objects import *

p=argparse.ArgumentParser()
p.add_argument('--binary',required=True)
p.add_argument('--pair-only',action='store_true')
p.add_argument('--no-delta',action='store_true')
p.add_argument('--memory-latency',default='30ns')
a=p.parse_args()
binary=Path(a.binary).resolve()
if not binary.is_file():raise RuntimeError('Build benchmarks/cpu_probe.c first')
s=System();s.clk_domain=SrcClockDomain(clock='2GHz',voltage_domain=VoltageDomain())
s.mem_mode='timing';s.mem_ranges=[AddrRange('64MiB')];s.cache_line_size=64
s.front=NoncoherentXBar(width=32,frontend_latency=1,forward_latency=1,response_latency=1)
s.mlc=PactMlcCache(banks=8,sets_per_bank=2,ways=2,extra_tags=1,
    hybrid=not a.pair_only,delta=not a.no_delta)
s.memory=SimpleMemory(range=s.mem_ranges[0],latency=a.memory_latency)
s.mlc.cpu_side=s.front.mem_side_ports;s.mlc.mem_side=s.memory.port
s.system_port=s.front.cpu_side_ports
s.cpu=X86TimingSimpleCPU()
s.cpu.icache_port=s.front.cpu_side_ports;s.cpu.dcache_port=s.front.cpu_side_ports
s.cpu.createInterruptController()
s.cpu.interrupts[0].pio=s.front.mem_side_ports
s.cpu.interrupts[0].int_requestor=s.front.cpu_side_ports
s.cpu.interrupts[0].int_responder=s.front.mem_side_ports
s.cpu.mmu.itb.walker.port=s.front.cpu_side_ports
s.cpu.mmu.dtb.walker.port=s.front.cpu_side_ports
s.workload=SEWorkload.init_compatible(str(binary))
s.workload.remote_gdb_port=0
process=Process(cmd=[str(binary)],output=str(Path(m5.options.outdir).resolve()/'program.out'),
                errout=str(Path(m5.options.outdir).resolve()/'program.err'))
s.cpu.workload=process;s.cpu.createThreads()
root=Root(full_system=False,system=s)
m5.instantiate()
event=m5.simulate(100000000000)
cause=event.getCause();code=event.getCode()
if cause!='exiting with last active thread context' or code!=0:
    raise RuntimeError(f'Guest did not exit successfully: {cause}; code={code}')
# Finish any accepted cache/port work before final state/statistics inspection.
m5.drain();m5.stats.dump()
result={'status':'passed','cpu':'X86TimingSimpleCPU','cores':1,'ruby':False,
    'l1':False,'cache_payload_bytes':2048,'working_set_bytes':8192,
    'pair_only':a.pair_only,'delta':not a.no_delta,'memory_latency':a.memory_latency,
    'exit_cause':cause,'exit_code':code,'end_tick':m5.curTick()}
Path(m5.options.outdir,'cpu-result.json').write_text(json.dumps(result,indent=2)+'\n')
print('PACT_CPU_RESULT '+json.dumps(result))

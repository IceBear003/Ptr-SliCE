"""Project-owned SE workload through real L1/Ruby/encoded LLC, not SPEC.

Uses the pinned official factory and our native protocol adapter. The SRAM
reference uses the official MESI data path, with the SAME L1 and physical LLC
payload capacity (not the native extra logical tags).
"""
import argparse
import json
from pathlib import Path
import sys
import m5
from m5.objects import *

ROOT=Path(__file__).resolve().parents[1]
sys.path.insert(0,str(ROOT/'gem5/configs'))
from common import Options
from ruby import Ruby, MESI_Two_Level as factory

p=argparse.ArgumentParser()
Options.addNoISAOptions(p)
Ruby.define_options(p)
p.add_argument('--binary',required=True)
p.add_argument('--workload',choices=['single','shared'],default='single')
p.add_argument('--policy',choices=['hybrid','pair','reference'],default='hybrid')
p.add_argument('--no-delta',action='store_true')
p.add_argument('--native-sets',type=int,default=16)
p.add_argument('--native-banks',type=int,default=1)
p.add_argument('--native-ways',type=int,default=4)
p.add_argument('--native-extra-tags',type=int,default=1)
p.add_argument('--memory-latency',default='30ns')
p.add_argument('--finite-buffers',type=int,default=0)
p.add_argument('--diagnostic-late-binding',action='store_true',
    help='Negative test: deliberately omit pre-ELF binding; must fail closed before any timing work')
p.add_argument('--diagnostic-no-clone-authority',action='store_true',
    help='Negative shared test: use official workload without fresh-page authorization')
p.set_defaults(num_cpus=1,num_l2caches=1,num_dirs=1,cacheline_size=64,
    mem_type='SimpleMemory',mem_size='64MiB',sys_clock='2GHz',ruby_clock='2GHz',
    l1d_size='1KiB',l1i_size='1KiB',l1d_assoc=2,l1i_assoc=2)
a=p.parse_args()
binary=Path(a.binary).resolve()
if not binary.is_file():p.error('Build the project-owned benchmarks/cpu_probe.c ELF first')
if a.num_cpus!=(2 if a.workload=='shared' else 1) or a.num_l2caches!=1 or a.num_dirs!=1 or a.cacheline_size!=64:
    p.error('Single/shared workload requires 1/2 CPUs, one L2/directory and 64B lines')
if a.access_backing_store:p.error('Do not add an authoritative shadow memory')
if a.native_sets<1 or a.native_sets&(a.native_sets-1) or not 1<=a.native_ways<=16:
    p.error('Power-of-two sets and 1..16 physical ways required')
if a.native_banks<1 or a.native_banks>8 or a.native_banks&(a.native_banks-1):
    p.error('1/2/4/8 physical banks required')
if not 0<=a.native_extra_tags<=a.native_ways:p.error('Extra tags must fit physical ways')
if a.finite_buffers and (a.finite_buffers<2 or a.network!='simple'):
    p.error('Finite fixture requires SimpleNetwork and at least two message slots')
hybrid=a.policy=='hybrid'
extra=a.native_extra_tags if hybrid else 0
a.l2_size=str(a.native_banks*a.native_sets*(a.native_ways+extra)*64)+'B'
a.l2_assoc=a.native_ways+extra
bindings=[]
if a.policy!='reference':
    factory.MESI_Two_Level_L1Cache_Controller=PACT_MLC_NATIVE_L1Cache_Controller
    factory.MESI_Two_Level_DMA_Controller=PACT_MLC_NATIVE_DMA_Controller
    original_directories=Ruby.create_directories
    def directories(options,*positional):
        options.protocol='PACT_MLC_NATIVE'
        return original_directories(options,*positional)
    factory.create_directories=directories
    def native_l2(**kwargs):
        native=PactMlcCache(banks=a.native_banks,sets_per_bank=a.native_sets,ways=a.native_ways,
            extra_tags=extra,hybrid=hybrid,delta=hybrid and not a.no_delta,
            predictor=hybrid,protocol_store=True)
        endpoint=PactRubyData(slots=8)
        gate=PactSliccGate(cache=native,store=endpoint,slots=8,cores=a.num_cpus,
            bind_functional_at_init=not a.diagnostic_late_binding,ranges=[AddrRange(a.mem_size)])
        controller=PACT_MLC_NATIVE_L2Cache_Controller(mlc_gate=gate,number_of_TBEs=8,
            nativeCommands=MessageBuffer(ordered=True,buffer_size=32),**kwargs)
        bindings.append((gate,controller));endpoint.port=native.cpu_side;native.mem_side=gate.backing
        return controller
    factory.MESI_Two_Level_L2Cache_Controller=native_l2
    from native_escape import install
    install(factory,bindings)

s=System(cpu=[X86TimingSimpleCPU(cpu_id=i) for i in range(a.num_cpus)],
    mem_ranges=[AddrRange(a.mem_size)],cache_line_size=64)
s.voltage_domain=VoltageDomain(voltage=a.sys_voltage)
s.clk_domain=SrcClockDomain(clock=a.sys_clock,voltage_domain=s.voltage_domain)
s.mem_mode='timing'
s.workload=PactX86SEWorkload() if a.workload=='shared' and not a.diagnostic_no_clone_authority else SEWorkload.init_compatible(str(binary))
s.workload.remote_gdb_port=0
process=Process(cmd=[str(binary)],output=str(Path(m5.options.outdir).resolve()/'program.out'),
    errout=str(Path(m5.options.outdir).resolve()/'program.err'))
for cpu in s.cpu:cpu.workload=process;cpu.createThreads()
Ruby.create_system(a,False,s,cpus=s.cpu)
s.ruby.clk_domain=SrcClockDomain(clock=a.ruby_clock,voltage_domain=s.voltage_domain)
s.ruby.randomization=False
peers=[]
if bindings:
    peers=[obj for obj in s.ruby.descendants() if isinstance(obj,
        (PACT_MLC_NATIVE_L1Cache_Controller,PACT_MLC_NATIVE_Directory_Controller))]
    assert len(peers)==a.num_cpus+1
    for peer in peers:peer.mlc_gate=bindings[0][0]
for mem in s.mem_ctrls:
    if isinstance(mem,SimpleMemory):mem.latency=a.memory_latency
if a.finite_buffers:
    s.ruby.network.buffer_size=a.finite_buffers
    native_commands=[controller.nativeCommands for _,controller in bindings]
    for obj in s.descendants():
        if isinstance(obj,MessageBuffer) and not any(obj is command for command in native_commands):
            obj.buffer_size=a.finite_buffers
for cpu,seq in zip(s.cpu,s.ruby._cpu_ports):
    if a.finite_buffers:seq.max_outstanding_requests=a.finite_buffers
    seq.no_retry_on_stall=False;seq.using_ruby_tester=False
    cpu.createInterruptController();seq.connectCpuPorts(cpu)
root=Root(full_system=False,system=s)
m5.ticks.setGlobalFrequency('1ps')
m5.instantiate()
for gate,controller in bindings:
    # Controller/functional peers were bound during init, BEFORE ELF loading.
    # Timing queue construction has no recursive controller Param dependency.
    gate.bindQueues(controller.L1RequestToL2Cache.getCCObject(),
        controller.responseToL2Cache.getCCObject(),controller.unblockToL2Cache.getCCObject())
    gate.bindTransport(controller.nativeCommands.getCCObject(),
        controller.L1RequestFromL2Cache.getCCObject(),controller.responseFromL2Cache.getCCObject(),
        controller.nativeReplies.getCCObject())
event=m5.simulate(min(a.abs_max_tick,100000000000))
cause=event.getCause();code=event.getCode()
if cause!='exiting with last active thread context' or code!=0:
    raise RuntimeError('Actual coherent CPU failed: '+cause+' code='+str(code))
m5.drain();m5.stats.dump()
result={'status':'passed','cpu':'X86TimingSimpleCPU','cores':a.num_cpus,'l1':True,'ruby':True,
    'workload':a.workload,'cpu_names':[cpu.path() for cpu in s.cpu],
    'sequencers':[seq.path() for seq in s.ruby._cpu_ports],
    'policy':a.policy,'delta':hybrid and not a.no_delta,'finite_buffers':a.finite_buffers,
    'native_banks':a.native_banks,'native_sets':a.native_sets,'native_ways':a.native_ways,
    'extra_tags':extra,'physical_llc_bytes':a.native_banks*a.native_sets*a.native_ways*64,
    'l2_logical_tags':a.native_banks*a.native_sets*(a.native_ways+extra),
    'l1d_size':a.l1d_size,'l1i_size':a.l1i_size,'l1d_assoc':a.l1d_assoc,'l1i_assoc':a.l1i_assoc,
    'cpu_name':s.cpu[0].path(),'sequencer':s.ruby._cpu_ports[0].path(),'mem_type':a.mem_type,
    'memory_latency':a.memory_latency if a.mem_type=='SimpleMemory' else None,'end_tick':m5.curTick(),
    'exit_cause':cause,'exit_code':code,'native_cache':bindings[0][0].cache.path() if bindings else None,
    'scope':'actual x86 SE single/clone shared program through private L1/Ruby; not SPEC performance'}
Path(m5.options.outdir,'coherent-cpu-result.json').write_text(json.dumps(result,indent=2)+'\n')
print('PACT_COHERENT_CPU_RESULT '+json.dumps(result))

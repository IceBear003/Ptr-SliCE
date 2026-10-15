"""Actual SLICC encoded LLC: Pair/Hybrid and single/two-owner retirement.

Uses pinned official L1/directory/network, never the student's sources.
Finite protocol/router-buffer fixtures do not prove formal deadlock freedom.
Bound functional/checkpoint handling and full RTL message transport remain open.
"""
import argparse
import json
from pathlib import Path
import sys
import m5
from m5.objects import *

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT/'gem5/configs'))
from common import Options
from ruby import Ruby, MESI_Two_Level as factory

p = argparse.ArgumentParser()
Options.addNoISAOptions(p)
Ruby.define_options(p)
p.add_argument('--maxloads', type=int, default=1000)
p.add_argument('--tester-deadlock-cycles', type=int, default=100000)
p.add_argument('--native-sets', type=int, default=4)
p.add_argument('--native-ways', type=int, default=2)
p.add_argument('--hybrid', action='store_true')
p.add_argument('--no-delta', action='store_true')
p.add_argument('--native-extra-tags', type=int, default=1)
p.add_argument('--coherent-training', action='store_true')
p.add_argument('--coherent-two-victims', action='store_true')
p.add_argument('--coherent-functional',action='store_true')
p.add_argument('--coherent-checkpoint',help='Actual warm protocol snapshot path; save then continue')
p.add_argument('--restore-coherent',action='store_true')
p.add_argument('--audit-restored-checkpoint',help='Diagnostic exact snapshot immediately after restore')
p.add_argument('--functional-without-drain',action='store_true',help='Diagnostic: required rejection of live debug access')
p.add_argument('--finite-buffers',type=int,default=0,
    help='Bound every MessageBuffer including links/routers; zero keeps the reference default')
p.set_defaults(sys_clock='2GHz', ruby_clock='2GHz', num_l2caches=1)
a = p.parse_args()
if a.coherent_two_victims:
    a.coherent_training=True
if a.coherent_functional:
    a.coherent_training=True
if a.coherent_checkpoint:
    a.coherent_training=True;Ruby.RubySystem=PactCheckpointRubySystem
if a.restore_coherent and not a.coherent_checkpoint:p.error('--restore-coherent needs --coherent-checkpoint')
if a.coherent_checkpoint and (a.coherent_functional or a.coherent_two_victims):p.error('Checkpoint fixture is a separate workload')
if a.functional_without_drain and not a.coherent_functional:
    p.error('--functional-without-drain requires --coherent-functional')
if a.coherent_training:
    a.num_cpus=2;a.hybrid=True;a.native_sets=4;a.native_ways=4;a.native_extra_tags=1
    if a.coherent_two_victims:a.native_extra_tags=2
if a.num_l2caches != 1:
    raise ValueError('Initial native LLC fixture requires one SLICC L2 bank')
if a.finite_buffers and (a.finite_buffers<2 or a.network!='simple'):
    raise ValueError('Finite fixture uses SimpleNetwork and at least two slots for atomic two-victim admission')
if a.native_sets < 1 or a.native_sets & (a.native_sets-1) or not 1 <= a.native_ways <= 16:
    raise ValueError('Power-of-two sets and 1..16 ways required')
a.l1d_size = a.l1i_size = '256B'
a.l1d_assoc = a.l1i_assoc = 2
extra = a.native_extra_tags if a.hybrid else 0
if not 0 <= extra <= a.native_ways or not 1 <= a.num_cpus <= 8:
    raise ValueError('Extra tags <= physical ways; 1..8 actual L1 peers required')
# CacheMemory holds metadata only; extra logical tags are not extra payload.
a.l2_size = str(a.native_sets*(a.native_ways+extra)*64)+'B'
a.l2_assoc = a.native_ways+extra

factory.MESI_Two_Level_L1Cache_Controller = PACT_MLC_NATIVE_L1Cache_Controller
factory.MESI_Two_Level_DMA_Controller = PACT_MLC_NATIVE_DMA_Controller
original_directories = Ruby.create_directories
def native_directories(options, *positional):
    options.protocol = 'PACT_MLC_NATIVE'
    return original_directories(options, *positional)
factory.create_directories = native_directories
pending_bindings = []

def native_l2(**kwargs):
    native = PactMlcCache(banks=1, sets_per_bank=a.native_sets, ways=a.native_ways,
        extra_tags=extra, hybrid=a.hybrid, delta=a.hybrid and not a.no_delta,
        predictor=a.hybrid, protocol_store=True)
    endpoint = PactRubyData(slots=8)
    gate = PactSliccGate(cache=native, store=endpoint, slots=8, cores=a.num_cpus,
        ranges=[AddrRange(a.mem_size)])
    controller = PACT_MLC_NATIVE_L2Cache_Controller(mlc_gate=gate, number_of_TBEs=8,
        nativeCommands=MessageBuffer(ordered=True,buffer_size=32), **kwargs)
    # Bind after C++ objects exist; a circular controller/gate Param creates
    # both a Python-parent and a recursive C++ construction dependency.
    pending_bindings.append((gate, controller))
    endpoint.port = native.cpu_side
    # Only actual frozen victim data/control may cross this port. The gate
    # transports it through the real Ruby directory and returns its actual ACK.
    native.mem_side = gate.backing
    return controller
factory.MESI_Two_Level_L2Cache_Controller = native_l2
from native_escape import install
install(factory,pending_bindings)

tester = PactCoherentTrainer(two_victims=a.coherent_two_victims,functional_probe=a.coherent_functional,
    checkpoint_probe=bool(a.coherent_checkpoint)) if a.coherent_training else RubyTester(check_flush=False,
    checks_to_complete=a.maxloads,wakeup_frequency=10,deadlock_threshold=a.tester_deadlock_cycles)
s = System(cpu=tester, mem_ranges=[AddrRange(a.mem_size)], cache_line_size=64)
s.voltage_domain = VoltageDomain(voltage=a.sys_voltage)
s.clk_domain = SrcClockDomain(clock=a.sys_clock, voltage_domain=s.voltage_domain)
Ruby.create_system(a, False, s, cpus=[tester]*a.num_cpus)
if a.coherent_checkpoint:
    s.ruby.ranges=s.mem_ranges
    for obj in s.ruby.descendants():
        if isinstance(obj,RubyCache):obj.replacement_policy=PactCheckpointLRU()
functional_peers=[obj for obj in s.ruby.descendants() if isinstance(obj,
    (PACT_MLC_NATIVE_L1Cache_Controller,PACT_MLC_NATIVE_Directory_Controller))]
assert len(functional_peers)==a.num_cpus+1
for peer in functional_peers:peer.mlc_gate=pending_bindings[0][0]
if a.finite_buffers:
    # setup_buffers has already created links/router buffers using copied
    # defaults. Setting network.buffer_size alone would leave those unbounded.
    s.ruby.network.buffer_size=a.finite_buffers
    native_commands=[controller.nativeCommands for _,controller in pending_bindings]
    finite_count=0
    for obj in s.descendants():
        if isinstance(obj,MessageBuffer):
            if not any(obj is command for command in native_commands):obj.buffer_size=a.finite_buffers
            finite_count+=1
    print('PACT_FINITE_BUFFERS count='+str(finite_count)+' capacity='+str(a.finite_buffers)+' nativeCommands=32')
s.ruby.clk_domain = SrcClockDomain(clock=a.ruby_clock, voltage_domain=s.voltage_domain)
s.ruby.randomization = not bool(a.coherent_checkpoint)
if not a.coherent_training:tester.num_cpus = len(s.ruby._cpu_ports)
for port in s.ruby._cpu_ports:
    if a.finite_buffers:
        # Official Sequencer.issueRequest enqueues mandatoryQueue without
        # checking its free slots. Bound admitted outstanding requests too;
        # otherwise RubyTester can overflow that FIFO before the first L1 edge.
        port.max_outstanding_requests=a.finite_buffers
    if a.coherent_training:
        tester.ports=port.in_ports
    elif port.support_data_reqs and port.support_inst_reqs:
        tester.cpuInstDataPort = port.in_ports
    elif port.support_data_reqs:
        tester.cpuDataPort = port.in_ports
    else:
        tester.cpuInstPort = port.in_ports
    port.no_retry_on_stall = not a.coherent_training
    port.using_ruby_tester = not a.coherent_training
root = Root(full_system=False, system=s)
s.mem_mode = 'timing'
m5.ticks.setGlobalFrequency('1ps')
m5.instantiate(a.coherent_checkpoint if a.restore_coherent else None)
for gate, controller in pending_bindings:
    gate.bindController(controller.getCCObject())
    gate.bindQueues(controller.L1RequestToL2Cache.getCCObject(),
        controller.responseToL2Cache.getCCObject(), controller.unblockToL2Cache.getCCObject())
    gate.bindTransport(controller.nativeCommands.getCCObject(),
        controller.L1RequestFromL2Cache.getCCObject(),controller.responseFromL2Cache.getCCObject(),
        controller.nativeReplies.getCCObject())
    for peer in functional_peers:gate.bindFunctionalPeer(peer.getCCObject())
    if a.coherent_training:tester.bindFunctionalGate(gate.getCCObject())
    if a.coherent_checkpoint:
        directory=next(peer for peer in functional_peers if isinstance(peer,PACT_MLC_NATIVE_Directory_Controller))
        s.ruby.bindCheckpoint(gate.getCCObject(),directory.directory.getCCObject())
        for peer in functional_peers:
            if isinstance(peer,PACT_MLC_NATIVE_L1Cache_Controller):
                s.ruby.addCheckpointCache(peer.L1Icache.getCCObject(),False);s.ruby.addCheckpointCache(peer.L1Dcache.getCCObject(),False)
        s.ruby.addCheckpointCache(controller.L2cache.getCCObject(),True);s.ruby.finishCheckpointBinding()
if a.coherent_functional or (a.coherent_checkpoint and not a.restore_coherent):tester.functionalSeed()
print('PACT_NATIVE_LLC: actual SLICC async native data, NO resident L2 Entry.DataBlk; '+
    ('Hybrid binding in development' if a.hybrid else 'Pair binding'))
checkpoint_positions={}
if a.coherent_checkpoint:
    if not a.restore_coherent:
        event=m5.simulate(a.abs_max_tick)
        if event.getCause()!='PACT coherent checkpoint prepared':raise RuntimeError('Warm preparation failed: '+event.getCause())
        m5.simulate(500*5000);m5.drain();m5.checkpoint(a.coherent_checkpoint)
        import csv
        for suffix in ('commands','pipeline','tbe','predictor'):
            file=next(Path(m5.options.outdir).glob('*.'+suffix+'.csv'))
            with file.open() as stream:checkpoint_positions[suffix]=sum(1 for _ in csv.DictReader(stream))
    else:
        m5.drain()
        if a.audit_restored_checkpoint:m5.checkpoint(a.audit_restored_checkpoint)
    verified=tester.verifyCheckpoint();checkpoint_tick=m5.curTick();m5.stats.reset();tester.resumeCheckpoint()
event = m5.simulate(a.abs_max_tick)
if a.coherent_functional:
    if event.getCause()!='PACT functional fixture prepared':raise RuntimeError('Functional preparation did not complete: '+event.getCause())
    m5.simulate(500*5000)
    if not a.functional_without_drain:m5.drain()
    tester.functionalProbe()
    event=m5.simulate(a.abs_max_tick)
expected_exit='PACT coherent training oracle passed' if a.coherent_training else 'Ruby Tester completed'
if event.getCause() != expected_exit:
    raise RuntimeError('Native SLICC LLC did not complete: '+event.getCause())
# RubyTester does not reschedule its issue event after reaching the threshold.
# Let only already-issued work finish, then use real object drain, not an
# assumed quiet interval. This does not add new benchmark requests.
grace = m5.simulate(500*5000)
m5.drain()
m5.stats.dump()
print('PACT_NATIVE_LLC drained after tester stopped issuing; grace='+grace.getCause())
print('PACT_NATIVE_LLC completed tick='+str(m5.curTick()))
if a.coherent_checkpoint:
    result={'status':'passed','restore':a.restore_coherent,'checkpoint_tick':checkpoint_tick,
        'end_tick':m5.curTick(),'verified_saved_lines':verified,'trace_positions':checkpoint_positions,
        'scope':'actual drained warm protocol/native snapshot; deterministic fixture, not transient or arbitrary topology restore'}
    Path(m5.options.outdir,'coherent-checkpoint-result.json').write_text(json.dumps(result,indent=2)+'\n')
    print('PACT_COHERENT_CHECKPOINT_RESULT '+json.dumps(result))

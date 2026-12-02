"""Cold-only common architectural start for matched three-level experiments.

The source stops KVM before the guest's workbegin. A typed cold contract
proves cache/native state empty before saving CPU, RAM and COW disk state.
Receivers restore that exact checkpoint and switch to the same timing CPUs.
Warm cache checkpoints remain unsupported and must fail closed.
"""

from pathlib import Path
import argparse, hashlib, json, sys
import m5
from m5.defines import buildEnv
from m5.objects import *

HERE = Path(__file__).resolve().parents[1]
V = HERE
sys.path.insert(0, str(V / "gem5/configs"))
from common import Options
from common.Benchmarks import SysConfig
from common.FSConfig import makeLinuxX86System
from ruby import Ruby

buildEnv["PROTOCOL"] = "MESI_Three_Level"
from native_factory import install, install_reference, bind

p = argparse.ArgumentParser(description=__doc__)
Options.addNoISAOptions(p)
Ruby.define_options(p)
p.add_argument("--kernel", required=True)
p.add_argument("--disk-image", required=True)
p.add_argument("--mode", choices=["make", "restore"], required=True)
p.add_argument("--checkpoint-dir", required=True)
p.add_argument("--guest-script", required=True)
p.add_argument("--workload-manifest", required=True)
p.add_argument(
    "--design",
    choices=["native4", "stock4", "compactR2", "compactE2", "compactS2"],
    default="native4",
)
p.add_argument("--max-ticks", type=int, default=30_000_000_000_000)
p.add_argument("--trace-flush", action="store_true")
p.add_argument("--trace-core", type=int, choices=range(4))
p.add_argument("--lean-traces", action="store_true")
p.add_argument("--array-read-cycles", type=int)
p.add_argument("--array-write-cycles", type=int)
p.add_argument("--restore-dirty-only", action="store_true")
p.add_argument("--warm-source-negative", action="store_true")
p.add_argument("--grouped-oracle", action="store_true")
p.add_argument("--trace-output", action="store_true")
p.add_argument("--set-admission", action="store_true")
p.add_argument("--victim-head-escape", action="store_true")
p.add_argument("--implicit32", action="store_true")
p.set_defaults(
    protocol="MESI_Three_Level",
    num_cpus=4,
    num_l2caches=4,
    num_dirs=4,
    num_clusters=1,
    mem_size="3GiB",
    mem_type="DDR4_2400_16x4",
    mem_channels=2,
    cacheline_size=64,
    sys_clock="3GHz",
    ruby_clock="3GHz",
    l0i_size="32KiB",
    l0d_size="32KiB",
    l0i_assoc=4,
    l0d_assoc=4,
    l1d_size="256KiB",
    l1d_assoc=8,
    l2_size="1MiB",
    l2_assoc=16,
    enable_prefetch=False,
)
a = p.parse_args()
if a.max_ticks <= 0 or a.max_ticks >= 2**63:
    p.error("--max-ticks must be positive and fit in signed 64 bits")
if a.restore_dirty_only and (a.mode != "restore" or a.design != "compactR2"):
    p.error("--restore-dirty-only requires a compactR2 Timing receiver")
array_overrides = (a.array_read_cycles, a.array_write_cycles)
if any(cycles is not None for cycles in array_overrides):
    if a.mode != "restore" or a.design == "stock4":
        p.error("Array latency overrides require a native Timing receiver")
    if any(cycles is not None and not 0 < cycles < 2**32 for cycles in array_overrides):
        p.error("Array service durations must be positive 32-bit unsigned values")
a.cpu_type = "TimingSimpleCPU"
assert a.num_cpus == a.num_l2caches == a.num_dirs == 4 and a.mem_channels == 2
assert (
    a.mem_size == "3GiB"
    and a.sys_clock == a.ruby_clock == "3GHz"
    and not a.access_backing_store
)
assert a.mode == "restore" or a.design == "native4"
assert not a.warm_source_negative or a.mode == "make"
kernel = Path(a.kernel).resolve()
disk = Path(a.disk_image).resolve()
checkpoint = Path(a.checkpoint_dir).resolve()
assert kernel.is_file() and disk.is_file()
bindings = []
compact = a.design in ("compactR2", "compactE2", "compactS2")
sets = 512 if compact else 1024
extra = 16 if a.design in ("compactR2", "compactE2") else 0
if a.design == "stock4":
    install_reference(a, full_system=True)
else:
    install(
        a,
        bindings,
        sets=sets,
        ways=16,
        extra=extra,
        restore=a.design == "compactR2",
        full_system=True,
    )
s = makeLinuxX86System(
    "atomic_noncaching",
    4,
    SysConfig(disks=[str(disk)], rootdev="/dev/hda", mem=a.mem_size),
    True,
    cmdline="earlyprintk=ttyS0 console=ttyS0 lpj=7999923 root=/dev/hda rootfstype=ext4 rw init=/sbin/init nokaslr mitigations=off",
)
s.workload.object_file = str(kernel)
s.cache_line_size = 64
assert Path(
    a.guest_script
).is_file()  # Delivered in derived disk; no functional readfile
workload_manifest = json.loads(Path(a.workload_manifest).read_text())
assert 1 <= workload_manifest["threads"] <= a.num_cpus
managed_guest = workload_manifest.get("guest_protocol") == "ptrslice-fs-v1"
if managed_guest and a.victim_head_escape and not a.set_admission:
    p.error("--victim-head-escape requires --set-admission")
if a.trace_core is not None and (not managed_guest or a.mode != "restore"):
    p.error("--trace-core requires a managed Timing receiver")
if a.lean_traces and (not managed_guest or a.mode != "restore" or a.design == "stock4"):
    p.error("--lean-traces requires a managed native Timing receiver")
s.voltage_domain = VoltageDomain(voltage=a.sys_voltage)
s.clk_domain = SrcClockDomain(clock=a.sys_clock, voltage_domain=s.voltage_domain)
s.cpu = [X86KvmCPU(cpu_id=i, usePerf=False, clk_domain=s.clk_domain) for i in range(4)]
Ruby.RubySystem = PactColdRubySystem
Ruby.create_system(a, True, s, s.iobus, s._dma_ports, getattr(s, "_bootmem", None))
s.ruby.ranges = list(s.mem_ranges) + (
    [s._bootmem.range] if hasattr(s, "_bootmem") else []
)
s.ruby.expected_cores = 4
s.ruby.expected_banks = 4
s.ruby.clk_domain = SrcClockDomain(clock=a.ruby_clock, voltage_domain=s.voltage_domain)
s.ruby.randomization = False
s.ruby.network.buffer_size = 4
s.iobus.mem_side_ports = s.ruby._io_port.in_ports
if managed_guest:
    # CPU-side data requests only. Exclude I-cache and page-walker traffic.
    # The data port binding is moved to each successor CPU by takeOverFrom.
    s.data_monitors = [
        CommMonitor(
            disable_burst_length_hists=True,
            disable_bandwidth_hists=True,
            disable_itt_dists=True,
            disable_outstanding_hists=True,
            disable_transaction_hists=True,
        )
        for _ in range(4)
    ]
    if a.trace_core is not None:
        monitor = s.data_monitors[a.trace_core]
        monitor.requests = MemTraceProbe(
            manager=monitor,
            probe_name="PktRequest",
            trace_file="data-requests.trc.gz",
            with_pc=True,
        )
        monitor.responses = MemTraceProbe(
            manager=monitor,
            probe_name="PktResponse",
            trace_file="data-responses.trc.gz",
        )
for cpu, seq in zip(s.cpu, s.ruby._cpu_ports):
    cpu.createThreads()
    cpu.createInterruptController()
    if managed_guest:
        monitor = s.data_monitors[int(cpu.cpu_id)]
        cpu._cached_ports = [
            port for port in cpu._cached_ports if port != "dcache_port"
        ]
        cpu.dcache_port = monitor.cpu_side_port
        monitor.mem_side_port = seq.in_ports
    seq.connectCpuPorts(cpu)
    seq.no_retry_on_stall = False
    seq.using_ruby_tester = False
    seq.max_outstanding_requests = 16
for obj in s.ruby.descendants():
    kind = type(obj).__name__
    if kind.endswith("L0Cache_Controller"):
        obj.mandatory_queue_latency = 4
        obj.number_of_TBEs = 8
    if kind.endswith("L1Cache_Controller"):
        obj.l1_request_latency = 9
        obj.l1_response_latency = 9
        obj.number_of_TBEs = 8
        obj.cache.replacement_policy = LRURP()
    if kind.endswith("L2Cache_Controller"):
        obj.l2_response_latency = 40
        obj.number_of_TBEs = 8
        cache = obj.L2cache
        assoc = int(cache.assoc)
        sets_actual = int(cache.size) // (assoc * 64)
        cache.replacement_policy = PactGroupedLRU(
            sets=sets_actual, ways=assoc, reference_oracle=a.grouped_oracle
        )
    if isinstance(obj, MessageBuffer):
        obj.buffer_size = 32 if any(obj is c.nativeCommands for _, c in bindings) else 4
for obj in s.ruby.descendants():
    if isinstance(obj, (MESI_Three_Level_DMA_Controller, PACT_MLC_NATIVE_DMA_Controller)):
        # Each admitted DMA request can have one fragment in mandatoryQueue.
        # The DMA sequencer gates admission by its outstanding window.
        obj.mandatoryQueue.buffer_size = obj.dma_sequencer.max_outstanding_requests
array_cycles = {
    "read_soft": 6 if a.array_read_cycles is None else a.array_read_cycles,
    "read_hard": 12 if a.array_read_cycles is None else a.array_read_cycles,
    "write_hard": 30 if a.array_write_cycles is None else a.array_write_cycles,
    "write_soft": 12 if a.array_write_cycles is None else a.array_write_cycles,
}
for gate, ctrl in bindings:
    gate.serialize_native_sets = a.set_admission
    if a.victim_head_escape:
        gate.admission_victim_head_escape = True
    gate.cache.implicit32 = a.implicit32
    gate.cache.soft_only_compression = a.design == "compactS2"
    gate.cache.restore_dirty_only = a.restore_dirty_only
    for name, cycles in array_cycles.items():
        setattr(gate.cache, name, cycles)
s.switch_cpus = [PactStoppedTimingCPU(cpu_id=i, switched_out=True) for i in range(4)]
s.output_cpus = [PactStoppedTimingCPU(cpu_id=i, switched_out=True) for i in range(4)]
for old_group, new_group in [(s.cpu, s.switch_cpus), (s.switch_cpus, s.output_cpus)]:
    for old, new in zip(old_group, new_group):
        new.workload = old.workload
        new.clk_domain = old.clk_domain
        new.isa = old.isa
        new.createThreads()
for cpu in s.cpu:
    cpu.eventq_index = 0
    for obj in cpu.descendants():
        obj.eventq_index = 0
s.kvm_vm = KvmVM()
s.exit_on_work_items = True
root = Root(full_system=True, system=s, sim_quantum=0)
m5.ticks.setGlobalFrequency("1ps")
out = Path(m5.options.outdir)
if a.lean_traces:
    # Reuse the pinned binary. Its native trace streams open during
    # instantiation, before Python can start or stop simulation.
    for gate, _ in bindings:
        for suffix in ("pipeline", "tbe"):
            (out / f"{gate.cache.path()}.{suffix}.csv").symlink_to("/dev/null")
m5.instantiate(str(checkpoint) if a.mode == "restore" else None)
if bindings:
    bind(s, bindings)
bound = {"controllers": [], "queues": [], "native_gates": []}
for obj in s.ruby.descendants():
    if isinstance(obj, RubyController):
        s.ruby.bindColdController(obj.getCCObject())
        bound["controllers"].append(obj.path())
    if isinstance(obj, MessageBuffer):
        s.ruby.bindColdQueue(obj.getCCObject())
        bound["queues"].append(obj.path())
for gate, ctrl in bindings:
    s.ruby.bindColdGate(gate.getCCObject())
    bound["native_gates"].append(gate.path())
for names in bound.values():
    names.sort()
(out / "cold-binding.json").write_text(json.dumps(bound, indent=2) + "\n")
s.ruby.finishColdBinding()
events = []
deadline = a.max_ticks + (m5.curTick() if managed_guest else 0)


def replacement_state():
    return {
        obj.path(): json.loads(obj.stateSummary())
        for obj in s.ruby.descendants()
        if isinstance(obj, PactGroupedLRU)
    }


def remaining_ticks(phase):
    remaining = deadline - m5.curTick()
    if remaining <= 0:
        raise RuntimeError(
            f"{phase}: simulated tick budget exhausted at {m5.curTick()}"
        )
    return remaining


def simulate(phase, expected, *, bank=None):
    event = m5.simulate(remaining_ticks(phase))
    row = {
        "phase": phase,
        "cause": event.getCause(),
        "code": event.getCode(),
        "tick": m5.curTick(),
    }
    if bank is not None:
        row["bank"] = bank
    events.append(row)
    print("PACT_FS_EVENT " + json.dumps(row), flush=True)
    if row["cause"] != expected or row["code"] != 0:
        raise RuntimeError(f"Expected {expected!r} with code 0, got {row}")
    return row["tick"]


def drain(phase):
    if not managed_guest:
        m5.drain()
        return
    # The pinned gem5 m5.drain() runs without a tick bound and consumes
    # guest exit events. Follow its drain loop with explicit event checks.
    from _m5 import drain as drain_api, event as event_api

    manager = drain_api.DrainManager.instance()
    while not manager.isDrained():
        remaining = remaining_ticks(phase)
        if manager.tryDrain():
            break
        event = event_api.simulate(remaining)
        if event.getCause() != "Finished drain" or event.getCode() != 0:
            raise RuntimeError(
                f"{phase}: unexpected {event.getCause()!r} / {event.getCode()} "
                f"during drain at {m5.curTick()}"
            )


def sha(f):
    with f.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def dump_stats(name, *, latest=False):
    m5.stats.dump()
    raw = (out / "stats.txt").read_bytes()
    if latest:
        offset = raw.rfind(b"---------- Begin Simulation Statistics ----------")
        assert offset >= 0, name
        raw = raw[offset:]
    (out / name).write_bytes(raw)


if a.mode == "make":
    simulate("source-before-roi", "m5_exit instruction encountered")
    if a.warm_source_negative:
        m5.switchCpus(s, list(zip(s.cpu, s.switch_cpus)))
    if a.warm_source_negative:
        simulate("source-workbegin", "workbegin")
        simulate("source-warm-workend", "workend")
    assert not checkpoint.exists(), "Never overwrite a checkpoint identity"
    drain("source-checkpoint")
    m5.checkpoint(str(checkpoint))
    identity = {
        "status": "cold_checkpoint_created_pending_audit",
        "checkpoint_phase": "before-workbegin",
        "source_exit_tick": events[0]["tick"],
        "checkpoint_tick": m5.curTick(),
        "events": events,
        "checkpoint_dir": str(checkpoint),
        "kernel_sha256": sha(kernel),
        "disk_sha256": sha(disk),
        "guest_script_sha256": sha(Path(a.guest_script)),
        "workload_manifest_sha256": sha(Path(a.workload_manifest)),
        "files": {
            str(f.relative_to(checkpoint)): sha(f)
            for f in sorted(checkpoint.rglob("*"))
            if f.is_file()
        },
        "scope": "Common CPU/RAM/COW before workbegin; receivers execute the actual workbegin on timing CPUs. Source drain may advance clock. Full ROI and timing prelude both reported.",
    }
    (out / "checkpoint-identity.json").write_text(json.dumps(identity, indent=2) + "\n")
    print("PACT_COLD_CHECKPOINT " + json.dumps(identity), flush=True)
else:
    restored_tick = m5.curTick()
    m5.switchCpus(s, list(zip(s.cpu, s.switch_cpus)))
    switched_tick = m5.curTick()
    assert switched_tick == restored_tick, "CPU switch advanced the common start"
    assert s.getMemoryMode() == m5.params.allEnums["MemoryMode"]("timing").getValue()
    print(
        "PACT_RESTORED_PRELUDE_START "
        + json.dumps(
            {
                "tick": restored_tick,
                "source": "validated-cold-checkpoint-before-workbegin",
            }
        ),
        flush=True,
    )
    start = simulate("roi-begin", "workbegin")
    dump_stats("prelude-stats.txt", latest=managed_guest)
    lru_begin = replacement_state()
    m5.stats.reset()
    end = simulate("roi-end", "workend")
    lru_end = replacement_state()
    dump_stats("roi-stats.txt", latest=True)
    print(f"PACT_FS_DRAIN_BEGIN {m5.curTick()}", flush=True)
    drain("roi-end")
    drained = m5.curTick()
    print(f"PACT_FS_DRAIN_END {drained}", flush=True)
    if bindings or not managed_guest:
        for cpu in s.switch_cpus:
            print(f"PACT_FS_SWITCH_OUT {cpu.path()} {m5.curTick()}", flush=True)
            cpu.switchOut()
    dump_stats("pre-flush-stats.txt", latest=managed_guest)
    flushes = []
    if bindings and (a.trace_flush or not managed_guest):
        m5.debug.flags["ProtocolTrace"].enable()
    for gate, ctrl in bindings:
        began = m5.curTick()
        gate.cache.startFlush()
        bank = ctrl.version.getValue()
        completed = simulate(
            "native-bank-flush", "PACT timed cache flush complete", bank=bank
        )
        drain(f"bank-{bank}-flush")
        flushes.append(
            {
                "bank": bank,
                "start_tick": began,
                "completion_tick": completed,
                "end_tick": m5.curTick(),
            }
        )
    dump_stats("post-flush-stats.txt", latest=managed_guest)
    flush_end = m5.curTick()
    m5.debug.flags["ProtocolTrace"].disable()
    if a.trace_output:
        m5.debug.flags["ProtocolTrace"].enable()
    if bindings or not managed_guest:
        for old, new in zip(s.switch_cpus, s.output_cpus):
            new.takeOverFrom(old)
    output_tick = simulate(
        "application-output-complete", "m5_exit instruction encountered"
    )
    drain("output-complete")
    dump_stats("full-timing-stats.txt", latest=managed_guest)
    result = {
        "status": "runtime_completed_pending_output_audit",
        "full_system": True,
        "design": a.design,
        "reference": a.design == "stock4",
        "workload_manifest": str(Path(a.workload_manifest).resolve()),
        "guest_script": str(Path(a.guest_script).resolve()),
        "ProtocolTrace_after_flush": a.trace_output,
        "implicit32_enabled": a.implicit32,
        "victim_head_escape_enabled": a.victim_head_escape,
        "grouped_reference_oracle_enabled": a.grouped_oracle,
        "replacement_state_before_ROI": lru_begin,
        "replacement_state_after_ROI": lru_end,
        "cores": 4,
        "clock": "3GHz",
        "ROI_cpu": "PactStoppedTimingCPU",
        "ROI_ticks": end - start,
        "roi_begin_tick": start,
        "roi_end_tick": end,
        "restored_tick": restored_tick,
        "prelude_ticks": start - restored_tick,
        "timing_checkpoint_through_ROI_ticks": end - restored_tick,
        "checkpoint_dir": str(checkpoint),
        "events": (
            events
            if managed_guest
            else [e for e in events if e["phase"] != "native-bank-flush"]
        ),
        "kernel": str(kernel),
        "root_image": str(disk),
        "timing_cpu_paths": [cpu.path() for cpu in s.switch_cpus],
        "physical_llc_bytes": 4 * sets * 16 * 64,
        "LLC_banks": 4,
        "actual_DDR4_channels": len(s.mem_ctrls),
        "flushes": flushes,
        "native_sets_per_bank": sets,
        "native_ways": 16,
        "native_extra_tags": extra,
        "logical_tag_capacity_B": 4 * sets * (16 + extra) * 64,
        "restore_sibling": a.design == "compactR2",
        "soft_only_compression": a.design == "compactS2",
        "restore_dirty_only": a.restore_dirty_only,
        "timing_max_ticks": a.max_ticks,
        "trace_core": a.trace_core,
        "lean_traces": a.lean_traces,
        "native_array_cycles": array_cycles if bindings else None,
        "drain_ticks": drained - end,
        "output_ticks": output_tick - flush_end,
        "checkpoint_through_output_ticks": output_tick - restored_tick,
        "roi_through_native_flush_ticks": flush_end - start if flushes else None,
        "scope": "Common cold CPU, RAM and COW checkpoint, 3GiB, four cores. Timing prelude, ROI, drain, native flush and output are distinct phases.",
    }
    (out / "fs-result.json").write_text(json.dumps(result, indent=2) + "\n")
    print("PACT_FS_RESULT " + json.dumps(result), flush=True)

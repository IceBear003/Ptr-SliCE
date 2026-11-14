"""Cold-only common architectural start for matched three-level experiments.

The source stops KVM before the actual PARSEC workbegin. A typed cold contract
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
    "--design", choices=["native4", "stock4", "compactR2"], default="native4"
)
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
sets = 512 if a.design == "compactR2" else 1024
extra = 16 if a.design == "compactR2" else 0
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
assert workload_manifest["threads"] == 4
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
for cpu, seq in zip(s.cpu, s.ruby._cpu_ports):
    cpu.createThreads()
    cpu.createInterruptController()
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
for gate, ctrl in bindings:
    gate.serialize_native_sets = a.set_admission
    if a.victim_head_escape:
        gate.admission_victim_head_escape = True
    gate.cache.implicit32 = a.implicit32
    gate.cache.read_soft = 6
    gate.cache.read_hard = 12
    gate.cache.write_hard = 30
    gate.cache.write_soft = 12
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
out = Path(m5.options.outdir)
(out / "cold-binding.json").write_text(json.dumps(bound, indent=2) + "\n")
s.ruby.finishColdBinding()
events = []


def replacement_state():
    return {
        obj.path(): json.loads(obj.stateSummary())
        for obj in s.ruby.descendants()
        if isinstance(obj, PactGroupedLRU)
    }


def simulate(phase, expected):
    event = m5.simulate(30000000000000 - m5.curTick())
    row = {
        "phase": phase,
        "cause": event.getCause(),
        "code": event.getCode(),
        "tick": m5.curTick(),
    }
    events.append(row)
    print("PACT_FS_EVENT " + json.dumps(row), flush=True)
    assert row["cause"] == expected and row["code"] == 0, row
    return row["tick"]


def sha(f):
    return hashlib.file_digest(f.open("rb"), "sha256").hexdigest()


if a.mode == "make":
    simulate("source-before-roi", "m5_exit instruction encountered")
    if a.warm_source_negative:
        m5.switchCpus(s, list(zip(s.cpu, s.switch_cpus)))
    if a.warm_source_negative:
        simulate("source-workbegin", "workbegin")
        simulate("source-warm-workend", "workend")
    assert not checkpoint.exists(), "Never overwrite a checkpoint identity"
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
    m5.stats.dump()
    (out / "prelude-stats.txt").write_bytes((out / "stats.txt").read_bytes())
    lru_begin = replacement_state()
    m5.stats.reset()
    end = simulate("roi-end", "workend")
    lru_end = replacement_state()
    m5.stats.dump()
    roi_raw = (out / "stats.txt").read_bytes()
    roi_marker = b"---------- Begin Simulation Statistics ----------"
    roi_offset = roi_raw.rfind(roi_marker)
    assert roi_offset >= 0
    (out / "roi-stats.txt").write_bytes(roi_raw[roi_offset:])
    m5.drain()
    for cpu in s.switch_cpus:
        cpu.switchOut()
    m5.stats.dump()
    (out / "pre-flush-stats.txt").write_bytes((out / "stats.txt").read_bytes())
    flushes = []
    if bindings:
        m5.debug.flags["ProtocolTrace"].enable()
    for gate, ctrl in bindings:
        began = m5.curTick()
        gate.cache.startFlush()
        event = m5.simulate(30000000000000 - m5.curTick())
        assert event.getCause() == "PACT timed cache flush complete", event.getCause()
        m5.drain()
        flushes.append(
            {
                "bank": ctrl.version.getValue(),
                "start_tick": began,
                "end_tick": m5.curTick(),
            }
        )
    m5.stats.dump()
    (out / "post-flush-stats.txt").write_bytes((out / "stats.txt").read_bytes())
    flush_end = m5.curTick()
    m5.debug.flags["ProtocolTrace"].disable()
    if a.trace_output:
        m5.debug.flags["ProtocolTrace"].enable()
    for old, new in zip(s.switch_cpus, s.output_cpus):
        new.takeOverFrom(old)
    simulate("application-output-complete", "m5_exit instruction encountered")
    m5.drain()
    m5.stats.dump()
    (out / "full-timing-stats.txt").write_bytes((out / "stats.txt").read_bytes())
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
        "events": events,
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
        "roi_through_native_flush_ticks": flush_end - start if flushes else None,
        "scope": "Common cold architectural start before actual workbegin,3GiB,four cores. Timing prelude and complete actual ROI reported separately. Author checkpoint is at workbegin; that remaining difference is explicit. Full native flush separate. Original prebuilt benchmark with official runconf args. No exact paper artifact identity or SOTA claim; physical device/cost and full suite matching remain open.",
    }
    (out / "fs-result.json").write_text(json.dumps(result, indent=2) + "\n")
    print("PACT_FS_RESULT " + json.dumps(result), flush=True)

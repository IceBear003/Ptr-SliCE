"""Small ordinary-CPU coherence probes. Report correctness, never application speedup."""

from pathlib import Path
import argparse, json, sys
import m5
from m5.defines import buildEnv
from m5.objects import *

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "gem5/configs"))
from common import Options
from ruby import Ruby

buildEnv["PROTOCOL"] = "MESI_Three_Level"
from native_factory import install, install_reference, bind

p = argparse.ArgumentParser()
Options.addNoISAOptions(p)
Ruby.define_options(p)
p.add_argument(
    "--design", choices=["stock4", "native4", "compactR2"], default="native4"
)
p.add_argument(
    "--probe", choices=["hierarchy", "pair", "replacement"], default="hierarchy"
)
p.add_argument("--victim-head-escape", action="store_true")
p.add_argument("--set-admission", action="store_true")
p.add_argument("--implicit32", action="store_true")
p.set_defaults(
    protocol="MESI_Three_Level",
    l2_size="1MiB",
    l2_assoc=16,
    num_cpus=4,
    num_l2caches=4,
    num_dirs=4,
    num_clusters=1,
    mem_size="4MiB",
    mem_type="SimpleMemory",
    sys_clock="3GHz",
    ruby_clock="3GHz",
    l0i_size="32KiB",
    l0d_size="32KiB",
    l0i_assoc=4,
    l0d_assoc=4,
    l1d_size="256KiB",
    l1d_assoc=8,
    enable_prefetch=False,
)
a = p.parse_args()
a.cpu_type = "TimingSimpleCPU"
assert a.num_cpus == a.num_l2caches == a.num_dirs == 4 and a.mem_size == "4MiB"
assert a.design != "stock4" or (
    a.probe == "hierarchy" and not a.set_admission and not a.implicit32
)
sets, ways, extra = (
    (16, 2, 0)
    if a.probe == "replacement"
    else ((512, 16, 16) if a.design == "compactR2" else (1024, 16, 0))
)
bindings = []
if a.design == "stock4":
    install_reference(a)
else:
    install(
        a, bindings, sets=sets, ways=ways, extra=extra, restore=a.design == "compactR2"
    )
tester = PactCoherentTrainer(
    **(
        {
            "pair_expansion_probe": True,
            "pair_implicit32_values": True,
            "private_return_stride": 0x80000,
        }
        if a.probe == "pair"
        else {"hierarchy_calibration": True}
    )
)
s = System(
    cpu=tester,
    mem_ranges=[AddrRange(a.mem_size)],
    cache_line_size=64,
    mem_mode="timing",
)
s.voltage_domain = VoltageDomain(voltage=a.sys_voltage)
s.clk_domain = SrcClockDomain(clock=a.sys_clock, voltage_domain=s.voltage_domain)
Ruby.create_system(a, False, s, cpus=[tester] * 4)
for mem in s.mem_ctrls:
    mem.latency = "30ns"
s.ruby.clk_domain = SrcClockDomain(clock=a.ruby_clock, voltage_domain=s.voltage_domain)
s.ruby.network.buffer_size = 4
s.ruby.randomization = False
for obj in s.descendants():
    kind = type(obj).__name__
    if kind.endswith("L0Cache_Controller"):
        obj.mandatory_queue_latency = 4
        obj.number_of_TBEs = 8
    if kind.endswith("L1Cache_Controller"):
        obj.l1_request_latency = 9
        obj.l1_response_latency = 9
        obj.number_of_TBEs = 8
    if kind.endswith("L2Cache_Controller"):
        obj.l2_response_latency = 40
        obj.number_of_TBEs = 8
        cache = obj.L2cache
        cache.replacement_policy = PactGroupedLRU(
            sets=int(cache.size) // (int(cache.assoc) * 64),
            ways=int(cache.assoc),
            reference_oracle=True,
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
for port in s.ruby._cpu_ports:
    port.max_outstanding_requests = 16
    port.no_retry_on_stall = False
    port.using_ruby_tester = False
    tester.ports = port.in_ports
root = Root(full_system=False, system=s)
m5.ticks.setGlobalFrequency("1ps")
m5.instantiate()
if bindings:
    bind(s, bindings)
    tester.bindFunctionalGate(bindings[1 if a.probe == "pair" else 0][0].getCCObject())
events = []


def simulate(expected):
    event = m5.simulate(2000000000 - m5.curTick())
    row = {"tick": m5.curTick(), "cause": event.getCause(), "code": event.getCode()}
    events.append(row)
    print("PTRSLICE_EVENT " + json.dumps(row), flush=True)
    assert row["cause"] == expected and row["code"] == 0, row


simulate("PACT coherent training oracle passed")
m5.simulate(2500000)
m5.drain()
flushes = []
for gate, ctrl in bindings:
    start = m5.curTick()
    gate.cache.startFlush()
    simulate("PACT timed cache flush complete")
    m5.drain()
    flushes.append(
        {"bank": int(ctrl.version), "start_tick": start, "end_tick": m5.curTick()}
    )
lines = tester.verifyFlushedMemory() if bindings else 0
m5.stats.dump()
result = {
    "status": "passed",
    "kind": "directed_correctness_only",
    "design": a.design,
    "probe": a.probe,
    "set_admission": a.set_admission,
    "implicit32": a.implicit32,
    "cores": 4,
    "banks": 4,
    "sets_per_bank": sets,
    "ways": ways,
    "extra_tags": extra,
    "native_backing_lines_verified": lines,
    "flushes": flushes,
    "events": events,
    "SOTA_claim": False,
}
(Path(m5.options.outdir) / "result.json").write_text(
    json.dumps(result, indent=2) + "\n"
)
print("PTRSLICE_RESULT " + json.dumps(result))

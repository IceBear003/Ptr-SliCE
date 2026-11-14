"""Portable fixed geometry reuse benchmark; immutable ordinary packet fixtures."""

from pathlib import Path
import argparse, hashlib, json, sys
import m5
from m5.defines import buildEnv
from m5.objects import *

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "gem5/configs"))
from common import Options
from ruby import Ruby
from native_factory import install, bind

buildEnv["PROTOCOL"] = "MESI_Three_Level"
p = argparse.ArgumentParser()
Options.addNoISAOptions(p)
Ruby.define_options(p)
p.add_argument("--fixture", type=Path, required=True)
p.add_argument("--implicit32", action="store_true")
p.add_argument("--placement", choices=["soft", "hs-e"], default="hs-e")
p.set_defaults(
    protocol="MESI_Three_Level",
    num_cpus=4,
    num_l2caches=4,
    num_dirs=4,
    num_clusters=1,
    mem_size="4MiB",
    mem_type="SimpleMemory",
    sys_clock="3GHz",
    ruby_clock="3GHz",
    l0i_size="256B",
    l0d_size="256B",
    l0i_assoc=2,
    l0d_assoc=2,
    l1d_size="256B",
    l1d_assoc=2,
    enable_prefetch=False,
)
a = p.parse_args()
a.cpu_type = "TimingSimpleCPU"
assert a.num_cpus == a.num_l2caches == a.num_dirs == 4
fixture = json.loads(a.fixture.read_text())
assert fixture["status"] == "prepared" and fixture["cores"] == 4
sets, ways, extra = fixture["sets_per_bank"], fixture["ways"], fixture["extra_tags"]
assert sets == 2 and ways == extra == 16
initial_writes = fixture.get("initial_write_passes", 0)
assert (
    initial_writes in (0, 1)
    and fixture["warmup_passes"] == 2
    and fixture["measured_passes"] == 4
)


def sha(p):
    with p.open("rb") as f:
        return hashlib.file_digest(f, "sha256").hexdigest()


testers = []
for core, row in enumerate(fixture["traces"]):
    path = a.fixture.parent / row["file"]
    assert sha(path) == row["sha256"] and row["core"] == core
    testers.append(
        PactTester(
            trace_file=str(path),
            operations=row["operations"],
            checkpoint_at=fixture["initial_fill_operations_per_core"],
        )
    )
bindings = []
install(a, bindings, sets=sets, ways=ways, extra=extra, restore=False)
s = System(
    testers=testers,
    mem_ranges=[AddrRange(a.mem_size)],
    cache_line_size=64,
    mem_mode="timing",
)
s.voltage_domain = VoltageDomain(voltage=a.sys_voltage)
s.clk_domain = SrcClockDomain(clock=a.sys_clock, voltage_domain=s.voltage_domain)
Ruby.create_system(a, False, s, cpus=testers)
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
        obj.L2cache.replacement_policy = PactGroupedLRU(
            sets=sets, ways=ways + extra, reference_oracle=True
        )
    if isinstance(obj, MessageBuffer):
        obj.buffer_size = 32 if any(obj is c.nativeCommands for _, c in bindings) else 4
for gate, ctrl in bindings:
    gate.serialize_native_sets = True
    gate.admission_victim_head_escape = True
    gate.cache.implicit32 = a.implicit32
    if a.placement == "soft":
        gate.cache.soft_only_compression = True
    gate.cache.read_soft = 6
    gate.cache.read_hard = 12
    gate.cache.write_hard = 30
    gate.cache.write_soft = 12
assert len(s.ruby._cpu_ports) == 4
for tester, port in zip(testers, s.ruby._cpu_ports):
    port.max_outstanding_requests = 16
    port.no_retry_on_stall = False
    port.using_ruby_tester = False
    tester.port = port.in_ports
root = Root(full_system=False, system=s)
m5.ticks.setGlobalFrequency("1ps")
m5.instantiate()
bind(s, bindings)
out = Path(m5.options.outdir)
events = []


def simulate(label, expected, ticks=2000000000):
    event = m5.simulate(ticks)
    row = dict(
        phase=label, tick=m5.curTick(), cause=event.getCause(), code=event.getCode()
    )
    events.append(row)
    print("CAPACITY_EVENT " + json.dumps(row), flush=True)
    assert row["cause"] == expected and row["code"] == 0, row


for i in range(4):
    simulate("initial-fill-barrier", "PactTester checkpoint barrier")
m5.drain()
warm_end = m5.curTick()
m5.stats.dump()
(out / "warm-stats.txt").write_bytes((out / "stats.txt").read_bytes())
for i in range(4):
    simulate("ordinary-source-complete", "PactTester oracle passed")
m5.drain()
work_end = m5.curTick()
m5.stats.dump()
(out / "work-stats.txt").write_bytes((out / "stats.txt").read_bytes())
flushes = []
for gate, ctrl in bindings:
    start = m5.curTick()
    gate.cache.startFlush()
    simulate("paid-flush", "PACT timed cache flush complete")
    m5.drain()
    flushes.append(
        dict(bank=int(ctrl.version), start_tick=start, end_tick=m5.curTick())
    )
actual = {}
for row in fixture["final_lines"]:
    address = row["address"]
    bank = (address // 64) % 4
    data = bindings[bank][0].maintenanceMemoryHex(address)
    assert data == row["hex"], (address, data, row["hex"])
    actual[str(address)] = data
(out / "verified-ram.json").write_text(
    json.dumps(actual, sort_keys=True, indent=2) + "\n"
)
m5.stats.dump()
result = dict(
    status="passed",
    kind="tiny_four_bank_capacity_mixed_reuse",
    full_system=False,
    placement=a.placement,
    implicit32=a.implicit32,
    cores=4,
    banks=4,
    sets_per_bank=sets,
    ways=ways,
    extra_tags=extra,
    physical_payload_B=4 * sets * ways * 64,
    logical_tag_capacity_B=4 * sets * (ways + extra) * 64,
    actual_CPU_packet_operations=sum(r["operations"] for r in fixture["traces"]),
    final_RAM_lines_checked=len(actual),
    final_RAM_B_checked=64 * len(actual),
    warmup_end_tick=warm_end,
    measured_begin_tick=warm_end,
    measured_end_tick=work_end,
    fixture_name=fixture.get("name", f'n{fixture["lines_per_core"]}'),
    lines_per_core=fixture["lines_per_core"],
    initial_write_passes=initial_writes,
    warmup_passes=2,
    measured_passes=4,
    raw_lines_per_core=fixture.get("raw_lines_per_core", 0),
    RAW_fraction=fixture.get("RAW_fraction", 0),
    workset_B=fixture["workset_B"],
    workset_B_over_payload=fixture["workset_B_over_payload"],
    ordinary_work_end_tick=work_end,
    events=events,
    flushes=flushes,
    fixture_sha256=sha(a.fixture),
    SOTA_claim=False,
    scope="PactTester sends real ordinary 64B packets through four private hierarchies and canonical native LLC endpoints. Four sources use disjoint byte-oracle address sets. Final RAM bytes checked through actual bound memory directories after native flush and private invalidation. Authored fixture optionally initializes nonzero values with one full timing write pass,then two warmup and four measured read passes; not an application, steady-state proof, or SOTA result.",
)
(out / "result.json").write_text(json.dumps(result, indent=2) + "\n")
print("CAPACITY_RESULT " + json.dumps(result), flush=True)

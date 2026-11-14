"""Byte, window, residency and finite native resource audits for portable fixtures."""

from pathlib import Path
import collections
import configparser
import csv
import hashlib
import heapq
import itertools
import json
import os
import sys

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE / "auditors"))
from check_flush_resource_trace import check as check_resources


def sha(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def read(path):
    return json.loads(path.read_text())


def stats(path):
    values = {}
    for line in path.read_text().splitlines():
        words = line.split()
        if len(words) > 1:
            try:
                values[words[0]] = float(words[1])
            except ValueError:
                pass
    return values


def delta(before, after):
    return {
        key: after.get(key, 0) - before.get(key, 0)
        for key in before.keys() | after.keys()
    }


def audit_case(case, fixture_path, placement):
    launch, result, fixture = (
        read(case / "launch.json"),
        read(case / "result.json"),
        read(fixture_path),
    )
    assert launch["exit_code"] == 0 and result["status"] == "passed"
    assert result["placement"] == placement and result["fixture_sha256"] == sha(
        fixture_path
    )
    assert (
        result["implicit32"]
        and fixture["warmup_passes"] == 2
        and fixture["measured_passes"] == 4
    )
    n, writes = fixture["lines_per_core"], fixture.get("initial_write_passes", 0)
    assert n in [32, 36, 40, 48, 64] and writes in [0, 1]
    expected, cpu_reads, cpu_writes = {}, 0, 0
    cfg = configparser.ConfigParser(interpolation=None)
    cfg.read(case / "config.ini")
    assert (
        cfg["root"]["full_system"] == "false" and cfg["system"]["mem_mode"] == "timing"
    )
    assert sum(cfg[s].get("type") == "PactTester" for s in cfg.sections()) == 4
    assert sum(cfg[s].get("type") == "RubySequencer" for s in cfg.sections()) == 4
    for core, trace in enumerate(fixture["traces"]):
        path = fixture_path.parent / trace["file"]
        assert sha(path) == trace["sha256"] and trace["core"] == core
        with path.open() as stream:
            rows = list(csv.DictReader(stream))
        addresses = [64 * (core + 4 * i) for i in range(n)]
        assert len(rows) == trace["operations"] == (6 + writes) * n
        assert [int(r["address"]) for r in rows] == addresses * (6 + writes)
        local = {address: bytes(64) for address in addresses}
        for i, row in enumerate(rows):
            address, data = int(row["address"]), bytes.fromhex(row["hex"])
            assert (
                len(data) == 64
                and int(row["mask"]) == (1 << 64) - 1
                and int(row["gap_cycles"]) == 1
            )
            if writes and i < n:
                assert row["op"] == "W"
                local[address] = data
                cpu_writes += 1
            else:
                assert row["op"] == "R" and data == local[address]
                cpu_reads += 1
        assert not expected.keys() & local.keys()
        expected.update(local)
        obj = cfg[f"system.testers{core}"]
        assert obj["operations"] == str((6 + writes) * n)
        assert obj["checkpoint_at"] == str((2 + writes) * n) and obj[
            "trace_file"
        ] == str(path)
    assert result["actual_CPU_packet_operations"] == cpu_reads + cpu_writes
    assert {
        int(k): bytes.fromhex(v) for k, v in read(case / "verified-ram.json").items()
    } == expected
    assert {
        r["address"]: bytes.fromhex(r["hex"]) for r in fixture["final_lines"]
    } == expected
    events = [
        json.loads(s.removeprefix("CAPACITY_EVENT "))
        for s in (case / "run.log").read_text().splitlines()
        if s.startswith("CAPACITY_EVENT ")
    ]
    assert events == result["events"] and all(e["code"] == 0 for e in events)
    assert [e["cause"] for e in events] == ["PactTester checkpoint barrier"] * 4 + [
        "PactTester oracle passed"
    ] * 4 + ["PACT timed cache flush complete"] * 4
    begin, end = result["measured_begin_tick"], result["measured_end_tick"]
    assert (
        result["warmup_end_tick"] == begin
        and events[3]["tick"] <= begin < end
        and events[7]["tick"] <= end
    )
    assert (
        result["physical_payload_B"] == 8192
        and result["logical_tag_capacity_B"] == 16384
    )
    native = [s for s in cfg.sections() if cfg[s].get("type") == "PactMlcCache"]
    assert len(native) == 4
    for bank in range(4):
        gate = f"system.ruby.l2_cntrl{bank}.mlc_gate"
        cache = gate + ".cache"
        c = cfg[cache]
        assert c["sets_per_bank"] == "2" and c["ways"] == c["extra_tags"] == "16"
        assert c["hybrid"] == c["local_policy"] == c["implicit32"] == "true"
        assert (
            c["restore_sibling"]
            == c["migrate_sibling"]
            == c["pack_pressure"]
            == "false"
        )
        assert c["soft_only_compression"] == str(placement == "soft").lower()
        assert c["external_bank_bits"] == "2" and cfg[c["clk_domain"]]["clock"] == "333"
        assert (
            cfg[gate]["serialize_native_sets"]
            == cfg[gate]["admission_victim_head_escape"]
            == "true"
        )
        active, leases = {}, {}
        with (case / (gate + ".gate.csv")).open() as stream:
            for row in csv.DictReader(stream):
                key = row["address"], row["token"]
                if row["phase"] == "submit":
                    assert key not in active
                    active[key] = row
                elif row["phase"] == "consume":
                    active.pop(key)
                assert len(active) <= 8
        assert not active
        with (case / (gate + ".coherence-admission.csv")).open() as stream:
            for row in csv.DictReader(stream):
                address, which_set = int(row["address"]), int(row["set"])
                assert ((address // 64) >> 2) % 2 == which_set
                if row["phase"] == "acquire":
                    assert address not in leases and which_set not in leases.values()
                    leases[address] = which_set
                elif row["phase"] == "release":
                    assert leases.pop(address) == which_set
                else:
                    assert row["phase"] == "blocked"
                assert len(leases) <= 8
        assert not leases
        with (case / (cache + ".functional.csv")).open() as stream:
            for row in csv.DictReader(stream):
                assert int(row["tick"]) == 0, "Live native functional bypass"

    # Merge actual committed owner snapshots across all four banks.
    def commands(bank):
        with (
            case / f"system.ruby.l2_cntrl{bank}.mlc_gate.cache.commands.csv"
        ).open() as stream:
            prior = -1
            for row in csv.DictReader(stream):
                tick = int(row["tick"])
                assert tick >= prior
                prior = tick
                yield tick, bank, row

    markers = [
        (begin, -1, {"marker": "warmup-end"}),
        (end, -1, {"marker": "measurement-end"}),
    ]
    markers += [
        (r["end_tick"], -1, {"marker": "flush-end", "bank": r["bank"]})
        for r in result["flushes"]
    ]
    merged = heapq.merge(
        *(commands(i) for i in range(4)), sorted(markers), key=lambda r: r[0]
    )
    owners, tiles, boundaries = {}, {}, []
    for tick, group in itertools.groupby(merged, key=lambda r: r[0]):
        batch = list(group)
        for _, bank, row in batch:
            if bank < 0:
                continue
            which_set, tile = int(row["set"]), int(row["tile"])
            assert 0 <= which_set < 2 and 0 <= tile < 16 and row["bank"] == "0"
            key = bank, which_set, tile
            for address in tiles.get(key, (0, ()))[1]:
                assert owners.pop(address) == key
            mode = int(row["mode"])
            new = tuple(
                int(row[k + "_owner"])
                for k in ["main", "side"]
                if row[k + "_valid"] == "1"
            )
            assert mode in range(5) and len(set(new)) == len(new)
            if len(new) == 2:
                assert mode == 4
            if placement == "soft":
                assert mode in [0, 1, 3] and len(new) <= 1
            for address in new:
                assert (
                    address not in owners
                    and (address // 64) % 4 == bank
                    and ((address // 64) >> 2) % 2 == which_set
                )
                owners[address] = key
            tiles[key] = mode, new
        assert len(owners) <= len(expected)
        for _, bank, row in batch:
            if bank >= 0:
                continue
            if row["marker"] == "flush-end":
                assert all(key[0] != row["bank"] for key in owners.values())
            else:
                boundaries.append(
                    dict(
                        phase=row["marker"],
                        tick=tick,
                        logical_lines=len(owners),
                        modes=dict(
                            collections.Counter(
                                mode for mode, addresses in tiles.values() if addresses
                            )
                        ),
                        owners=sorted(owners),
                    )
                )
    assert len(boundaries) == 2 and not owners

    # Same bank view transformation as the research audits; relative symlinks
    # keep the complete result directory movable after the run.
    resource_dir = case / "resource-audit"
    resource_dir.mkdir()
    bank_audits = []
    for bank, name in enumerate(sorted(native)):
        view = resource_dir / f"bank{bank}"
        view.mkdir()
        derived = configparser.ConfigParser(interpolation=None)
        derived.read(case / "config.ini")
        for other in native:
            if other != name:
                derived.remove_section(other)
        with (view / "config.ini").open("w") as stream:
            derived.write(stream)
        for path in list(case.glob(name + ".*.csv")) + [case / "stats.txt"]:
            (view / path.name).symlink_to(os.path.relpath(path, view))
        bank_audits.append(dict(bank=bank, result=check_resources(view)))
    assert all(r["result"]["command_count"] > 0 for r in bank_audits)

    operations = {0: "read_S", 1: "read_H_inclusive", 2: "write_H", 3: "write_S"}
    cutoffs = dict(warmup=begin, work=end, total=result["flushes"][-1]["end_tick"])
    files = dict(warmup="warm-stats.txt", work="work-stats.txt", total="stats.txt")
    cumulative = {}
    for stage, cutoff in cutoffs.items():
        values, array, busy = stats(case / files[stage]), collections.Counter(), 0
        for name in native:
            counted = collections.Counter()
            with (case / (name + ".commands.csv")).open() as stream:
                for row in csv.DictReader(stream):
                    op = int(row["operation"])
                    if int(row["tick"]) <= cutoff and op in operations:
                        counted[op] += 1
                        array[operations[op]] += 1
                        busy += int(row["duration_cycles"])
            for op, field in [
                (0, "softReads"),
                (1, "hardReads"),
                (2, "hardWrites"),
                (3, "softWrites"),
            ]:
                assert counted[op] == values.get(name + "." + field, 0)
        memory = {
            key: int(
                sum(
                    values.get(f"system.mem_ctrls{i}.{key}::total", 0) for i in range(4)
                )
            )
            for key in ["numReads", "numWrites", "bytesRead", "bytesWritten"]
        }
        assert (
            memory["bytesRead"] == 64 * memory["numReads"]
            and memory["bytesWritten"] == 64 * memory["numWrites"]
        )
        llc = {
            key: int(
                sum(
                    values.get(
                        f"system.ruby.l2_cntrl{i}.mlc_gate.llc_tags.m_demand_{key}", 0
                    )
                    for i in range(4)
                )
            )
            for key in ["hits", "misses", "accesses"]
        }
        private = {
            level: {
                key: int(
                    sum(
                        values.get(f"system.ruby.{obj}{i}.{cache}.m_demand_{key}", 0)
                        for i in range(4)
                    )
                )
                for key in ["hits", "misses", "accesses"]
            }
            for level, obj, cache in [
                ("L1D", "l0_cntrl", "Dcache"),
                ("L2", "l1_cntrl", "cache"),
            ]
        }
        assert llc["hits"] + llc["misses"] == llc["accesses"]
        cumulative[stage] = dict(
            tick=cutoff,
            memory=memory,
            LLC=llc,
            private=private,
            array=dict(array),
            busy_cycles_sum=busy,
        )
    before, after = cumulative["warmup"], cumulative["work"]
    memory, llc = delta(before["memory"], after["memory"]), delta(
        before["LLC"], after["LLC"]
    )
    private = {
        k: delta(before["private"][k], after["private"][k]) for k in before["private"]
    }
    assert llc["accesses"] == 16 * n and memory["numReads"] == llc["misses"]
    assert memory["numWrites"] == memory["bytesWritten"] == 0
    for value in private.values():
        assert value == dict(hits=0, misses=16 * n, accesses=16 * n)
    row = dict(
        status="passed",
        placement=placement,
        lines_per_core=n,
        RAW_fraction=fixture.get("RAW_fraction", 0),
        workset_B_over_payload=n / 32,
        CPU_packet_operations=cpu_reads + cpu_writes,
        CPU_reads=cpu_reads,
        CPU_writes=cpu_writes,
        CPU_full_byte_read_checks=64 * cpu_reads,
        final_RAM_B_checked=64 * len(expected),
        warmup_us=begin / 1e6,
        measured_read_us=(end - begin) / 1e6,
        paid_flush_us=(
            result["flushes"][-1]["end_tick"] - result["flushes"][0]["start_tick"]
        )
        / 1e6,
        whole_run_through_flush_us=result["flushes"][-1]["end_tick"] / 1e6,
        measured_memory=memory,
        measured_LLC=llc,
        measured_private=private,
        measured_array_operations=delta(before["array"], after["array"]),
        measured_array_busy_cycles_sum=after["busy_cycles_sum"]
        - before["busy_cycles_sum"],
        boundary_logical_lines=[r["logical_lines"] for r in boundaries],
        boundaries=boundaries,
        cumulative=cumulative,
        physical_array_commands=sum(r["result"]["command_count"] for r in bank_audits),
        full_native_resource_audit=True,
        resource_banks=bank_audits,
        raw_file_sha256={p.name: sha(p) for p in case.iterdir() if p.is_file()},
        SOTA_claim=False,
        scope="Actual packet bytes/RAM,global owner boundaries,LLC/memory window counters,and all four native array/pipeline/TBE resources. Finite authored input; no general protocol deadlock proof,RTL/PPA or external SOTA conclusion.",
    )
    (case / "audit.json").write_text(json.dumps(row, indent=2) + "\n")
    return row


def check_pair(soft_case, hs_case):
    left, right = configparser.ConfigParser(
        interpolation=None
    ), configparser.ConfigParser(interpolation=None)
    left.read(soft_case / "config.ini")
    right.read(hs_case / "config.ini")
    assert left.sections() == right.sections()
    differences = []
    for section in left.sections():
        assert set(left[section]) == set(right[section])
        for key in left[section]:
            a = left[section][key].replace(str(soft_case), "{CASE}")
            b = right[section][key].replace(str(hs_case), "{CASE}")
            if a != b:
                assert (
                    section.endswith(".mlc_gate.cache")
                    and key == "soft_only_compression"
                    and (a, b) == ("true", "false")
                ), (section, key, a, b)
                differences.append(dict(section=section, key=key, values=[a, b]))
    assert len(differences) == 4
    return differences

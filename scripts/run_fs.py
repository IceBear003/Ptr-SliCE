#!/usr/bin/env python3
"""Run and audit one full-system workload from a common cold checkpoint."""

import argparse
import configparser
import csv
import hashlib
import heapq
import json
import math
from pathlib import Path
import re
import resource
import subprocess
import sys

from fingerprints import binary_fingerprint as sha, native_fingerprint
from fs_port_timing import load_trace_decoder, measure_data_port
from prepare_fs_smoke import coremark_signature

ROOT = Path(__file__).resolve().parents[1]
DESIGNS = ("stock4", "native4", "compactR2", "compactE2", "compactS2")
TARGET = "PACT_RUBY_X86"
CONFIG = ROOT / "configs/full_system.py"


def read(path):
    return json.loads(path.read_text())


def write(path, data):
    path.write_text(json.dumps(data, indent=2) + "\n")


def require(condition, message):
    if not condition:
        raise ValueError(message)


def rows_with_prefix(path, prefix):
    with path.open() as stream:
        return [
            json.loads(line[len(prefix) :])
            for line in stream
            if line.startswith(prefix)
        ]


def without_core_dump():
    resource.setrlimit(resource.RLIMIT_CORE, (0, 0))


def stage(args, dest, common, contract, mode, design, checkpoint):
    dest.mkdir()
    command = [
        str(args.binary),
        "--debug-flags=PseudoInst,WorkItems",
        "-d",
        str(dest),
        str(CONFIG),
        *common,
        "--mode",
        mode,
        "--design",
        design,
        "--checkpoint-dir",
        str(checkpoint),
        "--max-ticks",
        str(args.boot_max_ticks if mode == "make" else args.max_ticks),
    ]
    if mode == "restore" and design != "stock4":
        for enabled, flag in (
            (args.set_admission, "--set-admission"),
            (args.victim_head_escape, "--victim-head-escape"),
            (args.implicit32, "--implicit32"),
            (args.lean_traces, "--lean-traces"),
        ):
            if enabled:
                command.append(flag)
        for cycles, flag in (
            (args.array_read_cycles, "--array-read-cycles"),
            (args.array_write_cycles, "--array-write-cycles"),
        ):
            if cycles is not None:
                command.extend([flag, str(cycles)])
    if mode == "restore" and args.trace_core is not None:
        command.extend(["--trace-core", str(args.trace_core)])
    if mode == "restore" and design == "compactR2" and args.restore_dirty_only:
        command.append("--restore-dirty-only")
    launch = {
        "mode": mode,
        "design": design,
        "command": command,
        "contract": contract,
        "host_timeout_seconds": args.timeout,
        "status": "running",
    }
    write(dest / "launch.json", launch)
    with (dest / "run.log").open("w") as log:
        try:
            code = subprocess.run(
                command,
                stdout=log,
                stderr=subprocess.STDOUT,
                timeout=args.timeout,
                preexec_fn=without_core_dump,
            ).returncode
            status = "simulator_completed" if code == 0 else "simulator_failed"
        except subprocess.TimeoutExpired:
            code, status = 124, "host_timeout"
    launch.update(status=status, exit_code=code)
    write(dest / "launch.json", launch)
    require(code == 0, f"{design}: {status} ({code}), see {dest / 'run.log'}")


def audit_source(source, contract):
    launch = read(source / "launch.json")
    require(
        launch["mode"] == "make"
        and launch["status"] == "simulator_completed"
        and launch["contract"] == contract,
        "Checkpoint launcher identity differs",
    )
    identity = read(source / "checkpoint-identity.json")
    for key in (
        "kernel_sha256",
        "disk_sha256",
        "guest_script_sha256",
        "workload_manifest_sha256",
    ):
        require(identity[key] == contract[key], f"Checkpoint has a different {key}")
    checkpoint = Path(identity["checkpoint_dir"])
    actual_files = {
        str(path.relative_to(checkpoint)): sha(path)
        for path in checkpoint.rglob("*")
        if path.is_file()
    }
    require(
        identity["checkpoint_phase"] == "before-workbegin"
        and "m5.cpt" in actual_files
        and actual_files == identity["files"],
        "Checkpoint state, file inventory or digest differs",
    )
    log = source / "run.log"
    proof = rows_with_prefix(log, "PACT_COLD_EMPTY ")
    require(
        [row["phase"] for row in proof] == ["source-prepare", "source-serialize"]
        and all(
            row["cache_record_bytes"] == 0 and row["native_banks"] == 4 for row in proof
        )
        and [row["phase"] for row in rows_with_prefix(log, "PACT_FS_EVENT ")]
        == ["source-before-roi"],
        "Source lacks cold-state and pre-workbegin proofs",
    )
    return identity


def load_stats(path):
    stats = {}
    for line in path.read_text().splitlines():
        fields = line.split()
        if len(fields) >= 2:
            stats[fields[0]] = fields[1]
    return stats


def port_metrics(stats, roi_ticks, cores):
    per_core = []
    for cpu in range(cores):
        row = {"core": cpu}
        for kind in ("read", "write"):
            prefix = f"system.data_monitors{cpu}.{kind}LatencyHist::"
            n = int(stats[prefix + "samples"])
            mean = float(stats[prefix + "mean"]) if n else 0.0
            require(math.isfinite(mean) and mean >= 0, f"Invalid {prefix}mean")
            row[kind] = {
                "response_packets": n,
                "packet_ticks_estimate": n * mean,
                "packet_tick_percent_of_this_core_roi": 100 * n * mean / roi_ticks,
            }
        per_core.append(row)
    return {
        "denominator_core_ticks": roi_ticks * cores,
        "data_port": per_core,
        "packet_tick_percent_of_core_time": {
            kind: 100
            * sum(row[kind]["packet_ticks_estimate"] for row in per_core)
            / (roi_ticks * cores)
            for kind in ("read", "write")
        },
        "scope": "CPU data-port accepted request to delivered response. Estimated from printed means. Split packets can overlap. Includes guest OS during ROI, excludes translation, retries before acceptance and instruction fetches.",
    }


def memory_metrics(stats, result):
    def sum_stat(names):
        entries = [int(stats[name]) for name in names if name in stats]
        return sum(entries) if entries else None

    insts = sum_stat(
        f"{cpu}.commitStats0.numInsts" for cpu in result["timing_cpu_paths"]
    )
    misses = sum_stat(
        f"system.ruby.l2_cntrl{b}.L2cache.m_demand_misses" for b in range(4)
    )
    return {
        "committed_instructions": insts,
        "llc_ruby_tag_demand_misses": misses,
        "llc_ruby_tag_demand_mpki": (
            1000 * misses / insts if misses is not None and insts else None
        ),
        "dram_read_requests": sum_stat(
            f"system.mem_ctrls{ch}.readReqs" for ch in range(2)
        ),
        "dram_write_requests": sum_stat(
            f"system.mem_ctrls{ch}.writeReqs" for ch in range(2)
        ),
        "native": (
            {
                kind: sum_stat(
                    f"system.ruby.l2_cntrl{b}.mlc_gate.cache.{kind}" for b in range(4)
                )
                for kind in (
                    "hardReads",
                    "softReads",
                    "hardWrites",
                    "softWrites",
                    "siblingRestores",
                    "strictExits",
                    "pressureShares",
                )
            }
            if result["flushes"]
            else None
        ),
    }


def array_intervals(path, bank, begin, end, period, cycles_by_op):
    # pact::Op ReadS, ReadH, WriteH and WriteS each hold the bank's array.
    previous_end = 0
    with path.open(newline="") as stream:
        for row in csv.DictReader(stream):
            operation = int(row["operation"])
            if operation not in (0, 1, 2, 3):
                continue
            completed = int(row["tick"])
            cycles = int(row["duration_cycles"])
            require(
                cycles == cycles_by_op[operation],
                f"Bank {bank} executed op {operation} in {cycles} cycles",
            )
            issue = completed - period * cycles
            require(issue >= previous_end, f"Bank {bank} array operations overlapped")
            previous_end = completed
            if issue >= end:
                break
            if completed > begin:
                yield max(issue, begin), min(completed, end), bank, (
                    "read" if operation < 2 else "write"
                )


def native_array_metrics(dest, result):
    config = configparser.ConfigParser(interpolation=None)
    config.read(dest / "config.ini")
    period = config.getint("system.ruby.clk_domain", "clock")
    begin, end = result["roi_begin_tick"], result["roi_end_tick"]
    bank_ticks = {}
    intervals = []
    for flush in result["flushes"]:
        bank = flush["bank"]
        prefix = dest / f"system.ruby.l2_cntrl{bank}.mlc_gate.cache"
        with Path(f"{prefix}.flush.csv").open(newline="") as stream:
            boundaries = [
                (row["phase"], int(row["tick"]))
                for row in csv.DictReader(stream)
                if row["phase"] in ("begin", "end")
            ]
        require(
            boundaries
            == [("begin", flush["start_tick"]), ("end", flush["completion_tick"])],
            f"Bank {bank} lacks physical flush begin and completion records",
        )
        bank_ticks[bank] = {"read": 0, "write": 0}
        names = ("read_soft", "read_hard", "write_hard", "write_soft")
        cycles_by_op = tuple(config.getint(prefix.name, name) for name in names)
        require(
            config.getboolean(prefix.name, "restore_dirty_only")
            == result.get("restore_dirty_only", False),
            f"Dirty-only restore configuration differs for bank {bank}",
        )
        array_cycles = result.get("native_array_cycles")
        if array_cycles is not None:
            require(
                cycles_by_op == tuple(array_cycles[name] for name in names),
                f"Array configuration differs for bank {bank}",
            )
        intervals.append(
            array_intervals(
                Path(f"{prefix}.commands.csv"), bank, begin, end, period, cycles_by_op
            )
        )
    last = dict.fromkeys(("read", "write", "either"), begin)
    active = dict.fromkeys(last, 0)
    for issue, complete, bank, kind in heapq.merge(*intervals):
        bank_ticks[bank][kind] += complete - issue
        for group in (kind, "either"):
            active[group] += max(0, complete - max(issue, last[group]))
            last[group] = max(last[group], complete)
    roi_ticks = end - begin
    return {
        "banks": bank_ticks,
        "denominator_bank_ticks": roi_ticks * len(bank_ticks),
        "percent_of_bank_time": {
            kind: 100
            * sum(totals[kind] for totals in bank_ticks.values())
            / (roi_ticks * len(bank_ticks))
            for kind in ("read", "write")
        },
        "any_bank_active_ticks": active,
        "any_bank_active_percent_of_roi": {
            kind: 100 * ticks / roi_ticks for kind, ticks in active.items()
        },
    }


def audit_case(dest, fixture, source, design, decoder=None):
    result = read(dest / "fs-result.json")
    banks = [] if design == "stock4" else list(range(4))
    proof = rows_with_prefix(dest / "run.log", "PACT_COLD_EMPTY ")
    require(
        len(proof) == 1
        and proof[0]["phase"] == "receiver-fresh"
        and proof[0]["cache_record_bytes"] == 0
        and proof[0]["native_banks"] == len(banks)
        and proof[0]["tick"] == result["restored_tick"] == source["checkpoint_tick"],
        "Receiver lacks matched cold-state proof",
    )
    events = result["events"]
    phases = [
        "roi-begin",
        "roi-end",
        *(["native-bank-flush"] * len(banks)),
        "application-output-complete",
    ]
    ticks = [row["tick"] for row in events]
    require(
        [row["phase"] for row in events] == phases
        and all(row["code"] == 0 for row in events)
        and ticks == sorted(ticks)
        and ticks[1] - ticks[0] == result["ROI_ticks"] > 0
        and events == rows_with_prefix(dest / "run.log", "PACT_FS_EVENT "),
        "Incomplete or inconsistent simulator lifecycle",
    )
    flushes = result["flushes"]
    require(
        [row["bank"] for row in flushes] == banks
        and [row["bank"] for row in events[2:-1]] == banks
        and all(
            ticks[1]
            <= row["start_tick"]
            < row["completion_tick"]
            == event["tick"]
            <= row["end_tick"]
            < ticks[-1]
            for row, event in zip(flushes, events[2:-1])
        ),
        "Incomplete paid flush",
    )
    console = (dest / "system.pc.com_1.device").read_text(errors="replace")
    console = console.replace("serial8250: too much work for irq4\n", "")
    result_files = {}
    if fixture["benchmark"] == "ptrslice-fs-smoke":
        blocks = re.findall(
            r"^PTRSLICE_GUEST_VALUES_BEGIN\n((?:\d+\n){4})PTRSLICE_GUEST_VALUES_END$",
            console,
            re.M,
        )
        digests = [hashlib.sha256(block.encode()).hexdigest() for block in blocks]
    elif fixture["benchmark"] == "gapbs-bfs":
        require(
            re.findall(r"^Verification\s*:\s*(\w+)\s*$", console, re.M) == ["PASS"]
            and console.count("PTRSLICE_GAP_COMPLETE") == 1,
            "GAPBS did not emit exactly one verified BFS trial",
        )
        digests = [None]
    elif fixture["benchmark"] == "coremark":
        actual_crc = coremark_signature(console)
        require(
            actual_crc == fixture["expected_crc"]
            and console.count("PTRSLICE_COREMARK_COMPLETE") == 1
            and re.findall(r"^Iterations\s*:[ \t]*(\d+)\s*$", console, re.M)
            == [str(fixture["iterations"])],
            "CoreMark output differs from the reference CRCs or iteration count",
        )
        digests = [
            hashlib.sha256(json.dumps(actual_crc, sort_keys=True).encode()).hexdigest()
        ]
    else:
        digests = re.findall(r"^PTRSLICE_GUEST_PASS ([a-f0-9]{64})\s*$", console, re.M)
        names = fixture.get("guest_results")
        if names is not None:
            require(
                isinstance(names, list)
                and names
                and all(isinstance(name, str) and name for name in names)
                and len(set(names)) == len(names) == len(digests),
                "Expected one output digest per declared result file",
            )
            result_files = dict(zip(names, digests, strict=True))
            if len(digests) > 1:
                manifest = json.dumps(
                    result_files, sort_keys=True, separators=(",", ":")
                )
                digests = [hashlib.sha256(manifest.encode()).hexdigest()]
    require(
        len(digests) == 1 and "PTRSLICE_GUEST_FAIL " not in console,
        "Missing unique guest validation pass",
    )
    expected = fixture.get("expected_result_sha256")
    require(
        not expected or digests[0] == expected,
        "Guest output digest differs from independent expected value",
    )
    stats = load_stats(dest / "roi-stats.txt")
    trace = measure_data_port(dest, result, decoder) if decoder else None
    return {
        "design": design,
        "status": "passed",
        "result_sha256": digests[0],
        **({"result_file_sha256": result_files} if result_files else {}),
        "ROI_ticks": result["ROI_ticks"],
        "prelude_ticks": result["prelude_ticks"],
        "drain_ticks": result["drain_ticks"],
        "output_ticks": result["output_ticks"],
        "flush_ticks": sum(row["end_tick"] - row["start_tick"] for row in flushes),
        "checkpoint_through_output_ticks": result["checkpoint_through_output_ticks"],
        "data_timing": port_metrics(stats, result["ROI_ticks"], result["cores"]),
        "data_port_union": trace,
        "native_array_cycles": result.get("native_array_cycles"),
        "restore_dirty_only": result.get("restore_dirty_only", False),
        "soft_only_compression": result.get("soft_only_compression", False),
        "lean_traces": result.get("lean_traces", False),
        "logical_tag_capacity_B": result["logical_tag_capacity_B"],
        "memory": memory_metrics(stats, result),
        "native_array": native_array_metrics(dest, result) if banks else None,
    }


def prune_passed_traces(dest):
    traces = sorted(dest.glob("system.ruby.*.csv"))
    traces.extend(
        dest / name for name in ("data-requests.trc.gz", "data-responses.trc.gz")
        if (dest / name).exists()
    )
    removed_bytes = 0
    warnings = []
    for trace in traces:
        try:
            size = trace.stat().st_size
            trace.unlink()
            removed_bytes += size
        except OSError as error:
            warnings.append(f"{trace.name}: {error}")
    return {"removed_bytes": removed_bytes, "warnings": warnings}


def main(args):
    decoder = load_trace_decoder() if args.trace_core is not None else None
    args.out = args.out.resolve()
    args.binary = args.binary.resolve(strict=True)
    manifest = args.fixture.resolve(strict=True)
    fixture = read(manifest)
    require(
        fixture["guest_protocol"] == "ptrslice-fs-v1",
        "Expected the managed guest protocol",
    )
    require(
        args.timeout > 0
        and all(0 < ticks < 2**63 for ticks in (args.max_ticks, args.boot_max_ticks)),
        "Invalid simulation deadline",
    )
    require(
        not args.victim_head_escape or args.set_admission,
        "Victim head escape requires set admission",
    )
    require(len(set(args.designs)) == len(args.designs), "Designs must be unique")
    require(
        not args.restore_dirty_only or "compactR2" in args.designs,
        "--restore-dirty-only requires a compactR2 receiver",
    )
    overrides = (args.array_read_cycles, args.array_write_cycles)
    require(
        all(cycles is None or 0 < cycles < 2**32 for cycles in overrides),
        "Array service durations must be positive 32-bit unsigned values",
    )
    require(
        args.designs != ["stock4"] or all(cycles is None for cycles in overrides),
        "Array latency overrides require a native design",
    )
    build = read(args.build_manifest)
    require(
        build["target"] == TARGET
        and build["upstream_commit"] == read(ROOT / "upstream.json")["commit"]
        and build["native_source_fingerprint"] == native_fingerprint()
        and sha(args.binary) == build["binary_sha256"]
        and bool(re.fullmatch(r"[0-9a-f]{64}", build["build_config_sha256"])),
        "Binary, build manifest or native source identity differs. Rebuild the pinned target.",
    )
    contract = {
        "native_build": build,
        "config_sha256": sha(CONFIG),
        "factory_sha256": sha(ROOT / "configs/native_factory.py"),
        "workload_manifest_sha256": sha(manifest),
    }
    common = ["--workload-manifest", str(manifest)]
    for key, flag, fixture_hash, contract_hash in (
        ("kernel", "--kernel", "kernel_sha256", "kernel_sha256"),
        ("root_image", "--disk-image", "root_image_sha256", "disk_sha256"),
        (
            "guest_script",
            "--guest-script",
            "guest_script_sha256",
            "guest_script_sha256",
        ),
    ):
        path = (manifest.parent / fixture[key]).resolve(strict=True)
        digest = sha(path)
        require(
            digest == fixture[fixture_hash], f"Fixture {key} differs from its digest"
        )
        common.extend([flag, str(path)])
        contract[contract_hash] = digest

    args.out.mkdir(parents=True)
    source = args.source.resolve() if args.source else args.out / "source"
    if not args.source:
        stage(
            args,
            source,
            common,
            contract,
            "make",
            "native4",
            source / "cold-checkpoint",
        )
    identity = audit_source(source, contract)
    rows = []
    for design in args.designs:
        dest = args.out / design
        try:
            stage(
                args,
                dest,
                common,
                contract,
                "restore",
                design,
                Path(identity["checkpoint_dir"]),
            )
            row = audit_case(dest, fixture, identity, design, decoder)
        except (ValueError, OSError, KeyError) as error:
            row = {"design": design, "status": "failed", "detail": str(error)}
        rows.append(row)
        write(dest / "output-check.json", row)
        if args.metrics_only and row["status"] == "passed":
            row["trace_cleanup"] = prune_passed_traces(dest)
            write(dest / "output-check.json", row)
        print(f"{design}: {row['status']}", flush=True)
    summary = {
        "status": (
            "passed" if all(row["status"] == "passed" for row in rows) else "failed"
        ),
        "benchmark": fixture["benchmark"],
        "input": fixture["input"],
        "threads": fixture["threads"],
        "workload_identity": {
            key: fixture[key]
            for key in (
                "copies",
                "upstream_commit",
                "graph_sha256",
                "iterations",
                "expected_crc",
                "guest_executable_sha256",
                "speccmds_sha256",
                "compare_cmd_sha256",
                "spec_executable_sha256",
                "guest_coordinator_sha256",
                "guest_validator_sha256",
                "guest_results",
                "expected_result_sha256",
            )
            if key in fixture
        },
        "runner_sha256": sha(Path(__file__)),
        "run_options": {
            "trace_core": args.trace_core,
            "metrics_only": args.metrics_only,
            "lean_traces": args.lean_traces,
            "max_ticks": args.max_ticks,
            "set_admission": args.set_admission,
            "victim_head_escape": args.victim_head_escape,
            "implicit32": args.implicit32,
            "restore_dirty_only": args.restore_dirty_only,
        },
        "case_contract": contract,
        "checkpoint_identity_sha256": sha(source / "checkpoint-identity.json"),
        "designs": rows,
    }
    write(args.out / "summary.json", summary)
    print(args.out / "summary.json")
    return 0 if summary["status"] == "passed" else 1


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--fixture", type=Path, required=True)
    parser.add_argument("--out", type=Path, required=True, help="New output directory")
    parser.add_argument(
        "--source", type=Path, help="Previously audited source result directory"
    )
    parser.add_argument(
        "--binary", type=Path, default=ROOT / f"gem5/build/{TARGET}/gem5.opt"
    )
    parser.add_argument(
        "--build-manifest",
        type=Path,
        default=ROOT / f"results/build-manifest-{TARGET}.json",
    )
    parser.add_argument(
        "--timeout",
        type=int,
        default=1800,
        help="Wall-clock seconds per simulator invocation",
    )
    parser.add_argument(
        "--max-ticks",
        type=int,
        default=30_000_000_000_000,
        help="Simulated ticks per invocation (1 ps each)",
    )
    parser.add_argument(
        "--boot-max-ticks",
        type=int,
        default=30_000_000_000_000,
        help="Simulated ticks to boot and save the source checkpoint",
    )
    parser.add_argument(
        "--designs", nargs="+", choices=DESIGNS, default=list(DESIGNS[:3])
    )
    parser.add_argument("--set-admission", action="store_true")
    parser.add_argument("--victim-head-escape", action="store_true")
    parser.add_argument("--implicit32", action="store_true")
    parser.add_argument(
        "--restore-dirty-only",
        action="store_true",
        help="In compactR2, retain and restore only siblings marked dirty at the LLC",
    )
    parser.add_argument(
        "--array-read-cycles",
        type=int,
        help="Override both H and S read service cycles in native designs",
    )
    parser.add_argument(
        "--array-write-cycles",
        type=int,
        help="Override both H and S write service cycles in native designs",
    )
    parser.add_argument(
        "--trace-core",
        type=int,
        choices=range(4),
        help="Measure non-overlapping data-port timing for one CPU using packet traces",
    )
    parser.add_argument(
        "--lean-traces",
        action="store_true",
        help="Discard native pipeline and TBE diagnostics during simulation",
    )
    parser.add_argument(
        "--metrics-only",
        action="store_true",
        help="Remove packet and native CSV traces after each case passes its audits",
    )
    try:
        sys.exit(main(parser.parse_args()))
    except (OSError, ValueError, KeyError) as exc:
        sys.exit(f"Ptr-SliCE FS: {exc}")

#!/usr/bin/env python3
"""Portable two-policy benchmark with byte, cost and native-resource checks."""

from pathlib import Path
import argparse
import csv
import datetime
import importlib.util
import json
import os
import resource
import subprocess
import sys
import traceback

sys.dont_write_bytecode = True
from audit import audit_case, check_pair, read, sha

HERE = Path(__file__).resolve().parent


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--project", type=Path, required=True)
    parser.add_argument("--binary", type=Path)
    parser.add_argument("--build-manifest", type=Path)
    parser.add_argument("--build-config", type=Path)
    parser.add_argument("--out", type=Path)
    parser.add_argument("--timeout", type=int, default=90)
    parser.add_argument("--suite", choices=["mixed", "reuse"], default="mixed")
    parser.add_argument("--raw-lines", type=int, choices=[0, 4, 8, 40])
    parser.add_argument("--lines", type=int, choices=[32, 36, 40, 48, 64])
    args = parser.parse_args()
    if args.timeout <= 0:
        parser.error("--timeout must be positive")
    if args.suite == "mixed":
        if args.lines is not None:
            parser.error("--lines belongs to --suite reuse")
        name = f"raw{4 if args.raw_lines is None else args.raw_lines}"
    else:
        if args.raw_lines is not None:
            parser.error("--raw-lines belongs to --suite mixed")
        name = f"n{40 if args.lines is None else args.lines}"
    project = args.project.resolve()
    binary = (args.binary or project / "gem5/build/PACT_RUBY_X86/gem5.opt").resolve()
    manifest = (
        args.build_manifest or project / "results/build-manifest-PACT_RUBY_X86.json"
    ).resolve()
    build_config = (
        args.build_config or project / "gem5/build/PACT_RUBY_X86/gem5.build/config"
    ).resolve()
    build, upstream = read(manifest), read(project / "upstream.json")
    assert (
        build["target"] == "PACT_RUBY_X86"
        and build["upstream_commit"] == upstream["commit"]
    )
    assert (
        subprocess.check_output(
            ["git", "rev-parse", "HEAD"], cwd=project / "gem5", text=True
        ).strip()
        == upstream["commit"]
    )
    spec = importlib.util.spec_from_file_location(
        "bench_native_fp", project / "scripts/fingerprints.py"
    )
    fp = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(fp)
    source = fp.native_fingerprint()
    assert (
        source == build["native_source_fingerprint"]
    ), "Source differs from build; rebuild the project"
    assert (
        sha(binary) == build["binary_sha256"]
        and sha(build_config) == build["build_config_sha256"]
    )
    assert (
        "admission_victim_head_escape"
        in (project / "overlay/src/pact/PactSliccGate.py").read_text()
    ), "This benchmark requires the integrated held-victim API; rebuild the current project"
    fixture = HERE / "fixtures" / args.suite / name / "fixture.json"
    origins = read(HERE / "ORIGINS.json")
    origin = [
        r for r in origins["fixtures"] if r["suite"] == args.suite and r["name"] == name
    ]
    assert len(origin) == 1 and sha(fixture) == origin[0]["sha256"]
    data = read(fixture)
    template = config = project / "configs/capacity_reuse.py"
    assert config.is_file(), "Missing the repository benchmark configuration"
    out = (
        args.out
        or project
        / "results"
        / (
            "reuse-bench-"
            + datetime.datetime.now(datetime.timezone.utc).strftime("%Y%m%dT%H%M%S%fZ")
        )
    ).resolve()
    assert not out.is_relative_to(
        HERE
    ), "Keep outputs outside the benchmark source directory"
    out.mkdir(parents=True, exist_ok=False)
    static = [
        Path(__file__).resolve(),
        HERE / "audit.py",
        template,
        config,
        fixture,
        manifest,
        build_config,
        binary,
        project / "configs/native_factory.py",
        HERE / "ORIGINS.json",
    ]
    static += list((HERE / "auditors").glob("*.py"))
    static += [fixture.parent / r["file"] for r in data["traces"]]
    identities = {str(p): sha(p) for p in static}

    def limits():
        resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
        resource.setrlimit(resource.RLIMIT_FSIZE, (128 * 1024**2, 128 * 1024**2))

    rows = []
    for placement in ["soft", "hs-e"]:
        case = out / placement
        case.mkdir()
        command = [
            str(binary),
            "-d",
            str(case),
            str(config),
            "--fixture",
            str(fixture),
            "--implicit32",
            "--placement",
            placement,
        ]
        launch = dict(
            status="running",
            args=command,
            native_build=build,
            fixture=str(fixture),
            placement=placement,
            file_sha256=identities,
            started_utc=datetime.datetime.now(datetime.timezone.utc).isoformat(),
            supervisor_pid=os.getpid(),
            supervisor_starttime=Path("/proc/self/stat").read_text().split()[21],
        )
        path = case / "launch.json"
        path.write_text(json.dumps(launch, indent=2) + "\n")
        with (case / "run.log").open("w") as log:
            child = subprocess.Popen(
                command, stdout=log, stderr=subprocess.STDOUT, preexec_fn=limits
            )
            launch.update(
                actual_VM_pid=child.pid,
                actual_VM_starttime=Path(f"/proc/{child.pid}/stat")
                .read_text()
                .split()[21],
            )
            path.write_text(json.dumps(launch, indent=2) + "\n")
            try:
                code = child.wait(timeout=args.timeout)
            except subprocess.TimeoutExpired:
                child.kill()
                code = child.wait()
                launch["host_timeout"] = True
        launch.update(
            status="runtime_completed_audit_pending" if code == 0 else "failed",
            exit_code=code,
            finished_utc=datetime.datetime.now(datetime.timezone.utc).isoformat(),
        )
        path.write_text(json.dumps(launch, indent=2) + "\n")
        row = dict(status="failed", placement=placement, actual_simulator_exit=code)
        try:
            for p, digest in identities.items():
                assert sha(Path(p)) == digest, p
            assert fp.native_fingerprint() == source, "Native source changed during run"
            if code == 0:
                row = audit_case(case, fixture, placement)
                row["actual_simulator_exit"] = code
        except Exception:
            (case / "audit-failure.txt").write_text(traceback.format_exc())
            row = dict(
                status="failed",
                placement=placement,
                actual_simulator_exit=code,
                audit_failure="audit-failure.txt",
            )
        rows.append(row)
        print(
            json.dumps(
                {
                    key: row[key]
                    for key in ["status", "placement", "actual_simulator_exit"]
                }
            ),
            flush=True,
        )
    passed = all(r["status"] == "passed" for r in rows)
    differences = check_pair(out / "soft", out / "hs-e") if passed else []
    summary = dict(
        status="passed" if passed else "failed",
        suite=args.suite,
        fixture_name=name,
        fixture_sha256=sha(fixture),
        native_build=build,
        cases=rows,
        actual_pair_config_differences=differences,
        SOTA_claim=False,
        scope="Two fixed-geometry internal policies. All ordinary bytes,final RAM,actual memory/LLC/array activities and all bank finite resources checked. Include initialization and paid final flush for whole work. Same reserved budget does not prove equal optimized silicon area or power/energy; synthetic input is not an external SOTA result.",
    )
    if passed:
        soft, hs = rows
        summary["HS_measured_time_change_percent"] = 100 * (
            hs["measured_read_us"] / soft["measured_read_us"] - 1
        )
        summary["HS_whole_run_time_change_percent"] = 100 * (
            hs["whole_run_through_flush_us"] / soft["whole_run_through_flush_us"] - 1
        )
        columns = [
            "placement",
            "measured_read_us",
            "warmup_us",
            "paid_flush_us",
            "whole_run_through_flush_us",
            "measured_memory_reads",
            "total_memory_reads",
            "total_memory_writes",
            "physical_array_commands",
        ]
        with (out / "summary.csv").open("w", newline="") as stream:
            writer = csv.DictWriter(stream, fieldnames=columns)
            writer.writeheader()
            for row in rows:
                item = {k: row[k] for k in columns if k in row}
                item.update(
                    measured_memory_reads=row["measured_memory"]["numReads"],
                    total_memory_reads=row["cumulative"]["total"]["memory"]["numReads"],
                    total_memory_writes=row["cumulative"]["total"]["memory"][
                        "numWrites"
                    ],
                )
                writer.writerow(item)
    (out / "summary.json").write_text(json.dumps(summary, indent=2) + "\n")
    print(out / "summary.json", flush=True)
    return 0 if passed else 1


if __name__ == "__main__":
    raise SystemExit(main())

#!/usr/bin/env python3
"""Small-first Blackscholes full-system runner with a common pre-ROI checkpoint."""

from pathlib import Path
import argparse, datetime, hashlib, importlib.util, json, math, re, resource, subprocess

ROOT = Path(__file__).resolve().parents[1]
p = argparse.ArgumentParser()
p.add_argument("--fixture", type=Path, required=True)
p.add_argument("--source", type=Path)
p.add_argument(
    "--designs",
    nargs="+",
    choices=["stock4", "native4", "compactR2"],
    default=["stock4", "native4"],
)
p.add_argument("--set-admission", action="store_true")
p.add_argument("--victim-head-escape", action="store_true")
p.add_argument("--implicit32", action="store_true")
p.add_argument("--binary", type=Path)
p.add_argument("--build-manifest", type=Path)
p.add_argument("--timeout", type=int, default=1800)
a = p.parse_args()


def read(p):
    return json.loads(p.read_text())


def sha(p):
    return hashlib.file_digest(p.open("rb"), "sha256").hexdigest()


f = read(a.fixture)
assert f["benchmark"] == "blackscholes" and f["threads"] == 4
kernel = Path(f["kernel"])
image = Path(f["root_image"])
script = Path(f["guest_script"])
wm = Path(f.get("workload_manifest", str(a.fixture.resolve())))
assert (
    sha(kernel) == f["kernel_sha256"]
    and sha(image) == f["root_image_sha256"]
    and sha(script) == f["guest_script_sha256"]
)
spec = importlib.util.spec_from_file_location("fp", ROOT / "scripts/fingerprints.py")
fp = importlib.util.module_from_spec(spec)
spec.loader.exec_module(fp)
binary = (a.binary or ROOT / "gem5/build/PACT_RUBY_X86/gem5.opt").resolve()
build = read(a.build_manifest or ROOT / "results/build-manifest-PACT_RUBY_X86.json")
assert (
    fp.native_fingerprint() == build["native_source_fingerprint"]
    and sha(binary) == build["binary_sha256"]
)
out = (
    ROOT
    / "results"
    / (
        "parsec-"
        + datetime.datetime.now(datetime.timezone.utc).strftime("%Y%m%dT%H%M%S%fZ")
    )
)
out.mkdir(parents=True)
cfg = ROOT / "configs/full_system.py"
factory = ROOT / "configs/native_factory.py"


def no_core():
    resource.setrlimit(resource.RLIMIT_CORE, (0, 0))


def launch(dest, mode, design, checkpoint):
    dest.mkdir()
    args = [
        str(binary),
        "--debug-flags=PseudoInst,WorkItems",
        "-d",
        str(dest),
        str(cfg),
        "--kernel",
        str(kernel),
        "--disk-image",
        str(image),
        "--guest-script",
        str(script),
        "--workload-manifest",
        str(wm),
        "--mode",
        mode,
        "--design",
        design,
        "--checkpoint-dir",
        str(checkpoint),
    ]
    if a.set_admission:
        args.append("--set-admission")
    if a.victim_head_escape and design != "stock4":
        args.append("--victim-head-escape")
    if a.implicit32 and design != "stock4":
        args.append("--implicit32")
    l = {
        "status": "running",
        "args": args,
        "native_build": build,
        "fixture_sha256": sha(a.fixture),
        "config_sha256": sha(cfg),
        "factory_sha256": sha(factory),
        "mode": mode,
        "design": design,
        "victim_head_escape": a.victim_head_escape and design != "stock4",
    }
    (dest / "launch.json").write_text(json.dumps(l, indent=2) + "\n")
    with (dest / "run.log").open("w") as log:
        try:
            code = subprocess.run(
                args,
                stdout=log,
                stderr=subprocess.STDOUT,
                preexec_fn=no_core,
                timeout=a.timeout,
            ).returncode
        except subprocess.TimeoutExpired:
            code = 124
    l.update(status="completed" if code == 0 else "failed", exit_code=code)
    (dest / "launch.json").write_text(json.dumps(l, indent=2) + "\n")
    return l


if a.source:
    source = a.source.resolve()
else:
    source = out / "source"
    l = launch(source, "make", "native4", source / "cold-checkpoint")
    assert l["exit_code"] == 0, "Source failed; retained logs identify the cause"
identity = read(source / "checkpoint-identity.json")
checkpoint = Path(identity["checkpoint_dir"])
assert (
    identity["disk_sha256"] == f["root_image_sha256"]
    and identity["kernel_sha256"] == f["kernel_sha256"]
    and identity["guest_script_sha256"] == f["guest_script_sha256"]
)
assert identity["workload_manifest_sha256"] == sha(wm)
source_log = (source / "run.log").read_text()
assert (
    "pseudo_inst::workbegin(" not in source_log
    and identity["checkpoint_phase"] == "before-workbegin"
)
for name, h in identity["files"].items():
    assert sha(checkpoint / name) == h
proof = [
    json.loads(line.removeprefix("PACT_COLD_EMPTY "))
    for line in source_log.splitlines()
    if line.startswith("PACT_COLD_EMPTY ")
]
assert [x["phase"] for x in proof] == ["source-prepare", "source-serialize"] and all(
    x["cache_record_bytes"] == 0 and x["native_banks"] == 4 for x in proof
)
input_path = Path(f["input_file"])
assert sha(input_path) == f["input_sha256"]
input_lines = input_path.read_text().splitlines()
count = int(input_lines[0])
expected = [float(x.split()[-1]) for x in input_lines[1:]]
assert len(expected) == count == f["options"]
rows = []
for design in a.designs:
    dest = out / design
    l = launch(dest, "restore", design, checkpoint)
    row = {"design": design, "exit_code": l["exit_code"], "status": "failed"}
    if l["exit_code"] == 0:
        r = read(dest / "fs-result.json")
        console = (dest / "system.pc.com_1.device").read_text()
        assert console.count("PREBUILT_APPLICATION_PASS") == 1
        text = console.split("PREBUILT_OUTPUT_BEGIN\n")[1].split("PREBUILT_OUTPUT_END")[
            0
        ]
        lines = text.splitlines()
        values = [float(x) for x in lines[1:]]
        assert int(lines[0]) == len(values) == count and all(map(math.isfinite, values))
        error = max(abs(x - y) for x, y in zip(values, expected))
        assert error < 1e-4
        digest = hashlib.sha256(text.encode()).hexdigest()
        assert re.findall(r"^([a-f0-9]{64})\s+prices.txt\s*$", console, re.M) == [
            digest
        ]
        events = r["events"]
        assert (
            [x["cause"] for x in events]
            == ["workbegin", "workend", "m5_exit instruction encountered"]
            and r["restored_tick"] == identity["checkpoint_tick"]
            and events[1]["tick"] - events[0]["tick"] == r["ROI_ticks"]
        )
        fresh = [
            json.loads(line.removeprefix("PACT_COLD_EMPTY "))
            for line in (dest / "run.log").read_text().splitlines()
            if line.startswith("PACT_COLD_EMPTY ")
        ]
        assert (
            len(fresh) == 1
            and fresh[0]["phase"] == "receiver-fresh"
            and fresh[0]["cache_record_bytes"] == 0
        )
        assert len(r["flushes"]) == (0 if design == "stock4" else 4)
        row.update(
            status="passed",
            options=count,
            max_absolute_error=error,
            complete_output_sha256=digest,
            ROI_ticks=r["ROI_ticks"],
            prelude_ticks=r["prelude_ticks"],
            physical_llc_bytes=r["physical_llc_bytes"],
            same_architectural_checkpoint=True,
            full_physical_resource_audit=False,
        )
    rows.append(row)
    (dest / "output-check.json").write_text(json.dumps(row, indent=2) + "\n")
    print(design + ": " + row["status"], flush=True)
summary = {
    "status": "passed" if all(x["status"] == "passed" for x in rows) else "failed",
    "benchmark": "blackscholes",
    "input": f["input"],
    "threads": 4,
    "cases": rows,
    "native_build": build,
    "fixture_sha256": sha(a.fixture),
    "source_identity_sha256": sha(source / "checkpoint-identity.json"),
    "SOTA_claim": False,
    "scope": "Full output/actual ROI/common cold start checks. test input is correctness only. Physical resource,energy,area and paper-condition audits remain separate; no SOTA inference.",
}
(out / "summary.json").write_text(json.dumps(summary, indent=2) + "\n")
print(str(out / "summary.json"))
assert summary["status"] == "passed"

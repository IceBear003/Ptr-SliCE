#!/usr/bin/env python3
"""Run portable small probes and retain per-case commands, identities, output and exit code."""

from pathlib import Path
import argparse, datetime, hashlib, importlib.util, json, resource, subprocess

ROOT = Path(__file__).resolve().parents[1]
p = argparse.ArgumentParser()
p.add_argument("--binary", type=Path)
p.add_argument("--build-manifest", type=Path)
p.add_argument("--matrix", type=Path, default=ROOT / "benchmarks/small.json")
p.add_argument("--timeout", type=int, default=180)
a = p.parse_args()
spec = importlib.util.spec_from_file_location("fp", ROOT / "scripts/fingerprints.py")
fp = importlib.util.module_from_spec(spec)
spec.loader.exec_module(fp)


def sha(p):
    return hashlib.file_digest(p.open("rb"), "sha256").hexdigest()


binary = (a.binary or ROOT / "gem5/build/PACT_RUBY_X86/gem5.opt").resolve()
manifest = a.build_manifest or ROOT / "results/build-manifest-PACT_RUBY_X86.json"
build = json.loads(manifest.read_text())
assert (
    build["native_source_fingerprint"] == fp.native_fingerprint()
    and sha(binary) == build["binary_sha256"]
)
out = (
    ROOT
    / "results"
    / (
        "small-"
        + datetime.datetime.now(datetime.timezone.utc).strftime("%Y%m%dT%H%M%S%fZ")
    )
)
out.mkdir(parents=True)
rows = []


def no_core():
    resource.setrlimit(resource.RLIMIT_CORE, (0, 0))


for case in json.loads(a.matrix.read_text())["cases"]:
    dest = out / case["name"]
    dest.mkdir()
    args = [str(binary), "-d", str(dest), str(ROOT / "configs/small.py"), *case["args"]]
    launch = {
        "status": "running",
        "args": args,
        "native_build": build,
        "config_sha256": sha(ROOT / "configs/small.py"),
        "factory_sha256": sha(ROOT / "configs/native_factory.py"),
    }
    (dest / "launch.json").write_text(json.dumps(launch, indent=2) + "\n")
    with (dest / "run.log").open("w") as log:
        try:
            code = subprocess.run(
                args,
                stdout=log,
                stderr=subprocess.STDOUT,
                timeout=a.timeout,
                preexec_fn=no_core,
            ).returncode
        except subprocess.TimeoutExpired:
            code = 124
    result = (
        json.loads((dest / "result.json").read_text())
        if (dest / "result.json").exists()
        else None
    )
    passed = code == 0 and result is not None and result["status"] == "passed"
    launch.update(status="passed" if passed else "failed", exit_code=code)
    (dest / "launch.json").write_text(json.dumps(launch, indent=2) + "\n")
    rows.append(
        {
            "case": case["name"],
            "status": launch["status"],
            "exit_code": code,
            "result": result,
        }
    )
    print(case["name"] + ": " + launch["status"], flush=True)
summary = {
    "status": "passed" if all(r["status"] == "passed" for r in rows) else "failed",
    "kind": "directed_correctness_only",
    "SOTA_claim": False,
    "cases": rows,
    "native_build": build,
}
(out / "summary.json").write_text(json.dumps(summary, indent=2) + "\n")
print(str(out / "summary.json"))
assert summary["status"] == "passed"

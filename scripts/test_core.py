#!/usr/bin/env python3
"""Fast independent core/ECC/TBE/codec checks; no gem5 download required."""

from pathlib import Path
import argparse, datetime, hashlib, json, os, subprocess, time

ROOT = Path(__file__).resolve().parents[1]
p = argparse.ArgumentParser()
p.add_argument("--cxx", default=os.environ.get("CXX", "c++"))
p.add_argument("--sanitize", action="store_true")
p.add_argument("--tests", nargs="+")
a = p.parse_args()
out = (
    ROOT
    / "results"
    / (
        "core-"
        + datetime.datetime.now(datetime.timezone.utc).strftime("%Y%m%dT%H%M%S%fZ")
    )
)
out.mkdir(parents=True)


def sha(f):
    return hashlib.file_digest(f.open("rb"), "sha256").hexdigest()


records = []
for name in a.tests or [
    "core_test",
    "state_test",
    "plan_commit_test",
    "tbe_ram_test",
    "tbe_image_test",
    "shared_custody_test",
    "victim_drain_test",
    "release_plan_test",
    "write_semantics_test",
    "directory_notify_test",
    "implicit32_codec_test",
]:
    source = ROOT / "tests" / (name + ".cc")
    binary = out / name
    args = [
        a.cxx,
        "-std=c++20",
        "-O1" if a.sanitize else "-O2",
        "-g",
        "-I",
        str(ROOT / "core"),
        str(source),
        "-o",
        str(binary),
    ]
    if a.sanitize:
        args += ["-fsanitize=address,undefined", "-fno-omit-frame-pointer"]
    began = time.monotonic()
    with (out / (name + ".build.log")).open("w") as log:
        subprocess.run(
            args, stdout=log, stderr=subprocess.STDOUT, check=True, timeout=600
        )
    with (out / (name + ".run.log")).open("w") as log:
        subprocess.run(
            [str(binary)], stdout=log, stderr=subprocess.STDOUT, check=True, timeout=600
        )
    records.append(
        {
            "test": name,
            "status": "passed",
            "elapsed_s": time.monotonic() - began,
            "source_sha256": sha(source),
            "binary_sha256": sha(binary),
            "run_log_sha256": sha(out / (name + ".run.log")),
        }
    )
    print(name + ": passed", flush=True)
summary = {
    "status": "passed",
    "kind": "core_correctness_only",
    "sanitize": a.sanitize,
    "compiler": subprocess.check_output([a.cxx, "--version"], text=True).splitlines()[
        0
    ],
    "tests": records,
    "SOTA_claim": False,
}
(out / "summary.json").write_text(json.dumps(summary, indent=2) + "\n")
print(str(out / "summary.json"))

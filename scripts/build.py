#!/usr/bin/env python3
"""Build only the independently cloned, version-pinned official gem5 tree."""

from pathlib import Path
import argparse
import json
import os
import subprocess
from datetime import datetime, timezone
from fingerprints import native_fingerprint, binary_fingerprint

ROOT = Path(__file__).resolve().parents[1]
parser = argparse.ArgumentParser()
parser.add_argument("-j", type=int, default=2)
parser.add_argument(
    "--target",
    choices=["PACT", "PACT_X86", "PACT_RUBY_X86"],
    default="PACT",
    help="Packet-only PACT, x86 PACT_X86, or Ruby-enabled PACT_RUBY_X86",
)
parser.add_argument("--cxx", help="Compiler environment override, e.g. /usr/bin/g++-13")
parser.add_argument(
    "--cc", help="C compiler environment override, e.g. /usr/bin/gcc-13"
)
args = parser.parse_args()
upstream = json.loads((ROOT / "upstream.json").read_text())
if not (ROOT / "gem5/.git").exists():
    subprocess.run(
        [
            "git",
            "clone",
            "--depth",
            "1",
            "--branch",
            upstream["tag"],
            upstream["upstream"],
            str(ROOT / "gem5"),
        ],
        check=True,
    )
commit = subprocess.check_output(
    ["git", "rev-parse", "HEAD"], cwd=ROOT / "gem5", text=True
).strip()
if commit != upstream["commit"]:
    raise RuntimeError("Gem5 commit differs from upstream.json")
if subprocess.run(["git", "diff", "--quiet"], cwd=ROOT / "gem5").returncode:
    raise RuntimeError(
        "Tracked upstream changes exist; preserve them and use a clean pinned tree"
    )
subprocess.run(["python3", str(ROOT / "scripts/install_overlay.py")], check=True)
environment = os.environ.copy()
if args.cxx:
    environment["CXX"] = args.cxx
if args.cc:
    environment["CC"] = args.cc
before = native_fingerprint()
extra = []
if args.target == "PACT_RUBY_X86":
    extra = [f'EXTRAS={ROOT / "protocol-extra"}']
    # A changed defconfig is not automatically applied to an existing build.
    # Explicitly add our protocol while retaining the legacy MESI reference.
    subprocess.run(
        [
            "scons",
            "setconfig",
            f"build/{args.target}",
            *extra,
            "RUBY_PROTOCOL_PACT_MLC=y",
            "RUBY_PROTOCOL_MESI_Two_Level=y",
            "RUBY_PROTOCOL_PACT_MLC_NATIVE=y",
            "RUBY_PROTOCOL_MESI_Three_Level=y",
            "USE_MULTIPLE_PROTOCOLS=y",
            "PROTOCOL=MESI_Two_Level",
        ],
        cwd=ROOT / "gem5",
        env=environment,
        check=True,
    )
subprocess.run(
    [
        "scons",
        f"build/{args.target}/gem5.opt",
        *extra,
        f"-j{args.j}",
        "--linker=gold",
        "--without-tcmalloc",
    ],
    cwd=ROOT / "gem5",
    env=environment,
    check=True,
)
if native_fingerprint() != before:
    raise RuntimeError("Native sources changed during build; rebuild the target")
manifest = {
    "target": args.target,
    "native_source_fingerprint": before,
    "binary_sha256": binary_fingerprint(ROOT / f"gem5/build/{args.target}/gem5.opt"),
    "build_config_sha256": binary_fingerprint(
        ROOT / f"gem5/build/{args.target}/gem5.build/config"
    ),
    "upstream_commit": commit,
    "timestamp_utc": datetime.now(timezone.utc).isoformat(),
}
(ROOT / "results").mkdir(exist_ok=True)
(ROOT / "results" / f"build-manifest-{args.target}.json").write_text(
    json.dumps(manifest, indent=2) + "\n"
)

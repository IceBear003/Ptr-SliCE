#!/usr/bin/env python3
"""Install the experiment adapter on a copy of a licensed SPEC guest root."""

import argparse
import json
from pathlib import Path, PurePosixPath
import re
import shutil
import subprocess

from fingerprints import binary_fingerprint as sha
from prepare_fs_smoke import ROOT, build_marker


def guest_path(name):
    path = PurePosixPath(name)
    if not re.fullmatch(r"/[a-zA-Z0-9_./+-]+", name) or ".." in path.parts:
        raise argparse.ArgumentTypeError(
            "Use an absolute guest path without spaces or '..'"
        )
    return str(path)


def prepare(args):
    out = args.out.resolve()
    kernel = args.kernel.resolve(strict=True)
    base = args.root_image.resolve(strict=True)
    validator = args.validator.resolve(strict=True)
    result = guest_path(args.run_dir + "/" + args.result)
    out.mkdir(parents=True)
    disk = out / "root.ext4"
    subprocess.run(
        ["cp", "--reflink=auto", "--sparse=always", str(base), str(disk)], check=True
    )

    def debug(command, writable=False):
        return subprocess.run(
            ["debugfs", *(["-w"] if writable else []), "-R", command, str(disk)],
            cwd=out,
            capture_output=True,
            check=True,
        )

    def extract(guest, local):
        debug(f"dump {guest} {local}")
        path = out / local
        if not path.is_file() or not path.stat().st_size:
            raise ValueError(f"Guest file missing or empty: {guest}")
        return path

    commands = extract(f"{args.run_dir}/speccmds.cmd", "licensed-speccmds.cmd")
    compares = extract(f"{args.run_dir}/compare.cmd", "licensed-compare.cmd")
    binary = extract(args.executable, "licensed-executable")
    build_marker(out / "marker")
    guest = out / "guest.sh"
    shutil.copyfile(ROOT / "helpers/fs_guest.sh", guest)
    shutil.copyfile(validator, out / "validate.sh").chmod(0o755)
    run = out / "run.sh"
    run.write_text(f"""#!/bin/sh
set -eu
export OMP_NUM_THREADS=1 OMP_THREAD_LIMIT=1
exec taskset -c 0 {args.spec_root}/bin/specinvoke speccmds.cmd
""")
    run.chmod(0o755)
    boot = out / "boot.sh"
    boot.write_text(f"""#!/bin/bash
set -e
cd {args.spec_root}
source ./shrc
cd {args.run_dir}
rm -f -- {result}
/opt/ptrslice/marker checkpoint
/bin/sh /opt/ptrslice/guest.sh /opt/ptrslice/run.sh /opt/ptrslice/validate.sh {result}
while :; do sleep 100; done
""")
    boot.chmod(0o755)
    debug("mkdir /opt", True)
    debug("mkdir /opt/ptrslice", True)
    for source, target in (
        ("marker", "/opt/ptrslice/marker"),
        ("guest.sh", "/opt/ptrslice/guest.sh"),
        ("run.sh", "/opt/ptrslice/run.sh"),
        ("validate.sh", "/opt/ptrslice/validate.sh"),
        ("boot.sh", args.boot_hook),
    ):
        debug(f"rm {target}", True)
        debug(f"write {source} {target}", True)
        installed = extract(target, "installation-check")
        if sha(installed) != sha(out / source):
            raise ValueError(f"Guest injection differs for {target}")
        installed.unlink()
    fixture = out / "fixture.json"
    fixture.write_text(
        json.dumps(
            {
                "guest_protocol": "ptrslice-fs-v1",
                "benchmark": args.benchmark,
                "input": args.input,
                "threads": 1,
                "copies": 1,
                "kernel": str(kernel),
                "kernel_sha256": sha(kernel),
                "root_image": str(disk),
                "root_image_sha256": sha(disk),
                "guest_script": str(guest),
                "guest_script_sha256": sha(guest),
                "guest_run_dir": args.run_dir,
                "guest_result": result,
                "guest_boot_hook": args.boot_hook,
                "speccmds_sha256": sha(commands),
                "compare_cmd_sha256": sha(compares),
                "spec_executable_sha256": sha(binary),
                "guest_validator_sha256": sha(validator),
                "expected_result_sha256": args.expected_result_sha256,
            },
            indent=2,
        )
        + "\n"
    )
    for path in (commands, compares, binary):
        path.unlink()
    print(fixture)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--kernel", type=Path, required=True)
    parser.add_argument(
        "--root-image",
        type=Path,
        required=True,
        help="Unpartitioned ext4 root with installed SPEC and runsetup output",
    )
    parser.add_argument("--spec-root", type=guest_path, required=True)
    parser.add_argument("--run-dir", type=guest_path, required=True)
    parser.add_argument("--executable", type=guest_path, required=True)
    parser.add_argument(
        "--validator",
        type=Path,
        required=True,
        help="Guest shell script with the official output check",
    )
    parser.add_argument(
        "--result",
        required=True,
        help="Fresh non-empty output file relative to --run-dir",
    )
    parser.add_argument("--benchmark", choices=["505.mcf_r", "557.xz_r"], required=True)
    parser.add_argument("--input", choices=["test", "train", "ref"], default="test")
    parser.add_argument(
        "--boot-hook",
        type=guest_path,
        default="/root/.bashrc",
        help="Path invoked exactly once by the guest boot launcher",
    )
    parser.add_argument(
        "--expected-result-sha256",
        help="Optional digest from an independently validated execution",
    )
    parser.add_argument("--out", type=Path, required=True)
    args = parser.parse_args()
    if args.result.startswith("/") or args.result in ("", "."):
        parser.error("--result must be a file relative to --run-dir")
    if args.expected_result_sha256 and not re.fullmatch(
        "[0-9a-f]{64}", args.expected_result_sha256
    ):
        parser.error("Expected a lowercase SHA-256 digest")
    try:
        prepare(args)
    except (OSError, ValueError, subprocess.CalledProcessError) as error:
        parser.exit(1, f"SPEC fixture: {error}\n")

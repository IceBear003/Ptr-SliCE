#!/usr/bin/env python3
"""Build a script-only derived fixture from the checksum-pinned official PARSEC disk."""

from pathlib import Path
import argparse, base64, datetime, hashlib, json, shutil, struct, subprocess, tarfile

ROOT = Path(__file__).resolve().parents[1]
p = argparse.ArgumentParser()
p.add_argument("--image", type=Path, required=True)
p.add_argument("--kernel", type=Path, required=True)
p.add_argument("--input", choices=["test", "simsmall", "simlarge"], default="test")
p.add_argument("--out", type=Path)
a = p.parse_args()
assert shutil.which("debugfs") and shutil.which(
    "cc"
), "Install e2fsprogs and a C compiler"
image = a.image.resolve()
kernel = a.kernel.resolve()
out = (a.out or ROOT / "workloads" / ("blackscholes-" + a.input + "-t4")).resolve()
assert not out.exists(), "Use a new fixture directory"
out.mkdir(parents=True)


def sha(p):
    return hashlib.file_digest(p.open("rb"), "sha256").hexdigest()


assert (
    sha(kernel) == "f1a296c98297e5b04b621ca0ad0eeddd2a916153613ffd5e5fd629deff5dcfc2"
), "Kernel identity differs"
print("Checking official24GiB image identity...", flush=True)
assert image.stat().st_size == 25769803776
assert (
    hashlib.file_digest(image.open("rb"), "md5").hexdigest()
    == "19131e62c5b10f137948ec5975391477"
), "Official image MD5 differs"
with image.open("rb") as f:
    mbr = f.read(512)
assert mbr[510:512] == b"\x55\xaa" and mbr[450] == 0x83
start, count = struct.unpack_from("<II", mbr, 454)
assert start == 2048 and count == 50327552
root = out / "root.ext4"
print("Creating sparse derived partition...", flush=True)
with image.open("rb") as source, root.open("xb") as dest:
    source.seek(start * 512)
    remaining = count * 512
    while remaining:
        chunk = source.read(min(8 * 1024 * 1024, remaining))
        assert chunk
        if chunk == bytes(len(chunk)):
            dest.seek(len(chunk), 1)
        else:
            dest.write(chunk)
        remaining -= len(chunk)
    dest.truncate(count * 512)


def dump(src, name):
    dest = out / name
    dest.parent.mkdir(parents=True, exist_ok=True)
    subprocess.run(
        ["debugfs", "-R", f"dump {src} {dest.name}", str(root)],
        cwd=dest.parent,
        stdout=subprocess.DEVNULL,
        stderr=subprocess.PIPE,
        check=True,
    )
    assert dest.is_file() and dest.stat().st_size > 0, src
    return dest


base = "/home/gem5/parsec-benchmark"
binary_guest = (
    base + "/pkgs/apps/blackscholes/inst/amd64-linux.gcc-hooks/bin/blackscholes"
)
binary = dump(binary_guest, "original-blackscholes")
old_dl = dump("/lib/x86_64-linux-gnu/libdl-2.27.so", "libdl-2.27.so")
archive_guest = base + "/pkgs/apps/blackscholes/inputs/input_" + a.input + ".tar"
archive = dump(archive_guest, "input.tar")
inputs = out / "input"
inputs.mkdir()
with tarfile.open(archive) as t:
    t.extractall(inputs, filter="data")
filename = {"test": "in_4.txt", "simsmall": "in_4K.txt", "simlarge": "in_64K.txt"}[
    a.input
]
input_file = inputs / filename
options = int(input_file.read_text().splitlines()[0])
helper = out / "pre-roi.so"
subprocess.run(
    [
        "cc",
        "-shared",
        "-fPIC",
        "-O2",
        "-Wall",
        "-Wextra",
        "-Werror",
        "-o",
        str(helper),
        str(ROOT / "helpers/pre_roi.c"),
        "-Wl,--no-as-needed",
        str(old_dl),
    ],
    check=True,
)
version = subprocess.check_output(["readelf", "--version-info", str(helper)], text=True)
assert "GLIBC_2.34" not in version
script = out / "guest.sh"
script.write_text(
    "\n".join(
        [
            "#!/bin/bash",
            "set -eu",
            "export LC_ALL=C",
            "task_dir=$(mktemp -d /tmp/ptrslice-XXXXXX)",
            'cd "$task_dir"',
            "base64 -d > pre-roi.so <<'PTRSLICE_HELPER'",
            base64.b64encode(helper.read_bytes()).decode(),
            "PTRSLICE_HELPER",
            f"echo '{sha(helper)}  pre-roi.so' | sha256sum -c -",
            f"echo '{sha(binary)}  {binary_guest}' | sha256sum -c -",
            f"echo '{sha(archive)}  {archive_guest}' | sha256sum -c -",
            f"tar -xf {archive_guest}",
            "export LD_LIBRARY_PATH="
            + base
            + "/pkgs/libs/hooks/inst/amd64-linux.gcc-hooks/lib",
            f'LD_PRELOAD="$task_dir/pre-roi.so" {binary_guest} 4 {filename} prices.txt > benchmark.stdout 2> benchmark.stderr',
            "cat benchmark.stdout",
            "cat benchmark.stderr",
            "sha256sum prices.txt",
            "echo PREBUILT_OUTPUT_BEGIN",
            "cat prices.txt",
            "echo PREBUILT_OUTPUT_END",
            "echo PREBUILT_APPLICATION_PASS",
            "m5 exit",
        ]
    )
    + "\n"
)
launcher = out / "root-bashrc"
launcher.write_text("#!/bin/bash\n/bin/bash /root/ptrslice-run.sh\n")
subprocess.run(
    ["debugfs", "-w", "-R", "rm /root/.bashrc", str(root)],
    capture_output=True,
    check=True,
)
for src, guest in [(script, "/root/ptrslice-run.sh"), (launcher, "/root/.bashrc")]:
    result = subprocess.run(
        ["debugfs", "-w", "-R", f"write {src.name} {guest}", str(root)],
        cwd=out,
        capture_output=True,
        text=True,
        check=True,
    )
    assert "Allocated inode" in result.stdout, (result.stdout, result.stderr)
recheck = dump(binary_guest, "rechecked-blackscholes")
assert sha(recheck) == sha(binary)
manifest = {
    "status": "prepared",
    "created_utc": datetime.datetime.now(datetime.timezone.utc).isoformat(),
    "benchmark": "blackscholes",
    "input": a.input,
    "threads": 4,
    "options": options,
    "kernel": str(kernel),
    "kernel_sha256": sha(kernel),
    "root_image": str(root),
    "root_image_sha256": sha(root),
    "guest_script": str(script),
    "guest_script_sha256": sha(script),
    "input_file": str(input_file),
    "input_sha256": sha(input_file),
    "binary_sha256": sha(binary),
    "helper_sha256": sha(helper),
    "official_image_md5": "19131e62c5b10f137948ec5975391477",
    "source_image_sha256": "581f15b067019245377fa0a03ead430b9ce6cbc9674148aa9fbd5c091e3489b5",
    "scope": "Original benchmark/inputs/libraries retained. Only root login launcher and experiment script changed; extra exit before original workbegin. No live functional m5 readfile/writefile.",
}
(out / "fixture.json").write_text(json.dumps(manifest, indent=2) + "\n")
print(str(out / "fixture.json"))

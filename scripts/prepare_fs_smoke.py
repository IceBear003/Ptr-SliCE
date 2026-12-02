#!/usr/bin/env python3
"""Build a minimal bootable full-system fixture with no licensed inputs."""

import argparse
import json
import re
import shutil
import subprocess
from pathlib import Path

from fingerprints import binary_fingerprint as sha

ROOT = Path(__file__).resolve().parents[1]
GAP_COMMIT = "941462c7c42e786e4e006a9211b0576ef78d23f7"
COREMARK_COMMIT = "1f483d5b8316753a742cbf5590caf5bd0a4e4777"


def coremark_signature(output):
    # The guest kernel can insert this UART warning in the middle of a line.
    output = output.replace("serial8250: too much work for irq4\n", "")
    fields = re.findall(
        r"^(seedcrc|\[0\]crc(?:list|matrix|state|final))[ \t]*:[ \t]*(0x[0-9a-f]{4})$",
        output,
        re.M,
    )
    if (
        len(fields) != 5
        or len(dict(fields)) != 5
        or re.search(r"(?im)^\[\d+\]ERROR", output)
    ):
        raise ValueError("CoreMark's five CRC fields did not validate")
    return dict(fields)


def build_coremark(out, source, binary):
    repo = source.resolve(strict=True)
    commit = subprocess.check_output(
        ["git", "-C", str(repo), "rev-parse", "HEAD"], text=True
    ).strip()
    if (
        commit != COREMARK_COMMIT
        or subprocess.run(
            ["git", "-C", str(repo), "diff", "--quiet", "HEAD"]
        ).returncode
    ):
        raise ValueError(
            f"Expected an unmodified CoreMark checkout at {COREMARK_COMMIT}"
        )
    port = repo / "posix"
    flags = [
        "-O2",
        "-I",
        str(repo),
        "-I",
        str(port),
        '-DFLAGS_STR="-O2 -static; fixed validation input"',
        "-DSEED_METHOD=SEED_VOLATILE",
        "-DVALIDATION_RUN=1",
        "-DITERATIONS=32",
    ]
    kernel_sources = [
        repo / name
        for name in ("core_list_join.c", "core_matrix.c", "core_state.c", "core_util.c")
    ] + [port / "core_portme.c"]
    control = out / "coremark-reference"
    subprocess.run(
        [
            "cc",
            "-static",
            *flags,
            "-o",
            str(control),
            str(repo / "core_main.c"),
            *map(str, kernel_sources),
        ],
        check=True,
    )
    expected = coremark_signature(subprocess.check_output([str(control)], text=True))
    main_object = out / "coremark-main.o"
    subprocess.run(
        [
            "cc",
            *flags,
            "-Dmain=ptrslice_coremark_main",
            "-c",
            str(repo / "core_main.c"),
            "-o",
            str(main_object),
        ],
        check=True,
    )
    build_guest_binary(
        binary,
        ROOT / "benchmarks/fs-coremark.c",
        *flags,
        "-D_GNU_SOURCE",
        str(main_object),
        *map(str, kernel_sources),
        "-Wl,--wrap=start_time,--wrap=stop_time",
    )
    return {
        "benchmark": "coremark",
        "input": "2k-validation-32-iterations",
        "threads": 1,
        "upstream_commit": commit,
        "iterations": 32,
        "expected_crc": expected,
    }


def build_guest_binary(path, source, *options, libraries=()):
    gem5 = ROOT / "gem5"
    util = gem5 / "util/m5/src"
    subprocess.run(
        [
            "cc",
            "-O2",
            "-static",
            "-no-pie",
            *options,
            "-I",
            str(gem5 / "include"),
            "-I",
            str(util),
            "-o",
            str(path),
            str(source),
            str(util / "m5_mmap.c"),
            str(util / "abi/x86/m5op.S"),
            str(util / "abi/x86/m5op_addr.S"),
            *libraries,
        ],
        check=True,
    )


def prepare(args):
    out = args.out.resolve()
    kernel = args.kernel.resolve(strict=True)
    busybox = args.busybox.resolve(strict=True)
    out.mkdir(parents=True)
    tree = out / "root"
    for path in ("bin", "dev", "proc", "sbin", "sys", "tmp", "opt/ptrslice"):
        (tree / path).mkdir(parents=True)
    app = tree / "opt/ptrslice"
    shutil.copyfile(busybox, tree / "bin/busybox").chmod(0o755)
    for cmd in ("sh", "mount", "sleep"):
        (tree / "bin" / cmd).symlink_to("busybox")
    if args.gapbs:
        gap = args.gapbs.resolve(strict=True)
        commit = subprocess.check_output(
            ["git", "-C", str(gap), "rev-parse", "HEAD"], text=True
        ).strip()
        if (
            commit != GAP_COMMIT
            or subprocess.run(
                ["git", "-C", str(gap), "diff", "--quiet", "HEAD", "--", "src"]
            ).returncode
        ):
            raise ValueError(f"Expected an unmodified GAPBS src tree at {GAP_COMMIT}")
        obj = out / "gap-bfs.o"
        subprocess.run(
            [
                "c++",
                "-std=c++11",
                "-O3",
                "-Dmain=ptrslice_gap_main",
                "-Werror=return-type",
                "-c",
                str(gap / "src/bfs.cc"),
                "-o",
                str(obj),
            ],
            check=True,
        )
        converter = out / "gap-converter"
        graph = app / "graph.sg"
        subprocess.run(
            [
                "c++",
                "-std=c++11",
                "-O3",
                str(gap / "src/converter.cc"),
                "-o",
                str(converter),
            ],
            check=True,
        )
        subprocess.run([str(converter), "-g", "10", "-b", str(graph)], check=True)
        build_guest_binary(
            app / "smoke",
            ROOT / "benchmarks/fs-gap-bfs.cc",
            str(obj),
            libraries=("-lstdc++",),
        )
        fixture_kind = {
            "benchmark": "gapbs-bfs",
            "input": "kron-g10-root0-n1",
            "threads": 1,
            "upstream_commit": commit,
            "graph_sha256": sha(graph),
        }
    elif args.coremark:
        fixture_kind = build_coremark(out, args.coremark, app / "smoke")
    elif args.disk_read:
        sample = app / "dma-input.bin"
        sample.write_bytes(bytes((i ^ (i >> 8)) & 255 for i in range(64 * 1024)))
        expected = sha(sample)
        build_guest_binary(
            app / "smoke",
            ROOT / "benchmarks/fs-disk-read.c",
            "-D_GNU_SOURCE",
            f'-DEXPECTED_SHA256="{expected}"',
        )
        fixture_kind = {
            "benchmark": "ptrslice-fs-disk-read",
            "input": "64KiB-aligned-direct-read",
            "threads": 1,
            "expected_result_sha256": expected,
        }
    else:
        build_guest_binary(app / "smoke", ROOT / "benchmarks/fs-smoke.c", "-pthread")
        expected = "".join(
            f"{32768 * (32767 + 2 * index) // 2}\n" for index in range(4)
        )
        (app / "expected.txt").write_text(expected)
        fixture_kind = {
            "benchmark": "ptrslice-fs-smoke",
            "input": "1MiB-array",
            "threads": 4,
            "expected_result_sha256": sha(app / "expected.txt"),
        }
    guest = tree / "sbin/init"
    guest.write_text("""#!/bin/sh
export PATH=/bin
mount -t devtmpfs dev /dev
exec </dev/console >/dev/console 2>&1
mount -t proc proc /proc
mount -t sysfs sys /sys
/opt/ptrslice/smoke
while :; do sleep 100; done
""")
    guest.chmod(0o755)
    disk = out / "root.ext4"
    subprocess.run(
        [
            "mke2fs",
            "-q",
            "-t",
            "ext4",
            "-O",
            "^metadata_csum_seed,^orphan_file",
            "-d",
            str(tree),
            str(disk),
            "64M",
        ],
        check=True,
    )
    fixture = out / "fixture.json"
    fixture.write_text(
        json.dumps(
            {
                "guest_protocol": "ptrslice-fs-v1",
                **fixture_kind,
                "kernel": str(kernel),
                "kernel_sha256": sha(kernel),
                "root_image": str(disk),
                "root_image_sha256": sha(disk),
                "guest_script": str(guest),
                "guest_script_sha256": sha(guest),
                "guest_executable_sha256": sha(app / "smoke"),
            },
            indent=2,
        )
        + "\n"
    )
    print(fixture)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--kernel", type=Path, required=True)
    parser.add_argument(
        "--busybox", type=Path, required=True, help="Static x86-64 BusyBox"
    )
    workload = parser.add_mutually_exclusive_group()
    workload.add_argument(
        "--gapbs",
        type=Path,
        help=f"Use GAPBS BFS instead of the built-in smoke. Requires commit {GAP_COMMIT}",
    )
    workload.add_argument(
        "--coremark",
        type=Path,
        help=f"Use the short CoreMark validation workload at commit {COREMARK_COMMIT}",
    )
    workload.add_argument(
        "--disk-read",
        action="store_true",
        help="Exercise Ruby DMA with an aligned 64 KiB guest disk read",
    )
    parser.add_argument("--out", type=Path, required=True)
    prepare(parser.parse_args())

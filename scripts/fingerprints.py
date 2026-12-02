"""Native overlay identity, independent of diagnostic scripts and HTML."""

import hashlib
import json
import subprocess
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
X86_DECODER = Path("src/arch/x86/isa/decoder/one_byte_opcodes.isa")
X86_PATCH = ROOT / "patches/gem5-x86-rex-xchg.patch"


def native_fingerprint():
    digest = hashlib.sha256()
    paths = [ROOT / "upstream.json", X86_PATCH]
    for directory in ("core", "overlay", "protocol-extra"):
        paths.extend(
            p
            for p in (ROOT / directory).rglob("*")
            if p.is_file()
            and "__pycache__" not in p.parts
            and (
                p.suffix in (".hh", ".cc", ".py", ".sm", ".slicc")
                or p.name in ("SConscript", "SConsopts", "Kconfig")
                or p.parent.name == "build_opts"
            )
        )
    for path in sorted(paths):
        digest.update(str(path.relative_to(ROOT)).encode())
        digest.update(path.read_bytes())
    return digest.hexdigest()


def binary_fingerprint(path):
    with Path(path).open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def verify_gem5_source(repo, *, apply_x86_patch=False):
    command = ["git", "diff", "--name-only", "-z", "HEAD"]
    changed = subprocess.check_output(command, cwd=repo)
    if apply_x86_patch and not changed:
        subprocess.run(["git", "apply", str(X86_PATCH)], cwd=repo, check=True)
        changed = subprocess.check_output(command, cwd=repo)
    expected = json.loads((ROOT / "upstream.json").read_text())["x86_decoder_sha256"]
    if (
        changed != X86_DECODER.as_posix().encode() + b"\0"
        or binary_fingerprint(repo / X86_DECODER) != expected
    ):
        raise RuntimeError(
            "gem5 source differs from the pinned checkout with the expected x86 patch"
        )


def verify_native_build(target):
    path = ROOT / "results" / f"build-manifest-{target}.json"
    if not path.is_file():
        raise RuntimeError(
            f"Missing current build manifest: build target {target} first"
        )
    manifest = json.loads(path.read_text())
    expected = json.loads((ROOT / "upstream.json").read_text())["commit"]
    commit = subprocess.check_output(
        ["git", "rev-parse", "HEAD"], cwd=ROOT / "gem5", text=True
    ).strip()
    if (
        manifest["target"] != target
        or manifest["upstream_commit"] != expected
        or commit != expected
    ):
        raise RuntimeError(f"{target} upstream /target identity differs")
    verify_gem5_source(ROOT / "gem5")
    if manifest["native_source_fingerprint"] != native_fingerprint():
        raise RuntimeError(
            f"Native source differs from built {target}; rebuild before testing"
        )
    if manifest["binary_sha256"] != binary_fingerprint(
        ROOT / f"gem5/build/{target}/gem5.opt"
    ):
        raise RuntimeError(f"{target} binary differs from its build manifest")
    config = ROOT / f"gem5/build/{target}/gem5.build/config"
    if not config.is_file() or manifest.get(
        "build_config_sha256"
    ) != binary_fingerprint(config):
        raise RuntimeError(f"{target} compiled config differs from its build manifest")
    return manifest

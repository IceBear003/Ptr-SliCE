#!/usr/bin/env python3
"""Link version-controlled extension sources into the pinned official checkout."""

from pathlib import Path
import os

ROOT = Path(__file__).resolve().parents[1]
SOURCE = ROOT / "overlay"
TARGET = ROOT / "gem5"
for source in SOURCE.rglob("*"):
    if not source.is_file():
        continue
    destination = TARGET / source.relative_to(SOURCE)
    destination.parent.mkdir(parents=True, exist_ok=True)
    if destination.is_symlink():
        if destination.resolve() != source.resolve():
            raise RuntimeError(f"Unexpected existing link: {destination}")
        continue
    if destination.exists():
        raise RuntimeError(
            f"Preserving existing file; expected clean upstream: {destination}"
        )
    destination.symlink_to(os.path.relpath(source, destination.parent))
print("Official gem5 overlay installed")

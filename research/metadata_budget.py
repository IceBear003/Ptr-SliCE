#!/usr/bin/env python3
"""Bit budget for the proposed design. Not silicon area or a gem5 result."""
import argparse
import json
import math


def budget(capacity_mib=1, ways=16, extra_tags=4, pa_bits=48, banks=8,
           stored_bitmaps=True):
    capacity = int(capacity_mib * 2**20)
    assert capacity > 0 and capacity % (64 * ways) == 0
    tiles = capacity // 64
    sets = tiles // ways
    assert sets & (sets - 1) == 0
    assert ways & (ways - 1) == 0 and 0 <= extra_tags <= ways
    tag = pa_bits - int(math.log2(sets)) - 6
    tile_id = int(math.log2(ways))
    # Each sidecar tag includes tag, valid, dirty, MESI, RRIP, tile ID,
    # compression format and generation. Sharer bits/ECC are excluded explicitly.
    sidecar_bits = tag + 1 + 1 + 2 + 2 + tile_id + 4 + 1
    rows = {
        "sidecar_tags": sets * extra_tags * sidecar_bits,
        "tile_state_busy_generation": tiles * 5,
        "main_tag_compression_format": tiles * 4,
        "tile_write_hotness": tiles * 2,
        "set_epoch": sets * 8,
        "allocation_bitmaps": tiles * 3 + sets * 4 if stored_bitmaps else 0,
        # 1 valid + 18 signature (region/request hash) + 3 confidence + 4 age.
        "predictor_2048_entries": 2048 * 26,
        # (PA - 6) line address + 11 index + valid/observed-write/censored.
        "training_sampler_256_entries": 256 * (pa_bits - 6 + 11 + 3),
        "main_line_observed_write": tiles,
        "escape_and_merge_payload_buffers": banks * 4 * 64 * 8,
    }
    total = sum(rows.values())
    return {
        "capacity_mib": capacity_mib, "sets": sets, "tiles": tiles,
        "ways": ways, "extra_tags_per_set": extra_tags,
        "sidecar_entry_bits": sidecar_bits,
        "stored_bitmaps": stored_bitmaps,
        "bits_by_component": rows, "total_bytes": total / 8,
        "incremental_bits_over_data_percent": total / (capacity * 8) * 100,
        "max_logical_capacity_multiplier": 1 + extra_tags / ways,
        "exclusions": ["base tags/directory", "extra sharer/owner metadata",
                       "data and metadata ECC", "buffer address/control",
                       "SRAM ports/decoders/comparators/wires", "macro padding"],
    }


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--mib", type=int, default=1)
    parser.add_argument("--extra-tags", type=int, default=4)
    parser.add_argument("--derived-masks", action="store_true")
    args = parser.parse_args()
    print(json.dumps(budget(args.mib, extra_tags=args.extra_tags,
                            stored_bitmaps=not args.derived_masks),
                     ensure_ascii=False, indent=2))

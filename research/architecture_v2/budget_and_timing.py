#!/usr/bin/env python3
"""Arithmetic specification for the proposed architecture, NOT a gem5 model.

All latencies below are deliberately chosen design assumptions, not measurements.
Storage is implemented bit capacity, not silicon area. Register bit-equivalents,
SRAM bits, and MLC bits must not be treated as equal-area objects.
"""

from __future__ import annotations

import argparse
import json
from dataclasses import asdict, dataclass


@dataclass(frozen=True)
class StorageRow:
    name: str
    entries: int
    bytes_per_entry: int
    technology: str
    detail: str

    @property
    def total_bytes(self) -> int:
        return self.entries * self.bytes_per_entry

    def output(self) -> dict:
        return {**asdict(self), "total_bytes": self.total_bytes,
                "total_bits": self.total_bytes * 8,
                "KiB": self.total_bytes / 1024}


def secded_check_bits(data_bits: int) -> int:
    """Hamming parity bits plus one overall parity bit."""
    parity = 0
    while (1 << parity) < data_bits + parity + 1:
        parity += 1
    return parity + 1


def storage_budget(mib: int = 1, extra_tags: int = 4) -> dict:
    if type(mib) is not int or mib < 1 or mib > 32 or mib & (mib - 1):
        raise ValueError("mib must be a power-of-two integer from 1 through 32")
    if type(extra_tags) is not int or not 0 <= extra_tags <= 16:
        raise ValueError("extra_tags must be an integer from 0 through 16")
    payload = mib * 1024 * 1024
    tiles = payload // 64
    sets = tiles // 16
    set_bits = sets.bit_length() - 1
    tag_bits = 48 - 6 - set_bits
    assert sets % 8 == 0 and sets == 1 << set_bits
    primary_common_raw = 51 + tag_bits - 32
    primary_new_raw = 64 + tag_bits - 32
    assert primary_new_raw <= 64

    rows = [
        StorageRow("data_payload", tiles, 64, "MLC", "H 32 B + S 32 B per tile; excludes ECC"),
        StorageRow("data_ecc", tiles, 8, "MLC", "8 B per 64 B raw payload; domain-local ECC required"),
        StorageRow("physical_validity", sets, 4, "FF-bit-equivalent", "Two physical-domain valid/transient flags per tile; 32 bits per 16-tile set, also present in the matched MLC baseline"),
        StorageRow("primary_records", tiles, 9, "SRAM", "64-bit implemented data word + 8 ECC bits"),
        StorageRow("sidecar_records", sets * extra_tags, 9, "SRAM", "64-bit implemented data word + 8 ECC bits"),
        StorageRow("set_control", sets, 9, "SRAM", "64-bit word + 8 ECC bits"),
        StorageRow("physical_heat", sets, 9, "SRAM", "one protected 64-bit word per set"),
        StorageRow("predictor", 8 * 256, 9, "SRAM", "256 protected entries per bank"),
        StorageRow("sample_records", 8 * 32, 9, "FF-associative", "32 protected associative training registers per bank; comparators and priority logic area separate"),
        StorageRow("transactions", 8 * 8, 288, "SRAM", "256 B raw transaction record + 32 B ECC"),
        StorageRow("exit_buffers", 8 * 4, 81, "SRAM", "72 B raw payload/control + 9 B ECC"),
        StorageRow("protection_buffers", 8 * 2, 72, "SRAM", "64 B raw payload + 8 B ECC"),
        StorageRow("hint_queues", 8 * 16, 5, "SRAM", "32 raw bits + 7 ECC bits rounded to 40 bits"),
        StorageRow("completion_queues", 8 * 8, 5, "SRAM", "32 raw bits + 7 ECC bits rounded to 40 bits"),
        StorageRow("bank_control", 8, 72, "SRAM", "64 B raw control + 8 B ECC"),
        StorageRow("base_cache", 8 * 8, 81, "SRAM", "optional: 72 B raw entry + 9 B ECC"),
        StorageRow("pipeline_registers", 8, 848, "FF-bit-equivalent", "register capacity only; not SRAM or synthesized area"),
        StorageRow("predictor_port_pipeline", 8, 48, "FF-bit-equivalent", "query8 + training8 + result4 + protected in-flight operation20 + clock/scan8 bytes; separately budgeted, no free hidden queue"),
    ]
    by_name = {row.name: row for row in rows}
    nonpayload = sum(row.total_bytes for row in rows if row.name != "data_payload")
    base_cache = by_name["base_cache"].total_bytes
    sram = sum(row.total_bytes for row in rows if row.technology == "SRAM")
    pipeline_ff = sum(row.total_bytes for row in rows if row.technology == "FF-bit-equivalent" and row.name != "physical_validity")
    sample_ff = by_name["sample_records"].total_bytes
    validity_ff = by_name["physical_validity"].total_bytes
    ff = pipeline_ff + sample_ff + validity_ff
    # This is a declared MATCHED counterfactual, not the legacy implementation.
    increments = {
        name: by_name[name].total_bytes
        for name in ("sidecar_records", "physical_heat", "predictor",
                     "sample_records", "protection_buffers", "hint_queues",
                     "base_cache", "predictor_port_pipeline")
    }
    increments["extra_transaction_capacity"] = 8 * 8 * 144
    increments["extra_codec_pipeline_register_bits_as_bytes"] = 8 * 576
    incremental_total = sum(increments.values())
    return {
        "scope": "Proposed storage arithmetic only; no physical area or measured gem5 claim",
        "configuration": {
            "payload_MiB": mib, "payload_bytes": payload, "coherence_line_bytes": 64,
            "tile_bytes": 64, "banks": 8, "tiles_per_set": 16,
            "extra_tags_per_set": extra_tags, "physical_address_bits": 48,
            "cores": 8, "tiles": tiles, "sets_total_all_banks": sets,
            "sets_per_bank": sets // 8, "tag_bits": tag_bits,
            "max_logical_lines": tiles + sets * extra_tags,
            "max_logical_capacity_factor": 1 + extra_tags / 16,
        },
        "primary_record_comparison": {
            "common_raw_bits": primary_common_raw,
            "new_raw_bits": primary_new_raw,
            "common_ideal_secded_bits": primary_common_raw + secded_check_bits(primary_common_raw),
            "new_ideal_secded_bits": primary_new_raw + secded_check_bits(primary_new_raw),
            "common_implemented_word_bits": 72,
            "new_implemented_word_bits": 72,
            "implemented_increment_bytes": 0,
            "common_fields_bits": {
                "tag": tag_bits, "valid": 1, "dirty": 1,
                "stable_coherence": 2, "sharers": 8, "owner": 3,
                "owner_valid": 1, "array_current": 1, "RRIP": 2,
            },
            "new_primary_fields_bits": {
                "codec": 4, "mode": 3, "delta": 1,
                "write_history": 2, "sample": 1, "cooldown": 2,
            },
            "new_sidecar_fields_bits": {
                "codec": 4, "tile_id": 4,
                "write_history": 2, "sample": 1, "cooldown": 2,
            },
            "transient_state_note": "Two coherence bits describe stable states only; full protocol transient state lives in the budgeted TBE, not these two bits",
            "note": "Both use a 64-bit SRAM word plus 8 ECC bits; unused bits are padding, not free physical area",
        },
        "rows": [row.output() for row in rows],
        "totals": {
            "payload_bytes": payload,
            "nonpayload_including_array_ecc_and_ff_bytes": nonpayload,
            "nonpayload_including_array_ecc_and_ff_KiB": nonpayload / 1024,
            "nonpayload_percent_of_payload_bits": 100 * nonpayload / payload,
            "all_storage_bit_equivalent_bytes": payload + nonpayload,
            "sram_bytes": sram,
            "array_ecc_bytes": by_name["data_ecc"].total_bytes,
            "ff_bit_equivalent_bytes": ff,
            "pipeline_ff_bit_equivalent_bytes": pipeline_ff,
            "associative_sample_ff_bit_equivalent_bytes": sample_ff,
            "predictor_port_ff_bit_equivalent_bytes": by_name["predictor_port_pipeline"].total_bytes,
            "physical_domain_valid_ff_bit_equivalent_bytes": validity_ff,
            "without_delta_base_cache_only_nonpayload_bytes": nonpayload - base_cache,
            "without_delta_base_cache_only_sram_bytes": sram - base_cache,
        },
        "matched_rounded_baseline_increment": {
            "assumptions": [
                "Reference uses the same payload, array ECC and rounded 72-bit primary records",
                "Reference has the same two physical-domain valid/transient flags per tile",
                "Reference shares set-control, exit, completion and bank-control capacity",
                "Reference has half the raw transaction capacity: 128 B + 16 B ECC per entry",
                "Only 576 B of pipeline FF capacity per bank is attributed to added codecs",
                "An additional 48 B of FF capacity per bank budgets the finite predictor port pipeline",
                "This declared comparison does not infer unmeasured legacy-baseline hardware",
            ],
            "items_bytes": increments,
            "total_bytes": incremental_total,
            "total_KiB": incremental_total / 1024,
            "percent_of_payload_bits": 100 * incremental_total / payload,
            "without_delta_base_cache_only_bytes": incremental_total - base_cache,
        },
        "exclusions": [
            "SRAM macro rounding beyond the stated word widths, ports and banking overhead",
            "Combinational encoders/decoders, comparators, arbitration logic and wires",
            "Physical circuit area, leakage and timing closure",
            "Without-Delta subtotal removes ONLY the optional base cache; it does not pretend all codec hardware disappears",
        ],
    }


@dataclass(frozen=True)
class Stage:
    name: str
    start: int
    end: int
    resource: str


def scenario(name: str, stages: list[Stage], expected: int) -> dict:
    for stage in stages:
        assert 0 <= stage.start < stage.end
    for resource in {s.resource for s in stages}:
        ordered = sorted((s for s in stages if s.resource == resource), key=lambda s: s.start)
        for left, right in zip(ordered, ordered[1:]):
            assert left.end <= right.start, (name, resource, left, right)
    completion = max(s.end for s in stages)
    assert completion == expected, (name, completion, expected)
    array_busy = sum(s.end - s.start for s in stages if s.resource == "array")
    return {"name": name, "completion_cycle": completion,
            "array_busy_cycles": array_busy, "stages": [asdict(s) for s in stages]}


def timing_scenarios() -> dict:
    tag_route = [Stage("tag_state_lookup", 0, 2, "tag"), Stage("route", 2, 3, "route")]
    out = []
    for mode, read_end, decode, expected in (("S", 7, 1, 11), ("H", 11, 1, 15), ("P", 11, 0, 14)):
        stages = tag_route + [Stage("array_read", 3, read_end, "array"),
                              Stage("ECC_decode", read_end, read_end + 1, "ECC")]
        time = read_end + 1
        if decode:
            stages.append(Stage("line_decode", time, time + decode, "codec"))
            time += decode
        stages.append(Stage("response_egress", time, time + 2, "egress"))
        out.append(scenario("read_" + mode, stages, expected))
    out.append(scenario("read_D", tag_route + [
        Stage("read_H_and_S", 3, 11, "array"),
        Stage("ECC_decode_parallel_domains", 11, 12, "ECC"),
        Stage("base_decode", 12, 13, "base_decoder"),
        Stage("patch_decode", 12, 14, "patch_decoder"),
        Stage("XOR_reconstruct", 14, 15, "XOR"),
        Stage("response_egress", 15, 17, "egress")], 17))

    prefix = tag_route + [
        Stage("predict", 0, 2, "predictor"),
        Stage("encode_full_line", 0, 2, "codec"),
        Stage("select", 3, 4, "allocator"),
        Stage("reserve", 4, 5, "reservation")]
    for mode, duration, expected in (("S", 8, 16), ("H", 20, 28), ("P", 28, 36)):
        stages = prefix + [Stage("ECC_encode", 5, 6, "ECC")]
        if mode == "P":
            stages += [Stage("program_H", 6, 26, "array"), Stage("program_S", 26, 34, "array")]
        else:
            stages += [Stage("program_" + mode, 6, 6 + duration, "array")]
        stages += [Stage("commit", 6 + duration, 8 + duration, "metadata")]
        out.append(scenario("write_" + mode, stages, expected))

    for base_hit, patch_fits, expected in ((True, True, 18), (False, True, 30),
                                            (True, False, 38), (False, False, 50)):
        stages = prefix + [Stage("base_cache_query", 0, 2, "base_cache")]
        if base_hit:
            formation = 3
        else:
            stages += [Stage("read_H_base", 5, 13, "array"),
                       Stage("ECC_decode_base", 13, 14, "ECC"),
                       Stage("decode_base", 14, 15, "base_decoder")]
            formation = 15
        stages += [Stage("XOR_form_patch", formation, formation + 1, "XOR"),
                   Stage("pack_patch", formation + 1, formation + 4, "patch_packer"),
                   Stage("ECC_encode_target", formation + 4, formation + 5, "ECC")]
        start = formation + 5
        if patch_fits:
            stages += [Stage("program_S_patch", start, start + 8, "array")]
            end = start + 8
        else:
            stages += [Stage("fallback_program_H", start, start + 20, "array"),
                       Stage("fallback_program_S", start + 20, start + 28, "array")]
            end = start + 28
        stages += [Stage("commit", end, end + 2, "metadata")]
        label = "write_D_" + ("base_hit" if base_hit else "base_miss")
        if not patch_fits:
            label += "_overflow_to_P"
        out.append(scenario(label, stages, expected))

    out.append(scenario("split_H_update_with_restore_comparison", prefix + [
        Stage("ECC_encode_new_H", 5, 6, "ECC"),
        Stage("read_S_protect", 5, 9, "array"),
        Stage("ECC_decode_S", 9, 10, "ECC"),
        Stage("program_H", 10, 30, "array"),
        Stage("restore_S", 30, 38, "array"),
        Stage("commit", 38, 40, "metadata")], 40))
    out.append(scenario("strict_H_update_clean_unshared_S_exit", prefix + [
        Stage("ECC_encode_new_H", 5, 6, "ECC"),
        Stage("clean_S_exit", 5, 7, "metadata"),
        Stage("program_H", 7, 27, "array"),
        Stage("commit", 27, 29, "metadata")], 29))
    out.append(scenario("strict_H_update_dirty_LLC_current_unshared_S_exit", prefix + [
        Stage("ECC_encode_new_H", 5, 6, "ECC"),
        Stage("read_S", 5, 9, "array"),
        Stage("ECC_decode_S", 9, 10, "ECC"),
        Stage("decode_S", 10, 11, "decoder"),
        Stage("writeback_responsibility_handoff", 11, 13, "exit_buffer"),
        Stage("remove_S_mapping", 13, 15, "metadata"),
        Stage("program_H", 15, 35, "array"),
        Stage("commit", 35, 37, "metadata")], 37))
    out.append(scenario("exploratory_enter_D_from_S_only", prefix + [
        Stage("read_old_encoded_S_base", 5, 9, "array"),
        Stage("ECC_decode_preserve_encoded_base", 9, 10, "ECC"),
        Stage("decode_old_base", 10, 11, "base_decoder"),
        Stage("XOR_new_image_against_old_base", 11, 12, "XOR"),
        Stage("pack_patch", 12, 15, "patch_packer"),
        Stage("ECC_encode_target", 15, 16, "ECC"),
        Stage("program_H_with_buffered_old_base", 16, 36, "array"),
        Stage("program_S_patch", 36, 44, "array"),
        Stage("commit_S_only_to_Pair_D", 44, 46, "metadata")], 46))
    return {
        "assumptions": {
            "cycle_period_ns": 0.5,
            "interval_convention": "[start, end), cycle 0 = accepted at bank ingress",
            "queues": "empty; necessary credits available; no conflicting requests",
            "excluded": "NoC travel, CPU/L1 service, DRAM, queue waits, external coherence",
            "read_S_cycles": 4, "read_H_or_P_cycles": 8,
            "program_S_cycles": 8, "program_H_cycles": 20,
            "D_read_parallelism": "two ECC domain checks and base/patch decode lanes are budgeted",
            "write_payload": "complete latest 64 B image is available at cycle 0",
            "predictor": "ordinary reads bypass; V0 query/training/sweep share a two-cycle non-overlapping SRAM operation; this empty-queue table assumes one own-region query and no sweep collision",
            "partial_updates": "must add latest-image acquisition and merge before this write timeline",
            "fallback": "overflow example is D-to-uncompressed-P, not a guaranteed profitable rebase",
            "H_update_ECC": "incoming H target ECC computed in parallel before programming; protected S is retained as the corrected encoded codeword including valid ECC, so restoration does not require decompression or re-encoding",
            "exploratory_S_to_D": "Same-owner S-only tile, H empty, primary record reserved, old S compressed base <=32 B and new patch <=32 B; encoded old base buffered before destructive H programming; full latest new image supplied at cycle 0",
            "external_coherence": "unbounded workload-dependent Q_coherence; no fabricated constant total",
        },
        "scenarios": out,
    }


def run_tests() -> list[str]:
    result = storage_budget()
    assert result["configuration"]["tiles"] == 16384
    assert result["configuration"]["sets_total_all_banks"] == 1024
    assert result["configuration"]["tag_bits"] == 32
    assert result["totals"]["sram_bytes"] == 250080
    assert result["totals"]["ff_bit_equivalent_bytes"] == 13568
    assert result["totals"]["physical_domain_valid_ff_bit_equivalent_bytes"] == 4096
    assert result["totals"]["pipeline_ff_bit_equivalent_bytes"] == 7168
    assert result["totals"]["predictor_port_ff_bit_equivalent_bytes"] == 384
    comparison = result["primary_record_comparison"]
    assert (comparison["common_ideal_secded_bits"], comparison["new_ideal_secded_bits"]) == (58, 72)
    assert sum(comparison["common_fields_bits"].values()) == 51
    assert sum(comparison["new_primary_fields_bits"].values()) + 51 == 64
    assert sum(comparison["new_sidecar_fields_bits"].values()) + 51 == 64
    assert result["matched_rounded_baseline_increment"]["total_bytes"] == 88000
    assert storage_budget(32, 16)["configuration"]["tag_bits"] == 27
    assert storage_budget(32, 16)["configuration"]["max_logical_capacity_factor"] == 2
    assert storage_budget(1, 0)["configuration"]["max_logical_capacity_factor"] == 1
    for mib, extra in ((0, 4), (3, 4), (64, 4), (True, 4), (1, -1), (1, 17), (1, True)):
        try:
            storage_budget(mib, extra)
        except ValueError:
            pass
        else:
            raise AssertionError((mib, extra))
    schedules = timing_scenarios()["scenarios"]
    assert len(schedules) == 15
    assert {s["name"]: s["completion_cycle"] for s in schedules}["read_D"] == 17
    try:
        scenario("must_reject_conflict", [Stage("a", 0, 3, "array"), Stage("b", 2, 4, "array")], 4)
    except AssertionError:
        pass
    else:
        raise AssertionError("overlapping same-resource intervals accepted")
    return ["budget geometry and SECDED arithmetic", "rounded-baseline increment",
            "minimum/maximum capacity and sidecar bounds", "invalid and boolean inputs rejected",
            "15 timing totals and per-resource non-overlap", "deliberate overlap rejected"]


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--mib", type=int, default=1)
    parser.add_argument("--extra-tags", type=int, default=4)
    args = parser.parse_args()
    tests = run_tests()
    print(json.dumps({"verification_scope": "Arithmetic totals and same-resource interval overlap assertions only; does not validate data dependencies, queue behavior, gem5 or hardware correctness",
                      "tests_passed": tests,
                      "storage": storage_budget(args.mib, args.extra_tags),
                      "timing": timing_scenarios()}, ensure_ascii=False, indent=2))


if __name__ == "__main__":
    main()

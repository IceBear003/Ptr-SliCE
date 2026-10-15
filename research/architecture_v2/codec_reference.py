#!/usr/bin/env python3
"""Executable, byte-exact reference for specification sections 5 and 10.

This is a pure codec correctness model, not a Ruby implementation, coherence
model, cycle simulator, ECC implementation, or hardware performance result.
The format tag lives outside the payload. All word and mask bytes are little
endian. Run this file to execute deterministic self-tests and print JSON.
"""

from __future__ import annotations

from collections import Counter
from dataclasses import dataclass
import json
import random
from typing import Callable


LINE_BYTES = 64
DOMAIN_BYTES = 32
FORMAT_LENGTHS = {0: 0, 1: 8, 2: 16, 3: 24, 4: 20, 15: 64}
# format: (word bytes, signed delta bytes)
DELTA_FORMATS = {2: (8, 1), 3: (8, 2), 4: (4, 1)}


def _bytes_of_length(value: bytes, length: int, name: str) -> bytes:
    if not isinstance(value, bytes) or len(value) != length:
        raise ValueError(f"{name} must be exactly {length} bytes")
    return value


def _words(data: bytes, word_bytes: int) -> list[int]:
    return [int.from_bytes(data[i:i + word_bytes], "little")
            for i in range(0, len(data), word_bytes)]


def _pack_words(words: list[int], word_bytes: int) -> bytes:
    return b"".join(word.to_bytes(word_bytes, "little") for word in words)


@dataclass(frozen=True)
class EncodedLine:
    format: int
    payload: bytes

    @property
    def fits_domain(self) -> bool:
        return len(self.payload) <= DOMAIN_BYTES

    def domain_bytes(self) -> bytes:
        """Pad a legal compressed payload to its physical 32-byte domain."""
        decode_line(self)  # Reject malformed externally constructed records.
        if not self.fits_domain:
            raise ValueError("RAW requires Pair; it cannot fit one domain")
        return self.payload.ljust(DOMAIN_BYTES, b"\x00")


def _base_delta_candidate(data: bytes, fmt: int) -> EncodedLine | None:
    word_bytes, delta_bytes = DELTA_FORMATS[fmt]
    words = _words(data, word_bytes)
    base = words[0]
    # Python ints implement expanded arithmetic: no unsigned wraparound.
    deltas = [word - base for word in words]
    low = -(1 << (8 * delta_bytes - 1))
    high = (1 << (8 * delta_bytes - 1)) - 1
    if not all(low <= delta <= high for delta in deltas):
        return None
    payload = base.to_bytes(word_bytes, "little")
    payload += b"".join(delta.to_bytes(delta_bytes, "little", signed=True)
                        for delta in deltas)
    return EncodedLine(fmt, payload)


def encode_line(data: bytes) -> EncodedLine:
    """Encode a complete 64-byte line; choose shortest, then smallest format."""
    _bytes_of_length(data, LINE_BYTES, "line")
    candidates = [EncodedLine(15, data)]
    if not any(data):
        candidates.append(EncodedLine(0, b""))
    if data == data[:8] * 8:
        candidates.append(EncodedLine(1, data[:8]))
    for fmt in DELTA_FORMATS:
        candidate = _base_delta_candidate(data, fmt)
        if candidate is not None:
            candidates.append(candidate)
    return min(candidates, key=lambda item: (len(item.payload), item.format))


def decode_line(encoded: EncodedLine) -> bytes:
    """Decode one exact-length payload, rejecting malformed/range-invalid data.

    This validates the declared format, not global shortest-format selection;
    e.g. a valid repeat record containing zero remains decodable.
    """
    fmt, payload = encoded.format, encoded.payload
    if fmt not in FORMAT_LENGTHS:
        raise ValueError("unknown codec format")
    _bytes_of_length(payload, FORMAT_LENGTHS[fmt], "encoded payload")
    if fmt == 0:
        return bytes(LINE_BYTES)
    if fmt == 1:
        return payload * 8
    if fmt == 15:
        return payload
    word_bytes, delta_bytes = DELTA_FORMATS[fmt]
    base = int.from_bytes(payload[:word_bytes], "little")
    deltas = [int.from_bytes(payload[i:i + delta_bytes], "little", signed=True)
              for i in range(word_bytes, len(payload), delta_bytes)]
    if deltas[0] != 0:
        raise ValueError("first word must equal base; first delta must be zero")
    values = [base + delta for delta in deltas]
    if not all(0 <= value < (1 << (word_bytes * 8)) for value in values):
        raise ValueError("decoded word would underflow or overflow")
    return _pack_words(values, word_bytes)


def decode_domain(fmt: int, physical: bytes) -> bytes:
    """Decode a padded compressed domain; require canonical zero padding."""
    _bytes_of_length(physical, DOMAIN_BYTES, "physical domain")
    if fmt not in FORMAT_LENGTHS or FORMAT_LENGTHS[fmt] > DOMAIN_BYTES:
        raise ValueError("format cannot occupy one domain")
    length = FORMAT_LENGTHS[fmt]
    if any(physical[length:]):
        raise ValueError("nonzero compressed-domain padding")
    return decode_line(EncodedLine(fmt, physical[:length]))


def encode_delta(base: bytes, current: bytes) -> bytes | None:
    """Return padded 32B fixed-base patch, or None when >24 bytes differ.

    This function does not decide whether the H base is compressible or whether
    allocating Pair/DELTA is profitable. Both are external admission checks.
    Call every update with the same frozen base, never with the previous X.
    """
    _bytes_of_length(base, LINE_BYTES, "base")
    _bytes_of_length(current, LINE_BYTES, "current")
    mask = 0
    nonzero = bytearray()
    for index, (old, new) in enumerate(zip(base, current)):
        delta = old ^ new
        if delta:
            mask |= 1 << index
            nonzero.append(delta)
    if len(nonzero) > 24:
        return None
    return (mask.to_bytes(8, "little") + bytes(nonzero)).ljust(32, b"\x00")


def decode_delta(base: bytes, physical: bytes) -> bytes:
    """Reconstruct X from frozen B and one canonical fixed-size patch."""
    _bytes_of_length(base, LINE_BYTES, "base")
    _bytes_of_length(physical, DOMAIN_BYTES, "patch domain")
    mask = int.from_bytes(physical[:8], "little")
    count = mask.bit_count()
    if count > 24:
        raise ValueError("patch mask exceeds 24-byte payload capacity")
    values = physical[8:8 + count]
    if any(value == 0 for value in values):
        raise ValueError("mask set for zero XOR byte; noncanonical patch")
    if any(physical[8 + count:]):
        raise ValueError("nonzero patch padding")
    result = bytearray(base)
    cursor = 0
    for index in range(LINE_BYTES):
        if mask & (1 << index):
            result[index] ^= values[cursor]
            cursor += 1
    return bytes(result)


class _Checks:
    def __init__(self) -> None:
        self.by_group: Counter[str] = Counter()

    def check(self, group: str, condition: bool, description: str) -> None:
        if not condition:
            raise AssertionError(f"{group}: {description}")
        self.by_group[group] += 1

    def rejects(self, group: str, function: Callable[[], object], label: str) -> None:
        try:
            function()
        except ValueError:
            self.by_group[group] += 1
            return
        raise AssertionError(f"{group}: accepted malformed input: {label}")


def selftest() -> dict[str, object]:
    checks = _Checks()
    formats: Counter[str] = Counter()
    rng = random.Random(20261013)

    def roundtrip(data: bytes, group: str, expected: int | None = None) -> None:
        encoded = encode_line(data)
        formats[str(encoded.format)] += 1
        checks.check(group, decode_line(encoded) == data, "line round-trip")
        checks.check(group, len(encoded.payload) == FORMAT_LENGTHS[encoded.format],
                     "payload exact length")
        if expected is not None:
            checks.check(group, encoded.format == expected, "format selection")
        if encoded.fits_domain:
            checks.check(group, decode_domain(encoded.format, encoded.domain_bytes()) == data,
                         "padded physical-domain round-trip")

    base64 = 0x1234567889AB8000
    vectors = [
        (bytes(64), 0),
        (_pack_words([0xFEDCBA9876543210] * 8, 8), 1),
        (_pack_words([base64 + x for x in (0, -128, 127, 1, -1, 2, 3, 4)], 8), 2),
        (_pack_words([base64 + x for x in (0, -32768, 32767, 128, -129, 2, 3, 4)], 8), 3),
        (_pack_words([0x12340000 + x for x in (0, -128, 127, 1, -1, 2, 3, 4,
                                             5, 6, 7, 8, 9, 10, 11, 12)], 4), 4),
        (_pack_words([0, (1 << 64) - 1, 0, 1 << 63, 7, 12, 19, 44], 8), 15),
    ]
    for data, expected in vectors:
        roundtrip(data, "explicit_formats", expected)

    checks.check("golden_byte_layout", encode_line(vectors[1][0]).payload ==
                 b"\x10\x32\x54\x76\x98\xba\xdc\xfe", "repeat word little-endian")
    checks.check("golden_byte_layout", encode_line(vectors[2][0]).payload ==
                 b"\x00\x80\xab\x89\x78\x56\x34\x12\x00\x80\x7f\x01\xff\x02\x03\x04",
                 "base64 and signed delta8 exact bytes")
    checks.check("golden_byte_layout", encode_line(vectors[3][0]).payload[8:14] ==
                 b"\x00\x00\x00\x80\xff\x7f", "signed delta16 little-endian endpoints")
    checks.check("golden_byte_layout", encode_line(vectors[4][0]).payload[:7] ==
                 b"\x00\x00\x34\x12\x00\x80\x7f", "base32 and signed delta8 exact bytes")
    patch_example = bytearray(64)
    patch_example[0], patch_example[7], patch_example[63] = 0xAA, 0x11, 0xFF
    expected_patch = b"\x81" + bytes(6) + b"\x80\xaa\x11\xff" + bytes(21)
    checks.check("golden_byte_layout", encode_delta(bytes(64), bytes(patch_example)) == expected_patch,
                 "mask bit i denotes byte i; payload ordered by increasing byte index")
    checks.check("golden_byte_layout", decode_delta(bytes(64), expected_patch) == bytes(patch_example),
                 "explicit high-bit mask byte decodes")

    # Force-check each base-delta format independently of shortest selection.
    for fmt, (word_bytes, delta_bytes) in DELTA_FORMATS.items():
        lower = -(1 << (8 * delta_bytes - 1))
        upper = (1 << (8 * delta_bytes - 1)) - 1
        base = 1 << (word_bytes * 8 - 1)
        count = 64 // word_bytes
        data = _pack_words([base, base + lower, base + upper] + [base] * (count - 3), word_bytes)
        encoded = _base_delta_candidate(data, fmt)
        checks.check("signed_boundaries", encoded is not None, "inclusive endpoints accepted")
        checks.check("signed_boundaries", decode_line(encoded) == data, "endpoint reconstruction")
        for outside in (lower - 1, upper + 1):
            bad_range = _pack_words([base, base + outside] + [base] * (count - 2), word_bytes)
            checks.check("signed_boundaries", _base_delta_candidate(bad_range, fmt) is None,
                         "outside endpoint rejected without truncation")
        for first, second in ((0, (1 << (word_bytes * 8)) - 1),
                              ((1 << (word_bytes * 8)) - 1, 0)):
            wrapped = _pack_words([first, second] + [first] * (count - 2), word_bytes)
            checks.check("signed_boundaries", _base_delta_candidate(wrapped, fmt) is None,
                         "unsigned wrap cannot create small delta")

    for _ in range(1000):
        roundtrip(rng.randbytes(64), "random_payloads")

    for number in range(1000):
        kind = number % 5
        if kind == 0:
            data = bytes(64)
        elif kind == 1:
            data = rng.randbytes(8) * 8
        else:
            word_bytes = 4 if kind == 4 else 8
            radius = 32767 if kind == 3 else 127
            maximum = (1 << (word_bytes * 8)) - 1
            base = rng.randint(radius + 1, maximum - radius - 1)
            offsets = [0] + [rng.randint(-radius, radius)
                             for _ in range(64 // word_bytes - 1)]
            data = _pack_words([base + offset for offset in offsets], word_bytes)
        roundtrip(data, "structured_payloads")

    frozen = _pack_words([0x1122334455667788] * 8, 8)
    for count in (0, 1, 24, 25):
        updated = bytearray(frozen)
        for index in range(count):
            updated[index] ^= index + 1
        patch = encode_delta(frozen, bytes(updated))
        checks.check("patch_boundaries", (patch is not None) == (count <= 24),
                     f"capacity boundary k={count}")
        if patch is not None:
            checks.check("patch_boundaries", len(patch) == 32, "physical patch size")
            checks.check("patch_boundaries", decode_delta(frozen, patch) == bytes(updated),
                         "boundary reconstruction")

    fits = overflows = 0
    for _ in range(500):
        # Generate every current version relative to this unchanged base.
        count = rng.randrange(36)
        updated = bytearray(frozen)
        for index in rng.sample(range(64), count):
            updated[index] ^= rng.randrange(1, 256)
        current = bytes(updated)
        patch = encode_delta(frozen, current)
        checks.check("fixed_base_updates", (patch is not None) == (count <= 24),
                     "fixed-base capacity accounting")
        if patch is not None:
            fits += 1
            checks.check("fixed_base_updates", decode_delta(frozen, patch) == current,
                         "fixed-base reconstruction")
        else:
            overflows += 1

    first = bytearray(frozen)
    for index in range(24):
        first[index] ^= 1
    second = bytearray(first)
    second[24] ^= 1
    initial_patch = encode_delta(frozen, bytes(first))
    adjacent_patch = encode_delta(bytes(first), bytes(second))
    checks.check("cumulative_not_adjacent", initial_patch is not None, "24 changes fit")
    checks.check("cumulative_not_adjacent", adjacent_patch is not None, "adjacent one-byte change fits")
    checks.check("cumulative_not_adjacent", encode_delta(frozen, bytes(second)) is None,
                 "25 cumulative changes overflow frozen-base patch")
    checks.check("cumulative_not_adjacent", decode_delta(bytes(first), adjacent_patch) == bytes(second),
                 "adjacent patch only valid with adjacent base")
    checks.check("cumulative_not_adjacent", decode_delta(frozen, adjacent_patch) != bytes(second),
                 "must not silently treat prior version as frozen base")

    checks.rejects("malformed_inputs", lambda: encode_line(bytes(63)), "short logical line")
    checks.rejects("malformed_inputs", lambda: decode_line(EncodedLine(9, b"")), "unknown codec")
    checks.rejects("malformed_inputs", lambda: decode_line(EncodedLine(2, bytes(15))), "short payload")
    checks.rejects("malformed_inputs", lambda: decode_line(EncodedLine(2, bytes(8) + b"\x01" + bytes(7))),
                   "nonzero first delta")
    checks.rejects("malformed_inputs", lambda: decode_line(EncodedLine(2, bytes(9) + b"\xff" + bytes(6))),
                   "decoded word underflow")
    checks.rejects("malformed_inputs", lambda: decode_line(EncodedLine(2, b"\xff" * 8 + b"\x00\x01" + bytes(6))),
                   "decoded word overflow")
    checks.rejects("malformed_inputs", lambda: EncodedLine(15, bytes(64)).domain_bytes(), "RAW in one domain")
    checks.rejects("malformed_inputs", lambda: decode_domain(0, bytes(31) + b"\x01"), "nonzero line padding")
    checks.rejects("malformed_inputs", lambda: encode_delta(bytes(63), frozen), "short base")
    checks.rejects("malformed_inputs", lambda: decode_delta(frozen, bytes(31)), "short patch")
    checks.rejects("malformed_inputs", lambda: decode_delta(frozen, ((1 << 25) - 1).to_bytes(8, "little") + bytes(24)),
                   "patch popcount overflow")
    checks.rejects("malformed_inputs", lambda: decode_delta(frozen, bytes(31) + b"\x01"), "nonzero patch padding")
    checks.rejects("malformed_inputs", lambda: decode_delta(frozen, b"\x01" + bytes(31)), "zero XOR under set mask")

    return {
        "status": "passed",
        "model_scope": "pure byte-format correctness; not Ruby, ECC, coherence, timing, or performance",
        "seed": 20261013,
        "checks_total": sum(checks.by_group.values()),
        "checks_by_group": dict(checks.by_group),
        "payload_cases": {"explicit": 6, "random": 1000, "structured": 1000},
        "selected_formats": dict(sorted(formats.items(), key=lambda item: int(item[0]))),
        "fixed_base_update_cases": {"total": 500, "fit": fits, "overflow": overflows},
        "patch_boundaries": [0, 1, 24, 25],
        "cumulative_example": {"previous_changed_bytes": 24, "adjacent_changed_bytes": 1,
                               "frozen_base_changed_bytes": 25, "frozen_base_patch": "overflow"},
    }


if __name__ == "__main__":
    print(json.dumps(selftest(), ensure_ascii=False, indent=2))

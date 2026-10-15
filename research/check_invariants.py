#!/usr/bin/env python3
"""Executable sequential specification of one proposed 64 B physical tile.

This is NOT a cache simulator, compression evaluation, coherence proof, or RTL.
Toy compression encodes equal 32 B halves into 32 B; decode is lossless.
Every H program deliberately destroys S, so correctness cannot depend on
predictor accuracy. A backing store stands in for completed coherence-safe
eviction/writeback. No timing, power, read disturbance, or concurrent events.
"""
from dataclasses import dataclass
import random
import unittest


@dataclass
class Record:
    address: int
    dirty: bool = False


class Tile:
    def __init__(self):
        self.mode = "E"
        self.h = self.s = None
        self.hbits = self.sbits = bytes(32)
        self.memory = {}
        self.h_programs = self.pair_finishes = self.writebacks = 0
        self.stalls = 0

    def _hard_program(self, data):
        assert len(data) == 32
        self.hbits = data
        self.sbits = bytes([0xFF]) * 32  # deterministic destructive disturbance
        self.h_programs += 1

    def _sync_mode(self):
        self.mode = "HS" if self.h and self.s else "H" if self.h else "S" if self.s else "E"

    def read(self, address):
        if self.h and self.h.address == address:
            return self.hbits + self.sbits if self.mode == "P" else self.hbits * 2
        if self.s and self.s.address == address:
            return self.sbits * 2
        return self.memory[address]

    def _evict(self, domain):
        record = getattr(self, domain)
        if record:
            data = self.read(record.address)
            if record.dirty:
                self.memory[record.address] = data
                self.writebacks += 1
            else:
                assert self.memory[record.address] == data
            setattr(self, domain, None)
        self._sync_mode()

    def fill(self, address, data, placement):
        assert len(data) == 64
        assert not any(r and r.address == address for r in (self.h, self.s))
        assert placement in ("P", "H", "S")
        if placement == "P":
            assert self.mode == "E"
        elif placement == "H":
            assert self.mode == "E", "S-only -> HS is forbidden without evacuating S"
            assert data[:32] == data[32:]
        else:
            assert self.mode in ("E", "H")
            assert data[:32] == data[32:]
        self.memory[address] = data
        if placement in ("H", "P"):
            self._hard_program(data[:32])
            self.h = Record(address)
            if placement == "P":
                self.sbits = data[32:]
                self.pair_finishes += 1
                self.mode = "P"
            else:
                self._sync_mode()
        else:
            self.sbits = data[:32]
            self.s = Record(address)
            self._sync_mode()

    def update(self, address, data, escape_credit=True):
        assert len(data) == 64
        in_h = self.h is not None and self.h.address == address
        in_s = self.s is not None and self.s.address == address
        assert in_h or in_s
        compressed = data[:32] == data[32:]
        conflict = (in_h and self.s is not None) or (in_s and not compressed and self.h is not None)
        if conflict and not escape_credit:
            self.stalls += 1
            return False  # no byte, owner, or dirty-bit mutation
        if in_h:
            if self.s:
                self._evict("s")
            old_pair = self.mode == "P"
            self._hard_program(data[:32])
            self.h.dirty = True
            if old_pair or not compressed:
                self.mode = "P"
                self.sbits = data[32:]
                self.pair_finishes += 1
            else:
                self.mode = "H"
        elif compressed:
            self.sbits = data[:32]
            self.s.dirty = True
        else:
            if self.h:
                self._evict("h")
            record = self.s
            self.s = None
            self.h = record
            self.h.dirty = True
            self._hard_program(data[:32])
            self.sbits = data[32:]
            self.pair_finishes += 1
            self.mode = "P"
        return True

    def partial_update(self, address, offset, payload, escape_credit=True):
        assert 0 <= offset <= 64 and offset + len(payload) <= 64
        whole = bytearray(self.read(address))
        whole[offset:offset + len(payload)] = payload
        return self.update(address, bytes(whole), escape_credit)

    def evict(self, address):
        if self.h and self.h.address == address:
            self._evict("h")
        elif self.s and self.s.address == address:
            self._evict("s")
        else:
            raise KeyError(address)


class Invariants(unittest.TestCase):
    def test_pair_is_not_single_step(self):
        t = Tile(); data = bytes(range(64)); t.fill(1, data, "P")
        self.assertEqual(t.read(1), data)
        self.assertEqual((t.h_programs, t.pair_finishes), (1, 1))

    def test_partial_pair_preserves_unwritten_bytes(self):
        t = Tile(); data = bytes(range(64)); t.fill(1, data, "P")
        t.partial_update(1, 3, b"xyz")
        self.assertEqual(t.read(1), data[:3] + b"xyz" + data[6:])

    def test_s_only_cannot_accept_h(self):
        t = Tile(); t.fill(2, b"B" * 64, "S")
        with self.assertRaises(AssertionError):
            t.fill(1, b"A" * 64, "H")
        self.assertEqual(t.read(2), b"B" * 64)

    def test_wrong_stability_prediction_drains_dirty_s(self):
        t = Tile(); t.fill(1, b"A" * 64, "H"); t.fill(2, b"B" * 64, "S")
        t.update(2, b"C" * 64)
        t.update(1, b"D" * 64)
        self.assertEqual(t.mode, "H")
        self.assertEqual(t.read(2), b"C" * 64)
        self.assertEqual(t.writebacks, 1)

    def test_no_credit_stalls_before_mutation(self):
        t = Tile(); t.fill(1, b"A" * 64, "H"); t.fill(2, b"B" * 64, "S")
        self.assertFalse(t.update(1, b"D" * 64, escape_credit=False))
        self.assertEqual((t.mode, t.read(1), t.read(2)), ("HS", b"A"*64, b"B"*64))

    def test_s_expansion_preserves_h_owner(self):
        t = Tile(); t.fill(1, b"A" * 64, "H"); t.fill(2, b"B" * 64, "S")
        t.update(1, b"C" * 64)  # drains S; reinsert it
        t.fill(2, b"B" * 64, "S")
        t.update(2, bytes(range(64)))
        self.assertEqual(t.read(1), b"C" * 64)
        self.assertEqual(t.read(2), bytes(range(64)))
        self.assertEqual(t.mode, "P")

    def test_randomized_sequential_reference(self):
        for seed in range(32):
            rng = random.Random(seed); t = Tile(); expected = {}; next_addr = 0
            for _ in range(500):
                residents = [r.address for r in (t.h, t.s) if r]
                if not residents or (rng.random() < .35 and t.mode in ("E", "H")):
                    next_addr += 1
                    placement = rng.choice(["P", "H", "S"]) if t.mode == "E" else "S"
                    data = bytes(rng.randrange(256) for _ in range(32)) * 2
                    if placement == "P":
                        data = bytes(rng.randrange(256) for _ in range(64))
                    t.fill(next_addr, data, placement); expected[next_addr] = data
                elif rng.random() < .25:
                    t.evict(rng.choice(residents))
                else:
                    a = rng.choice(residents); offset = rng.randrange(64)
                    payload = bytes([rng.randrange(256)])
                    if t.partial_update(a, offset, payload, rng.random() > .2):
                        expected[a] = expected[a][:offset] + payload + expected[a][offset+1:]
                for a, data in expected.items():
                    self.assertEqual(t.read(a), data, (seed, a, t.mode))


if __name__ == "__main__":
    unittest.main(verbosity=2)

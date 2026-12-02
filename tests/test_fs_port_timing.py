import unittest

from scripts.fs_port_timing import interval_union


class DataPortTimingTest(unittest.TestCase):
    def test_union_clips_split_requests_and_separates_address_spaces(self):
        read_a = (0, 64, 4, "read")
        read_b = (0, 68, 4, "read")
        write = (0, 100, 4, "write")
        atomic = (0, 128, 8, "atomic")
        requests = [
            (5, False, read_a, 0x1000),
            (12, False, read_b, 0x1000),
            (17, False, write, 0xFFFFFFFF81000000),
            (24, False, atomic, 0x1004),
        ]
        responses = [
            (time, True, key, 0)
            for time, key in ((15, read_a), (18, read_b), (25, write), (36, atomic))
        ]
        result = interval_union(requests, responses, 10, 30)
        self.assertEqual(
            result["all"]["ticks"], {"read": 8, "write": 8, "atomic": 6, "any": 20}
        )
        self.assertEqual(result["user"]["ticks"]["any"], 14)
        self.assertEqual(result["kernel"]["ticks"]["any"], 8)

    def test_same_address_can_be_reissued_at_response_tick(self):
        key = (0, 64, 8, "read")
        requests = [(5, False, key, 0x1000), (10, False, key, 0x1004)]
        responses = [(10, True, key, 0), (15, True, key, 0)]
        result = interval_union(requests, responses, 0, 25)
        self.assertEqual(result["all"]["ticks"]["any"], 10)

    def test_unmatched_response_fails_closed(self):
        with self.assertRaisesRegex(ValueError, "no matching request"):
            interval_union([], [(10, True, (0, 64, 8, "read"), 0)], 0, 25)

    def test_idle_core_has_zero_busy_time(self):
        result = interval_union([], [], 0, 25)
        self.assertEqual(result["all"]["ticks"]["any"], 0)

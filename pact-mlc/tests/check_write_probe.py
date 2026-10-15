#!/usr/bin/env python3
"""Correlate real accepted backing packets and array events with ingress masks.

This is separate from the independent newest-byte oracle in PactTester: a
successful readback alone cannot show that a full overwrite avoided a read.
"""
from collections import Counter, defaultdict
import csv
import json
from pathlib import Path
import sys

root = Path(sys.argv[1])
def rows(suffix):
    paths = list(root.glob('*.' + suffix + '.csv'))
    assert len(paths) == 1, paths
    with paths[0].open() as handle:
        return list(csv.DictReader(handle))

requests, backing, commands = rows('requests'), rows('backing'), rows('commands')
functional = rows('functional')
stats = {}
for line in (root / 'stats.txt').read_text().splitlines():
    fields = line.split()
    if len(fields) > 1 and fields[0].startswith('system.mlc.'):
        try: stats[fields[0].removeprefix('system.mlc.')] = float(fields[1])
        except ValueError: pass
by_key = {}
for request in requests:
    key = int(request['transaction']), int(request['origin_tick'])
    assert key not in by_key, ('duplicate lookup / invalid request', key)
    by_key[key] = request
    assert int(request['tick']) % 500 == int(request['origin_tick']) % 500 == 0
memory = defaultdict(list)
for packet in backing:
    key = int(packet['transaction']), int(packet['origin_tick'])
    assert key in by_key, ('backing request lacks live originating request', packet)
    memory[key].append(packet)
physical = defaultdict(list)
for command in commands:
    key = int(command['transaction']), int(command['origin_tick'])
    assert key in by_key, ('physical operation lacks live originating request', command)
    physical[key].append(command)
actions = Counter()
for key, request in by_key.items():
    action = request['action']; actions[action] += 1
    size, mask = int(request['size']), int(request['byte_mask'])
    fills = [packet for packet in memory[key] if packet['fill'] == '1']
    if action == 'invalid':
        assert mask == 0 and not memory[key] and not physical[key], request
    elif action.startswith('full-'):
        assert size == 64 and mask == (1 << 64) - 1 and not fills, request
    elif action == 'partial-miss':
        assert mask != 0 and mask != (1 << 64) - 1 and len(fills) == 1, request
        assert int(fills[0]['address']) == (int(request['address']) & ~63)
    elif action == 'partial-hit':
        assert mask != 0 and mask != (1 << 64) - 1 and not fills, request
        ops = [int(row['operation']) for row in physical[key]]
        assert ops and ops[0] in (0, 1), ('partial hit lacks actual old-image sense', request, ops)
    elif action == 'read-miss':
        assert len(fills) == 1, request
    elif action == 'read-hit':
        assert not fills, request
    else:
        raise AssertionError(('unknown action', request))
assert len(requests) == 46
implicit = [row for row in requests if row['byte_enable_empty'] == '1']
assert len(implicit) == 4
assert Counter(row['action'] for row in implicit) == {
    'full-miss': 1, 'read-hit': 2, 'partial-miss': 1}, implicit
for row in implicit:
    assert int(row['byte_mask']) == ((1 << int(row['size'])) - 1) << (int(row['address']) & 63), row
implicit_functional = [row for row in functional if row['byte_enable_empty'] == '1']
assert Counter((row['action'], row['write']) for row in implicit_functional) == {
    ('hit', '1'): 1, ('hit', '0'): 1}, implicit_functional
assert actions['full-miss'] >= 22 and actions['full-hit'] == 1
assert actions['partial-miss'] == 3 and actions['partial-hit'] == 2 and actions['invalid'] == 2
assert stats['fullWriteNoRead'] == actions['full-miss']
assert stats['partialMerges'] == 5 and stats['invalidWrites'] == 2
assert stats['backingReads'] == sum(row['fill'] == '1' for row in backing)
assert stats['backingWrites'] == sum(row['fill'] == '0' for row in backing) > 0
assert any(int(row['address']) == 4096 and row['fill'] == '0' for row in backing), 'functional-updated dirty B not evicted'
print(json.dumps({'status': 'passed', 'requests': len(requests), 'actions': actions,
                  'implicit_byte_enable_timing_requests': len(implicit),
                  'implicit_byte_enable_functional_requests': len(implicit_functional),
                  'actual_backing_reads': stats['backingReads'],
                  'actual_dirty_writebacks': stats['backingWrites'],
                  'full_miss_no_read': stats['fullWriteNoRead'],
                  'partial_merges': stats['partialMerges'], 'invalid_writes': stats['invalidWrites']}, indent=2))

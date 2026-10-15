"""Independent trace checks for actual directory-release packet causality."""
import configparser
import csv
import json
from pathlib import Path
import sys

root = Path(sys.argv[1])
log = Path(sys.argv[2]).read_text()
results = [json.loads(s.split(' ', 1)[1]) for s in log.splitlines()
           if s.startswith('PACT_RELEASE_RESULT ')]
assert len(results) == 1 and results[0]['status'] == 'passed'
result = results[0]
config = configparser.ConfigParser()
config.read(root / 'config.ini')
pair = config['system.tester']['pair_only'] == 'true'
side = config['system.tester']['release_side'] == 'true'
target, survivor = (4224 if side else 0), (64 if pair else 0 if side else 4224)
assert config['system.bus']['type'] == 'NoncoherentXBar'
assert 'system.bus.cpu_side_ports' in config['system.tester']['handoff']
assert 'system.bus.cpu_side_ports' in config['system.mlc']['mem_side']
assert result['protocol_writes'] == 1 and result['native_writes'] >= 1
assert result['release_completions'] == 2 and result['latest_refetches'] == 1
assert result['response_rejections'] == 1 and result['request_retries'] >= 1
assert result['native_requests'] == (11 if pair else 17)

def rows(name):
    with (root / name).open() as stream:
        return list(csv.DictReader(stream))

peer = rows('system.tester.release-peer.csv')
commands = rows('system.mlc.commands.csv')
requests = rows('system.mlc.requests.csv')

def phases(phase):
    return [r for r in peer if r['phase'] == phase]

def one(phase):
    found = phases(phase)
    assert len(found) == 1, (phase, found)
    return found[0]

accepted = one('protocol-wb-accepted')
memory_response = one('protocol-wb-memory-response')
response = one('protocol-wb-response')
assert int(memory_response['tick']) >= int(accepted['tick']) + 40 * 500
assert int(response['tick']) >= int(memory_response['tick'])
issued = phases('release-issued')
done = phases('release-finished')
acks = phases('release-ack-accepted')
assert len(issued) == len(done) == len(acks) == 2
assert [r['ticket'] for r in issued] == ['1', '2']
assert all(int(r['tick']) > int(response['tick']) for r in issued)
assert not phases('authorization-denied')
assert all(int(r['address']) == target for r in phases('authorization-granted'))
for send, ack, finish in zip(issued, acks, done):
    assert send['ticket'] == ack['ticket'] == finish['ticket']
    assert int(ack['tick']) == int(finish['tick'])
    assert peer.index(ack) < peer.index(finish), 'freeze removed before accepted response'

rejected = one('release-ack-rejected')
retry = one('release-ack-retry')
assert int(retry['tick']) == int(rejected['tick']) + 80 * 500
assert int(acks[0]['tick']) == int(retry['tick'])
blocked = one('same-address-request-rejected')
probe_issued = one('probe-issued')
probe_done = one('probe-complete')
assert int(rejected['tick']) < int(blocked['tick']) < int(retry['tick'])
assert int(probe_issued['tick']) > int(done[1]['tick'])
assert int(probe_done['tick']) > int(done[1]['tick'])

release_requests = [r for r in requests if r['action'].startswith('release-')]
assert [r['action'] for r in release_requests] == ['release-hit', 'release-miss']
for i, request in enumerate(release_requests):
    key = request['transaction'], request['origin_tick']
    assert int(request['origin_tick']) == int(issued[i]['tick'])
    observed = [r for r in commands if (r['transaction'], r['origin_tick']) == key]
    if i == 0:
        assert len(observed) == 1 and observed[0]['operation'] == '5'
        assert observed[0]['duration_cycles'] == '2'
        assert int(observed[0]['tick']) == int(request['origin_tick']) + 4 * 500
        assert int(rejected['tick']) == int(observed[0]['tick'])
    else:
        assert not observed, 'idempotent release miss touched the array /metadata'
        assert int(acks[1]['tick']) == int(request['origin_tick']) + 2 * 500
    for file in ('system.mlc.tbe.csv', 'system.mlc.pipeline.csv', 'system.mlc.backing.csv'):
        assert not [r for r in rows(file) if (r['transaction'], r['origin_tick']) == key], (file, key)

# Read routing before and after metadata removal proves the surviving owner
# stays in its original physical domain. No private native lookup API is used.
reads = [r for r in requests if r['action'] == 'read-hit']
before = [r for r in reads if int(r['tick']) < int(accepted['tick'])]
after = [r for r in reads if int(done[0]['tick']) < int(r['tick']) < int(issued[1]['tick'])]
assert [int(r['address']) for r in before] == [target, survivor]
assert len(after) == 1 and int(after[0]['address']) == survivor

def senses(request):
    return [r for r in commands if r['transaction'] == request['transaction']
            and r['origin_tick'] == request['origin_tick'] and r['operation'] in ('0', '1')]

if not pair:
    a, b = senses(before[0]), senses(before[1])
    assert len(a) == len(b) == 1 and a[0]['tile'] == b[0]['tile']
    assert (a[0]['operation'], b[0]['operation']) == (('0', '1') if side else ('1', '0'))
    kept = senses(after[0])
    assert len(kept) == 1 and kept[0]['tile'] == b[0]['tile']
    assert kept[0]['operation'] == b[0]['operation']
assert all(int(r['address']) != target for r in phases('native-wb-accepted'))
assert len([r for r in phases('backing-read') if int(r['address']) == target]) == 1
print(json.dumps({'status': 'passed', 'oracle': result,
    'real_external_write_response_before_authorization': True,
    'release_hit_commit_cycles': 4, 'release_miss_ack_cycles': 2,
    'response_hold_cycles': 80, 'freeze_retained_until_accepted_response': True,
    'no_release_array_tbe_pipeline_or_backing_access': True,
    'hs_survivor_domain_unchanged': not pair,
    'scope': 'real native packets; simulated protocol peer, NOT Ruby /SLICC or checkpoint proof'}, indent=2))

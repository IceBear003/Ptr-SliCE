"""Actual end-to-end Ruby oracle and bounded native SLICC data causality."""
import configparser
import csv
import json
from pathlib import Path
import re
import sys

ROOT = Path(__file__).resolve().parents[1]
out = Path(sys.argv[1])
log = Path(sys.argv[2]).read_text()
sources = int(sys.argv[3])
assert 'PACT_NATIVE_LLC completed tick=' in log and 'NO resident L2 Entry.DataBlk' in log
assert 'PACT_NATIVE_LLC drained after tester stopped issuing' in log
config = configparser.ConfigParser(interpolation=None)
config.read(out/'config.ini')
counts = {role: sum(config[s].get('type') == 'PACT_MLC_NATIVE_'+role+'_Controller'
                   for s in config.sections()) for role in ('L1Cache', 'L2Cache', 'Directory')}
assert counts == {'L1Cache': sources, 'L2Cache': 1, 'Directory': 1}, counts
assert not any(config[s].get('type', '').startswith(('MESI_Two_Level_', 'PACT_MLC_L2'))
               for s in config.sections())
def only_type(kind):
    found = [s for s in config.sections() if config[s].get('type') == kind]
    assert len(found) == 1, (kind, found)
    return found[0]
native = only_type('PactMlcCache')
gate = only_type('PactSliccGate')
endpoint = only_type('PactRubyData')
l2 = only_type('PACT_MLC_NATIVE_L2Cache_Controller')
assert config[native]['protocol_store'] == 'true'
assert config[native]['hybrid'] == config[native]['delta'] == config[native]['predictor'] == 'false'
assert config[l2]['number_of_TBEs'] == config[gate]['slots'] == config[endpoint]['slots'] == '8'
assert config[l2]['mlc_gate'] == gate
assert config[endpoint]['port'] == native+'.cpu_side'

text = (ROOT/'protocol-extra/PACT_Native-L2cache.sm').read_text()
entry = re.search(r'structure\(Entry,.*?\n  \}', text, re.S).group(0)
assert 'DataBlock' not in entry and 'cache_entry.DataBlk' not in text
generated = (ROOT/'gem5/build/PACT_RUBY_X86/mem/ruby/protocol/PACT_MLC_NATIVE/L2Cache_Entry.hh').read_text()
assert 'm_DataBlk' not in generated

def rows(suffix):
    files = list(out.glob('*'+suffix))
    assert len(files) == 1, (suffix, files)
    with files[0].open() as stream:
        return list(csv.DictReader(stream))

gates, stores = rows('.gate.csv'), rows('.store.csv')
assert len([r for r in gates if r['phase'] == 'bind']) == 1
assert len([r for r in gates if r['phase'] == 'bind-queues']) == 1
requests, commands = rows('.requests.csv'), rows('.commands.csv')
assert not rows('.backing.csv'), 'Encoded LLC silently bypassed Ruby directory/memory'
assert not rows('.retirement.csv'), 'Pair directory-driven binding unexpectedly evicted a physical owner'
assert not [r for r in requests if r['action'] == 'read-miss']
submit = [r for r in gates if r['phase'] == 'submit']
consume = [r for r in gates if r['phase'] == 'consume']
def key(r): return r['address'], r['token']
store_groups, gate_groups = {}, {}
for row in stores: store_groups.setdefault(key(row), []).append(row)
for row in gates: gate_groups.setdefault(key(row), []).append(row)
consume_by_key = {key(row): row for row in consume}
assert submit and len({key(r) for r in submit}) == len(submit)
assert len({key(r) for r in consume}) == len(consume)
assert {key(r) for r in consume} <= {key(r) for r in submit}
live, peak = set(), 0
for row in gates:
    if row['phase'] == 'submit':
        assert key(row) not in live
        live.add(key(row)); peak = max(peak, len(live))
    elif row['phase'] == 'consume':
        live.remove(key(row))
assert peak <= 8 and not live, ('native gate not drained', live)
completed_keys = {key(r) for r in consume}
kinds = {k: sum(r['kind'] == k and key(r) in completed_keys for r in submit) for k in ('0', '1', '2')}
all_kinds = {k: sum(r['kind'] == k for r in submit) for k in ('0', '1', '2')}
assert all(kinds.values()), ('need real hit, fill/owner write and directory-release coverage', kinds)
for event in submit:
    related = store_groups.get(key(event), [])
    phases = [r['phase'] for r in related]
    expected = {
        '0': ['submit', 'issue-read', 'done-read', 'ready', 'retire'],
        '1': ['submit', 'issue-write', 'done-write', 'issue-read', 'done-read', 'ready', 'retire'],
        '2': ['submit-release', 'issue-release', 'done-release', 'ready', 'retire'],
    }[event['kind']]
    # RubyTester stops at its completed-check threshold, not global drain.
    # In-flight tails must be a valid finite prefix; do not invent completion.
    assert phases == expected[:len(phases)], (event, phases)
    if key(event) not in completed_keys:
        assert len(phases) < len(expected)
        continue
    assert phases == expected, (event, phases)
    done = consume_by_key[key(event)]
    ready = [r for r in related if r['phase'] == 'ready'][0]
    assert int(done['tick']) >= int(ready['tick'])
    assert int(related[-1]['tick']) == int(done['tick'])
    if event['kind'] == '2':
        auth = [r for r in gate_groups[key(event)] if r['phase'] == 'release-authorized']
        ack = [r for r in gate_groups[key(event)] if r['phase'] == 'release-native-ack']
        assert auth and len(ack) == 1 and int(ack[0]['tick']) <= int(ready['tick'])

assert kinds['2'] <= len([r for r in requests if r['action'].startswith('release-')]) <= all_kinds['2']
assert kinds['0']+kinds['1'] <= len([r for r in requests if r['action'] == 'read-hit']) <= all_kinds['0']+all_kinds['1']
assert any(r['operation'] in ('2', '3') for r in commands)
stats = (out/'stats.txt').read_text()
for name in ('backingReads', 'backingWrites'):
    assert re.search(r'^'+re.escape(native+'.'+name)+r'\s+0\b', stats, re.M)
assert re.search(r'^simFreq\s+1000000000000\b', stats, re.M)
print(json.dumps({'status': 'passed', 'protocol': 'PACT_MLC_NATIVE', 'controllers': counts,
    'ruby_check_threshold': int(config['system.cpu']['checks_to_complete']),
    'native_read_transactions': kinds['0'], 'native_write_readback_transactions': kinds['1'],
    'directory_driven_releases': kinds['2'], 'no_resident_l2_data_block': True,
    'peak_gate_transactions': peak, 'in_flight_after_endpoint_drain': len(live),
    'head_identity_conflicts': sum(r['phase'] == 'head-conflict' for r in gates),
    'no_native_backing_access_or_physical_eviction': True,
    'scope': 'actual coherent Pair LLC data, endpoint drain and Ruby byte oracle; NOT Hybrid two-owner retirement, CPU/SPEC, protocol checkpoint or NoC escape proof'}, indent=2))

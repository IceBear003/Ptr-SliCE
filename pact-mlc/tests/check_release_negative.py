"""Release misuse must fail before any native metadata or array command."""
import csv
import json
from pathlib import Path
import resource
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
binary = Path(sys.argv[1])
authority = 'Protocol release lacks completed latest-data responsibility transfer'
malformed = 'Invalid protocol-authorized release request'
cases = {'early': authority, 'stale': authority, 'address': authority, 'deny': authority,
         'zero': malformed, 'command': malformed, 'write-info': malformed,
         'untagged': 'Bound retirement interface requires aligned full-line data or authorized release'}

def suppress_core():
    resource.setrlimit(resource.RLIMIT_CORE, (0, 0))

results = []
for case, reason in cases.items():
    out = ROOT / 'results' / ('release-negative-' + case)
    process = subprocess.run([str(binary), '-d', str(out), str(ROOT / 'configs/release_probe.py'),
                              '--negative', case], cwd=ROOT, stdout=subprocess.PIPE,
                             stderr=subprocess.STDOUT, text=True, timeout=60, preexec_fn=suppress_core)
    (ROOT / 'results' / ('release-negative-' + case + '.log')).write_text(process.stdout)
    assert process.returncode == -6, (case, process.returncode, process.stdout[-3000:])
    assert reason.lower() in process.stdout.lower(), (case, process.stdout[-3000:])
    with (out / 'system.tester.release-peer.csv').open() as stream:
        peer = list(csv.DictReader(stream))
    attempt = [r for r in peer if r['phase'] in ('early-release-issued', 'release-ticket-published')]
    assert len(attempt) == 1, (case, attempt)
    tick = int(attempt[0]['tick'])
    assert not [r for r in peer if r['phase'] in ('release-ack-accepted', 'release-finished')]
    with (out / 'system.mlc.commands.csv').open() as stream:
        commands = list(csv.DictReader(stream))
    assert not [r for r in commands if int(r['tick']) >= tick], (case, 'native command after rejected authority')
    if case == 'early':
        assert not [r for r in peer if r['phase'] == 'protocol-wb-response']
    results.append({'case': case, 'exit': process.returncode, 'reason': reason,
                    'no_native_command_or_release_completion': True})
print(json.dumps({'status': 'passed', 'cases': results,
    'scope': 'simulator fail-stop before release; not hardware recovery /complete protocol verification'}, indent=2))

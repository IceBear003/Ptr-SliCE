#!/usr/bin/env python3
"""Assert that actual gem5 exercised the important management paths."""
import json
from pathlib import Path
import sys
values={}
for line in (Path(sys.argv[1])/'stats.txt').read_text().splitlines():
    fields=line.split()
    if len(fields)>1 and fields[0].startswith('system.mlc.'):
        try:values[fields[0].removeprefix('system.mlc.')]=float(fields[1])
        except ValueError:pass
for name in ['hardWrites','softWrites','hardReads','softReads','evictions']:
    assert values[name]>0,(name,values.get(name))
if '--hybrid' in sys.argv:
    for name in ['sharing','strictExits','deltaSuccess','deltaFail']:
        assert values[name]>0,('Unexercised path',name,values.get(name))
if '--concurrent' in sys.argv:assert values['maxConcurrent']>=2
if '--multi-tbe' in sys.argv:
    assert 2<=values['maxBankInFlight']<=6,values['maxBankInFlight']
    assert values['arrayWaitCycles']>0
if '--same-bank' in sys.argv:
    assert values['maxConcurrent']==1
    assert values['maxBankInFlight']==6
    assert values['exitWaitCycles']>0
if '--saturated' in sys.argv:assert values['maxInFlight']>=32
print(json.dumps({'status':'passed','exercised_counters':{key:values[key]
    for key in ['sharing','strictExits','deltaSuccess','deltaFail','maxConcurrent',
                'maxInFlight','maxBankInFlight','arrayWaitCycles','exitWaitCycles']}},indent=2))

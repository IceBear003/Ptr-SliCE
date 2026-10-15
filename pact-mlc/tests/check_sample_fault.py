#!/usr/bin/env python3
"""Actual gem5 injection trace + ECC counters, not a unit-model assertion."""
import csv
import json
from pathlib import Path
import sys
directory=Path(sys.argv[1]);kind=sys.argv[2]
values={}
for line in (directory/'stats.txt').read_text().splitlines():
    fields=line.split()
    if len(fields)>1 and fields[0].startswith('system.mlc.'):
        try:values[fields[0].removeprefix('system.mlc.')]=float(fields[1])
        except ValueError:pass
rows=list(csv.DictReader((directory/'system.mlc.sample-fault.csv').open()))
bits=[0] if kind=='single' else [0,1]
assert [int(row['bit']) for row in rows]==bits,rows
assert all(int(row['cycle'])==128 and int(row['bank'])==0 and int(row['slot'])==0 and
           int(row['initial_record_valid'])==1 for row in rows),rows
assert values['sampleFaultFlips']==len(bits),values
assert values['sampleEccCorrected']==(kind=='single'),values
assert values['sampleEccUncorrectable']==(kind=='double'),values
assert values['hardWrites']>0 and values['softWrites']>0,values
print(json.dumps({'status':'passed','kind':kind,'flipped_bits':bits,
    'corrected':values['sampleEccCorrected'],'discarded':values['sampleEccUncorrectable'],
    'scope':'actual live sample codeword injection, observed ECC behavior; workload data oracle must also pass'},indent=2))

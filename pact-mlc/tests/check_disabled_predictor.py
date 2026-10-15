#!/usr/bin/env python3
"""A disabled policy must not use an untimed prediction/sampling backdoor."""
import configparser
import csv
import json
from pathlib import Path
import sys
root=Path(sys.argv[1]);config=configparser.ConfigParser();config.read(root/'config.ini')
assert not config.getboolean('system.mlc','hybrid') or not config.getboolean('system.mlc','predictor')
values={}
for line in (root/'stats.txt').read_text().splitlines():
    fields=line.split()
    if len(fields)>1 and fields[0].startswith('system.mlc.'):
        try:values[fields[0].removeprefix('system.mlc.')]=float(fields[1])
        except ValueError:pass
for name in ('predictorQueries','predictorTraining','predictorSweeps','predictorDropped',
             'predictorAliasDropped','predictorEpochDropped','predictorWaitCycles',
             'sampleEccCorrected','sampleEccUncorrectable','sharing'):
    assert values[name]==0,(name,values[name])
with (root/'system.mlc.predictor.csv').open() as source:
    assert not list(csv.DictReader(source)),'disabled prediction emitted clocked port events'
assert values['reads']>0 and values['writes']>0 and values['backingWrites']>0,'no real workload / dirty eviction'
print(json.dumps({'status':'passed','prediction_accesses':0,'prediction_port_events':0,
                 'actual_reads':values['reads'],'actual_writes':values['writes'],
                 'dirty_writebacks':values['backingWrites'],'scope':'disabled policy; not physical area removal'},indent=2))

#!/usr/bin/env python3
"""Verify actual gem5 shared prediction SRAM port events and latency."""
import csv
import json
from pathlib import Path
import sys

def check(directory):
    paths=list(Path(directory).glob('*.predictor.csv'))
    assert len(paths)==1,paths
    pending={};last={};counts={0:0,1:0,2:0};completed={0:0,1:0,2:0}
    sweep_index={};sweep_last={};sweep_count={};max_cycle=0;rows=0
    with paths[0].open() as source:
        for raw in csv.DictReader(source):
            row={k:int(v) if k!='phase' else v for k,v in raw.items()}
            rows+=1;bank=row['bank'];kind=row['kind'];cycle=row['cycle']
            assert kind in counts and 0<=row['index']<256,row
            assert row['done']-row['start']==2,('not a two-cycle operation',row)
            max_cycle=max(max_cycle,cycle)
            if row['phase']=='issue':
                assert cycle==row['start'] and bank not in pending,row
                assert row['start']>=last.get(bank,0),('same-bank SRAM overlap',row)
                if kind==2:
                    assert row['index']==sweep_index.get(bank,0),('skipped background entry',row)
                    assert cycle-sweep_last.get(bank,0)<=66,('background sweep starvation',row)
                    sweep_last[bank]=cycle;sweep_count[bank]=sweep_count.get(bank,0)+1
                    sweep_index[bank]=(row['index']+1)%256
                else:
                    region=row['region']
                    assert row['index']==(region^(region>>8)^(region>>16))&255,row
                last[bank]=row['done'];pending[bank]=row;counts[kind]+=1
            else:
                assert row['phase']=='done' and cycle==row['done'],row
                issued=pending.pop(bank)
                assert all(row[k]==issued[k] for k in row if k not in ('phase','cycle')),row
                completed[kind]+=1
    assert counts[0]>0 and counts[1]>0 and counts[2]>0,counts
    # Simulator exit may leave only genuinely in-flight final operations.
    assert all(row['done']>max_cycle for row in pending.values()),pending
    # One sweep per 64 cycles, delayed at most two cycles by an in-flight op.
    for bank in last:
        assert sweep_count[bank]>=max_cycle//64-1,('background sweep starvation',bank)
    return {'status':'passed','trace_rows':rows,'query_operations':counts[0],
            'training_operations':counts[1],'sweep_operations':counts[2],
            'pending_at_exit':len(pending),'operation_latency_cycles':2,
            'same_bank_port_nonoverlap':True,'background_sweep_not_starved':True}

if __name__=='__main__':
    print(json.dumps(check(sys.argv[1]),indent=2))

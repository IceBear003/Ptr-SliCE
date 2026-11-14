#!/usr/bin/env python3
"""Check actual array/pipeline intervals and actual-owner retained TBE dependencies."""
import configparser
from trace_config import native_clock_period,native_object
import csv
import json
from pathlib import Path
import sys
from check_flush_pipeline_trace import check as check_pipeline,records
from check_flush_tbe_trace import check as check_tbe

def check(directory,require_overlap=False):
    config=configparser.ConfigParser();config.read(Path(directory)/'config.ini')
    period=native_clock_period(config,native_object(config))
    paths=list(Path(directory).glob('*.commands.csv'))
    assert len(paths)==1,paths
    rows=records(paths[0])
    intervals=[]
    last={};last_metadata={};metadata_count=0
    for row in rows:
        op=int(row['operation'])
        end=int(row['tick']);duration=int(row['duration_cycles'])*period
        start=end-duration;bank=int(row['bank'])
        assert start%period==0 and end%period==0,('off-edge command',row)
        if op in (4,5,15,18):
            assert start>=last_metadata.get(bank,0),(bank,'overlapping metadata port')
            last_metadata[bank]=end;metadata_count+=1
        if op>3:continue
        assert start>=last.get(bank,0),(bank,start,last.get(bank),'overlapping same bank')
        last[bank]=end
        intervals.append((start,end,bank))
    assert intervals,'No physical command evidence'
    edges=sorted([(s,1) for s,e,b in intervals]+[(e,-1) for s,e,b in intervals])
    count=0;peak=0
    for tick,delta in edges:
        count+=delta;peak=max(peak,count)
    if require_overlap:assert peak>=2,('No cross-bank array overlap',peak)
    command_count=len(intervals)
    del edges,intervals
    return {'command_count':command_count,'same_bank_nonoverlap':True,
            'metadata_commits_and_drops':metadata_count,'metadata_port_nonoverlap':True,
            'peak_simultaneous_array_commands':peak,'clock_tick_period':period,
            'pipeline':check_pipeline(directory),'tbe':check_tbe(directory)}

if __name__=='__main__':
    print(json.dumps(check(sys.argv[1],'--require-overlap' in sys.argv),indent=2))

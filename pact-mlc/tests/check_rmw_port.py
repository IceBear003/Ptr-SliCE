"""Actual issue/done, finite queue and per-bank ALU occupancy verification."""
from collections import defaultdict
import configparser
import csv
import json
from pathlib import Path
import sys

def check(directory):
    root=Path(directory)
    config=configparser.ConfigParser();config.read(root/'config.ini')
    latency=int(config['system.mlc']['rmw_cycles'])
    slots=int(config['system.mlc']['tbes_per_bank'])
    banks=int(config['system.mlc']['banks'])
    with (root/'system.mlc.rmw-port.csv').open() as f:events=list(csv.DictReader(f))
    with (root/'system.mlc.rmw.csv').open() as f:applications=list(csv.DictReader(f))
    def key(row):return int(row['transaction']),int(row['origin_tick'])
    issues={};done={};by_bank=defaultdict(list)
    for row in events:
        phase=row['phase'];k=key(row)
        assert phase in ('issue','done') and 0<=int(row['bank'])<banks,row
        target=issues if phase=='issue' else done
        assert k not in target,('duplicate ALU event',row);target[k]=row
    assert issues.keys()==done.keys() and len(issues)==len(applications)>0
    for application in applications:
        k=key(application);issue=issues[k];finish=done[k]
        start,end,ready=(int(issue[name]) for name in ('start','done','ready'))
        assert start>=ready and end-start==latency and int(issue['cycle'])==start
        assert int(finish['cycle'])==end
        for field in ('bank','transaction','origin_tick','address','ready','start','done'):
            assert issue[field]==finish[field],(field,issue,finish)
        assert int(application['tick'])==500*end
        assert int(application['address'])&~63==int(issue['address'])
        by_bank[int(issue['bank'])].append((start,end,ready,k))
    queue_peak=0
    for bank,intervals in by_bank.items():
        intervals.sort();previous=-1
        for start,end,ready,k in intervals:
            assert start>=previous,('overlapping same-bank ALUs',bank,intervals)
            previous=end
        assert [ready for start,end,ready,k in intervals]==sorted(ready for start,end,ready,k in intervals),\
            ('ALU FIFO readiness order violated',bank)
        edges=[]
        for start,end,ready,k in intervals:
            if ready<start:edges.extend(((ready,1),(start,-1)))
        depth=0
        for tick,change in sorted(edges):
            depth+=change;queue_peak=max(queue_peak,depth)
            assert 0<=depth<=slots,('queue exceeded TBE capacity',bank,depth)
        assert depth==0
    active=peak=0
    for tick,change in sorted((tick,change) for intervals in by_bank.values()
                              for start,end,ready,k in intervals for tick,change in ((start,1),(end,-1))):
        active+=change;peak=max(peak,active)
    assert active==0 and peak<=banks
    stats={}
    for line in (root/'stats.txt').read_text().splitlines():
        fields=line.split()
        if len(fields)>1 and fields[0].startswith('system.mlc.'):
            try:stats[fields[0].removeprefix('system.mlc.')]=float(fields[1])
            except ValueError:pass
    wait=sum(int(row['start'])-int(row['ready']) for row in issues.values())
    assert stats['rmwAluOperations']==len(issues)
    assert stats['rmwWaitCycles']==wait
    assert stats['maxRmwInFlight']==peak
    assert stats['maxRmwQueued']==queue_peak,(stats['maxRmwQueued'],queue_peak)
    return {'status':'passed','operations':len(issues),'latency_and_ii_cycles':latency,
            'same_bank_nonoverlap':True,'queue_wait_cycles':wait,'peak_queued_per_bank':queue_peak,
            'peak_parallel_alus':peak,'scope':'RMW resource trace; not arbitrary functor synthesis or coherence'}

if __name__=='__main__':print(json.dumps(check(sys.argv[1]),indent=2))

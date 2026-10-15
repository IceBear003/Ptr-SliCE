"""Exact cold-burst FIFO service and cross-bank parallelism verification."""
import csv
import json
from pathlib import Path
import sys
from check_rmw_port import check

root=Path(sys.argv[1]);log=Path(sys.argv[2]).read_text()
records=[line.removeprefix('PACT_RMW_BURST_RESULT ') for line in log.splitlines()
         if line.startswith('PACT_RMW_BURST_RESULT ')]
assert len(records)==1
oracle=json.loads(records[0]);assert oracle['status']=='passed'
assert oracle['operations']==16 and oracle['backing_reads']==oracle['amo_calls']==8
port=check(root);latency=port['latency_and_ii_cycles']
with (root/'system.mlc.rmw-port.csv').open() as f:
    issues=[row for row in csv.DictReader(f) if row['phase']=='issue']
assert len(issues)==8
ready_start=oracle['burst_tick']//500+2
for bank,addresses in ((0,[640,512,384,256,128,0]),(1,[192,64])):
    selected=[row for row in issues if int(row['bank'])==bank]
    assert [int(row['address']) for row in selected]==addresses,selected
    assert [int(row['ready']) for row in selected]==[ready_start+i for i in range(len(addresses))]
    assert [int(row['start']) for row in selected]==[ready_start+i*latency for i in range(len(addresses))]
assert port['queue_wait_cycles']==16*(latency-1) and port['peak_parallel_alus']==2
assert port['peak_queued_per_bank']==5-5//latency
with (root/'system.mlc.requests.csv').open() as f:requests=list(csv.DictReader(f))
assert sum(row['action']=='rmw-miss' for row in requests)==8
assert sum(row['action']=='read-hit' for row in requests)==8
with (root/'system.mlc.backing.csv').open() as f:backing=list(csv.DictReader(f))
assert len(backing)==8 and all(row['fill']=='1' for row in backing)
print(json.dumps({'status':'passed','oracle':oracle,'port':port,
                  'test_endpoint':'bounded synthetic same-edge backing responses; not DRAM bandwidth evidence'},indent=2))

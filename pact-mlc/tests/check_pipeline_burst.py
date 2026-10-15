"""Exact encoder FIFO and II=1 under eight simultaneous actual memory returns."""
import csv
import json
from pathlib import Path
import sys
from check_pipeline_trace import check
from check_tbe_trace import check as check_tbe

root=Path(sys.argv[1]);log=Path(sys.argv[2]).read_text()
records=[line.removeprefix('PACT_PIPELINE_BURST_RESULT ') for line in log.splitlines()
         if line.startswith('PACT_PIPELINE_BURST_RESULT ')]
assert len(records)==1
oracle=json.loads(records[0]);assert oracle['status']=='passed'
assert oracle['operations']==16 and oracle['backing_reads']==8 and oracle['amo_calls']==0
summary=check(root)
tbe=check_tbe(root)
assert tbe['front_transactions']==8 and tbe['backend_transactions']==16
assert tbe['plane_reads']==136 and tbe['plane_writes']==96 and tbe['protected_senses']==8 and tbe['protected_responses']==16
assert tbe['peak_queued_accesses']==6 and tbe['simultaneous_read_write_plane_edges']>0
with (root/'system.mlc.tbe.csv').open() as f:accesses=list(csv.DictReader(f))
inputs=[r for r in accesses if r['phase']=='issue' and r['kind']=='6' and r['source']=='1']
for bank,addresses in ((0,[640,512,384,256,128,0]),(1,[192,64])):
    selected=[r for r in inputs if int(r['bank'])==bank]
    assert [int(r['address']) for r in selected]==addresses
    assert [int(r['start']) for r in selected]==[oracle['burst_tick']//500+i for i in range(len(addresses))]
with (root/'system.mlc.pipeline.csv').open() as f:rows=list(csv.DictReader(f))
issues=[r for r in rows if r['phase']=='issue' and r['kind']=='0']
if issues:
    assert len(issues)==8
    for bank,addresses in ((0,[640,512,384,256,128,0]),(1,[192,64])):
        selected=[r for r in issues if int(r['bank'])==bank]
        assert [int(r['address']) for r in selected]==addresses,selected
        ready_offset=8 if bank==0 else 4
        assert [int(r['ready']) for r in selected]==[oracle['burst_tick']//500+ready_offset+i for i in range(len(addresses))]
        # Two codec slots are held through finite encoded-target SRAM writes.
        offsets=[8,9,13,14,16,17] if bank==0 else [4,5]
        assert [int(r['start']) for r in selected]==[oracle['burst_tick']//500+i for i in offsets]
    assert summary['input_wait_cycles']==14 and summary['output_wait_cycles']==29
    assert summary['peak_input_indexes']==4 and tbe['input_wait_cycles']==50
    assert summary['peak_unit_slots']==2 and summary['jobs_by_kind'][2]==4
else:
    assert summary['jobs_by_kind'].get(0,0)==0
    # Pair still uses the same finite input /target /control SRAM sequence.
    ecc=[r for r in rows if r['phase']=='issue' and r['kind']=='4']
    assert len(ecc)==8
    for bank,addresses in ((0,[640,512,384,256,128,0]),(1,[192,64])):
        selected=[r for r in ecc if int(r['bank'])==bank]
        assert [int(r['address']) for r in selected]==addresses,selected
        assert [int(r['start']) for r in selected]==[int(selected[0]['ready'])+i for i in range(len(addresses))]
    assert summary['input_wait_cycles']==0 and summary['output_wait_cycles']==16
    assert tbe['input_wait_cycles']==64 and summary['peak_input_indexes']==1
    assert summary['peak_unit_slots']==1
with (root/'system.mlc.requests.csv').open() as f:requests=list(csv.DictReader(f))
assert sum(r['action']=='read-miss' for r in requests)==8 and sum(r['action']=='read-hit' for r in requests)==8
with (root/'system.mlc.backing.csv').open() as f:backing=list(csv.DictReader(f))
assert len(backing)==8 and all(r['fill']=='1' for r in backing)
print(json.dumps({'status':'passed','oracle':oracle,'pipeline':summary,'tbe':tbe,
                  'bounded_reverse_memory_returns':True,'second_batch_uses_actual_domains':True},indent=2))

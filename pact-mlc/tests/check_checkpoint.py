#!/usr/bin/env python3
"""Compare actual uninterrupted continuation and fresh-process restoration."""
import configparser
import csv
import json
from pathlib import Path
import sys

baseline,restored,checkpoint=map(Path,sys.argv[1:4])
a=json.loads((baseline/'checkpoint-result.json').read_text())
b=json.loads((restored/'checkpoint-result.json').read_text())
assert a['status']==b['status']=='passed' and not a['restore'] and b['restore']
assert a['checkpoint_tick']==b['checkpoint_tick'] and a['end_tick']==b['end_tick']
assert a['verified_saved_lines']==b['verified_saved_lines']>0
ini=configparser.ConfigParser(interpolation=None);ini.read(checkpoint/'m5.cpt')
blob=bytes.fromhex(ini['system.mlc']['pact_state']);h=14695981039346656037
for byte in blob[:-8]:h=((h^byte)*1099511628211)&((1<<64)-1)
assert h==int.from_bytes(blob[-8:],'little'), 'saved blob integrity'
cursor=24
def u64():
    global cursor
    v=int.from_bytes(blob[cursor:cursor+8],'little');cursor+=8;return v
config=[u64() for _ in range(8)];cursor+=3
modes={};dirty=delta=0
for _ in range(config[0]*config[1]*config[2]):
    cursor+=74 # two actual 32B + 4B ECC + valid domains
    main=blob[cursor:cursor+13];cursor+=13;side=blob[cursor:cursor+13];cursor+=13
    mode=blob[cursor];cursor+=4
    modes[mode]=modes.get(mode,0)+1
    dirty+=bool(main[0] and main[1])+bool(side[0] and side[1]);delta+=bool(main[0] and main[2])
assert dirty>0, 'did not checkpoint any dirty owner'
if '--shared' in sys.argv:assert modes.get(4,0)>0,'no saved independent H/S owners'
if '--delta' in sys.argv:assert delta>0,'no saved frozen-base line'
if '--inflight' in sys.argv:assert a['checkpoint_tick']>a['before_drain_tick'],'no verified drain wait'
def read_rows(root,suffix):
    paths=list(root.glob('*.'+suffix+'.csv'));assert len(paths)==1
    with paths[0].open() as stream:return list(csv.DictReader(stream))
comparisons={}
positions=json.loads((checkpoint/'checkpoint-positions.json').read_text())
for suffix in ('commands','requests','backing','predictor','pipeline','tbe'):
    original=read_rows(baseline,suffix);replayed=read_rows(restored,suffix)
    # Predictor begin/end resume positions are preserved; carry-in completions
    # legitimately started before the checkpoint, with the same absolute time.
    tail=original[positions[suffix]:]
    assert tail==replayed,(suffix,'post-checkpoint event sequence / timing differs',len(tail),len(replayed))
    comparisons[suffix]=len(tail)
def model_stats(root):
    values={}
    for line in (root/'stats.txt').read_text().splitlines():
        fields=line.split()
        if len(fields)>1 and fields[0].startswith('system.mlc.'):
            try:values[fields[0]]=float(fields[1])
            except ValueError:pass
    return values
assert model_stats(baseline)==model_stats(restored),'post-restore ROI metrics differ'
print(json.dumps({'status':'passed','checkpoint_tick':a['checkpoint_tick'],'end_tick':a['end_tick'],
                  'verified_saved_lines':a['verified_saved_lines'],'saved_dirty_owners':dirty,'saved_delta_lines':delta,
                  'saved_modes':modes,'identical_continuation_events':comparisons},indent=2))

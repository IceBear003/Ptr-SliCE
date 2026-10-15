"""Execute save/continue and restore/continue on actual coherent encoded LLC."""
import csv
import configparser
import json
from pathlib import Path
import subprocess
import sys
from struct import unpack_from

ROOT=Path(__file__).resolve().parents[1]
binary=str(Path(sys.argv[1]).resolve())
checkpoint=ROOT/'results/coherent-warm-checkpoint'
reference=ROOT/'results/coherent-warm-reference'
restored=ROOT/'results/coherent-warm-restored'
audit=ROOT/'results/coherent-warm-validated'
for output,restore in ((reference,False),(restored,True)):
    with (ROOT/'results'/(output.name+'.log')).open('w') as log:
        run=subprocess.run([binary,'-d',str(output),str(ROOT/'configs/ruby_native_llc_probe.py'),
            '--coherent-checkpoint',str(checkpoint),'--finite-buffers','2','--mem-size','1MiB',
            *(['--restore-coherent','--audit-restored-checkpoint',str(audit)] if restore else [])],cwd=ROOT,stdout=log,stderr=subprocess.STDOUT)
    assert run.returncode==0,(output,run.returncode)
ref=json.loads((reference/'coherent-checkpoint-result.json').read_text())
new=json.loads((restored/'coherent-checkpoint-result.json').read_text())
assert ref['status']==new['status']=='passed'
assert not ref['restore'] and new['restore']
assert ref['checkpoint_tick']==new['checkpoint_tick'] and ref['end_tick']==new['end_tick']
assert ref['verified_saved_lines']==new['verified_saved_lines']>=9
assert not list(checkpoint.glob('*.cache.gz')),'used logical CacheRecorder replay instead of actual warm snapshot'
saved=configparser.ConfigParser(interpolation=None);saved.read(checkpoint/'m5.cpt')
loaded=configparser.ConfigParser(interpolation=None);loaded.read(audit/'m5.cpt')
snapshot_fields=0
for section in saved.sections():
    for key in ('pact_coherent_state','pact_state','generation','metadata_generation','next_metadata_issue'):
        if key in saved[section]:
            assert saved[section][key]==loaded[section][key],('actual restored snapshot differs',section,key)
            snapshot_fields+=1
assert snapshot_fields==5
native=next(s for s in saved.sections() if 'pact_state' in saved[s])
blob=bytes.fromhex(saved[native]['pact_state']);cursor=24
def u():
    global cursor
    value=unpack_from('<Q',blob,cursor)[0];cursor+=8;return value
def b():
    global cursor
    value=blob[cursor];cursor+=1;return value
banks,sets,ways,*_= [u() for _ in range(8)]
assert [b(),b(),b()]==[1,1,1]
tiles=[]
def owner():
    return dict(valid=b(),dirty=b(),delta=b(),address=u(),codec=b(),history=b())
for _ in range(banks*sets*ways):
    cursor+=74 # Two actual 32B+4B ECC+valid domains.
    main=owner();side=owner();mode=b();cursor+=3
    tiles.append(dict(main=main,side=side,mode=mode))
assert any(t['mode']==4 and t['main']['address']==0 and t['side']['address']==4352 for t in tiles),'no actual H/S at checkpoint'
assert any(t['main']['valid'] and t['main']['address']==64 and t['main']['delta'] and t['mode']==1 for t in tiles),'no actual Delta at checkpoint'
matched={}
for suffix,position in ref['trace_positions'].items():
    def rows(output):
        files=list(output.glob('*.'+suffix+'.csv'));assert len(files)==1
        with files[0].open() as stream:return list(csv.DictReader(stream))
    a=rows(reference)[position:];b=rows(restored)
    assert a==b,('post-checkpoint actual trace differs',suffix,len(a),len(b))
    matched[suffix]=len(a)
stats={}
for line in (reference/'stats.txt').read_text().splitlines():
    fields=line.split()
    if len(fields)>1:
        try:stats[fields[0]]=float(fields[1])
        except ValueError:pass
print(json.dumps({'status':'passed','reference':ref,'restored':new,'identical_actual_continuation_rows':matched,
    'identical_actual_snapshot_fields':snapshot_fields,'saved_real_hs_and_delta':True,
    'actual_peer_states_and_lru_not_replay':True,
    'scope':'actual save/load warm quiescent coherent objects and encoded native data; requires explicit coverage/state audit, not arbitrary transient/LLSC/HTM or topology support'},indent=2))

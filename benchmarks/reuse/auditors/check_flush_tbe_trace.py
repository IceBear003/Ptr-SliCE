"""Finite TBE audit extended for an actually recalled retained owner, not a stale array image."""
from collections import Counter,defaultdict,namedtuple
import configparser
import csv
import json
from pathlib import Path
import sys
from trace_config import native_object,native_clock_period

MASKS={17:(12,0),16:(9,0),0:(0,9),1:(9,0),2:(0,12),3:(13,0),4:(0,10),5:(10,0),6:(0,10),7:(10,0),
       9:(0,14),10:(14,0),11:(0,12),12:(13,0),13:(0,12),14:(12,0),15:(10,0)}
PAIRS={0:1,4:5,6:7,9:10,11:12,13:14}
Event=namedtuple('Event','kind start done purpose source address serial codec pair delta read_op')
def records(path):
    with path.open() as stream:yield from csv.DictReader(stream)
def request_key(row):return int(row['transaction']),int(row['origin_tick'])

def check(directory):
    root=Path(directory);config=configparser.ConfigParser();config.read(root/'config.ini')
    native=native_object(config);period=native_clock_period(config,native)
    retained_origins=set();retained_captures=defaultdict(dict);retained_remote_encodes=0
    retirement_path=root/(native+'.retirement.csv')
    if retirement_path.is_file():
        for row in records(retirement_path):
            identity=(int(row['transaction']),int(row['token'])-1)
            if row['phase']=='retain-replies-ready':retained_origins.add(identity)
            if row['phase']=='owner-captured':retained_captures[identity][int(row['victim'])]=int(row['tick'])//period
    slots=int(config[native]['tbes_per_bank']);assert slots&(slots-1)==0
    live={};waiting=defaultdict(list);last={};done={};events=defaultdict(list);front=defaultdict(dict)
    read_count=write_count=wait=peak=0;same_edge=defaultdict(lambda:[0,0]);last_cycle=-1
    simultaneous_edges=0
    for raw in records(root/(native+'.tbe.csv')):
        r={k:(v if k=='phase' else int(v)) for k,v in raw.items()};phase=r['phase'];cycle=r['cycle']
        assert cycle>=last_cycle,r;last_cycle=cycle
        # Records are globally time ordered. Finalize only the preceding
        # cycle's per-bank masks, retaining the exact old r&w edge count.
        if same_edge and cycle!=edge_cycle:
            simultaneous_edges+=sum(bool(r&w) for r,w in same_edge.values());same_edge.clear()
        edge_cycle=cycle
        key=request_key(r);identity=(*key,r['serial']);bank=r['bank']
        if r['kind']==8:assert r['write_mask']==0 and r['read_mask'] in (9,10),r
        else:assert (r['read_mask'],r['write_mask'])==MASKS[r['kind']],r
        assert r['source'] in (0,1,2,3) and r['purpose'] in (0,1,2),r
        if r['source']==3:
            assert r['kind'] in (6,7,15) and r['purpose']==1 and r['pair']==1 and r['delta']==0 and r['codec']==15,r
        if r['kind']==15:assert r['purpose']==1 and r['source'] in (0,3),r
        assert r['source_address']<(1<<48) and r['source_address']%64==0,r
        if r['kind'] in (4,5):assert r['source']==0
        if r['kind'] in (13,14,16,17):assert r['source']==2 and r['purpose']==0
        if phase=='ready':
            assert key not in live and identity not in done,r
            assert r['ready']==cycle and r['serial']==len(events[key]),r
            live[key]={'ready':r,'issue':None};waiting[bank].append(key)
            assert len(waiting[bank])<=slots
            peak=max(peak,len(waiting[bank]))
        else:
            assert key in live,r;state=live[key];ready=state['ready']
            for field in ('bank','address','kind','read_mask','write_mask','ready','serial','purpose','source','source_address','codec','pair','delta','read_op'):
                assert r[field]==ready[field],('TBE identity changed',field,r)
            if phase=='issue':
                assert state['issue'] is None and cycle==r['start']>=r['ready'],r
                position=waiting[bank].index(key)
                for older in waiting[bank][:position]:
                    old=live[older]['ready']
                    assert not (old['read_mask']&r['read_mask'] or old['write_mask']&r['write_mask']),('per-plane FIFO reordered',r,old)
                waiting[bank].remove(key)
                for direction,mask in enumerate((r['read_mask'],r['write_mask'])):
                    for plane in range(4):
                        if not mask&(1<<plane):continue
                        port=(bank,plane,direction)
                        assert cycle>=last.get(port,-1)+1,('plane port double booked',port,r)
                        last[port]=cycle
                    same_edge[bank][direction]|=mask
                read_count+=r['read_mask'].bit_count();write_count+=r['write_mask'].bit_count()
                wait+=cycle-r['ready'];state['issue']=r
            elif phase=='done':
                issue=state['issue'];assert issue is not None
                assert r['start']==issue['start'] and r['done']==cycle==issue['start']+1,r
                e=Event(r['kind'],r['start'],cycle,r['purpose'],r['source'],r['source_address'],r['serial'],r['codec'],r['pair'],r['delta'],r['read_op'])
                done[identity]=e;events[key].append(e)
                if e.kind<4:assert e.kind not in front[key];front[key][e.kind]=e
                del live[key]
            else:raise AssertionError(r)
    assert not live and not any(waiting.values())
    simultaneous_edges+=sum(bool(r&w) for r,w in same_edge.values())
    def image_write(key,read):
        writes=[e for e in events[key] if e.done<=read.start and MASKS.get(e.kind,(0,0))[1]&10]
        assert writes and writes[-1].kind==6,('protected image overwritten before WB read',key,read,writes[-1:])
        write=writes[-1]
        for field in ('purpose','source','address','codec','pair','delta','read_op'):
            assert getattr(write,field)==getattr(read,field),('refetch source changed',field,write,read)
        return write
    for key,history in events.items():
        for e in history:
            if e.kind==15:
                write=image_write(key,e);original=done[(*key,write.serial+1)]
                assert original.kind==7 and original.done<=e.start,('refetch without original protected read',key,e)
            if e.kind not in PAIRS:continue
            partner=done[(*key,e.serial+1)]
            assert partner.kind==PAIRS[e.kind] and partner.start>=e.done,(e,partner)
            for field in ('purpose','source','address','codec','pair','delta','read_op'):
                assert getattr(partner,field)==getattr(e,field),('stored/read source changed',field,e,partner)
    for key,group in front.items():
        assert set(group)=={0,1,2,3}
        a,b,c,d=(group[k] for k in range(4))
        assert b.start>=a.done and c.start>=b.done and d.start>=c.done,key
    def latest(key,kind,when,purpose=None,source=None):
        kinds=kind if isinstance(kind,tuple) else (kind,)
        found=[e for e in events[key] if e.kind in kinds and e.done<=when and
               (purpose is None or e.purpose==purpose) and (source is None or e.source==source)]
        assert found,('missing dependency',key,kind,when,purpose,source)
        return found[-1]
    active_pipe={};counts=Counter()
    for r in records(root/(native+'.pipeline.csv')):
        key=request_key(r);phase=r['phase'];cycle=int(r['cycle']);op=int(r['operation'])
        if phase=='issue':
            assert key not in active_pipe;active_pipe[key]=(op,None)
            if op==-1:assert key in front and cycle>=front[key][1].done
            elif op in (7,8,9):latest(key,5,cycle)
            elif op==14:
                image=latest(key,7,cycle,purpose=1)
                capture=retained_captures[key].get(image.address) if key in retained_origins else None
                if capture is not None:
                    assert config[native]['restore_sibling']==config[native]['protocol_store']=='true'
                    assert image.source==3,('retained latest owner was replaced by a stale array image',key,image)
                    write=image_write(key,image)
                    assert write.start>=capture+1 and image.done<=cycle
                    retained_remote_encodes+=1
                else:assert image.source==0,('unproven non-array retained source',key,image)

            elif op==13:latest(key,10,cycle)
            elif op==12:latest(key,7,cycle,purpose=2,source=0)
            elif op==10:latest(key,12,cycle)
            elif op==11:latest(key,14,cycle)
            counts[op]+=1
        elif phase=='compute':
            assert key in active_pipe and active_pipe[key][0]==op
            active_pipe[key]=(op,cycle)
        elif phase=='done':
            before,compute=active_pipe.pop(key);assert before==op and compute is not None
            output_kind=None
            if op==-1:assert front[key][2].start>=compute and cycle>=front[key][2].done
            elif op in (8,13):output_kind=7
            elif op==7 and latest(key,5,compute).pair:output_kind=7
            elif op==9:output_kind=10
            elif op==12:output_kind=12
            if output_kind is not None:
                read=latest(key,output_kind,cycle,source=0);write=done[(*key,read.serial-1)]
                assert write.start>=compute,('result bypassed protected store',r,write)
    assert not active_pipe
    hybrid=config[native]['hybrid']=='true'
    assert counts[-1]==(len(front) if hybrid else 0)
    programs=senses=responses=0
    for r in records(root/(native+'.commands.csv')):
        key=request_key(r);op=int(r['operation']);end=int(r['tick'])//period;start=end-int(r['duration_cycles'])
        if op==11:assert key in front and start>=front[key][3].done
        if op in (0,1):
            following=[e for e in events[key] if e.kind==4 and e.start>=end]
            assert following and following[0].read_op==op,('sense lacks matching protected snapshot',r);senses+=1
        if op in (2,3):latest(key,14,start);programs+=1
    owner_captures=defaultdict(dict)
    retirement=root/(native+'.retirement.csv')
    if retirement.is_file():
        for r in records(retirement):
            if r['phase']=='owner-captured':
                key=(int(r['transaction']),int(r['token'])-1)
                owner_captures[key][int(r['victim'])]=int(r['tick'])//period
    # Packet data is copied at allocation. With overlap, downstream acceptance
    # may wait while the context has already decoded the other victim.
    allocations={}
    port_trace=root/(native+'.backing-port.csv')
    if port_trace.is_file():
        for r in records(port_trace):
            if r['phase']=='allocate':
                identity=(request_key(r),int(r['address']),int(r['fill']))
                assert identity not in allocations
                allocations[identity]=int(r['cycle'])
    for r in records(root/(native+'.backing.csv')):
        if r.get('control')=='1':
            assert r['fill']=='0'
            continue # Clean directory notification carries no latest image.
        if r['fill']=='0':
            key=request_key(r);accepted=int(r['tick'])//period
            when=allocations[(key,int(r['address']),0)] if port_trace.is_file() else accepted
            assert when<=accepted,('packet accepted before data allocation',r,when)
            image=latest(key,(7,15),when,purpose=1)
            assert image.source in (0,3),('invalid WB latest source',r,image)
            assert image.address==int(r['address']),('WB image belongs to another owner',r,image)
            write=image_write(key,image)
            if image.source==3:
                capture=owner_captures[key].get(image.address)
                assert capture is not None and write.start>=capture+1,('owner WB bypassed protected capture/read',r,image)
    for r in records(root/(native+'.rmw-port.csv')):
        if r['phase']=='issue':latest(request_key(r),7,int(r['ready']))
    for history in events.values():responses+=sum(e.kind==8 for e in history)
    stats={}
    for line in (root/'stats.txt').read_text().splitlines():
        fields=line.split()
        if len(fields)>1 and fields[0].startswith(native+'.'):
            try:stats[fields[0].removeprefix(native+'.')]=float(fields[1])
            except ValueError:pass
    from trace_counter_window import validate
    totals={'tbeReadPlanes':read_count,'tbeWritePlanes':write_count,'tbeWaitCycles':wait}
    specs=[('tbeReadPlanes','issue',lambda r:int(r['read_mask']).bit_count()),
           ('tbeWritePlanes','issue',lambda r:int(r['write_mask']).bit_count()),
           ('tbeWaitCycles','issue',lambda r:int(r['cycle'])-int(r['ready']))]
    counter_window=validate(root,native,stats,totals,'tbe',specs,{'maxTbeQueued':peak})
    return {'status':'passed','front_transactions':len(front),'backend_transactions':len(events),
            'counter_window':counter_window,'plane_reads':read_count,'plane_writes':write_count,'input_wait_cycles':wait,'peak_queued_accesses':peak,
            'simultaneous_read_write_plane_edges':simultaneous_edges,
            'protected_senses':senses,'protected_responses':responses,'programs_after_target_read':programs,
            'protected_owner_images':sum(e.kind==7 and e.source==3 for h in events.values() for e in h),
            'protected_backing_refetches':sum(e.kind==15 for h in events.values() for e in h),
            'retained_remote_encodes_after_actual_capture':retained_remote_encodes,'independent_plane_1r1w':True,'read_and_write_latency_cycles':1,
            'scope':'native raw /logical /delta /target /response TBE paths; not complete RTL-bank equivalence'}

if __name__=='__main__':print(json.dumps(check(sys.argv[1]),indent=2))

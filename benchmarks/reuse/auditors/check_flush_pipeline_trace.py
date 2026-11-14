"""Independent finite queue / II / slot / output / program-dependency audit."""
from collections import Counter,defaultdict
import configparser
import csv
import json
from pathlib import Path
import sys
from trace_config import native_object,native_clock_period

CAPACITY={0:2,1:1,2:2,3:3,4:1,5:1}
OPERATIONS={0:{-1,14},1:{7},2:{8,9},3:{10},4:{11},5:{12,13}}
LATENCY={14:2,-1:2,7:1,8:1,9:2,10:3,11:1,12:1,13:1}
COUNTERS=('encoderJobs','eccDecoderJobs','decoderJobs','patchJobs','eccEncoderJobs','xorJobs')

def records(path):
    with path.open() as stream:
        yield from csv.DictReader(stream)

def check(directory):
    root=Path(directory)
    config=configparser.ConfigParser();config.read(root/'config.ini')
    native=native_object(config);period=native_clock_period(config,native)
    rows=records(root/(native+'.pipeline.csv'))
    tbes=int(config[native]['tbes_per_bank'])
    live={};waiting=defaultdict(list);results=defaultdict(list);occupied=Counter()
    last_issue={};last_return={};counts=Counter();input_wait=output_wait=peak_queue=peak_slots=0
    done_commands=Counter();last_cycle=-1
    for raw in rows:
        row={key:(value if key=='phase' else int(value)) for key,value in raw.items()}
        phase=row['phase'];cycle=row['cycle'];unit=(row['bank'],row['kind'])
        key=(row['transaction'],row['origin_tick'])
        assert cycle>=last_cycle,('time reversed',row);last_cycle=cycle
        assert row['kind'] in CAPACITY and row['operation'] in OPERATIONS[row['kind']],row
        assert row['latency']==LATENCY[row['operation']],row
        if phase=='ready':
            assert key not in live,('TBE in multiple data units',row)
            assert row['ready']==cycle,row
            live[key]={'ready':row,'issue':None,'compute':None,'eligible':None}
            waiting[unit].append(key)
            assert len(waiting[unit])<=tbes,('unbounded input queue',unit)
            peak_queue=max(peak_queue,len(waiting[unit]))
        else:
            assert key in live,row
            state=live[key];before=state['ready']
            for field in ('bank','kind','address','step','operation','latency','ready'):
                assert row[field]==before[field],('identity crossed stages',field,row,before)
            if phase=='issue':
                assert waiting[unit].pop(0)==key,('input FIFO reordered',row)
                assert state['issue'] is None and row['start']==cycle>=row['ready'],row
                assert row['compute']==cycle+row['latency'],row
                assert cycle>=last_issue.get(unit,-1)+1,('input II',row)
                last_issue[unit]=cycle;occupied[unit]+=1
                assert occupied[unit]<=CAPACITY[row['kind']],('finite slots exceeded',row)
                peak_slots=max(peak_slots,occupied[unit]);counts[row['kind']]+=1
                input_wait+=cycle-row['ready'];state['issue']=row
            elif phase=='compute':
                assert state['issue'] is not None and state['compute'] is None,row
                assert cycle==state['issue']['compute'] and row['start']==state['issue']['start'],row
                state['compute']=row
            elif phase=='eligible':
                assert state['compute'] is not None and state['eligible'] is None,row
                assert cycle>=state['compute']['cycle'],row
                state['eligible']=row;results[unit].append(key)
                assert len(results[unit])<=CAPACITY[row['kind']],('output queue exceeded slots',row)
            elif phase=='done':
                assert state['eligible'] is not None and row['done']==cycle>=row['compute'],row
                assert cycle>=last_return.get(unit,-1)+1,('output II',row)
                available=sorted(results[unit],key=lambda k:(live[k]['compute']['compute'],
                    live[k]['issue']['start'],k[0]))
                assert available[0]==key,('return arbitration',row)
                results[unit].remove(key);occupied[unit]-=1;last_return[unit]=cycle
                output_wait+=cycle-row['compute']
                if row['operation']>=0:
                    done_commands[(key,row['operation'],cycle*period,row['latency'])]+=1
                del live[key]
            else:raise AssertionError(('unknown phase',row))
    assert not live and not any(waiting.values()) and not any(results.values()) and not any(occupied.values())
    commands=records(root/(native+'.commands.csv'))
    last_ecc={};programs=0
    for row in commands:
        key=(int(row['transaction']),int(row['origin_tick']))
        op=int(row['operation']);end=int(row['tick']);latency=int(row['duration_cycles'])
        if op in LATENCY and op>=0:
            event=(key,op,end,latency)
            assert done_commands[event]>0,('command lacks actual pipeline return',row)
            done_commands[event]-=1
            if not done_commands[event]:del done_commands[event]
        if op==11:last_ecc[key]=end
        if op in (2,3):
            assert key in last_ecc and end-latency*period>=last_ecc[key],('program before ECC',row)
            programs+=1
    assert not any(done_commands.values()),('unconsumed pipeline completions',done_commands)
    stats={}
    for line in (root/'stats.txt').read_text().splitlines():
        fields=line.split()
        if len(fields)>1 and fields[0].startswith(native+'.'):
            try:stats[fields[0].removeprefix(native+'.')]=float(fields[1])
            except ValueError:pass
    from trace_counter_window import validate
    totals={name:counts[kind] for kind,name in enumerate(COUNTERS)}
    totals.update(pipelineInputWaitCycles=input_wait,pipelineOutputWaitCycles=output_wait)
    specs=[(name,'issue',lambda r,k=kind:int(r['kind'])==k) for kind,name in enumerate(COUNTERS)]
    specs += [('pipelineInputWaitCycles','issue',lambda r:int(r['cycle'])-int(r['ready'])),
              ('pipelineOutputWaitCycles','done',lambda r:int(r['cycle'])-int(r['compute']))]
    counter_window=validate(root,native,stats,totals,'pipeline',specs,
        {'maxPipelineQueued':peak_queue,'maxPipelineInFlight':peak_slots})
    if config[native]['hybrid']=='false':assert counts[0]==counts[2]==counts[3]==counts[5]==0
    return {'status':'passed','jobs_by_kind':dict(counts),'input_wait_cycles':input_wait,
            'output_wait_cycles':output_wait,'peak_input_indexes':peak_queue,'peak_unit_slots':peak_slots,
            'counter_window':counter_window,'programs_after_actual_ecc_return':programs,'finite_input_ii1_output_ii1':True,
            'scope':'actual native pipeline events; not TBE SRAM port or RTL full-bank equivalence'}

if __name__=='__main__':print(json.dumps(check(sys.argv[1]),indent=2))

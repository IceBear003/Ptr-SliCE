"""Bind cumulative counters to a verified FS ROI reset; retain full trace checks."""
import csv,json,re,configparser
from trace_config import native_clock_period
def validate(root,native,stats,totals,stream,specs,maxima):
    config=configparser.ConfigParser();config.read(root/'config.ini');period=native_clock_period(config,native)
    path=root/'fs-result.json'
    if not path.exists():
        for name,value in (totals|maxima).items():assert stats[name]==value,(name,stats.get(name),value)
        return {'scope':'exact whole-trace counters; no reset'}
    fs=json.loads(path.read_text());assert fs['full_system'] is True
    reset=int(fs['roi_begin_tick'])
    log=(root/'run.log').read_text()
    events=[json.loads(x) for x in re.findall(r'PACT_FS_EVENT (\{[^\n]+\})',log)]
    assert events==fs['events']
    begin=[(i,e) for i,e in enumerate(events) if e['phase']=='roi-begin']
    assert len(begin)==1 and begin[0][1]==dict(phase='roi-begin',cause='workbegin',code=0,tick=reset)
    begin_index=begin[0][0]
    assert [int(x) for x in re.findall(r'^(\d+): global: pseudo_inst::workbegin\(',log,re.M)]==[reset]
    after={name:0 for name in totals};edge=after.copy()
    with (root/(native+'.'+stream+'.csv')).open() as f:
        for row in csv.DictReader(f):
            tick=int(row['cycle'])*period
            if tick<reset:continue
            dest=edge if tick==reset else after
            for name,phase,amount in specs:
                if row['phase']==phase:dest[name]+=amount(row)
    checked={}
    for name in totals:
        # Rows on the same edge can straddle the Python reset. Their original
        # execution order relative to workbegin is not present in this CSV;
        # report the exact finite ambiguity instead of inventing that order.
        assert after[name]<=stats[name]<=after[name]+edge[name],(name,stats.get(name),after[name],edge[name])
        checked[name]={'reported':stats[name],'strictly_after_reset':after[name],'on_reset_edge':edge[name]}
    for name,value in maxima.items():assert 0<=stats[name]<=value,(name,stats.get(name),value)
    return {'scope':'post-ROI reset totals with explicit same-edge bounds; all ports/queues/stages checked over the full trace',
            'reset_tick':reset,'ROI_begin_event_index':begin_index,'actual_event_count':len(events),'counters':checked,'maxima_scope':'reported since reset bounded by measured whole-trace peak'}

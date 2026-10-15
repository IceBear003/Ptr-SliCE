"""Prove that the exact request behind the stock watchdog alarm later completes."""
import configparser
import json
from pathlib import Path
import re
import sys

alarm=Path(sys.argv[1]).read_text();root=Path(sys.argv[2]);positive=Path(sys.argv[3]).read_text()
assert 'Possible deadlock detected' in alarm and 'Ruby Tester completed' in positive
def field(label):
    match=re.search(rf'^\s*{label}:\s*(0x[0-9a-f]+|\d+)\s*$',alarm,re.M)
    assert match,label
    return int(match.group(1),0)
key=(field('Processor'),field('Addr'));submitted=field('Last Progress Time');alarm_time=field('Current Time')
ini=configparser.ConfigParser(interpolation=None);ini.read(root/'config.ini')
assert ini['system.cpu']['deadlock_threshold']=='100000'
assert ini['system.cpu']['checks_to_complete']=='1000'
updates=re.compile(r'^\s*(\d+): system.cpu: Update progress: index: (\d+)\s+address: (0x[0-9a-f]+) current_time: (\d+)\s*$')
erases=re.compile(r'^\s*(\d+): system.cpu: Erase progress: index: (\d+) address: (0x[0-9a-f]+)\s*$')
live={};completed=[];matching=[];unobserved=0
with (root/'trace.log').open() as trace:
    for line in trace:
        match=updates.match(line)
        if match:
            tick,source,address,cycle=match.groups();identity=(int(source),int(address,16))
            assert identity not in live and int(tick)==int(cycle)
            live[identity]=int(cycle);continue
        match=erases.match(line)
        if match:
            tick,source,address=match.groups();identity=(int(source),int(address,16));tick=int(tick)
            if identity not in live:unobserved+=1;continue # submitted before debug-start
            start=live.pop(identity);assert tick>=start
            completed.append(tick-start)
            if identity==key and start==submitted:matching.append(tick)
assert len(matching)==1 and matching[0]>alarm_time
assert len(completed)>1000 and max(completed)>50000 and max(completed)<=100000
print(json.dumps({'status':'passed','alarm_source':key[0],'alarm_address':hex(key[1]),
    'submitted_cycle':submitted,'original_alarm_cycle':alarm_time,'actual_completed_cycle':matching[0],
    'alarm_request_latency_cycles':matching[0]-submitted,'matched_completed_requests':len(completed),
    'maximum_observed_request_latency_cycles':max(completed),'watchdog_cycles':100000,
    'pending_at_tester_exit':len(live),'erases_with_submission_before_trace_start':unobserved,
    'scope':'exact alarmed request completed and 1000 checks finished; NOT general deadlock freedom or MLC coherence'},indent=2))

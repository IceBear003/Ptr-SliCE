"""Official MESI Ruby environment baseline, deliberately not PACT data proof."""
import configparser
import json
from pathlib import Path
import re
import sys
root=Path(sys.argv[1]);log=Path(sys.argv[2]).read_text();sources=int(sys.argv[3])
watchdog=int(sys.argv[4]) if len(sys.argv)>4 else 50000
assert 'Ruby Tester completed' in log,log[-2000:]
ini=configparser.ConfigParser(interpolation=None);ini.read(root/'config.ini')
l1=[s for s in ini.sections() if ini[s].get('type')=='MESI_Two_Level_L1Cache_Controller']
l2=[s for s in ini.sections() if ini[s].get('type')=='MESI_Two_Level_L2Cache_Controller']
assert len(l1)==sources and len(l2)==1
assert ini['system.cpu']['checks_to_complete']=='1000'
assert ini['system.cpu']['deadlock_threshold']==str(watchdog)
assert not any(ini[s].get('type') in ('PactMlcCache','PactRubyData') for s in ini.sections())
assert ini['system.clk_domain']['clock']=='1'
assert ini['system.ruby.clk_domain']['clock']=='1'
frequency=re.search(r'^simFreq\s+(\d+)\b',(root/'stats.txt').read_text(),re.M)
assert frequency and int(frequency.group(1))==1_000_000_000
print(json.dumps({'status':'passed','ruby_request_sources':sources,'l1_controllers':len(l1),'l2_controllers':len(l2),
    'tick_seconds':1e-9,'system_and_ruby_clock_hz':1_000_000_000,
    'checks_to_complete':1000,'tester_watchdog_cycles':watchdog,
    'scope':'official MESI_Two_Level SRAM data /Ruby infrastructure reference; NOT new MLC LLC or real CPUs'},indent=2))

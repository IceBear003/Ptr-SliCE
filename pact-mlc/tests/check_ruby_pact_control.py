"""Check independent generated controller types, not MLC array behavior."""
import configparser
import json
from pathlib import Path
import re
import sys
root=Path(sys.argv[1]);log=Path(sys.argv[2]).read_text();sources=int(sys.argv[3])
assert 'PACT_CONTROL_STAGE_ZERO:' in log and 'Ruby Tester completed' in log
ini=configparser.ConfigParser(interpolation=None);ini.read(root/'config.ini')
counts={role:sum(ini[s].get('type')=='PACT_MLC_'+role+'_Controller' for s in ini.sections())
        for role in ('L1Cache','L2Cache','Directory')}
assert counts=={'L1Cache':sources,'L2Cache':1,'Directory':1},counts
assert not any(ini[s].get('type','').startswith('MESI_Two_Level_') for s in ini.sections())
assert not any(ini[s].get('type') in ('PactMlcCache','PactRubyData') for s in ini.sections())
assert ini['system.cpu']['checks_to_complete']=='1000'
assert ini['system.cpu']['deadlock_threshold']=='100000'
assert ini['system.clk_domain']['clock']==ini['system.ruby.clk_domain']['clock']=='1'
freq=re.search(r'^simFreq\s+(\d+)\b',(root/'stats.txt').read_text(),re.M)
assert freq and int(freq.group(1))==1_000_000_000
print(json.dumps({'status':'passed','protocol':'PACT_MLC','control_stage':0,
 'controllers':counts,'checks_to_complete':1000,'watchdog_cycles':100000,
 'scope':'independent SLICC namespace /control infrastructure only; Entry.DataBlk still present, NO native MLC LLC'},indent=2))

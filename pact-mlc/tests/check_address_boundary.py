"""Positive PA47 data/ports, negative PA48 before truncated ownership."""
import json
from pathlib import Path
import subprocess
import sys
from check_trace import check
root=Path(__file__).resolve().parents[1]
binary=Path(sys.argv[1]).resolve() if len(sys.argv)>1 else root/'gem5/build/PACT/gem5.opt'
results={}
for bit in (47,48):
    output=root/'results'/f'address-bit-{bit}'
    log=root/'results'/f'address-bit-{bit}.log'
    with log.open('w') as stream:
        result=subprocess.run([str(binary),'-d',str(output),
            str(root/'configs/address_boundary.py'),'--bit',str(bit)],stdout=stream,stderr=subprocess.STDOUT)
    text=log.read_text()
    if bit==47:
        assert result.returncode==0 and 'PACT_ADDRESS_BOUNDARY passed bit=47' in text,text[-3000:]
        results[str(bit)]={'returncode':result.returncode,'ports':check(output)}
    else:
        assert result.returncode!=0 and 'Pact TBE address exceeds 48-bit geometry' in text,text[-3000:]
        assert 'PACT_ADDRESS_BOUNDARY passed' not in text
        results[str(bit)]={'returncode':result.returncode,'out_of_geometry_rejected':True}
print(json.dumps({'status':'passed','cases':results},indent=2))

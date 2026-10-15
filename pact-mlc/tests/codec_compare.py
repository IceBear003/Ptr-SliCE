#!/usr/bin/env python3
"""Byte-exact comparison against independently authored Python format reference."""
from pathlib import Path
import importlib.util
import random
import subprocess
import sys
ROOT=Path(__file__).resolve().parents[1]
source=ROOT/'tests/codec_reference.py'
spec=importlib.util.spec_from_file_location('pact_python_reference',source)
ref=importlib.util.module_from_spec(spec)
sys.modules[spec.name]=ref
spec.loader.exec_module(ref)
subprocess.run(['/usr/bin/g++-13','-std=c++17','-O2',str(ROOT/'tests/codec_cli.cc'),
                '-o',str(ROOT/'results/codec_cli')],check=True)
rng=random.Random(20261013)
cases=[bytes(64)]
for i in range(1000):
    cases.append(rng.randbytes(64))
    cases.append(rng.randbytes(8)*8)
    for width,delta in [(8,1),(8,2),(4,1)]:
        base=rng.randrange(65536,2**(8*width)-65536)
        ds=[0]+[rng.randrange(-2**(8*delta-1),2**(8*delta-1)) for _ in range(64//width-1)]
        cases.append(b''.join((base+d).to_bytes(width,'little') for d in ds))
text='\n'.join(x.hex() for x in cases)+'\n'
out=subprocess.run([str(ROOT/'results/codec_cli')],input=text,text=True,
                   capture_output=True,check=True).stdout.splitlines()
assert len(out)==len(cases)
for x,row in zip(cases,out):
    fmt,encoded=row.partition(' ')[::2]
    expected=ref.encode_line(x)
    assert (int(fmt),bytes.fromhex(encoded))==(expected.format,expected.payload)
print('{"status":"passed","byte_exact_cases":%d}'%len(cases))

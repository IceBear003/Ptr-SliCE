"""Own functional and native-escape derivatives of pinned official control.

Adds distinct native INV/ACK events; preserves upstream BSD notices. Emits patches
instead of modifying the official tree. Control markers carry no payload and
are delivered through public functionalWrite virtual hooks, never private C++.
"""
from pathlib import Path
import sys
import re
import difflib

def end_block(text,brace):
    end=brace+1;depth=1
    while depth:depth+=(text[end]=='{')-(text[end]=='}');end+=1
    return end

def escape_variant(text,port,actions,events):
    # Distinct events/actions avoid SLICC's unconditional resource accounting
    # requiring normal output credit for an escape reply.
    clones=[];mapping={}
    for name in actions:
        start=text.index('  action('+name+',');brace=text.index('{',start);end=end_block(text,brace)
        clone=text[start:end];new=name+'_native';mapping[name]=new
        clone=clone.replace('action('+name+',','action('+new+',',1)
        clone=re.sub(r'(action\([^,]+,\s*"[^"]*)"',r'\1n"',clone,count=1)
        clone=clone.replace('enqueue('+port+',','enqueue(nativeEscape_out,')
        clones.append(clone)
    first=text.index('  transition(');text=text[:first]+'\n\n'.join(clones)+'\n\n'+text[first:]
    def transition(match):
        head,body=match.group(1),match.group(2)
        parts=re.fullmatch(r'transition\((\{[^}]*\}|[^,]+),\s*(\{[^}]*\}|[^,]+)(,\s*[^)]*)?\)',head,re.S)
        assert parts,head
        names=re.findall(r'\b\w+\b',parts[2]);extra=[]
        for event,native in events.items():
            if event not in names:continue
            newbody=body
            for old,new in mapping.items():newbody=newbody.replace(old+';',new+';')
            extra.append('  transition('+parts[1]+', '+native+(parts[3] or '')+') {'+newbody+'\n  }')
        return match.group(0)+('\n\n'+'\n\n'.join(extra) if extra else '')
    return re.sub(r'  (transition\(.*?\))\s*\{(.*?)\n  \}',transition,text,flags=re.S)

ROOT=Path(__file__).resolve().parents[1]
outputs={}
for role in ('L1cache','dir'):
    text=(ROOT/f'gem5/src/mem/ruby/protocol/MESI_Two_Level-{role}.sm').read_text()
    anchor=' : Sequencer * sequencer;' if role=='L1cache' else ' : DirectoryMemory * directory;'
    assert text.count(anchor)==1
    text=text.replace(anchor,anchor+'\n   PactSliccGate * mlc_gate;')
    start=text.index('  int functionalWrite(Addr addr, Packet *pkt) {')
    brace=text.index('{',start);end=brace+1;depth=1
    while depth:
        depth+=(text[end]=='{')-(text[end]=='}');end+=1
    original=text[brace+1:end-1]
    body='''
    int control := mlc_gate.functionalControl(pkt);
    if (control != 0) {
      TBE tbe := TBEs[addr];
      assert(!is_valid(tbe));
'''
    if role=='L1cache':
        body+='''      if (control == 2) {
        if (L1Icache.isTagPresent(addr)) { L1Icache.deallocate(addr); }
        if (L1Dcache.isTagPresent(addr)) { L1Dcache.deallocate(addr); }
      }
      return 0;
    }
    return mlc_gate.functionalPrivateWrite(addr, pkt);
'''
    else:
        body+='''      if (control == 2) { setState(tbe, addr, State:I); }
      return 0;
    }
'''+'    TBE tbe := TBEs[addr];\n    assert(!is_valid(tbe));\n    return mlc_gate.functionalDirectoryWrite(addr, pkt);\n'
    text=text[:brace+1]+body+'  }'+text[end:]
    if role=='L1cache':
        text=text.replace('   MessageBuffer * responseFromL1Cache,',
            '   MessageBuffer * nativeEscapeFromL1, network="To", virtual_network="3", vnet_type="response";\n'
            '   MessageBuffer * responseFromL1Cache,',1)
        text=text.replace('    Inv,','    NativeInv, desc="Frozen physical-victim invalidate";\n    Inv,',1)
        old='          trigger(Event:Inv, in_msg.addr, cache_entry, tbe);';assert text.count(old)==1
        text=text.replace(old,'          if (mlc_gate.nativeFrozen(in_msg.addr)) { trigger(Event:NativeInv, in_msg.addr, cache_entry, tbe); }\n'
            '          else { trigger(Event:Inv, in_msg.addr, cache_entry, tbe); }')
        text=text.replace('  out_port(responseL1Network_out,',
            '  out_port(nativeEscape_out, ResponseMsg, nativeEscapeFromL1);\n  out_port(responseL1Network_out,',1)
        text=escape_variant(text,'responseL1Network_out',
            ['f_sendDataToL2','ft_sendDataToL2_fromTBE','fi_sendInvAck','e_sendAckToRequestor'],{'Inv':'NativeInv'})
    else:
        text=text.replace('   MessageBuffer * responseFromDir,',
            '   MessageBuffer * nativeEscapeFromDir, network="To", virtual_network="3", vnet_type="response";\n'
            '   MessageBuffer * responseFromDir,',1)
        text=text.replace('    Memory_Ack,','    Native_Memory_Ack, desc="Actual frozen victim memory ACK";\n    Memory_Ack,',1)
        text=text.replace('    CleanReplacement,','    Native_CleanReplacement, desc="Frozen clean victim permission return";\n    CleanReplacement,',1)
        for event in ('Memory_Ack','CleanReplacement'):
            old='          trigger(Event:'+event+', in_msg.addr, TBEs[in_msg.addr]);';assert text.count(old)==1
            text=text.replace(old,'          if (mlc_gate.nativeFrozen(in_msg.addr)) { trigger(Event:Native_'+event+', in_msg.addr, TBEs[in_msg.addr]); }\n'
                '          else { trigger(Event:'+event+', in_msg.addr, TBEs[in_msg.addr]); }')
        text=text.replace('  out_port(responseNetwork_out,',
            '  out_port(nativeEscape_out, ResponseMsg, nativeEscapeFromDir);\n  out_port(responseNetwork_out,',1)
        text=escape_variant(text,'responseNetwork_out',['a_sendAck','aa_sendAck'],
            {'Memory_Ack':'Native_Memory_Ack','CleanReplacement':'Native_CleanReplacement'})
    outputs[ROOT/f'protocol-extra/PACT_Native-{role}.sm']=text
if '--check' in sys.argv:
    for path,value in outputs.items():assert path.read_text()==value,str(path)
    print('Native functional L1/directory reproducible transforms matched')
elif '--patch' in sys.argv:
    print('*** Begin Patch')
    for path,value in outputs.items():
        if path.exists():
            print('*** Update File: '+str(path))
            delta=list(difflib.unified_diff(path.read_text().splitlines(),value.splitlines(),n=4))
            for line in delta[2:]:print('@@' if line.startswith('@@') else line)
            continue
        else:print('*** Add File: '+str(path))
        for line in value.splitlines():print('+'+line)
    print('*** End Patch')
else:raise SystemExit('Use --patch or --check')

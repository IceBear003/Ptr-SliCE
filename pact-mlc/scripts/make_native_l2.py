"""Emit an apply_patch for our native L2 derivative of pinned official control.

Keeps upstream's BSD notice; does not write /modify the official gem5 tree.
The transform is intentionally explicit and asserts all structural matches.
"""
from pathlib import Path
import re
import difflib
import sys

ROOT = Path(__file__).resolve().parents[1]
text = (ROOT/'gem5/src/mem/ruby/protocol/MESI_Two_Level-L2cache.sm').read_text()
text = text.replace(': CacheMemory * L2cache;', ': CacheMemory * L2cache;\n   PactSliccGate * mlc_gate;')
assert text.count('    DataBlock DataBlk,       desc="data for the block";') == 1
text = text.replace('    DataBlock DataBlk,       desc="data for the block";\n', '')
text = text.replace('    DataBlock DataBlk,          desc="Buffer for the data block";',
    '    DataBlock DataBlk,          desc="Finite transient latest-data snapshot only";\n'
    '    bool DataValid, default="false", desc="Snapshot was acquired from actual source";\n'
    '    bool MemoryAccepted, default="false", desc="Actual directory MEMORY_ACK observed";')

for name, signature in [('functionalRead', 'void functionalRead(Addr addr, Packet *pkt)'),
                         ('functionalWrite', 'int functionalWrite(Addr addr, Packet *pkt)')]:
    start = text.index('  ' + signature + ' {')
    brace = text.index('{', start)
    end, depth = brace + 1, 1
    while depth:
        depth += (text[end] == '{') - (text[end] == '}')
        end += 1
    body = '\n    TBE tbe := TBEs[addr];\n    assert(!is_valid(tbe)); // Drain before functional debug operations.\n'
    body += '    Entry entry := getCacheEntry(addr);\n'
    if name == 'functionalRead':
        body += '    assert(is_valid(entry));\n    mlc_gate.functionalRead(addr, pkt);\n'
    else:
        body += '    if (mlc_gate.functionalControl(pkt) == 1) { return 0; }\n'
        body += ('    if (!is_valid(entry)) { return 0; }\n'
                 '    int written := mlc_gate.functionalWrite(addr, pkt);\n'
                 '    if (written != 0) { L2cache.deallocate(addr); }\n'
                 '    return written;\n')
    text = text[:brace+1] + body + '  }' + text[end:]

text = text.replace('      cache_entry.DataBlk := in_msg.DataBlk;',
    '      assert(mlc_gate.ready(address)); // Actual program + encoded readback completed.')
text = text.replace('        cache_entry.DataBlk := in_msg.DataBlk;',
    '        assert(mlc_gate.ready(address)); // Actual dirty owner installation completed.')
text = text.replace('    tbe.DataBlk := cache_entry.DataBlk;',
    '    if (mlc_gate.ready(address)) {\n'
    '      tbe.DataBlk := mlc_gate.data(address);\n'
    '      tbe.DataValid := true;\n'
    '    } else {\n'
    '      tbe.DataValid := false; // New NP tag has no physical image yet.\n'
    '    }')
text = text.replace('      tbe.DataBlk := in_msg.DataBlk;',
    '      tbe.DataBlk := in_msg.DataBlk;\n      tbe.DataValid := true;')
text = text.replace('      out_msg.DataBlk := tbe.DataBlk;',
    '      assert(tbe.DataValid);\n      out_msg.DataBlk := tbe.DataBlk;')
text = text.replace('cache_entry.DataBlk', 'mlc_gate.data(address)')
# Flush data must also flow through the real installation/readback path.
text = text.replace('          out_msg.DataBlk := in_msg.DataBlk;',
    '          out_msg.DataBlk := mlc_gate.data(address);')
assert 'cache_entry.DataBlk' not in text

helpers = '''
  // No stable Entry contains a DataBlock. Port heads are held until actual
  // native completion; competing ports cannot change that address meanwhile.
  bool pg_needsRead(State state, Event event) {
    if ((state == State:SS || state == State:M) &&
        (event == Event:L1_GETS || event == Event:L1_GET_INSTR || event == Event:L1_GETX)) {
      return true;
    }
    if ((state == State:SS || state == State:M || state == State:MT) &&
        (event == Event:L2_Replacement || event == Event:L2_Replacement_clean ||
         event == Event:MEM_Inv || event == Event:Flush || event == Event:Flush_NP ||
         event == Event:Flush_Clean || event == Event:Flush_NP_Clean)) {
      return true;
    }
    return false;
  }

  bool pg_requestReady(Addr addr, Event event, Entry entry, TBE tbe,
                       DataBlock incoming, bool dirty) {
    if (!mlc_gate.permits(addr, 1)) { return false; }
    State state := getState(tbe, entry, addr);
    if (state == State:MT_F && event == Event:Flush_Data_Clean) {
      return mlc_gate.release(addr, 1); // Clean exclusive permission returned.
    }
    if ((state == State:MT && event == Event:L1_PUTX && dirty) ||
        (dirty && (event == Event:Flush || event == Event:Flush_NP || event == Event:Flush_Data))) {
      return mlc_gate.write(addr, 1, incoming, true, true);
    }
    if (pg_needsRead(state, event)) { return mlc_gate.read(addr, 1); }
    return true;
  }

  bool pg_responseReady(Addr addr, Event event, Entry entry, TBE tbe,
                        DataBlock incoming, bool dirty, bool owner_reply) {
    if (!mlc_gate.permits(addr, 2)) { return false; }
    State state := getState(tbe, entry, addr);
    if ((state == State:M_I && event == Event:Mem_Ack) ||
        (state == State:I_F && (event == Event:Mem_Ack || event == Event:Ack_all))) {
      if (state == State:I_F && event == Event:Ack_all) { assert(tbe.MemoryAccepted); }
      return mlc_gate.release(addr, 2); // Head is actual completed directory responsibility.
    }
    if ((event == Event:Mem_Data && (state == State:IS || state == State:ISS || state == State:IM)) ||
        ((event == Event:WB_Data || event == Event:WB_Data_clean) &&
         (state == State:MT_IIB || state == State:MT_IB))) {
      return mlc_gate.write(addr, 2, incoming, owner_reply && dirty, entry.Dirty || dirty);
    }
    if (pg_needsRead(state, event)) { return mlc_gate.read(addr, 2); }
    return true;
  }

'''
text = text.replace('  // ** OUT_PORTS **', helpers + '  // ** OUT_PORTS **')

# Wrap every trigger in the three official network in_ports; trigger success
# jumps to the wakeup loop, so consumption is appended to transition actions.
start = text.index('  in_port(L1unblockNetwork_in')
end = text.index('  // ACTIONS', start)
ports = text[start:end]
blocks = []
for match in re.finditer(r'  in_port\(', ports): blocks.append(match.start())
blocks.append(len(ports))
assert len(blocks) == 4
def wrap(section, role):
    def replace(match):
        args = match.group(1).strip()
        # Arguments may contain request-type helper parentheses.
        depth, split = 0, []
        begin = 0
        for i,c in enumerate(args):
            depth += (c == '(') - (c == ')')
            if c == ',' and not depth: split.append(args[begin:i].strip());begin=i+1
        split.append(args[begin:].strip())
        assert len(split) == 4, split
        event, addr, entry, tbe = split
        if role == 0:
            gate = f'mlc_gate.permits({addr}, 3)'
        elif role == 1:
            gate = (f'pg_responseReady({addr}, {event}, {entry}, {tbe}, in_msg.DataBlk, '
                    'in_msg.Dirty, machineIDToMachineType(in_msg.Sender) == MachineType:L1Cache)')
        else:
            # Probe victim while original request targets a different address.
            gate = f'pg_requestReady({addr}, {event}, {entry}, {tbe}, in_msg.DataBlk, in_msg.Dirty)'
        return f'if ({gate}) {{ trigger({args}); }}'
    return re.sub(r'trigger\((.*?)\);', replace, section, flags=re.S)
ports = ''.join(wrap(ports[blocks[i]:blocks[i+1]], i) for i in range(3))
ports = ports.replace('if (L2cache.cacheAvail(in_msg.addr)) {',
    'if (L2cache.cacheAvail(in_msg.addr) && !mlc_gate.hasCandidate(in_msg.addr)) {')
ports = ports.replace('Addr victim := L2cache.cacheProbe(in_msg.addr);',
    'if (!mlc_gate.hasCandidate(in_msg.addr)) {\n'
    '              mlc_gate.pinCandidate(in_msg.addr, L2cache.cacheProbe(in_msg.addr));\n'
    '            }\n            Addr victim := mlc_gate.candidate(in_msg.addr);')
text = text[:start] + ports + text[end:]

actions = '''
  action(pg_consumeNative, "pgc", desc="Retire only an actually completed native frame") {
    mlc_gate.consume(address);
  }
  action(pg_recordMemoryAck, "pga", desc="Remember directory handoff during flush") {
    peek(responseL2Network_in, ResponseMsg) {
      if (in_msg.Type == CoherenceResponseType:MEMORY_ACK) { tbe.MemoryAccepted := true; }
    }
  }
'''
text = text.replace('  // Transitions from I (Idle)', actions + '\n  // Transitions from I (Idle)')
deferred = 0
def transitions(match):
    global deferred
    header, body = match.group(1), match.group(2)
    # Delay free/reuse of the logical tag until its physical image is released.
    if 'rr_deallocateL2CacheBlock;' in body and re.search(r',\s*(I_I|S_I|M_I|MT_I|MCT_I)\s*\)', header):
        body = body.replace('    rr_deallocateL2CacheBlock;', '')
        deferred += 1
    if re.match(r'transition\(M_I, Mem_Ack, NP\)', header):
        body = '    rr_deallocateL2CacheBlock;\n' + body.lstrip('\n')
    if re.match(r'transition\(I_FF, Mem_Ack, I_F\)', header):
        body = '    pg_recordMemoryAck;\n' + body.lstrip('\n')
    return '  ' + header + ' {\n' + body.lstrip('\n').rstrip() + '\n    pg_consumeNative;\n  }'
text = re.sub(r'  (transition\(.*?\))\s*\{(.*?)\n  \}', transitions, text, flags=re.S)
assert deferred == 6, deferred
text = text.replace('    L2cache.deallocate(address);',
    '    assert(mlc_gate.released(address));\n    L2cache.deallocate(address);')
extra = '''
  transition({I_I, S_I, M_I, MT_I, MCT_I}, {L2_Replacement, L2_Replacement_clean}) {
    zz_stallAndWaitL1RequestQueue;
    pg_consumeNative;
  }
'''
text = text.rstrip()[:-1] + extra + '}\n'
# Actual SLICC-owned metadata service. No C++ access to generated private
# fields and no duplicated resident directory: only finite query snapshots.
text = text.replace('   PactSliccGate * mlc_gate;',
    '   PactSliccGate * mlc_gate;\n   MessageBuffer * nativeCommands;\n'
    '   MessageBuffer * nativeReplies, network="From", virtual_network="3", vnet_type="response";')
text = text.replace('    // events initiated by the local L1s',
    '    Native_MetaQuery, desc="Read actual metadata without data or permission mutation";\n'
    '    Native_DropTag, desc="Remove native-retired tag after actual handoff";\n'
    '    // events initiated by the local L1s')
text = text.replace('  void wakeUpBuffers(Addr a);',
    '  void wakeUpBuffers(Addr a);\n  void wakeUpAllBuffers(Addr a);')
text = text.replace('    mlc_gate.consume(address);',
    '    mlc_gate.consume(address);\n    mlc_gate.invalidateQueries(address);')
meta_port = '''
  in_port(nativeEscape_in, ResponseMsg, nativeReplies, rank = 4) {
    if (nativeEscape_in.isReady(clockEdge())) { mlc_gate.pollNativeReturns(); }
  }

  in_port(nativeMeta_in, NativeCmd, nativeCommands, rank = 3) {
    if (nativeMeta_in.isReady(clockEdge())) {
      peek(nativeMeta_in, NativeCmd) {
        Entry entry := getCacheEntry(in_msg.addr);
        TBE transient := TBEs[in_msg.addr];
        if (in_msg.Type == NativeCmdType:Query) {
          trigger(Event:Native_MetaQuery, in_msg.addr, entry, transient);
        } else {
          trigger(Event:Native_DropTag, in_msg.addr, entry, transient);
        }
      }
    }
  }

'''
text = text.replace('  in_port(L1unblockNetwork_in',meta_port+'  in_port(L1unblockNetwork_in')
response_start=text.index('  in_port(responseL2Network_in')
response_end=text.index('  // L1 Request',response_start)
response=text[response_start:response_end]
response=response.replace('        if(machineIDToMachineType(in_msg.Sender)',
    '        if (!mlc_gate.nativeFrozen(in_msg.addr)) {\n        if(machineIDToMachineType(in_msg.Sender)',1)
close=response.rfind('      }')
assert close>=0
response=response[:close]+'        } // Native frozen replies are consumed by the actual retirement poll.\n'+response[close:]
text=text[:response_start]+response+text[response_end:]
meta_actions = '''
  action(pg_replyMetadata, "pgmd", desc="Return only actual current SLICC owner/sharer state") {
    peek(nativeMeta_in, NativeCmd) {
      if (is_valid(cache_entry)) {
        State current := getState(tbe, cache_entry, address);
        bool usable := is_invalid(tbe) &&
            (current == State:M || current == State:SS || current == State:MT) && !mlc_gate.dataBusy(address);
        mlc_gate.replyMeta(address, in_msg.slot, in_msg.token, usable, cache_entry.Dirty,
            current == State:MT, cache_entry.Sharers, cache_entry.Exclusive);
      } else {
        mlc_gate.replyMissing(address, in_msg.slot, in_msg.token);
      }
    }
  }
  action(pg_removeNativeTag, "pgrm", desc="Actual metadata removal, not a shadow notification") {
    peek(nativeMeta_in, NativeCmd) {
      assert(is_valid(cache_entry)); assert(is_invalid(tbe));
      assert(mlc_gate.canDrop(address, in_msg.slot, in_msg.token));
      L2cache.deallocate(address); unset_cache_entry();
      mlc_gate.tagDropped(address, in_msg.slot, in_msg.token);
      wakeUpAllBuffers(address);
    }
  }
  action(pg_popNativeCommand, "pgpop", desc="Consume actual finite internal command") {
    nativeMeta_in.dequeue(clockEdge());
  }
'''
text = text.replace('  // Transitions from I (Idle)',meta_actions+'\n  // Transitions from I (Idle)')
state_block = re.search(r'state_declaration\(State,.*?\n  \}',text,re.S).group(0)
states = re.findall(r'^\s+(\w+),\s*AccessPermission:',state_block,re.M)
assert len(states) > 15
all_states = '{'+', '.join(states)+'}'
meta_transitions = f'''
  transition({all_states}, Native_MetaQuery) {{
    pg_replyMetadata;
    pg_popNativeCommand;
  }}
  transition({all_states}, Native_DropTag) {{
    pg_removeNativeTag;
    pg_popNativeCommand;
  }}
'''
text = text.rstrip()[:-1]+meta_transitions+'}\n'
assert 'DataBlock DataBlk,       desc="data for the block"' not in text
target = ROOT/'protocol-extra/PACT_Native-L2cache.sm'
if '--patch' in sys.argv:
    print('*** Begin Patch\n*** Update File: '+str(target))
    delta=list(difflib.unified_diff(target.read_text().splitlines(),text.splitlines(),n=4))
    for line in delta[2:]:print('@@' if line.startswith('@@') else line)
    print('*** End Patch')
    raise SystemExit(0)
if '--check' in sys.argv:
    assert target.read_text() == text, 'Native L2 differs from its pinned reproducible transform'
    print('Native L2 reproducible transform matched')
    raise SystemExit(0)
assert not target.exists(), 'Initial generator emits Add File only; use apply_patch for later edits'
print('*** Begin Patch\n*** Add File: ' + str(target))
for line in text.splitlines(): print('+' + line)
print('*** End Patch')

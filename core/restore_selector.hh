#pragma once
#include <cstdint>
#include <stdexcept>
namespace pact {
// A bounded online heuristic, not an oracle or an execution timing model.
// Real work still pays every native queue, recall, program and ACK.
struct RestoreObservation {
    unsigned reuse=0,missCycles=64,restoreCycles=20;
    bool dirty=false,exclusive=false;
    unsigned bankActive=1,arrayWait=0,encoderQueued=0,tbeQueued=0,backingUsed=0;
};
struct RestoreDecision {bool retain=false;unsigned reuseBenefit=0,exitCost=0,restoreCost=0;};
inline RestoreDecision selectRestore(unsigned policy,bool alwaysRestore,const RestoreObservation &o) {
    if(policy>3||o.reuse>3||!o.missCycles||!o.bankActive)
        throw std::invalid_argument("invalid bounded restore selector input");
    RestoreDecision d;d.reuseBenefit=o.reuse*o.missCycles/4;d.restoreCost=o.restoreCycles;
    // Exclusive metadata says latest data MAY be private; it does not reveal
    // the L1 dirty bit. Use half the miss estimate for that uncertainty.
    if(policy>=2)d.exitCost=o.dirty?o.missCycles:o.exclusive?o.missCycles/2:0;
    if(policy>=3){
        d.restoreCost+=o.arrayWait+(o.bankActive-1)*8+o.encoderQueued*2+o.tbeQueued*2;
        d.exitCost+=o.backingUsed*2;
    }
    d.retain=policy?o.reuse!=0&&d.reuseBenefit+d.exitCost>=d.restoreCost:alwaysRestore;
    return d;
}
}

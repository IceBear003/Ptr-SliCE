#include "../core/victim_drain.hh"
#include <iostream>

int main(){
    unsigned checks=0;
    auto check=[&](bool x){++checks;if(!x)throw std::runtime_error("directory notification contract");};
    auto rejects=[&](auto fn){bool caught=false;try{fn();}catch(const std::runtime_error&){caught=true;}check(caught);};
    using R=pact::VictimDrain::Resident;
    pact::VictimDrain d;R clean;clean.address=0;clean.notifyDirectory=true;
    d.begin(1,{clean});check(d.repliesComplete(1));check(!d.canDestroy(1));
    check(!d.cleanNotification(1,0,false));check(!d.canDestroy(1));rejects([&]{d.retire(1);});
    check(d.cleanNotification(1,0,true));check(d.canDestroy(1));rejects([&]{d.cleanNotification(1,0,true);});d.retire(1);
    clean.sharers=1u<<3;d.begin(2,{clean});rejects([&]{d.cleanNotification(2,0,true);});
    d.invalidateAck(2,0,3);check(!d.canDestroy(2));d.cleanNotification(2,0,true);d.retire(2);
    R dirty=clean;dirty.address=64;dirty.sharers=0;dirty.dirty=true;
    d.begin(3,{clean,dirty});d.invalidateAck(3,0,3);d.cleanNotification(3,0,true);
    rejects([&]{d.cleanNotification(3,64,true);});pact::Line bytes{};bytes[63]=117;d.arrayData(3,64,bytes);
    check(!d.canDestroy(3));check(!d.handoff(3,64,false));check(!d.canDestroy(3));
    d.handoff(3,64,true);check(d.canDestroy(3));d.retire(3);
    R owner;owner.address=0;owner.owner=2;owner.arrayCurrent=false;owner.notifyDirectory=true;
    d.begin(4,{owner});rejects([&]{d.cleanNotification(4,0,true);});
    d.ownerData(4,0,2,bytes,false);check(!d.canDestroy(4));d.cleanNotification(4,0,true);d.retire(4);
    owner.notifyDirectory=false;d.begin(5,{owner});d.ownerData(5,0,2,bytes,false);
    check(d.canDestroy(5));rejects([&]{d.cleanNotification(5,0,true);});d.retire(5);
    owner.notifyDirectory=true;owner.dirty=true;d.begin(6,{owner});
    rejects([&]{d.ownerCleanAck(6,0,3);});d.ownerCleanAck(6,0,2);
    check(d.repliesComplete(6));check(!d.canDestroy(6));d.arrayData(6,0,bytes);
    rejects([&]{d.ownerCleanAck(6,0,2);});d.handoff(6,0,true);check(d.canDestroy(6));d.retire(6);
    std::cout<<"{\"status\":\"passed\",\"checks\":"<<checks<<",\"scope\":\"core notification contract; not actual NoC\"}\n";
}

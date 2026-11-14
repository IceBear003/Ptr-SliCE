#include "../core/victim_drain.hh"
#include <algorithm>
#include <cstdlib>
#include <iostream>
using namespace pact;
static unsigned checks=0;
static void check(bool value,const char *message){++checks;if(!value){std::cerr<<message<<'\n';std::exit(1);}}
template<class Function>void reject(Function action,const char *message){
    bool rejected=false;try{action();}catch(const std::runtime_error &){rejected=true;}check(rejected,message);
}
int main(){
    Line owner{},array{};for(unsigned i=0;i<64;i++){owner[i]=uint8_t(19+37*i);array[i]=uint8_t(93+i*i);}
    // All 24 orders of two sharer ACKs, remote latest data and array capture.
    std::array<unsigned,4> events{0,1,2,3};
    do{
        VictimDrain drain;
        drain.begin(7,{{0,1u<<2,1,false,false},{64,1u<<3,{},true,true}});
        reject([&]{drain.arrayData(7,0,array);},"stale LLC image accepted for a remote owner");
        reject([&]{drain.invalidateAck(7,0,5);},"unrelated ACK removed a sharer");
        reject([&]{drain.ownerData(7,0,4,owner,true);},"unrelated owner supplied latest data");
        reject([&]{drain.retire(7);},"retired before recall /invalidation /handoff");
        for(unsigned event:events){
            check(!drain.canDestroy(7),"destructive write allowed before dirty handoff");
            if(event==0)drain.invalidateAck(7,0,2);
            if(event==1)drain.invalidateAck(7,64,3);
            if(event==2)drain.ownerData(7,0,1,owner,true);
            if(event==3)drain.arrayData(7,64,array);
        }
        check(drain.repliesComplete(7),"complete replies left a wait bit");
        check(drain.image(7,0)==owner&&drain.image(7,64)==array,"latest sources confused");
        check(!drain.handoff(7,0,false)&&!drain.canDestroy(7),"backpressure relinquished dirty responsibility");
        check(drain.handoff(7,0,true)&&!drain.canDestroy(7),"one handoff released a two-owner tile");
        check(drain.handoff(7,64,true)&&drain.canDestroy(7),"complete handoffs did not permit destruction");
        reject([&]{drain.invalidateAck(7,0,2);},"duplicate ACK accepted");
        drain.retire(7);
        reject([&]{drain.image(7,0);},"retired image remained accessible");
        drain.begin(8,{{0,0,{},true,false}});
        reject([&]{drain.invalidateAck(7,0,2);},"old token modified reused address");
        check(drain.canDestroy(8),"clean unshared line needs unnecessary data handoff");drain.retire(8);
    }while(std::next_permutation(events.begin(),events.end()));
    {
        VictimDrain drain;drain.begin(1,{{0,0,0,false,false}});
        check(drain.ownerExpected(1,0,0)&&!drain.ownerExpected(1,0,1),"owner admission identity");
        check(!drain.dirty(1,0),"clean owner was initially dirty");
        drain.ownerData(1,0,0,owner,true);
        check(!drain.ownerExpected(1,0,0),"duplicate owner remained expected");
        check(drain.dirty(1,0),"owner dirty state was not authoritative");
        for(unsigned bit=0;bit<576;bit++){
            drain.injectImageBit(1,0,bit);check(drain.image(1,0)==owner,"held image single-error corruption");
        }
        check(drain.correctedBits()==576,"single corrections not exact");
        drain.injectImageBit(1,0,0);drain.injectImageBit(1,0,1);
        reject([&]{drain.handoff(1,0,true);},"uncorrectable latest data transferred");
        check(!drain.canDestroy(1),"ECC failure permitted destructive reuse");
    }
    {
        VictimDrain drain;
        reject([&]{drain.begin(0,{});},"zero token accepted");
        reject([&]{drain.begin(1,{{1,0,{},true,false}});},"unaligned victim accepted");
        reject([&]{drain.begin(1,{{0,0,{},false,false}});},"no latest source accepted");
        reject([&]{drain.begin(1,{{0,0,8,false,false}});},"out-of-range owner accepted");
        reject([&]{drain.begin(1,{{0,1,0,false,false}});},"exclusive owner duplicated as sharer");
        reject([&]{drain.begin(1,{{0,0,{},true,false},{0,0,{},true,false}});},"duplicate address accepted");
        drain.begin(1,{});check(drain.canDestroy(1),"empty retirement rejected");drain.retire(1);
    }
    {
        VictimDrain drain;VictimDrain::Resident r;
        r.address=0;r.owner=1;r.arrayCurrent=false;r.dirty=true;r.notifyDirectory=true;r.dataOnly=true;
        drain.begin(9,{r});check(drain.repliesComplete(9)&&drain.canDestroy(9),"frozen private custody not admitted");
        reject([&]{drain.image(9,0);},"data-only custody fabricated a latest image");
        reject([&]{drain.ownerData(9,0,1,owner,true);},"data-only flight accepted an unrequested recall");
        reject([&]{drain.handoff(9,0,true);},"data-only custody fabricated a memory handoff");
        drain.retire(9);
        r.owner.reset();r.arrayCurrent=true;
        reject([&]{drain.begin(10,{r});},"data-only drop without real exclusive owner");
        r.owner=1;r.arrayCurrent=false;r.retained=true;
        reject([&]{drain.begin(10,{r});},"data-only drop mixed with retained latest image");
    }
    std::cout<<"{\"status\":\"passed\",\"checks\":"<<checks
             <<",\"scope\":\"functional victim-drain contract; NOT gem5 /SLICC integration or timing /protected-control proof\"}\n";
}

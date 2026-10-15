#include "Vpact_victim_drain.h"
#include "Vpact_victim_drain___024root.h"
#include "verilated.h"
#include "../core/victim_drain.hh"
#include <algorithm>
#include <iostream>
#include <random>
#include <stdexcept>
using namespace pact;
template<class T>static void drive(T &s,const Line &x){for(unsigned i=0;i<16;i++)s[i]=word(x.data()+4*i,4);}
template<class T>static Line read(const T &s){Line x{};for(unsigned i=0;i<16;i++)put(x.data()+4*i,s[i],4);return x;}
struct Expected {
    VictimDrain::Resident resident;
    uint8_t acks=0;bool owner=false,image=false,handed=false,notified=false;
    Line latest{};
    bool complete()const{return !acks&&!owner;}
    bool destroy()const{return complete()&&notified&&(!resident.dirty||handed);}
};
struct Fixture {
    Vpact_victim_drain d;VictimDrain core;std::vector<Expected> expected;
    bool live=false;uint64_t token=0,checks=0,cycles=0;
    void check(bool v,const char *msg){++checks;if(!v)throw std::runtime_error(std::string(msg)+" cycle="+std::to_string(cycles));}
    void settle(){d.clk=0;d.eval();}
    void edge(){d.clk=1;d.eval();++cycles;}
    Fixture(){d.reset=1;d.external_halt=0;d.begin_valid=0;d.evt_valid=0;d.image_index=0;
        settle();edge();d.reset=0;settle();verify();}
    void verify(){
        settle();check(!d.fatal_error,"unexpected retirement fatal");check(bool(d.active)==live,"retirement active");
        bool replies=live,destroy=live;
        for(const auto &v:expected){replies&=v.complete();destroy&=v.destroy();}
        check(bool(d.replies_complete)==replies,"retirement all replies");
        check(bool(d.can_destroy)==destroy,"early or missing destructive permission");
        if(live){check(core.repliesComplete(token)==replies,"core / independent replies");
            check(core.canDestroy(token)==destroy,"core / independent responsibility");}
        for(unsigned i=0;i<2;i++){
            d.image_index=i;settle();bool valid=live&&i<expected.size()&&expected[i].complete()&&expected[i].image;
            check(bool(d.image_valid)==valid,"retirement image validity");
            check(read(d.image_data)==(valid?expected[i].latest:Line{}),"latest protected image bytes");
            if(valid)check(core.image(token,expected[i].resident.address)==expected[i].latest,"core latest bytes");
        }
    }
    void inputBegin(uint64_t id,const std::vector<VictimDrain::Resident> &r){
        d.begin_valid=1;d.begin_token=id;d.begin_count=r.size();d.begin_owner_valid=0;
        d.begin_array_current=0;d.begin_dirty=0;d.begin_notify=0;
        for(unsigned i=0;i<2;i++){
            auto v=i<r.size()?r[i]:VictimDrain::Resident{};
            if(i==0){d.begin_addr0=v.address;d.begin_sharers0=v.sharers;d.begin_owner0=v.owner.value_or(0);}
            else{d.begin_addr1=v.address;d.begin_sharers1=v.sharers;d.begin_owner1=v.owner.value_or(0);}
            d.begin_owner_valid|=unsigned(v.owner.has_value())<<i;d.begin_array_current|=unsigned(v.arrayCurrent)<<i;
            d.begin_dirty|=unsigned(v.dirty)<<i;d.begin_notify|=unsigned(v.notifyDirectory)<<i;
        }
        settle();
    }
    void begin(uint64_t id,const std::vector<VictimDrain::Resident> &r){
        inputBegin(id,r);check(d.begin_ready,"begin credit");core.begin(id,r);live=true;token=id;expected.clear();
        for(auto &v:r){Expected e;e.resident=v;e.acks=v.sharers;e.owner=v.owner.has_value();e.notified=!v.notifyDirectory;expected.push_back(e);}
        edge();d.begin_valid=0;verify();
    }
    void inputEvent(unsigned kind,uint64_t addr,unsigned source=0,const Line &bytes={},bool dirty=false,bool accepted=false){
        d.evt_valid=1;d.evt_kind=kind;d.evt_token=token;d.evt_addr=addr;d.evt_source=source;
        drive(d.evt_data,bytes);d.evt_dirty=dirty;d.downstream_accepted=accepted;settle();
    }
    void event(unsigned kind,unsigned i=0,unsigned source=0,const Line &bytes={},bool dirty=false,bool accepted=false){
        uint64_t addr=i<expected.size()?expected[i].resident.address:0;
        inputEvent(kind,addr,source,bytes,dirty,accepted);check(d.evt_ready,"event credit");
        check(bool(d.dirty_hint_valid)==(kind==1&&dirty),"only accepted dirty owner DATA may train");
        check(d.dirty_hint_addr==((kind==1&&dirty)?addr:0),"dirty hint actual address");
        if(kind==5){core.retire(token);live=false;token=0;expected.clear();}
        else{
            auto &v=expected.at(i);
            switch(kind){
                case 0:core.invalidateAck(token,addr,source);v.acks&=uint8_t(~(1u<<source));break;
                case 1:core.ownerData(token,addr,source,bytes,dirty);v.latest=bytes;v.image=true;v.owner=false;v.resident.dirty|=dirty;break;
                case 2:core.ownerCleanAck(token,addr,source);v.owner=false;v.resident.arrayCurrent=true;break;
                case 3:core.arrayData(token,addr,bytes);v.latest=bytes;v.image=true;break;
                case 4:
                    if(v.resident.dirty){check(core.handoff(token,addr,accepted)==accepted,"handoff acceptance");if(accepted)v.handed=true;}
                    else check(core.cleanNotification(token,addr,accepted)==accepted,"clean notice acceptance");
                    if(accepted)v.notified=true;
                    break;
                default:throw std::runtime_error("fixture event kind");
            }
        }
        edge();d.evt_valid=0;verify();
    }
    void idle(unsigned n=1){d.begin_valid=0;d.evt_valid=0;for(unsigned i=0;i<n;i++){settle();edge();verify();}}
    void flip(unsigned kind,unsigned slot,unsigned bit){
        if(kind==0)d.rootp->pact_victim_drain__DOT__token_word[bit/32]^=uint32_t(1u<<(bit%32));
        else if(kind==1)d.rootp->pact_victim_drain__DOT__control_word[bit/32]^=uint32_t(1u<<(bit%32));
        else if(kind==2)d.rootp->pact_victim_drain__DOT__metadata_words[slot][bit/32]^=uint32_t(1u<<(bit%32));
        else d.rootp->pact_victim_drain__DOT__image_words[slot][bit/32]^=uint32_t(1u<<(bit%32));
        settle();
    }
    void closed(){settle();check(d.fatal_error&&!d.active&&!d.can_destroy&&!d.replies_complete&&
        !d.begin_ready&&!d.evt_ready&&!d.image_valid&&!d.dirty_hint_valid&&
        d.dirty_hint_addr==0&&read(d.image_data)==Line{},"fatal did not close every permission/data/hint port");}
    void fill(){
        std::vector<VictimDrain::Resident> r(2);
        for(unsigned i=0;i<2;i++){r[i].address=64*(i+1);r[i].dirty=true;r[i].notifyDirectory=true;}
        begin(0x123456789abcdefULL,r);
        for(unsigned i=0;i<2;i++){Line x{};for(unsigned b=0;b<64;b++)x[b]=uint8_t(b*17+i*31);event(3,i,0,x);}
    }
};
static unsigned dataBit(unsigned beat,unsigned bit){return bit<64?beat*64+bit:512+beat*8+bit-64;}
int main(int argc,char **argv){
    Verilated::commandArgs(argc,argv);std::mt19937_64 rng(20261015);
    uint64_t totalChecks=0,totalCycles=0,transactions=0,singles=0,doubles=0,negatives=0,waitCycles=0;
    auto sum=[&](const Fixture &f){totalChecks+=f.checks;totalCycles+=f.cycles;};
    {
        Fixture f;
        for(unsigned trial=0;trial<2000;trial++){
            unsigned count=trial%17==0?0:1+rng()%2;std::vector<VictimDrain::Resident> r(count);
            for(unsigned i=0;i<count;i++){
                auto &v=r[i];v.address=64*(1+i+2*trial);v.sharers=rng();v.dirty=rng()&1;v.notifyDirectory=rng()&1;
                if(rng()&1){v.owner=rng()%8;v.arrayCurrent=false;v.sharers&=uint8_t(~(1u<<*v.owner));}
            }
            f.begin(trial+1,r);++transactions;
            // Even malformed offered begin cannot corrupt a busy transaction.
            f.inputBegin(0,{});f.d.begin_count=3;
            f.check(!f.d.begin_ready&&f.d.evt_ready,"busy begin must not block current replies");f.edge();f.d.begin_valid=0;f.verify();
            std::vector<std::pair<unsigned,unsigned>> replies;
            for(unsigned i=0;i<count;i++){
                if(r[i].owner)replies.emplace_back(i,8);
                for(unsigned s=0;s<8;s++)if(r[i].sharers&(1u<<s))replies.emplace_back(i,s);
            }
            std::shuffle(replies.begin(),replies.end(),rng);
            for(auto [i,s]:replies){
                f.idle(rng()%3);
                if(s<8)f.event(0,i,s);
                else if(rng()%3==0)f.event(2,i,*r[i].owner);
                else{Line x{};for(auto &b:x)b=rng();f.event(1,i,*r[i].owner,x,rng()&1);}
            }
            for(unsigned i=0;i<count;i++){
                auto &v=f.expected[i];
                if(!v.image&&v.resident.dirty){Line x{};for(auto &b:x)b=rng();f.event(3,i,0,x);}
            }
            std::vector<unsigned> notifications;
            for(unsigned i=0;i<count;i++)if(f.expected[i].resident.dirty||!f.expected[i].notified)notifications.push_back(i);
            std::shuffle(notifications.begin(),notifications.end(),rng);
            for(auto i:notifications){
                for(unsigned n=0;n<1+rng()%9;n++){f.event(4,i,0,{},false,false);++waitCycles;f.check(!f.d.can_destroy,"local enqueue mistaken for directory ACK");}
                f.event(4,i,0,{},false,true);
            }
            f.check(f.d.can_destroy,"all actual acknowledgements did not permit retirement");f.event(5);f.idle();
        }
        sum(f);
    }
    // Explicit two different dirty owners: newest DATA can precede old sharer
    // ACKs, and the LAST directory acceptance is the destructive boundary.
    {
        Fixture f;std::vector<VictimDrain::Resident> r(2);
        r[0]={64,0x06,0,false,false,true};r[1]={128,0x09,2,false,true,true};f.begin(901,r);
        Line a{},b{};a.fill(0xa7);b.fill(0x3b);
        f.event(1,1,2,b,true);f.event(1,0,0,a,true);f.check(!f.d.image_valid,"owner DATA bypassed pending sharers");
        f.event(0,1,3);f.event(0,0,2);f.event(0,1,0);f.event(0,0,1);
        f.event(4,1,0,{},false,true);f.idle(40);f.check(!f.d.can_destroy,"first victim ACK released both domains");
        f.event(4,0,0,{},false,false);f.event(4,0,0,{},false,true);f.event(5);sum(f);
    }
    // A producer is allowed to hold the NEXT begin_valid indefinitely. Current
    // replies and directory ACKs must still pass, or both sides deadlock. Once
    // the old retire edge completes, exactly the held begin may be admitted.
    {
        Fixture f;f.fill();VictimDrain::Resident next;
        next.address=256;next.sharers=2;next.dirty=true;next.notifyDirectory=true;
        f.inputBegin(1002,{next});
        for(unsigned n=0;n<20;n++){f.check(!f.d.begin_ready&&f.d.evt_ready,"held next begin blocked reply ingress");f.edge();f.verify();}
        f.event(4,0,0,{},false,true);f.event(4,1,0,{},false,true);f.event(5);
        f.check(f.d.begin_ready,"completed old retirement did not release begin credit");
        f.begin(1002,{next});f.event(0,0,1);Line x{};x.fill(29);f.event(3,0,0,x);
        f.event(4,0,0,{},false,true);f.event(5);sum(f);
    }
    // Inject every physical bit in the four protected controls and both images.
    {
        Fixture f;f.fill();
        for(unsigned kind=0;kind<4;kind++)for(unsigned slot=0;slot<(kind>=2?2u:1u);slot++)
            for(unsigned bit=0;bit<(kind==3?576u:72u);bit++){
                f.flip(kind,slot,bit);f.check(f.d.corrected&&!f.d.fatal_error,"single bit not corrected");
                f.verify();f.idle();f.check(!f.d.corrected,"protected retirement state was not scrubbed");++singles;
            }
        sum(f);
    }
    // All C(72,2) errors in each of 20 actual SECDED codewords.
    {
        Fixture f;f.fill();
        for(unsigned kind=0;kind<4;kind++)for(unsigned slot=0;slot<(kind>=2?2u:1u);slot++)
            for(unsigned beat=0;beat<(kind==3?8u:1u);beat++)for(unsigned a=0;a<72;a++)for(unsigned b=a+1;b<72;b++){
                unsigned x=kind==3?dataBit(beat,a):a,y=kind==3?dataBit(beat,b):b;
                f.flip(kind,slot,x);f.flip(kind,slot,y);f.closed();
                f.flip(kind,slot,x);f.flip(kind,slot,y);f.check(!f.d.fatal_error,"fault fixture failed to repair");++doubles;
            }
        sum(f);
    }
    // Double errors become sticky after an edge even if raw bits are repaired.
    for(unsigned kind=0;kind<4;kind++){
        Fixture f;f.fill();f.flip(kind,0,0);f.flip(kind,0,1);f.closed();f.edge();
        f.flip(kind,0,0);f.flip(kind,0,1);for(unsigned n=0;n<8;n++){f.closed();f.edge();}
        ++negatives;sum(f);
    }
    for(unsigned scenario=0;scenario<10;scenario++){
        Fixture f;f.fill();bool coreRejected=false;
        try{
            switch(scenario){
                case 0:coreRejected=false;f.core.invalidateAck(f.token+1,64,0);break;
                case 1:f.core.arrayData(f.token,192,{});break;
                case 2:f.core.invalidateAck(f.token,64,9);break;
                case 3:f.core.invalidateAck(f.token,64,0);break;
                case 4:f.core.ownerData(f.token,64,0,{},true);break;
                case 5:f.core.arrayData(f.token,64,{});break;
                case 6:f.core.retire(f.token);break;
                case 7:f.core.ownerCleanAck(f.token,64,0);break;
                default:coreRejected=true;
            }
        }catch(const std::runtime_error &){coreRejected=true;}
        f.check(coreRejected,"core accepted malformed retirement event");
        if(scenario==0){f.inputEvent(0,64);f.d.evt_token=f.token+1;}
        else if(scenario==1)f.inputEvent(3,192);
        else if(scenario==2)f.inputEvent(0,64,9);
        else if(scenario==3)f.inputEvent(0,64,0);
        else if(scenario==4)f.inputEvent(1,64,0);
        else if(scenario==5)f.inputEvent(3,64);
        else if(scenario==6)f.inputEvent(5,0);
        else if(scenario==7)f.inputEvent(2,64,0);
        else if(scenario==8)f.inputEvent(6,64);
        else{f.d.external_halt=1;f.settle();}
        if(scenario!=9)f.check(f.d.evt_ready,"invalid event was not sampled at acceptance edge");
        f.edge();f.d.evt_valid=0;f.d.external_halt=0;f.closed();f.edge();f.closed();++negatives;sum(f);
    }
    // Before all private replies, even a purported downstream acceptance is
    // invalid. Also reject duplicate handoff / clean notification, rather than
    // counting the same acknowledgement twice toward two victims.
    for(unsigned scenario=0;scenario<4;scenario++){
        Fixture f;VictimDrain::Resident r;r.address=64;r.notifyDirectory=true;
        if(scenario==0){r.dirty=true;r.sharers=1;}
        if(scenario==1){r.owner=2;r.arrayCurrent=false;r.dirty=true;}
        if(scenario==2)r.dirty=true;
        f.begin(1000+scenario,{r});
        if(scenario==0||scenario==2){Line x{};x.fill(71);f.event(3,0,0,x);}
        if(scenario>=2)f.event(4,0,0,{},false,true);
        bool rejected=false;
        try{if(r.dirty)f.core.handoff(f.token,64,true);else f.core.cleanNotification(f.token,64,true);}
        catch(const std::runtime_error &){rejected=true;}
        f.check(rejected,"core accepted early / duplicate responsibility ACK");
        f.inputEvent(4,64,0,{},false,true);f.edge();f.d.evt_valid=0;f.closed();++negatives;sum(f);
    }
    for(unsigned scenario=0;scenario<8;scenario++){
        Fixture f;std::vector<VictimDrain::Resident> r(2);r[0].address=64;r[1].address=128;uint64_t id=1;
        if(scenario==0)id=0;
        if(scenario==1)r[0].address=65;
        if(scenario==2)r[1].address=64;
        if(scenario==3)r[0].arrayCurrent=false;
        if(scenario==4){r[0].owner=8;r[0].arrayCurrent=false;}
        if(scenario==5)r[0].owner=0; // owner and array-current simultaneously.
        if(scenario==6){r[0].owner=0;r[0].arrayCurrent=false;r[0].sharers=1;}
        if(scenario==7){r.push_back({});r[2].address=192;}
        bool rejected=false;try{f.core.begin(id,r);}catch(const std::runtime_error &){rejected=true;}
        f.check(rejected,"core accepted malformed begin");f.inputBegin(id,r);f.edge();f.d.begin_valid=0;f.closed();++negatives;sum(f);
    }
    // Valid ECC cannot legitimize impossible scheduling metadata.
    {
        Fixture f;f.fill();auto &raw=f.d.rootp->pact_victim_drain__DOT__control_word;
        uint64_t payload=7;raw[0]=payload;raw[1]=0;raw[2]=eccEncode(payload);f.settle();f.closed();f.edge();f.closed();++negatives;sum(f);
    }
    if(singles!=1440||doubles!=51120)throw std::runtime_error("physical fault coverage count");
    std::cout<<"{\"status\":\"passed\",\"transactions\":"<<transactions<<",\"cycles\":"<<totalCycles
        <<",\"checks\":"<<totalChecks<<",\"downstream_wait_cycles\":"<<waitCycles
        <<",\"single_faults\":"<<singles<<",\"double_pairs\":"<<doubles<<",\"negative_scenarios\":"<<negatives
        <<",\"protected_bytes\":180,\"sticky_fatal_bits\":1,\"scope\":\"unit retirement contract; not complete RTL NoC\"}\n";
}

#include "Vpact_cache_multi.h"
#include "Vpact_cache_multi___024root.h"
#include "verilated.h"
#include "../core/codec.hh"
#include <map>
#include <optional>
#include <random>
#include <iostream>
#include <deque>
#include <stdexcept>
using namespace pact;
#ifndef PACT_NORMAL_LIMIT
#define PACT_NORMAL_LIMIT 6
#endif
#ifndef PACT_MULTI_BANK_BITS
#define PACT_MULTI_BANK_BITS 0
#define PACT_MULTI_BANK_ID 0
#endif
template<class Signal>static void drive(Signal &signal,const Line &x) {
    for(unsigned i=0;i<16;i++)signal[i]=word(x.data()+4*i,4);
}
template<class Signal>static Line read(const Signal &signal) {
    Line x{};for(unsigned i=0;i<16;i++)put(x.data()+4*i,signal[i],4);return x;
}
struct RequestImage {unsigned id;uint64_t address,mask;bool write,error,semantic;Line input,want;};
struct ResponseImage {unsigned id,mode,tile;bool hit,miss,error,corrected,delta;Line data;};
struct BackingRead {uint64_t address,serial;Line data;};
struct HeldWriteback {uint64_t address;bool dirty;Line data;};
struct MultiFixture {
    Vpact_cache_multi d;std::mt19937_64 rng{20261014};
    std::map<uint64_t,Line> latest,committed,backing;
    std::map<uint64_t,unsigned> residentHistory;
    std::vector<uint64_t> retiringHistory;
    std::map<unsigned,RequestImage> pending;
    std::map<unsigned,ResponseImage> finished;
    std::map<unsigned,BackingRead> memory;
    std::optional<RequestImage> offered;
    std::optional<ResponseImage> heldResponse;
    std::optional<HeldWriteback> heldWb;
    std::optional<std::pair<unsigned,uint64_t>> heldRead;
    std::optional<unsigned> returning;
    std::deque<HeldWriteback> exits;
    unsigned nextId=0;uint64_t cycles=0,checks=0,accepted=0,completed=0,internalDone=0;
    uint64_t memoryReads=0,writebacks=0,dirtyWb=0,outOfOrder=0,serial=0,maxLive=0,maxMemory=0;
    uint64_t exitTransfers=0,exitForwards=0,maxExits=0;
    uint64_t creditRetries=0,creditGrants=0;unsigned creditOwned=0;
    uint64_t historyCommits=0,historyUpdates=0,historyReadFills=0;
    uint64_t wh=0,ws=0,rs=0,rh=0,arrayStart=0;unsigned arrayOp=0;bool arrayBusy=false;
    bool holdMemory=false,holdResponses=false,holdWritebacks=false;
    static uint64_t address(uint64_t logical){return ((logical>>6)<<(6+PACT_MULTI_BANK_BITS))|
        (uint64_t(PACT_MULTI_BANK_ID)<<6);}
    void check(bool ok,const char *message) {++checks;if(!ok)throw std::runtime_error(std::string(message)+" at cycle "+std::to_string(cycles));}
    Line noise(){Line x{};for(auto &b:x)b=rng();return x;}
    static Line seed(uint64_t a){Line x{};for(unsigned i=0;i<64;i++)x[i]=uint8_t(11+37*i+29*(a>>7));return x;}
    void ensure(uint64_t a){if(!latest.count(a)){auto x=seed(a);latest[a]=committed[a]=backing[a]=x;}}
    ResponseImage capture(){return {unsigned(d.resp_id),unsigned(d.resp_mode),unsigned(d.resp_tile),bool(d.resp_hit),
        bool(d.resp_miss),bool(d.resp_error),bool(d.resp_corrected),bool(d.resp_delta),read(d.resp_data)};}
    static bool same(const ResponseImage&a,const ResponseImage&b){return a.id==b.id&&a.mode==b.mode&&a.tile==b.tile&&
        a.hit==b.hit&&a.miss==b.miss&&a.error==b.error&&a.corrected==b.corrected&&a.delta==b.delta&&a.data==b.data;}
    void settle(){d.clk=0;d.eval();}
    MultiFixture() {
        d.reset=1;d.req_valid=0;d.req_id=0;d.req_addr=0;d.req_write=0;d.req_update=0;
        d.req_dirty=0;d.req_delta_enable=1;d.req_byte_mask=UINT64_MAX;d.train_valid=0;
        d.train_region=0;d.train_event=0;d.mem_resp_valid=0;d.mem_resp_id=0;
        d.resp_ready=0;d.wb_ready=0;d.mem_read_ready=0;
        for(unsigned i=0;i<3;i++)tick();d.reset=0;settle();
    }
    void offer(uint64_t a,bool write,const Line &input,uint64_t mask=UINT64_MAX,bool error=false,bool semantic=true) {
        a=address(a);
        check(!offered,"two producer packets offered");ensure(a);
        Line want=latest[a];if(write&&!error)for(unsigned i=0;i<64;i++)if(mask&(uint64_t(1)<<i))want[i]=input[i];
        offered=RequestImage{nextId++,a,mask,write,error,write&&semantic,input,want};
        d.req_id=offered->id;d.req_addr=a;d.req_write=write;d.req_update=offered->semantic;d.req_dirty=write;
        d.req_byte_mask=mask;drive(d.req_data,input);d.req_valid=1;settle();
    }
    void tick() {
        d.resp_ready=!holdResponses&&rng()%4!=0;d.wb_ready=!holdWritebacks&&rng()%4!=0;d.mem_read_ready=rng()%4!=0;
        if(!returning&&!holdMemory&&!memory.empty())returning=memory.rbegin()->first;
        d.mem_resp_valid=returning.has_value();
        if(returning){d.mem_resp_id=*returning;drive(d.mem_resp_data,memory.at(*returning).data);}
        settle();
        bool historyCommit=false;
        if(!d.reset) {
            auto *r=d.rootp;
            check(!d.fatal_error,"unexpected multi-bank fatal");
            if(r->pact_cache_multi__DOT__engine__DOT__core_resp_valid&&
                r->pact_cache_multi__DOT__engine__DOT__core_response_ready&&r->pact_cache_multi__DOT__engine__DOT__core_resp_retry)
                check(!r->pact_cache_multi__DOT__engine__DOT__physical__DOT__finalize_valid,
                    "internal retry finalized physical domain validity");
            auto free=4-exits.size()-creditOwned+unsigned(d.wb_valid&&d.wb_ready);
            check(r->pact_cache_multi__DOT__exit_free_credits==free,"independent occupied / reserved credit count");
            check(r->pact_cache_multi__DOT__exits__DOT__reserved==creditOwned,"actual protected reservation ownership");
            check(!r->pact_cache_multi__DOT__worker_wb_valid||r->pact_cache_multi__DOT__worker_wb_ready,
                "preflight grant still stalled at victim handoff");
            if(r->pact_cache_multi__DOT__worker_reserve_valid&&r->pact_cache_multi__DOT__worker_reserve_ready){
                auto needed=unsigned(r->pact_cache_multi__DOT__worker_reserve_need);
                check(creditOwned==0&&needed<=free&&needed<=2,"partial / duplicate / over-capacity reservation");
                creditOwned=needed;++creditGrants;
            }
            if(d.req_valid&&d.req_ready) {
                check(offered.has_value(),"admission without producer data");
                for(auto &[id,p]:pending)check(p.address!=offered->address&&id!=offered->id,"same-line / ID reused before response");
                pending.emplace(offered->id,*offered);if(offered->write&&!offered->error)latest[offered->address]=offered->want;
                ++accepted;maxLive=std::max<uint64_t>(maxLive,pending.size());
            }
            if(heldResponse)check(d.resp_valid&&same(capture(),*heldResponse),"response changed under backpressure");
            if(d.resp_valid) {
                auto response=capture();check(pending.count(response.id),"orphan / duplicate response ID");auto p=pending.at(response.id);
                if(response.error!=p.error)std::cerr<<"response error id="<<response.id<<" address="<<p.address
                    <<" write="<<p.write<<" mask="<<p.mask<<" error="<<response.error<<" expected="<<p.error
                    <<" mode="<<response.mode<<" hit="<<response.hit<<" miss="<<response.miss<<"\n";
                check(response.error==p.error,"wrong error response");
                check(response.hit!=response.miss,"response hit/miss not exclusive");
                if(!p.write&&!p.error)check(response.data==p.want,"newest-byte independent oracle mismatch");
                if(p.write||p.error)check(response.data==Line{},"write / error payload must be zero");
                if(d.resp_ready){finished[response.id]=response;pending.erase(response.id);heldResponse.reset();++completed;}else heldResponse=response;
            }
            if(heldWb)check(d.wb_valid&&d.wb_addr==heldWb->address&&bool(d.wb_dirty)==heldWb->dirty&&read(d.wb_data)==heldWb->data,
                "dirty responsibility packet changed under backpressure");
            if(d.wb_valid) {
                ensure(d.wb_addr);auto image=read(d.wb_data);
                check(!exits.empty(),"orphan external exit packet");auto expected=exits.front();
                check(d.wb_addr==expected.address&&bool(d.wb_dirty)==expected.dirty&&image==expected.data,
                    "exit FIFO address / version / payload mismatch");
                if(d.wb_ready){++writebacks;if(d.wb_dirty){backing[d.wb_addr]=image;++dirtyWb;}heldWb.reset();exits.pop_front();}
                else heldWb=HeldWriteback{d.wb_addr,bool(d.wb_dirty),image};
            }
            // Expected queue contents come from the independent COMMITTED
            // map at responsibility transfer, never from DUT output bytes.
            // Delayed older writes must not be compared to a newer version.
            if(r->pact_cache_multi__DOT__worker_wb_valid&&r->pact_cache_multi__DOT__worker_wb_ready) {
                check(creditOwned>0,"victim crossed without owned credit");--creditOwned;
                auto a=uint64_t(r->pact_cache_multi__DOT__worker_wb_addr);ensure(a);
                bool dirty=r->pact_cache_multi__DOT__worker_wb_dirty;
                auto wanted=dirty?committed[a]:Line{};
                check(read(r->pact_cache_multi__DOT__worker_wb_data)==wanted,"exit admission is not latest committed image");
                exits.push_back({a,dirty,wanted});++exitTransfers;maxExits=std::max<uint64_t>(maxExits,exits.size());
                retiringHistory.push_back(a);
                check(exits.size()<=4,"finite exit-buffer overflow");
            }
            if(r->pact_cache_multi__DOT__exit_forward)++exitForwards;
            if(r->pact_cache_multi__DOT__engine__DOT__control__DOT__manager__DOT__state==7&&
                r->pact_cache_multi__DOT__engine__DOT__control__DOT__manager__DOT__wr) {
                uint64_t a=r->pact_cache_multi__DOT__engine__DOT__control__DOT__manager__DOT__address;
                auto found=std::find_if(pending.begin(),pending.end(),[&](const auto &p){return p.second.address==a;});
                check(found!=pending.end(),"history commit has no original request");
                bool update=found->second.semantic&&!found->second.error;
                bool existing=residentHistory.count(a)!=0;
                unsigned expected=existing?residentHistory.at(a):0;
                if(existing&&update){expected=std::min(3u,expected+1);++historyUpdates;}
                if(!update)++historyReadFills;
                check(bool(r->pact_cache_multi__DOT__engine__DOT__control__DOT__manager__DOT__update)==update,
                    "semantic update lost / invented across RAM replay / fill");
                check(bool(r->pact_cache_multi__DOT__engine__DOT__control__DOT__manager__DOT__hit)==existing,
                    "history reference residency mismatch");
                check(r->pact_cache_multi__DOT__engine__DOT__control__DOT__manager__DOT__new_writes==expected,
                    "wrong saturated row history");
                for(auto victim:retiringHistory)residentHistory.erase(victim);
                retiringHistory.clear();residentHistory[a]=expected;historyCommit=true;++historyCommits;
            }
            if(heldRead)check(d.mem_read_valid&&d.mem_read_id==heldRead->first&&d.mem_read_addr==heldRead->second,"memory request changed while stalled");
            if(d.mem_read_valid) {
                if(d.mem_read_ready){
                    check(!memory.count(d.mem_read_id),"memory slot credit reused");ensure(d.mem_read_addr);
                    memory[d.mem_read_id]={d.mem_read_addr,serial++,backing[d.mem_read_addr]};++memoryReads;
                    maxMemory=std::max<uint64_t>(maxMemory,memory.size());heldRead.reset();
                }else heldRead=std::pair<unsigned,uint64_t>{d.mem_read_id,d.mem_read_addr};
            }
            if(d.mem_resp_valid&&d.mem_resp_ready) {
                auto delivered=memory.at(*returning).serial;
                for(auto &[slot,p]:memory)if(p.serial<delivered){++outOfOrder;break;}
                memory.erase(*returning);returning.reset();
            }
            // READ-ONLY observation of physical commit handoff, not a data
            // source for the DUT. Offered future writes are not yet committed.
            if(r->pact_cache_multi__DOT__worker_response&&r->pact_cache_multi__DOT__worker_resp_valid) {
                unsigned id=r->pact_cache_multi__DOT__active_request_id;check(pending.count(id),"cache completion lost original ID");
                auto p=pending.at(id);creditOwned=0;
                if(r->pact_cache_multi__DOT__worker_retry)++creditRetries;else ++internalDone;
                if(p.write&&!p.error&&!r->pact_cache_multi__DOT__worker_retry&&!r->pact_cache_multi__DOT__worker_error&&
                    (r->pact_cache_multi__DOT__actor_install||p.mask==UINT64_MAX||!r->pact_cache_multi__DOT__worker_miss))
                    committed[p.address]=p.want;
            }
            if(r->pact_cache_multi__DOT__engine__DOT__physical__DOT__cmd_valid&&r->pact_cache_multi__DOT__engine__DOT__physical__DOT__cmd_ready) {
                check(!arrayBusy,"shared physical array overlap");arrayBusy=true;arrayStart=cycles;
                arrayOp=r->pact_cache_multi__DOT__engine__DOT__operation;
                if(arrayOp==0)++rs;if(arrayOp==1)++rh;if(arrayOp==2)++wh;if(arrayOp==3)++ws;
            }
            if(r->pact_cache_multi__DOT__engine__DOT__array_done) {
                check(arrayBusy&&cycles-arrayStart==(arrayOp==0?4:arrayOp==1?8:arrayOp==2?20:8)+1,"shared array primitive latency");arrayBusy=false;
            }
        }
        bool admitted=d.req_valid&&d.req_ready&&!d.reset;
        d.clk=1;d.eval();++cycles;
        if(historyCommit) {
            std::map<uint64_t,unsigned> observed;auto *r=d.rootp;
            constexpr unsigned tagBits=48-6-PACT_MULTI_BANK_BITS-1;
            auto decoded=[](const auto &raw){uint64_t corrections=0;
                return eccDecode(uint64_t(raw[0])|(uint64_t(raw[1])<<32),uint8_t(raw[2]),corrections);};
            for(unsigned set=0;set<2;set++) {
                auto address=[&](uint64_t payload){return ((payload&((uint64_t(1)<<tagBits)-1))<<(6+PACT_MULTI_BANK_BITS+1))|
                    (uint64_t(set)<<(6+PACT_MULTI_BANK_BITS))|(uint64_t(PACT_MULTI_BANK_ID)<<6);};
                for(unsigned tile=0;tile<4;tile++) {
                    auto value=decoded(r->pact_cache_multi__DOT__engine__DOT__control__DOT__manager__DOT__main_words[set*4+tile]);
                    if(((value>>(tagBits+1))&7)!=0)observed[address(value)]=(value>>(tagBits+10))&3;
                }
                auto value=decoded(r->pact_cache_multi__DOT__engine__DOT__control__DOT__manager__DOT__side_words[set]);
                if((value>>(tagBits+1))&1)observed[address(value)]=(value>>(tagBits+8))&3;
            }
            check(observed==residentHistory,"actual protected primary / side history records mismatch");
        }
        if(admitted){offered.reset();d.req_valid=0;}
    }
    template<class Predicate>void wait(Predicate p,const char *message){unsigned n=0;while(!p()){tick();check(++n<10000,message);}}
    void drain(){holdMemory=false;holdResponses=false;holdWritebacks=false;
        wait([&]{return pending.empty()&&!offered&&memory.empty()&&exits.empty();},"multi drain timeout");}
    bool creditWaiting(unsigned id){
        for(unsigned n=0;n<8;n++){auto &raw=d.rootp->pact_cache_multi__DOT__descriptors[n];uint64_t corrections=0;
            auto value=eccDecode(uint64_t(raw[0])|(uint64_t(raw[1])<<32),uint8_t(raw[2]),corrections);
            if(((value>>58)&7)==7&&((value>>42)&65535)==id)return true;
        }return false;
    }
    ResponseImage transact(uint64_t a,bool write,const Line&x,uint64_t mask=UINT64_MAX,bool semantic=true) {
        unsigned id=nextId;offer(a,write,x,mask,false,semantic);wait([&]{return finished.count(id)!=0;},"directed transaction timeout");return finished.at(id);
    }
    void trainHint(uint64_t logical,unsigned event,unsigned times){
        d.train_region=address(logical)>>12;d.train_event=event;
        for(unsigned n=0;n<times;n++){
            d.train_valid=1;settle();wait([&]{return bool(d.train_ready);},"diagnostic hint credit");tick();d.train_valid=0;
            for(unsigned k=0;k<5;k++)tick();
        }
    }
};
#include "rtl_multi_fault.hh"
struct ExitConcurrencyEvidence {uint64_t checks,requests,stalledCompletions,forwards,maxEntries,fullCompletions,retries;};
static ExitConcurrencyEvidence exitConcurrencyTests() {
    MultiFixture f;f.holdWritebacks=true;
    // SETS2 / WAYS4: these all map to set0, forcing four dirty victims.
    // The first external WB is held while later operations REALLY commit.
    for(unsigned n=0;n<4;n++)f.transact(128*n,true,f.noise());
    auto before=f.internalDone;
    for(unsigned n=4;n<8;n++)f.transact(128*n,true,f.noise());
    f.check(f.internalDone>=before+4&&f.d.wb_valid&&f.dirtyWb==0&&f.exits.size()==4,
        "external dirty-WB stall still blocks cache operations before exit credits fill");
    auto stalledCompletions=f.internalDone-before;
    auto image=read(f.d.wb_data);auto a=uint64_t(f.d.wb_addr);
    // A pending dirty victim is NOT in backing memory yet. A read of that
    // address must use the protected newest exit image, not stale memory.
    auto reads=f.memoryReads,forwards=f.exitForwards;
    auto physicalReads=f.rs+f.rh,physicalWrites=f.wh+f.ws,commits=f.historyCommits;
    auto controlBefore=f.d.rootp->pact_cache_multi__DOT__engine__DOT__control__DOT__manager__DOT__set_words[0];
    auto hardBefore=f.d.rootp->pact_cache_multi__DOT__engine__DOT__physical__DOT__hard_valid;
    auto softBefore=f.d.rootp->pact_cache_multi__DOT__engine__DOT__physical__DOT__soft_valid;
    unsigned id=f.nextId;uint64_t logical=((a>>6)>>PACT_MULTI_BANK_BITS)<<6;
    f.offer(logical,false,f.noise());
    f.wait([&]{return f.exitForwards>forwards;},"pending dirty exit was not forwarded");
    f.check(f.memoryReads==reads&&f.backing[a]!=image,"forward test did not expose stale backing memory");
    // Installing needs a fifth exit. Detach BEFORE victim reads or writes.
    f.wait([&]{return f.creditWaiting(id);},"full exit queue did not detach into CREDIT_WAIT");
    for(unsigned n=0;n<80;n++)f.tick();
    f.check(f.exits.size()==4&&f.creditWaiting(id)&&!f.finished.count(id)&&read(f.d.wb_data)==image,
        "denied complete grant lost pending responsibility");
    f.check(f.rs+f.rh==physicalReads,"denied complete grant read victim before reservation");
    f.check(f.wh+f.ws==physicalWrites,"denied complete grant programmed before reservation");
    f.check(f.d.rootp->pact_cache_multi__DOT__engine__DOT__physical__DOT__hard_valid==hardBefore&&
        f.d.rootp->pact_cache_multi__DOT__engine__DOT__physical__DOT__soft_valid==softBefore,
        "denied complete grant changed physical-valid ownership");
    f.check(f.historyCommits==commits,"denied complete grant published metadata");
    f.check(!(f.d.rootp->pact_cache_multi__DOT__engine__DOT__control__DOT__manager__DOT__set_words[0]!=controlBefore),
        "denied complete grant advanced cursor / phase");
    unsigned parkedSlot=8;
    for(unsigned n=0;n<8;n++){
        auto &raw=f.d.rootp->pact_cache_multi__DOT__descriptors[n];
        uint64_t value=uint64_t(raw[0])|(uint64_t(raw[1])<<32);
        if(((value>>58)&7)==7&&((value>>42)&65535)==id)parkedSlot=n;
    }
    f.check(parkedSlot<8,"parked descriptor not found");
    f.d.req_valid=1;f.d.req_id=65000;f.d.req_addr=a;
    for(unsigned bit=0;bit<72;bit++){
        auto &raw=f.d.rootp->pact_cache_multi__DOT__descriptors[parkedSlot];
        raw[bit/32]^=uint32_t(1u<<(bit%32));f.settle();
        f.check(f.d.tbe_corrected&&!f.d.fatal_error&&!f.d.req_ready&&f.creditWaiting(id),
            "live CREDIT_WAIT single upset released address / phase / need");f.tick();
    }
    f.d.req_valid=0;
    // The added retry-install flag is bit8 for this WAYS4 geometry. Corrupt
    // actual plane3 storage while detached, then consume it on real replay.
    f.d.rootp->pact_cache_multi__DOT__storage__DOT__words[3*8+parkedSlot][0]^=1u<<8;
    auto completedWhileFull=f.completed;
    auto hit=f.transact(512,false,f.noise());f.check(hit.hit,"full exit queue prevented independent resident hit");
    f.transact(512,true,f.noise(),0xff0000);
    f.check(f.transact(512,false,f.noise()).hit,"full exits prevented readback of actual masked update");
    auto fullCompletions=f.completed-completedWhileFull;
    f.check(fullCompletions==3&&f.exits.size()==4&&f.creditWaiting(id)&&!f.finished.count(id)&&f.dirtyWb==0,
        "credit-wait worker blocked other actual reads / writes or consumed a full exit");
    f.drain();f.check(f.finished.at(id).data==image&&f.finished.at(id).corrected&&f.memoryReads==reads,
        "protected retry-install replay lost corrected newest image / issued stale memory read");
    // Repeated updates / evictions can queue multiple versions of ONE address.
    // Keep the old and new images delayed; the newer pending version must win.
    MultiFixture v;v.holdWritebacks=true;Line zero{},x{},y{};
    for(unsigned n=0;n<8;n++){put(x.data()+8*n,0xfedcba9876543210ULL,8);put(y.data()+8*n,0x123456789abcdef0ULL,8);}
    constexpr uint64_t h=131072,s=h+4096;
    // Diagnostic training constructs a repeatable same-address / two-version
    // fixture. Automatic training has separate unchanged integration coverage.
    auto train=[&](uint64_t address,unsigned event,unsigned times){
        v.d.train_region=MultiFixture::address(address)>>12;v.d.train_event=event;
        for(unsigned n=0;n<times;n++){
            v.d.train_valid=1;v.settle();v.wait([&]{return v.d.train_ready;},"version fixture train credit");
            v.tick();v.d.train_valid=0;for(unsigned k=0;k<5;k++)v.tick();
        }
    };
    v.transact(h,true,zero);train(h,3,6);
    v.transact(s+64,true,x);train(s,1,3);
    v.check(v.transact(s,true,x).mode==4,"version fixture first shared S");
    train(h,3,6);v.transact(h,true,zero); // queues old S while WB is blocked
    train(h,3,6);v.check(v.transact(h,true,zero,UINT64_MAX,false).mode==2,"version fixture stable H restore");
    train(s,1,3); // Recovery latency may mature stable labels; refresh hot evidence.
    v.check(v.transact(s,true,y).mode==4,"version fixture second shared S");
    train(h,3,6);v.transact(h,true,zero); // queues NEW S, without draining OLD S
    v.check(v.exits.size()==2&&v.exits[0].address==MultiFixture::address(s)&&
        v.exits[1].address==MultiFixture::address(s)&&v.exits[0].data==x&&v.exits[1].data==y,
        "version fixture did not retain both versions of one address");
    auto expected=v.latest[MultiFixture::address(s)];auto oldReads=v.memoryReads;
    unsigned readId=v.nextId;v.offer(s,false,v.noise());
    v.wait([&]{return v.exitForwards>0;},"newest pending version not forwarded");
    v.drain();v.check(v.finished.at(readId).data==expected&&expected==y&&v.memoryReads==oldReads,
        "multiple pending exit versions returned stale image");
    return {f.checks+v.checks,f.accepted+v.accepted,stalledCompletions,f.exitForwards+v.exitForwards,
        std::max(f.maxExits,v.maxExits),fullCompletions,f.creditRetries+v.creditRetries};
}
struct TwoVictimEvidence {uint64_t checks,requests,retries;};
static TwoVictimEvidence twoVictimCreditTests(){
    MultiFixture f;f.holdWritebacks=true;Line zero{},x{};
    for(unsigned n=0;n<8;n++)put(x.data()+8*n,0xfedcba9876543210ULL,8);
    constexpr uint64_t h=131072,s=h+4096;
    f.check(f.transact(h,true,zero).mode==2,"two-victim fixture initial H");f.trainHint(h,3,6);
    f.transact(s+64,true,x);f.trainHint(s,1,3);
    f.check(f.transact(s,true,x).mode==4,"two-victim fixture independent HS");
    for(unsigned n=1;n<4;n++)f.transact(h+128*n,true,f.noise());
    for(unsigned n=0;n<6;n++)f.transact(h+64+128*n,true,f.noise());
    f.check(f.exits.size()==3,"two-victim fixture requires exactly one unreserved entry");
    auto reads=f.rs+f.rh,writes=f.wh+f.ws,transfers=f.exitTransfers;
    unsigned id=f.nextId;f.offer(h+512,true,f.noise());
    f.wait([&]{return f.creditWaiting(id);},"one free entry partially admitted a two-victim operation");
    unsigned need=0;for(unsigned n=0;n<8;n++){
        auto &raw=f.d.rootp->pact_cache_multi__DOT__descriptors[n];
        uint64_t value=uint64_t(raw[0])|(uint64_t(raw[1])<<32);
        if(((value>>58)&7)==7&&((value>>42)&65535)==id)need=value>>62;
    }
    f.check(need==2&&f.rs+f.rh==reads&&f.wh+f.ws==writes&&f.exitTransfers==transfers,
        "two-victim denial changed old owners or consumed a partial grant");
    f.check(f.transact(h,false,f.noise()).hit&&f.transact(s,false,f.noise()).hit,
        "denied two-victim replacement removed H / S before responsibility transfer");
    auto popped=f.writebacks;f.holdWritebacks=false;
    f.wait([&]{return f.writebacks>popped;},"one external WB did not free second credit");f.holdWritebacks=true;
    f.wait([&]{return f.finished.count(id)!=0;},"two-credit replan did not complete");
    f.check(f.exitTransfers==transfers+2&&f.exits.size()==4&&f.creditOwned==0,
        "complete two-victim reservation did not produce both exact images");
    f.drain();f.transact(h,false,f.noise());f.transact(s,false,f.noise());
    return {f.checks,f.accepted,f.creditRetries};
}
int main(int argc,char **argv) {
    Verilated::commandArgs(argc,argv);MultiFixture f;
    f.holdMemory=true;f.holdResponses=true;
    for(unsigned n=0;n<PACT_NORMAL_LIMIT;n++){f.offer(128*n,false,f.noise());f.wait([&]{return !f.offered;},"prefix admission timeout");}
    f.wait([&]{return f.memory.size()==PACT_NORMAL_LIMIT;},"blocking cache engine did not detach multiple misses");
    f.check(f.pending.size()==PACT_NORMAL_LIMIT&&f.completed==0,"prefix TBE lifetime / occupancy");
    // All memory transactions are still live; no seventh/ninth normal slot.
    f.d.req_valid=1;f.d.req_id=65000;f.d.req_addr=MultiFixture::address(65536);f.settle();f.check(!f.d.req_ready,"reserved / exhausted TBE admitted normal request");f.d.req_valid=0;
    f.drain();f.check(f.outOfOrder>0,"no out-of-order memory reply evidence");
    // No tile/ID reuse while the first response remains blocked. A DIFFERENT
    // write must actually finish in the cache engine before that response ACK.
    f.holdResponses=true;f.offer(65536,true,f.noise());f.wait([&]{return f.d.resp_valid;},"held response not produced");
    auto first=f.capture();auto before=f.internalDone;
    f.d.req_valid=1;f.d.req_id=65000;f.d.req_addr=MultiFixture::address(65536);f.settle();f.check(!f.d.req_ready,"same-address pending-response lock broken");
    f.d.req_addr=MultiFixture::address(65664);f.d.req_id=first.id;f.settle();f.check(!f.d.req_ready,"pending request ID reused");f.d.req_valid=0;
    f.offer(65664,true,f.noise());f.wait([&]{return !f.offered;},"independent request blocked by egress");
    f.wait([&]{return f.internalDone>before;},"egress stall prevented another actual cache operation");
    f.check(f.d.resp_valid&&MultiFixture::same(f.capture(),first),"other cache operation altered held response");f.drain();
    // Exercise soft-domain sharing and frozen-base correctness THROUGH the
    // RAM-backed top, not only through the older single-transaction engine.
    constexpr uint64_t base=131072;
    Line zero{};auto hard=f.transact(base,true,zero);f.check(hard.mode==2,"multi cold-H fixture");
    for(unsigned n=0;n<180;n++)f.tick();
    auto repeated=[](uint64_t value){Line x{};for(unsigned i=0;i<8;i++)put(x.data()+8*i,value,8);return x;};
    f.transact(base+4160,true,repeated(17));f.transact(base+4160,true,repeated(18));
    auto shared=f.transact(base+4096,true,repeated(0xfedcba9876543210ULL));
    f.check(shared.mode==4,"multi automatic H/S sharing fixture");
    f.transact(base,false,f.noise());f.transact(base+4096,false,f.noise());
    auto exits=f.dirtyWb;f.transact(base,true,zero);f.check(f.dirtyWb>exits,"multi strict exit lost dirty S");
    auto refetched=f.transact(base+4096,false,f.noise());f.check(refetched.miss,"multi exited S did not refetch");
    f.trainHint(base,3,6);
    f.check(f.transact(base,true,zero,UINT64_MAX,false).mode==2,"multi stable H restore for Delta");
    Line sparse{};for(unsigned i=0;i<24;i++)sparse[i]=uint8_t(31*i+11);
    auto writes=f.wh;auto delta=f.transact(base,true,sparse);
    f.check(delta.delta&&delta.mode==1&&f.wh==writes,"multi frozen-H delta did not avoid H program");
    f.transact(base,false,f.noise());auto partial=f.noise();partial[24]=91;
    auto overflow=f.transact(base,true,partial,uint64_t(1)<<24);
    f.check(!overflow.delta&&overflow.mode==1&&f.wh==writes+1,"multi 25-byte delta overflow");f.transact(base,false,f.noise());
    // Exercise PA bit47 through the NEW admission directory / TBE metadata,
    // not merely through the nested single-engine directory.
    uint64_t high=uint64_t(1)<<(47-PACT_MULTI_BANK_BITS);
    f.transact(high,true,f.noise());f.transact(high,false,f.noise());f.transact(0,false,f.noise());
    // Full-line and sparse-mask updates, fills and evictions with 6/8 live
    // requests. The maps never feed hit data or victim data into the DUT.
    unsigned produced=0;
    while(produced<2000||!f.pending.empty()||f.offered||!f.exits.empty()) {
        if(produced<2000&&!f.offered) {
            uint64_t a=(f.rng()%64)*128;bool write=produced%3!=2;Line input=f.noise();
            if(produced%7==0)input.fill(0);else if(produced%5==0)input.fill(uint8_t(f.rng()));
            uint64_t mask=UINT64_MAX;if(write&&produced%4==0)mask=(uint64_t(1)<<0)|(uint64_t(1)<<31)|(uint64_t(1)<<63);
            bool error=write&&produced%137==0;if(error)mask=0;
            f.offer(a,write,input,mask,error);++produced;
        }
        f.tick();f.check(f.cycles<1000000,"random concurrent workload stalled");
    }
    f.check(f.maxLive==PACT_NORMAL_LIMIT&&f.maxMemory>=PACT_NORMAL_LIMIT,"missing saturation / detached memory coverage");
    f.check(f.accepted==f.completed&&f.dirtyWb>100&&f.memoryReads>100&&f.wh>0&&f.ws>0&&f.rh>0&&f.rs>0,"missing execution / responsibility coverage");
    auto faults=multiFaults();auto exitChecks=exitConcurrencyTests();auto twoVictims=twoVictimCreditTests();
    std::cout<<"{\"status\":\"passed\",\"bank_bits\":"<<PACT_MULTI_BANK_BITS<<",\"bank_id\":"<<PACT_MULTI_BANK_ID
        <<",\"normal_limit\":"<<PACT_NORMAL_LIMIT<<",\"requests\":"<<f.accepted
        <<",\"checks\":"<<f.checks<<",\"cycles\":"<<f.cycles<<",\"peak_live\":"<<f.maxLive
        <<",\"peak_memory\":"<<f.maxMemory<<",\"out_of_order_replies\":"<<f.outOfOrder
        <<",\"dirty_writebacks\":"<<f.dirtyWb<<",\"memory_reads\":"<<f.memoryReads
        <<",\"R_S\":"<<f.rs<<",\"R_H\":"<<f.rh<<",\"W_H\":"<<f.wh<<",\"W_S\":"<<f.ws
        <<",\"exit_transfers\":"<<f.exitTransfers<<",\"exit_forwards\":"<<f.exitForwards
        <<",\"peak_exits\":"<<f.maxExits<<",\"exit_concurrency_checks\":"<<exitChecks.checks
        <<",\"exit_directed_requests\":"<<exitChecks.requests
        <<",\"cache_completions_while_wb_stalled\":"<<exitChecks.stalledCompletions
        <<",\"directed_exit_forwards\":"<<exitChecks.forwards<<",\"directed_peak_exits\":"<<exitChecks.maxEntries
        <<",\"full_exit_queue_completions\":"<<exitChecks.fullCompletions<<",\"directed_credit_retries\":"<<exitChecks.retries
        <<",\"two_victim_credit_checks\":"<<twoVictims.checks<<",\"two_victim_requests\":"<<twoVictims.requests
        <<",\"two_victim_credit_retries\":"<<twoVictims.retries
        <<",\"history_commits\":"<<f.historyCommits<<",\"semantic_history_updates\":"<<f.historyUpdates
        <<",\"history_read_fills\":"<<f.historyReadFills
        <<",\"fault_checks\":"<<faults.checks<<",\"single_faults\":"<<faults.singles<<",\"fatal_closure_checks\":"<<faults.fatals<<"}\n";
}

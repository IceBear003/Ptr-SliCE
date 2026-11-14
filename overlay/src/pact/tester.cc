#include "pact/tester.hh"
#include "base/logging.hh"
#include "sim/sim_exit.hh"
#include "sim/serialize.hh"
#include "../../../core/state.hh"
#include <algorithm>
#include <sstream>
#include <fstream>
#include <iterator>
namespace gem5 {
// Match CPU request construction: setVirt/setPaddr on a fresh Request does
// not populate byte enables. In gem5 this means every byte is enabled.
static RequestPtr implicitByteEnableRequest(Addr address, unsigned size,
                                          RequestorID requestor) {
    auto request=std::make_shared<Request>();
    request->setVirt(address,size,0,requestor,0);
    request->setPaddr(address);
    panic_if(!request->getByteEnable().empty()||request->isMasked(),
             "CPU-shaped probe request must have implicit byte enables");
    return request;
}
PactTester::PactTester(const PactTesterParams &p):ClockedObject(p),
 port(name()+".port",*this),rid(p.system->getRequestorId(this)),total(p.write_probe?46:p.operations),stride(p.address_stride),base(p.base_addr),directed(p.directed),writeProbe(p.write_probe),
 checkpointFixture(p.checkpoint_fixture),checkpointAt(p.checkpoint_at),random(p.seed),event([this]{issue();},name()+".issue"){traceFile=p.trace_file;loadTrace();}
void PactTester::loadTrace(){
    if(traceFile.empty())return;
    fatal_if(writeProbe||directed||checkpointFixture,"CSV trace requires ordinary non-directed oracle");
    std::ifstream input(traceFile,std::ios::binary);
    fatal_if(!input,"Cannot open oracle CSV trace");
    std::string content((std::istreambuf_iterator<char>(input)),std::istreambuf_iterator<char>());
    traceIdentity=pact::stateHash(reinterpret_cast<const uint8_t*>(content.data()),content.size());
    std::istringstream document(content);std::string line;
    fatal_if(!std::getline(document,line),"Empty trace");
    if(!line.empty()&&line.back()=='\r')line.pop_back();
    const bool timed=line=="address,op,mask,hex,gap_cycles";
    fatal_if(line!="address,op,mask,hex"&&!timed,"Unknown trace format");
    while(std::getline(document,line)){
        if(!line.empty()&&line.back()=='\r')line.pop_back();
        if(line.empty())continue;
        std::istringstream fields(line);std::string a,op,mask,hex,extra,gap;
        fatal_if(!std::getline(fields,a,',')||!std::getline(fields,op,',')||
            !std::getline(fields,mask,',')||!std::getline(fields,hex,','),"Malformed CSV request");
        TraceRequest r{};r.address=std::stoull(a,nullptr,0);r.mask=std::stoull(mask,nullptr,0);
        if(timed){
            fatal_if(!std::getline(fields,gap,','),"Missing trace issue gap");
            size_t parsed=0;auto cycles=std::stoull(gap,&parsed,10);
            fatal_if(parsed!=gap.size()||cycles==0||cycles>1000000,"Invalid trace issue gap");
            r.gap=unsigned(cycles);
        }
        fatal_if(std::getline(fields,extra,','),"Extra CSV request column");
        fatal_if((r.address&63)||r.address>=(uint64_t(1)<<48)||r.mask==0||
            (op!="R"&&op!="W")||hex.size()!=128,"Invalid CSV request");
        r.write=op=="W";
        for(unsigned i=0;i<64;i++){
            auto nibble=[](char c)->unsigned{
                if(c>='0'&&c<='9')return c-'0';
                if(c>='a'&&c<='f')return c-'a'+10;
                if(c>='A'&&c<='F')return c-'A'+10;
                throw std::runtime_error("invalid trace hex byte");
            };
            r.data[i]=(nibble(hex[2*i])<<4)|nibble(hex[2*i+1]);
        }
        traceRequests.push_back(r);
    }
    fatal_if(traceRequests.size()!=total,"Trace length differs from oracle operation count");
}
void PactTester::issueTrace(){
    const auto &r=traceRequests.at(count);Addr address=base+r.address;
    auto req=std::make_shared<Request>(address,64,0,rid);
    pending=new Packet(req,r.write?MemCmd::WriteReq:MemCmd::ReadReq);pending->allocate();
    expectError=false;current=expected[address];
    if(r.write){
        std::copy(r.data.begin(),r.data.end(),pending->getPtr<uint8_t>());
        for(unsigned i=0;i<64;i++)if((r.mask>>i)&1)expected[address][i]=r.data[i];
        if(r.mask!=~uint64_t(0)){
            std::vector<bool> enabled(64);
            for(unsigned i=0;i<64;i++)enabled[i]=(r.mask>>i)&1;
            req->setByteEnable(enabled);
        }
    }
    send();
}
Port &PactTester::getPort(const std::string &n,PortID id) {
    if(n=="port")return port;
    return ClockedObject::getPort(n,id);
}
void PactTester::startup(){
    if(restored&&started)return; // drainResume uses the saved next issue edge.
    if(writeProbe)for(unsigned line=0;line<6;line++) {
        Addr a=base+4096*line;auto &seed=expected[a];
        for(unsigned i=0;i<64;i++)seed[i]=uint8_t(11+37*i+29*line);
        auto req=std::make_shared<Request>(a,64,0,rid);Packet packet(req,MemCmd::WriteReq);
        packet.dataStatic(seed.data());port.sendFunctional(&packet);
        panic_if(packet.isError(),"Write-probe functional memory seed failed");
    }
    started=true;resumeTick=clockEdge(Cycles(traceRequests.empty()?1:traceRequests.front().gap));schedule(event,resumeTick);
}
void PactTester::issue() {
    if(!traceRequests.empty()){issueTrace();return;}
    if(writeProbe){issueWriteProbe();return;}
    Addr a=base+(random()%2048)*64*stride;
    bool write=count%3!=2;
    unsigned offset=count%11==0?unsigned(random()%56):0;
    unsigned size=offset?8:64;
    if(directed&&count<10) {
        static const Addr addresses[]={0,512,1024,4096,4096,6144,0,0,0,0};
        a=base+addresses[count];write=count!=9;offset=0;size=64;
    }
    if(checkpointFixture&&(count==10||count==11)){a=base+256;write=true;offset=0;size=64;}
    auto req=std::make_shared<Request>(a+offset,size,0,rid);
    pending=new Packet(req,write?MemCmd::WriteReq:MemCmd::ReadReq);pending->allocate();
    current=expected[a];
    if(write) {
        if(checkpointFixture&&(count==10||count==11)){
            current.fill(0);if(count==11)for(unsigned j=0;j<24;j++)current[j]=uint8_t(31*j+11);
        }else if(directed&&count<8) {
            current.fill(0);
            if(count==7)for(unsigned j=0;j<24;j++)current[j]=uint8_t(31*j+11);
        }
        else if(directed&&count==8)for(auto &b:current)b=random();
        else if(count%7==0)current.fill(0);
        else if(count%5==0)for(auto &b:current)b=random();
        else if(count%2==0)current[random()%64]^=uint8_t(random()|1);
        else {uint8_t value=random();current.fill(value);}
        std::copy_n(current.begin()+offset,size,pending->getPtr<uint8_t>());
        std::copy_n(current.begin()+offset,size,expected[a].begin()+offset);
    }
    send();
}
void PactTester::issueWriteProbe() {
    if(count==20)functionalProbe(); // Previous timing transaction has retired.
    static const unsigned lines[]={0,0,1,1,1,1,2,2,3,3,3,3,3,3,4,4,5,5,0,0};
    unsigned line=count<20?lines[count]:count<40?16+count-20:count-40;
    Addr a=base+4096*line;bool write=count<20?count%2==0:count<40;
    unsigned offset=count==6?13:count==8?5:0,size=count==6?17:count==8?9:64;
    uint64_t mask=size==64?~uint64_t(0):(uint64_t(1)<<size)-1;
    if(count==2)mask=(uint64_t(15)<<16)|(uint64_t(1)<<63);
    if(count==4)mask=0xaaaaaaaaaaaaaaaaULL;
    if(count==6)mask=0x10005;
    if(count==18)mask=(uint64_t(1)<<0)|(uint64_t(1)<<31)|(uint64_t(1)<<63);
    expectError=count==12||count==14;if(expectError)mask=0;
    const bool implicitEnable=count==0||count==1||count==8||count==9;
    auto req=implicitEnable?implicitByteEnableRequest(a+offset,size,rid):
        std::make_shared<Request>(a+offset,size,0,rid);
    std::vector<bool> enable(size,true);
    if(write)for(unsigned i=0;i<size;i++)enable[i]=(mask&(uint64_t(1)<<i))!=0;
    pending=new Packet(req,write?MemCmd::WriteReq:MemCmd::ReadReq);pending->allocate();
    for(unsigned i=0;i<size;i++) {
        // Unwritten bytes are deliberately poisoned, not copied from truth.
        uint8_t value=uint8_t(7+53*i+17*count);pending->getPtr<uint8_t>()[i]=value;
        if(write&&enable[i]&&!expectError)expected[a][offset+i]=value;
    }
    // gem5 intentionally forbids mutable getPtr() on an already masked write.
    // Fill payload first, then attach the mask before transferring ownership.
    if(!implicitEnable)req->setByteEnable(enable);
    send();
}
void PactTester::functionalProbe() {
    Addr a=base+4096;auto req=std::make_shared<Request>(a+7,11,0,rid);
    std::vector<bool> enable(11,false);enable[0]=enable[4]=enable[10]=true;req->setByteEnable(enable);
    Data poisoned{};poisoned.fill(0xfe);Packet update(req,MemCmd::WriteReq);update.dataStatic(poisoned.data());
    port.sendFunctional(&update);panic_if(update.isError(),"Masked functional hit failed");
    for(unsigned i=0;i<11;i++)if(enable[i])expected[a][7+i]=poisoned[i];
    req=std::make_shared<Request>(a,64,0,rid);req->setByteEnable(std::vector<bool>(64,false));
    Packet invalid(req,MemCmd::WriteReq);invalid.dataStatic(poisoned.data());port.sendFunctional(&invalid);
    panic_if(!invalid.isError(),"Zero-enable functional write was accepted");
    req=implicitByteEnableRequest(a+21,3,rid);
    Packet implicitUpdate(req,MemCmd::WriteReq);implicitUpdate.dataStatic(poisoned.data());
    port.sendFunctional(&implicitUpdate);
    panic_if(implicitUpdate.isError(),"Implicit-enable functional hit failed");
    for(unsigned i=0;i<3;i++)expected[a][21+i]=poisoned[i];
    req=implicitByteEnableRequest(a,64,rid);Packet readback(req,MemCmd::ReadReq);readback.allocate();
    port.sendFunctional(&readback);
    for(unsigned i=0;i<64;i++)panic_if(readback.getConstPtr<uint8_t>()[i]!=expected[a][i],
        "Functional byte-enable oracle mismatch byte %u",i);
}
void PactTester::send() {panic_if(!pending,"unexpected tester retry");if(port.sendTimingReq(pending)){pending=nullptr;inFlight=true;}}
void PactTester::received(PacketPtr p) {
    panic_if(!inFlight,"Oracle response without an accepted request");inFlight=false;
    panic_if(p->isError()!=expectError,"Unexpected Pact oracle error at operation %u",count);
    if(!expectError&&p->isRead()) {
        auto a=p->getAddr()&~Addr(63);auto &want=expected[a];unsigned offset=p->getAddr()&63;
        for(unsigned i=0;i<p->getSize();i++)panic_if(p->getConstPtr<uint8_t>()[i]!=want[offset+i],
            "Pact oracle mismatch operation %u address %#llx byte %u",count,(unsigned long long)p->getAddr(),i);
    }
    delete p;
    if(++count==total){
        if(drainState()==DrainState::Draining)signalDrainDone();
        else exitSimLoop(writeProbe?"PactTester write-probe passed":"PactTester oracle passed");return;
    }
    unsigned delay=traceRequests.empty()?(directed&&count<=3?2100:1):traceRequests.at(count).gap;
    resumeTick=clockEdge(Cycles(delay));
    if(drainState()==DrainState::Draining){signalDrainDone();return;}
    if(checkpointAt&&count==checkpointAt&&!barrierSeen){barrierSeen=true;exitSimLoop("PactTester checkpoint barrier");return;}
    schedule(event,resumeTick);
}
DrainState PactTester::drain(){
    if(event.scheduled()){resumeTick=event.when();deschedule(event);}
    return pending||inFlight?DrainState::Draining:DrainState::Drained;
}
void PactTester::drainResume(){
    if(count<total&&!pending&&!inFlight&&!event.scheduled())schedule(event,std::max(resumeTick,clockEdge(Cycles(0))));
}
void PactTester::serialize(CheckpointOut&cp) const {
    panic_if(pending||inFlight||event.scheduled(),"Oracle checkpoint before drain");ClockedObject::serialize(cp);
    pact::StateWriter w(2);w.u64(total);w.u64(stride);w.u64(base);w.boolean(directed);w.boolean(writeProbe);w.boolean(checkpointFixture);
    w.u64(checkpointAt);w.u64(count);w.boolean(started);w.boolean(barrierSeen);w.boolean(expectError);w.u64(resumeTick);
    w.u64(expected.size());for(const auto&[address,data]:expected){w.u64(address);w.raw(data);}w.raw(current);
    std::ostringstream stream;stream<<random;w.text(stream.str());
    if(!traceFile.empty())w.u64(traceIdentity);
    paramOut(cp,"oracle_state",pact::stateHex(w.finish()));
}
void PactTester::unserialize(CheckpointIn&cp){
    ClockedObject::unserialize(cp);std::string hex;paramIn(cp,"oracle_state",hex);
    auto blob=pact::stateUnhex(hex);pact::StateReader r(blob,2);
    if(r.u64()!=total||r.u64()!=stride||r.u64()!=base||r.boolean()!=directed||r.boolean()!=writeProbe||r.boolean()!=checkpointFixture||r.u64()!=checkpointAt)
        throw std::runtime_error("oracle checkpoint config mismatch");
    count=r.integer(total);started=r.boolean();barrierSeen=r.boolean();expectError=r.boolean();resumeTick=r.u64();
    auto entries=r.integer(1000000);expected.clear();for(unsigned i=0;i<entries;i++){
        Addr address=r.u64();Data data{};r.raw(data);
        if((address&63)||!expected.emplace(address,data).second)throw std::runtime_error("invalid oracle checkpoint address");
    }
    r.raw(current);auto rng=r.text(16384);
    if(!traceFile.empty()&&r.u64()!=traceIdentity)throw std::runtime_error("checkpoint trace identity differs");
    r.end();std::istringstream stream(rng);stream>>random;
    if(!stream)throw std::runtime_error("invalid oracle checkpoint RNG");restored=true;
}
void PactTester::loadState(CheckpointIn&cp){
    fatal_if(!cp.sectionExists(name()),"Missing oracle checkpoint section: %s",name());SimObject::loadState(cp);
}
unsigned PactTester::verifyCheckpointData(){
    panic_if(pending||inFlight,"Checkpoint verification before oracle drain");
    for(const auto&[address,data]:expected){
        auto req=std::make_shared<Request>(address,64,0,rid);Packet packet(req,MemCmd::ReadReq);packet.allocate();port.sendFunctional(&packet);
        panic_if(packet.isError(),"Checkpoint oracle functional read error");
        for(unsigned i=0;i<64;i++)panic_if(packet.getConstPtr<uint8_t>()[i]!=data[i],
            "Checkpoint newest-data mismatch at %#llx byte %u",(unsigned long long)address,i);
    }
    return expected.size();
}
}

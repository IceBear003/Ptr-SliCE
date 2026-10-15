#include "pact/atomic_tester.hh"
#include "base/amo.hh"
#include "base/logging.hh"
#include "sim/sim_exit.hh"
#include <algorithm>
#include <cstring>
#include <iostream>

namespace gem5 {
// The invoked operation uses byte arithmetic; the oracle below independently
// uses scalar memcpy. Count real calls to expose non-idempotent replay bugs.
class ProbeByteAmo : public AtomicOpFunctor {
    unsigned bytes;uint64_t operand;bool exclusiveOr;unsigned *calls;
  public:
    ProbeByteAmo(unsigned n,uint64_t a,bool x,unsigned *c):
        bytes(n),operand(a),exclusiveOr(x),calls(c){}
    AtomicOpFunctor *clone() override {return new ProbeByteAmo(*this);}
    void operator()(uint8_t *data) override {
        ++*calls;uint64_t value=0;
        for(unsigned i=0;i<bytes;i++)value|=uint64_t(data[i])<<(8*i);
        value=exclusiveOr?value^operand:value+operand;
        for(unsigned i=0;i<bytes;i++)data[i]=uint8_t(value>>(8*i));
    }
};
class BurstScalarAmo : public AtomicOpFunctor {
    uint64_t amount;unsigned *calls;
  public:
    BurstScalarAmo(uint64_t a,unsigned *c):amount(a),calls(c){}
    AtomicOpFunctor *clone() override {return new BurstScalarAmo(*this);}
    void operator()(uint8_t *data) override {
        ++*calls;uint64_t value;std::memcpy(&value,data,8);value+=amount;std::memcpy(data,&value,8);
    }
};
PactAtomicTester::PactAtomicTester(const PactAtomicTesterParams &p):
    ClockedObject(p),burstMemory(name()+".memory",*this),requestor(p.system->getRequestorId(this)),
    singlePort(p.single_port||p.burst_probe||p.pipeline_probe),burstProbe(p.burst_probe||p.pipeline_probe),pipelineProbe(p.pipeline_probe),
    issueEvent([this]{issue();},name()+".issue"),
    burstReturnEvent([this]{burstDeliver();},name()+".burstReturn") {
    for(unsigned i=0;i<2;i++) {
        ports[i]=std::make_unique<TestPort>(name()+".port"+std::to_string(i),*this,i);
        retryEvents[i]=std::make_unique<EventFunctionWrapper>([this,i]{
            retrying[i]=true;ports[singlePort?0:i]->sendRetryResp();
        },name()+".responseRetry"+std::to_string(i));
    }
    if(!burstProbe)buildProgram();
}
Port &PactAtomicTester::getPort(const std::string &n,PortID id) {
    if(n=="port0")return *ports[0];
    if(n=="port1")return *ports[1];
    if(n=="memory")return burstMemory;
    return ClockedObject::getPort(n,id);
}
void PactAtomicTester::check(bool ok,const char *message) {
    ++checks;panic_if(!ok,"Atomic oracle at operation %u: %s",completed,message);
}
void PactAtomicTester::buildProgram() {
    std::mt19937_64 rng(20261014);
    auto append=[&](Kind kind,Addr address,unsigned size,bool match=true,bool implicit=false){
        Operation op{kind,address,size};for(auto &b:op.value)b=uint8_t(rng());
        op.operand=rng();op.match=match;op.implicit=implicit;program.push_back(op);
        if(kind!=Kind::Read)program.push_back({Kind::Read,address&~Addr(63),64});
    };
    // A 64B swap miss must read the old line, not take full-overwrite bypass.
    append(Kind::Swap,0,64,true,true);
    for(unsigned size:{1u,2u,4u,8u,16u})append(Kind::Swap,64+3,size,true,size==8);
    append(Kind::Cas,6*64+8,8,false);
    append(Kind::Write,128,64);append(Kind::Write,192,64);
    append(Kind::Read,6*64,64); // The failed-CAS fill must evict as clean.
    append(Kind::Cas,7*64+8,8,false); // Clean miss, failed comparison.
    append(Kind::Cas,7*64+8,8,true,true);
    append(Kind::Cas,7*64+8,8,false,true); // Hit, no program/commit/feedback.
    append(Kind::Cas,7*64+20,4,true);
    append(Kind::Cas,7*64+20,4,false);
    append(Kind::Add,3*64+5,8,true,true);
    append(Kind::Xor,3*64+31,4);
    Operation maximum{Kind::Write,2*64,64};maximum.value.fill(255);program.push_back(maximum);
    program.push_back({Kind::Read,2*64,64});
    program.push_back({Kind::NoReturnAdd,2*64+3,4,{},1,true,true});
    program.push_back({Kind::Read,2*64,64});
    program.push_back({Kind::Add,2*64+16,8,{},1});
    program.push_back({Kind::Read,2*64,64}); // Explicit 32/64-bit overflow to zero.
    program.push_back({Kind::Read,5*64,8,{},1,true,true,true});
    program.push_back({Kind::Write,5*64,64});
    program.push_back({Kind::Read,5*64,64}); // Permission hint is not a lock.
    for(Kind kind:{Kind::LL,Kind::SC,Kind::LockedRead,Kind::LockedWrite,
                   Kind::BadFunctorRead,Kind::NoFunctor,Kind::MaskedSwap,Kind::BadCasSize})
        append(kind,3*64+8,kind==Kind::BadCasSize?3:8);
    // Exercise many genuine dirty evictions and read-modify-refetch paths.
    for(unsigned i=0;i<200;i++) {
        Kind kind=Kind(unsigned(Kind::Swap)+rng()%4);unsigned size=rng()%2?4:8;
        Addr address=(rng()%8)*64+rng()%(65-size);
        append(kind,address,size,i%3!=0,i%2==0);
    }
    Operation clear{Kind::Write,counterAddress,64};program.push_back(clear);
    program.push_back({Kind::Read,counterAddress,64});
}
void PactAtomicTester::startup() {
    if(burstProbe){burstStartup();return;}
    for(unsigned line=0;line<9;line++) {
        Addr address=64*line;auto &image=expected[address];
        if(address!=counterAddress)for(unsigned i=0;i<64;i++)image[i]=uint8_t(11+37*i+29*line);
        auto req=std::make_shared<Request>(address,64,0,requestor);
        Packet seed(req,MemCmd::WriteReq);seed.dataStatic(image.data());ports[0]->sendFunctional(&seed);
        check(!seed.isError(),"initial functional memory seed");
    }
    next();
}
void PactAtomicTester::next() {
    if(!issueEvent.scheduled())schedule(issueEvent,clockEdge(Cycles(1)));
}
void PactAtomicTester::queue(unsigned port,const Operation &op) {
    check(!pending[port]&&!inFlight[port],"request slot reused");
    auto &image=expected[op.address&~Addr(63)];unsigned offset=op.address&63;
    std::copy_n(image.begin()+offset,op.size,wanted[port].begin());sizes[port]=op.size;
    Request::Flags flags=0;MemCmd command=MemCmd::SwapReq;error[port]=false;
    switch(op.kind) {
      case Kind::Read:command=MemCmd::ReadReq;break;
      case Kind::Write:command=MemCmd::WriteReq;break;
      case Kind::Swap:case Kind::MaskedSwap:flags=Request::MEM_SWAP;break;
      case Kind::Cas:case Kind::BadCasSize:flags=Request::MEM_SWAP_COND;break;
      case Kind::Add:case Kind::Xor:case Kind::NoFunctor:flags=Request::ATOMIC_RETURN_OP;break;
      case Kind::NoReturnAdd:flags=Request::ATOMIC_NO_RETURN_OP;break;
      case Kind::LL:flags=Request::LLSC;command=MemCmd::LoadLockedReq;break;
      case Kind::SC:flags=Request::LLSC;command=MemCmd::StoreCondReq;break;
      case Kind::LockedRead:flags=Request::LOCKED_RMW;command=MemCmd::LockedRMWReadReq;break;
      case Kind::LockedWrite:flags=Request::LOCKED_RMW;command=MemCmd::LockedRMWWriteReq;break;
      case Kind::BadFunctorRead:flags=Request::ATOMIC_RETURN_OP;command=MemCmd::ReadReq;break;
    }
    if(op.permissionOnly)flags.set(Request::READ_MODIFY_WRITE);
    RequestPtr req;
    if(op.implicit){req=std::make_shared<Request>();req->setVirt(op.address,op.size,flags,requestor,0);req->setPaddr(op.address);}
    else req=std::make_shared<Request>(op.address,op.size,flags,requestor);
    req->setContext(port);
    if(op.kind==Kind::Add||op.kind==Kind::NoReturnAdd||op.kind==Kind::Xor||op.kind==Kind::BadFunctorRead)
        req->setAtomicOpFunctor(std::make_unique<ProbeByteAmo>(op.size,op.operand,op.kind==Kind::Xor,&functorCalls));
    if(op.kind==Kind::Cas||op.kind==Kind::BadCasSize) {
        uint64_t old=0;std::memcpy(&old,image.data()+offset,op.size);
        req->setExtraData(op.match?old:old^1);
    }
    auto packet=new Packet(req,command);packet->allocate();
    std::copy_n(op.value.begin(),op.size,packet->getPtr<uint8_t>());
    if(op.kind==Kind::MaskedSwap){std::vector<bool> mask(op.size,true);mask[0]=false;req->setByteEnable(mask);}
    error[port]=unsigned(op.kind)>=unsigned(Kind::LL);
    if(error[port])++rejections;
    if(command==MemCmd::SwapReq)++rmwAttempts;
    responseCommand[port]=command==MemCmd::ReadReq?MemCmd::ReadResp:
        command==MemCmd::WriteReq?MemCmd::WriteResp:MemCmd::SwapResp;
    if(phase!=Phase::Contended&&!error[port]) {
        if(op.kind==Kind::Write||op.kind==Kind::Swap||(op.kind==Kind::Cas&&op.match)) {
            std::copy_n(op.value.begin(),op.size,image.begin()+offset);
            if(op.kind!=Kind::Write)++rmwUpdates;
        }else if(op.kind==Kind::Add||op.kind==Kind::NoReturnAdd||op.kind==Kind::Xor) {
            uint64_t scalar=0;std::memcpy(&scalar,image.data()+offset,op.size);
            scalar=op.kind==Kind::Xor?scalar^op.operand:scalar+op.operand;
            std::memcpy(image.data()+offset,&scalar,op.size);++rmwUpdates;++expectedFunctors;
        }else if(op.kind==Kind::Cas)++casFailures;
    }else if(phase==Phase::Contended){++rmwUpdates;++expectedFunctors;}
    pending[port]=packet;send(port);
}
void PactAtomicTester::send(unsigned port) {
    check(pending[port]!=nullptr,"retry without a pending request");
    unsigned physical=singlePort?0:port;
    check(!portBlocked[physical],"request sent before physical-port retry");
    auto packet=pending[port];pending[port]=nullptr;inFlight[port]=true;
    // Direct error responses may be synchronous: the response callback can
    // retire/delete the packet before sendTimingReq returns. Do not touch it
    // again after successful ownership transfer.
    if(!ports[physical]->sendTimingReq(packet)) {
        check(inFlight[port],"rejected request unexpectedly produced a response");
        pending[port]=packet;inFlight[port]=false;portBlocked[physical]=true;
    }
}
void PactAtomicTester::requestRetry(unsigned physicalPort) {
    if(burstProbe) {
        check(physicalPort==0&&burstRequestBlocked&&burstPending,"invalid burst request retry");
        burstRequestBlocked=false;burstSend();return;
    }
    check(portBlocked[physicalPort],"unexpected request retry notification");
    portBlocked[physicalPort]=false;
    unsigned candidate=2;
    for(unsigned i=0;i<2;i++)if(pending[i]&&(singlePort?0:i)==physicalPort){candidate=i;break;}
    check(candidate<2,"request retry has no pending logical stream");send(candidate);
}
void PactAtomicTester::issue() {
    if(burstProbe){burstIssue();return;}
    if(phase==Phase::Serial)queue(0,program.at(position));
    else if(phase==Phase::Contended) {
        for(unsigned i=0;i<2;i++)if(done[i]<perPort&&!pending[i]&&!inFlight[i]&&!portBlocked[singlePort?0:i])
            queue(i,{Kind::Add,counterAddress,8,{},1,true,i==1});
    }else if(phase==Phase::FinalRead)queue(0,{Kind::Read,counterAddress,64});
}
bool PactAtomicTester::received(unsigned port,PacketPtr packet) {
    if(burstProbe)return burstReceived(packet);
    check(port<2,"invalid logical stream identity");
    check(inFlight[port],"response without accepted request");
    check(packet->isError()==error[port],"unexpected response error");
    if(!error[port])check(packet->cmd==responseCommand[port],"incorrect response opcode");
    if(holding[port]) {
        check(retrying[port],"response retried before caller was ready");
        check(packet->cmd==heldCommand[port]&&packet->isError()==heldError[port],"blocked response status changed");
        check(std::equal(held[port].begin(),held[port].begin()+sizes[port],packet->getConstPtr<uint8_t>()),
              "blocked old-value response changed");
        holding[port]=retrying[port]=false;
    }else if(completed%5==0) {
        std::copy_n(packet->getConstPtr<uint8_t>(),sizes[port],held[port].begin());
        heldCommand[port]=packet->cmd;heldError[port]=packet->isError();holding[port]=true;++responseHolds;
        schedule(*retryEvents[port],clockEdge(Cycles(17)));return false;
    }
    if(phase==Phase::Contended) {
        uint64_t old=0;std::memcpy(&old,packet->getConstPtr<uint8_t>(),8);
        check(old==done[0]+done[1],"contended fetch-add returned duplicate, skipped or new value");
        ++done[port];uint64_t latest=done[0]+done[1];std::memcpy(expected[counterAddress].data(),&latest,8);
    }else if(!error[port]&&packet->isRead())
        check(std::equal(wanted[port].begin(),wanted[port].begin()+sizes[port],packet->getConstPtr<uint8_t>()),
              "old-value / full-line byte oracle mismatch");
    delete packet;inFlight[port]=false;++completed;
    if(phase==Phase::Serial&&++position==program.size())phase=Phase::Contended;
    else if(phase==Phase::Contended&&done[0]==perPort&&done[1]==perPort)phase=Phase::FinalRead;
    else if(phase==Phase::FinalRead){phase=Phase::Done;finish();return true;}
    next();return true;
}
void PactAtomicTester::finish() {
    check(functorCalls==expectedFunctors,"AMO functor not called exactly once per valid operation");
    check(!pending[0]&&!pending[1]&&!inFlight[0]&&!inFlight[1],"unfinished request at exit");
    std::cout<<"PACT_ATOMIC_RESULT {\"status\":\"passed\",\"operations\":"<<completed
        <<",\"rmw_attempts\":"<<rmwAttempts<<",\"rmw_updates\":"<<rmwUpdates
        <<",\"cas_failures\":"<<casFailures<<",\"rejected\":"<<rejections
        <<",\"amo_calls\":"<<functorCalls<<",\"contended_amos\":"<<done[0]+done[1]
        <<",\"response_holds\":"<<responseHolds<<",\"checks\":"<<checks<<"}"<<std::endl;
    exitSimLoop("PactAtomicTester passed");
}
Tick PactAtomicTester::BurstMemoryPort::recvAtomic(PacketPtr) {
    panic("Burst memory is a test-only timing / functional endpoint");
}
void PactAtomicTester::BurstMemoryPort::recvRespRetry() {
    panic("Pact cache must absorb the finite burst into existing TBE images");
}
void PactAtomicTester::burstStartup() {
    for(unsigned i=0;i<8;i++) {
        // banks=2: six bank0 lines in different sets, two bank1 lines.
        Addr address=i<6?128*i:64+128*(i-6);burstAddresses[i]=address;
        auto &old=burstOld[i];for(unsigned j=0;j<64;j++)old[j]=uint8_t(11+37*j+29*i);
        if(pipelineProbe&&i%2==0)old.fill(uint8_t(13+i));
        if(!pipelineProbe&&i==0)std::fill_n(old.begin()+8,8,255);
        burstNew[i]=old;
        // Independent byte-wise addition, including carry/wrap and neighbors.
        if(!pipelineProbe) {
            unsigned carry=17+i;
            for(unsigned j=8;j<16;j++){unsigned value=burstNew[i][j]+carry;burstNew[i][j]=uint8_t(value);carry=value>>8;}
        }
        auto request=std::make_shared<Request>(address,64,0,requestor);
        Packet seed(request,MemCmd::WriteReq);seed.dataStatic(old.data());ports[0]->sendFunctional(&seed);
        check(!seed.isError(),"burst initial memory seed");
    }
    next();
}
void PactAtomicTester::burstIssue() {
    if(burstRequestBlocked||burstPending||burstSent==8)return;
    unsigned id=burstSent+(burstReadback?8:0);Addr address=burstAddresses[burstSent];
    const bool read=burstReadback||pipelineProbe;
    auto request=std::make_shared<Request>(address+(read?0:8),read?64:8,
        read?Request::Flags(0):Request::Flags(Request::ATOMIC_RETURN_OP),requestor);
    request->setContext(id);
    if(!read)request->setAtomicOpFunctor(std::make_unique<BurstScalarAmo>(17+burstSent,&burstCalls[burstSent]));
    burstPending=new Packet(request,read?MemCmd::ReadReq:MemCmd::SwapReq);burstPending->allocate();
    std::fill_n(burstPending->getPtr<uint8_t>(),burstPending->getSize(),0xfe);burstSend();
}
void PactAtomicTester::burstSend() {
    check(burstPending&&!burstRequestBlocked,"burst send without port credit");
    auto packet=burstPending;unsigned id=packet->req->contextId();
    burstPending=nullptr;burstInFlight[id]=true;
    if(!ports[0]->sendTimingReq(packet)) {
        check(burstInFlight[id],"rejected burst request responded synchronously");
        burstInFlight[id]=false;burstPending=packet;burstRequestBlocked=true;return;
    }
    ++burstSent;if(burstSent<8)next();
}
bool PactAtomicTester::burstMemoryRequest(PacketPtr packet) {
    check(packet->cmd==MemCmd::ReadReq&&packet->getSize()==64,"unexpected burst backing opcode");
    check(burstResponses.size()<8&&!burstReadback,"burst backing request exceeded fixed batch");
    check(burstBacking.count(packet->getAddr()),"backing requested unknown burst line");
    ++burstBackingReads;burstResponses.push_back(packet);
    if(burstResponses.size()==8)schedule(burstReturnEvent,clockEdge(Cycles(5)));
    return true;
}
void PactAtomicTester::burstMemoryFunctional(PacketPtr packet) {
    auto address=packet->getAddr()&~Addr(63);auto &image=burstBacking[address];
    if(packet->isWrite())packet->writeDataToBlock(image.data(),64);
    else if(packet->isRead())std::copy_n(image.begin()+(packet->getAddr()&63),packet->getSize(),packet->getPtr<uint8_t>());
    else panic("Unsupported burst functional opcode");
    packet->makeResponse();
}
void PactAtomicTester::burstDeliver() {
    burstReturnTick=curTick();
    while(!burstResponses.empty()) {
        auto packet=burstResponses.back();burstResponses.pop_back();
        auto &image=burstBacking.at(packet->getAddr());
        std::copy(image.begin(),image.end(),packet->getPtr<uint8_t>());
        packet->headerDelay=packet->payloadDelay=0;packet->makeResponse();
        check(burstMemory.sendTimingResp(packet),"cache refused a credited finite burst response");
        // Packet may already be deleted after successful ownership transfer.
    }
}
bool PactAtomicTester::burstReceived(PacketPtr packet) {
    unsigned id=packet->req->contextId();check(id<16&&burstInFlight[id],"unknown burst response identity");
    check(!packet->isError(),"burst response error");
    if(id<8&&!pipelineProbe) {
        check(packet->cmd==MemCmd::SwapResp,"burst AMO response opcode");
        check(std::equal(burstOld[id].begin()+8,burstOld[id].begin()+16,packet->getConstPtr<uint8_t>()),
              "burst returned wrong old value");
    }else {
        check(packet->cmd==MemCmd::ReadResp,"burst full-line read opcode");
        unsigned index=id%8;
        check(std::equal(burstNew[index].begin(),burstNew[index].end(),packet->getConstPtr<uint8_t>()),
              "burst full-line / neighbor-byte mismatch");
    }
    delete packet;burstInFlight[id]=false;
    if(++burstReceivedCount==8) {
        if(!burstReadback){burstReadback=true;burstSent=burstReceivedCount=0;next();}
        else {
            check(burstBackingReads==8,"readback used stale test backing instead of actual arrays");
            for(auto calls:burstCalls)check(calls==(pipelineProbe?0:1),"unexpected burst AMO invocation count");
            std::cout<<(pipelineProbe?"PACT_PIPELINE_BURST_RESULT ":"PACT_RMW_BURST_RESULT ")
                <<"{\"status\":\"passed\",\"operations\":16,\"amo_calls\":"<<(pipelineProbe?0:8)<<","
                <<"\"backing_reads\":"<<burstBackingReads<<",\"burst_tick\":"<<burstReturnTick
                <<",\"end_tick\":"<<curTick()<<",\"checks\":"<<checks<<"}"<<std::endl;
            exitSimLoop(pipelineProbe?"Pact pipeline burst passed":"Pact RMW burst passed");
        }
    }
    return true;
}
}

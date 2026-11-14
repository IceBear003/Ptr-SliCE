#include "pact/ruby_data.hh"
#include "pact/write_info.hh"
#include "pact/release_info.hh"
#include "pact/clean_supply_info.hh"
#include "base/logging.hh"
#include "base/output.hh"
#include "sim/system.hh"
#include <algorithm>
namespace gem5 {
PactRubyData::PactRubyData(const PactRubyDataParams &p):ClockedObject(p),
    port(name()+".port",*this),requestor(p.system->getRequestorId(this)),commitForward(p.commit_forward),
    sendEvent([this]{send();},name()+".send") {
    fatal_if(!p.slots||p.slots>64,"PactRubyData slots must be 1..64");
    for(unsigned i=0;i<p.slots;i++)frames.push_back(std::make_unique<Frame>(*this,i));
    trace.open(simout.resolve(name()+".store.csv"));
    trace<<"phase,tick,slot,token,address,write,semantic_update,data_dirty\n";
}
void PactRubyData::init(){ClockedObject::init();fatal_if(!port.isConnected(),"Connect the actual MLC data port");}
Port &PactRubyData::getPort(const std::string &n,PortID id){
    if(n=="port")return port;return ClockedObject::getPort(n,id);
}
Tick PactRubyData::inputEdge(Tick arrival) const {
    Tick edge=clockEdge(Cycles(0));if(arrival<=edge)return edge;
    return edge+((arrival-edge+clockPeriod()-1)/clockPeriod())*clockPeriod();
}
void PactRubyData::log(const char *phase,unsigned slot,const Frame &f){
    trace<<phase<<','<<curTick()<<','<<slot<<','<<f.token<<','<<f.address<<','<<f.write<<','<<f.semantic<<','<<f.dirty<<'\n';
    trace.flush();
}
bool PactRubyData::submit(Addr a,uint64_t token,const ruby::DataBlock *bytes,bool semantic,bool dirty,bool releasing,bool cleanSupply){
    panic_if((a&63)||(a>>48)||(bytes&&bytes->getBlockSize()!=64)||(!bytes&&(semantic||dirty))||
        (semantic&&!dirty)||(releasing&&(bytes||!token))||
        (cleanSupply&&(bytes||releasing||!token)),"Invalid PactRubyData full-line operation");
    unsigned slot=frames.size();
    for(unsigned i=0;i<frames.size();i++){
        if(frames[i]->phase!=Phase::Free&&frames[i]->address==a){++denied;return false;}
        if(frames[i]->phase==Phase::Free&&slot==frames.size())slot=i;
    }
    if(slot==frames.size()){++denied;return false;}
    auto &f=*frames[slot];panic_if(f.event.scheduled()||f.packet,"Reusing live data-interface frame");
    f.address=a;f.token=token;f.write=bytes;f.semantic=semantic;f.dirty=dirty;f.releasing=releasing;
    f.data={};f.accepted=curTick();f.ready=0;
    ++requests;++active;peak=std::max(peak,active);log(releasing?"submit-release":"submit",slot,f);
    if(releasing){
        auto req=std::make_shared<Request>(a,64,0,requestor);
        req->setExtension(std::make_shared<PactReleaseInfo>(token));
        f.packet=new Packet(req,MemCmd::InvalidateReq);
        f.packet->pushSenderState(new State(slot,token,false,true));f.phase=Phase::QueuedRelease;
        sending.push_back(slot);wakeSend();
    }else if(bytes){
        auto req=std::make_shared<Request>(a,64,0,requestor);
        req->setExtension(std::make_shared<PactWriteInfo>(semantic,dirty,commitForward));
        f.packet=new Packet(req,MemCmd::WriteReq);f.packet->allocate();
        std::copy_n(bytes->getData(0,64),64,f.packet->getPtr<uint8_t>());
        f.packet->pushSenderState(new State(slot,token,true));f.phase=Phase::QueuedWrite;
        sending.push_back(slot);wakeSend();
    }else queueRead(slot,cleanSupply);
    return true;
}
void PactRubyData::queueRead(unsigned slot,bool cleanSupply){
    auto &f=*frames.at(slot);panic_if(f.packet,"Readback duplicates an unsent packet");
    auto req=std::make_shared<Request>(f.address,64,0,requestor);
    if(cleanSupply)req->setExtension(std::make_shared<PactCleanSupplyInfo>(f.token));
    f.packet=new Packet(req,MemCmd::ReadReq);f.packet->allocate();
    f.packet->pushSenderState(new State(slot,f.token,false));f.phase=Phase::QueuedRead;
    sending.push_back(slot);panic_if(sending.size()>frames.size(),"Unbounded MLC data-interface queue");wakeSend();
}
void PactRubyData::wakeSend(){if(!blocked&&!sendEvent.scheduled()&&!sending.empty())schedule(sendEvent,clockEdge(Cycles(1)));}
void PactRubyData::send(){
    if(blocked)return;
    while(!sending.empty()){
        unsigned slot=sending.front();sending.pop_front();auto &f=*frames.at(slot);auto p=f.packet;
        panic_if(!p||(f.phase!=Phase::QueuedRead&&f.phase!=Phase::QueuedWrite&&f.phase!=Phase::QueuedRelease),
            "Invalid data-interface FIFO head");
        bool write=f.phase==Phase::QueuedWrite,releasing=f.phase==Phase::QueuedRelease;
        f.packet=nullptr;f.phase=releasing?Phase::WaitingRelease:write?Phase::WaitingWrite:Phase::WaitingRead;
        // The peer may synchronously respond; ownership is prepared beforehand.
        if(!port.sendTimingReq(p)){
            f.packet=p;f.phase=releasing?Phase::QueuedRelease:write?Phase::QueuedWrite:Phase::QueuedRead;
            sending.push_front(slot);blocked=true;++retries;return;
        }
        log(releasing?"issue-release":write?"issue-write":"issue-read",slot,f);
    }
}
void PactRubyData::DataPort::recvReqRetry(){
    panic_if(!owner.blocked,"Unrequested MLC interface retry");owner.blocked=false;owner.wakeSend();
}
bool PactRubyData::response(PacketPtr p){
    auto state=dynamic_cast<State*>(p->popSenderState());panic_if(!state,"MLC reply lost interface identity");
    if(corruptNextReplyCommand){
        // Diagnostic only: corrupt an actual reply, never synthesize data or
        // completion. The normal validation below must reject it before use.
        p->cmd=state->write?MemCmd::ReadResp:MemCmd::WriteResp;
        corruptNextReplyCommand=false;
    }
    panic_if(p->cmd!=(state->release?MemCmd::InvalidateResp:state->write?MemCmd::WriteResp:MemCmd::ReadResp),
        "MLC reply command does not match submitted operation");
    auto &f=*frames.at(state->slot);
    panic_if(f.token!=state->token||f.address!=p->getAddr()||p->getSize()!=64||p->isError()||
        f.releasing!=state->release||f.phase!=(state->release?Phase::WaitingRelease:state->write?Phase::WaitingWrite:Phase::WaitingRead),
        "Stale / malformed / failed MLC data reply");
    Tick arrival=inputEdge(curTick()+p->headerDelay+p->payloadDelay);p->headerDelay=0;p->payloadDelay=0;
    log(state->release?"done-release":state->write?"done-write":"done-read",state->slot,f);
    if(state->release)f.phase=Phase::Latching;
    else if(state->write&&commitForward){
        auto info=p->req->getExtension<PactWriteInfo>();
        panic_if(!info||!info->forwardOnCommit||!info->committed,
            "Fill forwarding requires a completed native commit receipt");
        pact::Line bytes{};std::copy_n(p->getConstPtr<uint8_t>(),64,bytes.begin());
        f.data=pact::TbeWord::encode(bytes);f.phase=Phase::Latching;
        log("commit-forward",state->slot,f);
    }
    else if(state->write)f.phase=Phase::DelayRead;
    else {
        pact::Line bytes{};std::copy_n(p->getConstPtr<uint8_t>(),64,bytes.begin());
        f.data=pact::TbeWord::encode(bytes);f.phase=Phase::Latching;
    }
    // Ordinary ACKs still require array readback. The optional commit receipt
    // instead carries the protected, transaction-local fill image after the
    // actual store commit. A demand read always uses its own physical read.
    schedule(f.event,arrival+clockPeriod());delete state;delete p;return true;
}
void PactRubyData::advance(unsigned slot){
    auto &f=*frames.at(slot);
    if(f.phase==Phase::DelayRead)queueRead(slot);
    else if(f.phase==Phase::Latching){
        f.phase=Phase::Ready;f.ready=curTick();log("ready",slot,f);
        if(consumer)consumer->scheduleEvent(Cycles(1));
    }else panic("Data-interface event has no continuation");
}
PactRubyData::Frame &PactRubyData::find(Addr a,uint64_t token){
    for(auto &f:frames)if(f->phase!=Phase::Free&&f->address==a&&f->token==token)return *f;
    panic("No matching MLC interface address / token");
}
bool PactRubyData::ready(Addr a,uint64_t token) const {
    for(auto &f:frames)if(f->address==a&&f->token==token&&f->phase==Phase::Ready)return true;return false;
}
ruby::DataBlock PactRubyData::getData(Addr a,uint64_t token){
    auto &f=find(a,token);panic_if(f.phase!=Phase::Ready||f.releasing,"Ruby consumed MLC data before actual completion /from release");
    auto bytes=f.data.decode(corrected);ruby::DataBlock out(64);out.setData(bytes.data(),0,64);
    // Correct and scrub only this temporary consumer word, not the MLC array.
    f.data=pact::TbeWord::encode(bytes);return out;
}
void PactRubyData::retire(Addr a,uint64_t token){
    auto &f=find(a,token);panic_if(f.phase!=Phase::Ready||f.event.scheduled()||f.packet,"Early MLC interface retirement");
    unsigned slot=0;while(frames.at(slot).get()!=&f)++slot;
    log("retire",slot,f);f.phase=Phase::Free;f.data={};--active;++completed;
    if(active==0&&drainState()==DrainState::Draining)signalDrainDone();
}
void PactRubyData::bindConsumer(ruby::Consumer *value){
    panic_if(consumer&&consumer!=value,"MLC data endpoint cannot serve two coherence consumers");consumer=value;
}
void PactRubyData::functionalWrite(Addr a,const ruby::DataBlock &bytes){
    panic_if(active||(a&63)||(a>>48)||bytes.getBlockSize()!=64,"Functional seed requires quiescent interface");
    auto req=std::make_shared<Request>(a,64,0,requestor);Packet packet(req,MemCmd::WriteReq);packet.allocate();
    std::copy_n(bytes.getData(0,64),64,packet.getPtr<uint8_t>());port.sendFunctional(&packet);
}
void PactRubyData::injectReadyBit(Addr a,uint64_t token,unsigned bit){
    auto &f=find(a,token);panic_if(f.phase!=Phase::Ready,"Inject only an actual ready consumer word");f.data.flip(bit);
}
void PactRubyData::injectNextReplyCommand(){
    panic_if(corruptNextReplyCommand,"Reply command corruption already armed");
    corruptNextReplyCommand=true;
}
DrainState PactRubyData::drain(){
    if(active)return DrainState::Draining;
    panic_if(!sending.empty()||sendEvent.scheduled(),"Orphan data-interface work at drain");return DrainState::Drained;
}
}

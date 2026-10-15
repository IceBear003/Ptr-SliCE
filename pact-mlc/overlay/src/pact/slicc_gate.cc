#include "pact/slicc_gate.hh"
#include "pact/checkpoint_ruby.hh"
#include "base/output.hh"
#include <algorithm>
#include <limits>
#include "mem/ruby/protocol/PACT_MLC_NATIVE/NativeCmd.hh"
#include "mem/ruby/protocol/PACT_MLC_NATIVE/RequestMsg.hh"
#include "mem/ruby/protocol/PACT_MLC_NATIVE/ResponseMsg.hh"
#include "mem/ruby/system/RubySystem.hh"
#include "params/RubyController.hh"
#include "sim/system.hh"
#include "config/use_x86_isa.hh"
#if USE_X86_ISA
#include "pact/se_workload.hh"
#endif

namespace gem5::ruby {
PactSliccGate::PactSliccGate(const PactSliccGateParams &p):ClockedObject(p),backing(name()+".backing",*this),
    store(p.store),cache(p.cache),slots(p.slots),ranges(p.ranges.begin(),p.ranges.end()),cores(p.cores),
    checkpointSystem(p.ruby_system),bindFunctionalAtInit(p.bind_functional_at_init),
    flights(cache->retirementSlots()),probes(cache->retirementSlots()),
    retirementEvent([this]{retirementPoll();},name()+".retirement"){
    fatal_if(!p.slots||p.slots>64,"SLICC gate requires 1..64 finite slots");
    fatal_if(!cores||cores>8||ranges.empty(),"SLICC gate requires actual 1..8 cores and address ranges");
    trace.open(simout.resolve(name()+".gate.csv"));
    trace<<"phase,tick,address,token,owner,kind\n";
    retirementTrace.open(simout.resolve(name()+".native-victim-peer.csv"));
    retirementTrace<<"phase,tick,slot,token,target,address,source\n";
    functionalTrace.open(simout.resolve(name()+".coherent-functional.csv"));
    functionalTrace<<"phase,tick,address,source\n";
}
void PactSliccGate::init(){
    ClockedObject::init();fatal_if(!backing.isConnected(),"Connect native victim transport to SLICC gate");
    cache->bindRetirementClient(this);backing.sendRangeChange();
    if(bindFunctionalAtInit){
        // Public Ruby registry is populated by controller constructors. All
        // C++ objects exist before init(), and every init() finishes before SE
        // Process::initState loads ELF bytes. No generated private fields and
        // no circular controller/gate Param construction are required.
        fatal_if(!checkpointSystem||checkpointSystem->getProtocolInfo().getName()!="PACT_MLC_NATIVE",
            "Initial functional binding requires actual PACT_MLC_NATIVE RubySystem");
        auto &l2=checkpointSystem->m_abstract_controls.at(MachineType_L2Cache);
        auto &l1=checkpointSystem->m_abstract_controls.at(MachineType_L1Cache);
        auto &directory=checkpointSystem->m_abstract_controls.at(MachineType_Directory);
        fatal_if(l2.size()!=1||l1.size()!=cores||directory.size()!=1,
            "Initial functional binding requires one actual L2/directory and every L1 peer");
        bindController(l2.begin()->second);
        for(auto &[id,peer]:l1)bindFunctionalPeer(peer);
        bindFunctionalPeer(directory.begin()->second);
    }
}
Port &PactSliccGate::getPort(const std::string &n,PortID id){
    if(n=="backing")return backing;return ClockedObject::getPort(n,id);
}
void PactSliccGate::bindController(AbstractController *value){
    panic_if(!value||(controller&&controller!=value),"SLICC gate requires one real Consumer");
    controller=value;store->bindConsumer(controller);log("bind",Slot{});
}
void PactSliccGate::bindQueues(MessageBuffer *request,MessageBuffer *response,MessageBuffer *unblock){
    panic_if(!request||!response||!unblock||queues[0],"Bind three actual SLICC input queues once");
    queues={request,response,unblock};log("bind-queues",Slot{});
}
void PactSliccGate::bindTransport(MessageBuffer *cmd,MessageBuffer *inv,MessageBuffer *response,MessageBuffer *escape){
    panic_if(!cmd||!inv||!response||!escape||commands,"Bind actual SLICC command/output/escape transport once");
    commands=cmd;outInv=inv;outResponse=response;nativeReplies=escape;
}
void PactSliccGate::bindFunctionalPeer(AbstractController *peer){
    panic_if(!peer||(peer->getType()!=MachineType_L1Cache&&peer->getType()!=MachineType_Directory)||
        std::find(functionalPeers.begin(),functionalPeers.end(),peer)!=functionalPeers.end(),
        "Functional binding needs distinct actual L1 /directory peers");
    functionalPeers.push_back(peer);
}
RequestorID PactSliccGate::functionalRequestor() const {
    panic_if(!controller,"Functional requestor requires real bound controller");
    return controller->getRequestorId();
}
bool PactSliccGate::checkpointCapable() const {return dynamic_cast<PactCheckpointRubySystem*>(checkpointSystem)!=nullptr;}
bool PactSliccGate::checkpointPrepared() const {
    auto system=dynamic_cast<PactCheckpointRubySystem*>(checkpointSystem);
    return system&&system->prepared()&&drainState()==DrainState::Drained;
}
void PactSliccGate::checkpointValidate(Addr address){
    auto req=std::make_shared<Request>(address,64,0,functionalRequestor());
    Packet control(req,MemCmd::InvalidateReq);control.pushSenderState(new FunctionalMarker(1));
    controller->functionalWrite(address,&control);
    for(auto peer:functionalPeers)peer->functionalWrite(address,&control);
    delete control.popSenderState();
}
void PactSliccGate::serialize(CheckpointOut &cp) const {
    panic_if(!checkpointPrepared(),"Bound gate needs prepared exact protocol checkpoint");
    ClockedObject::serialize(cp);paramOut(cp,"generation",generation);paramOut(cp,"metadata_generation",metadataGeneration);
    paramOut(cp,"next_metadata_issue",nextMetadataIssue);
}
void PactSliccGate::unserialize(CheckpointIn &cp){
    panic_if(!checkpointCapable(),"Bound gate restore requires exact protocol RubySystem");
    ClockedObject::unserialize(cp);paramIn(cp,"generation",generation);paramIn(cp,"metadata_generation",metadataGeneration);
    paramIn(cp,"next_metadata_issue",nextMetadataIssue);
}
unsigned PactSliccGate::functionalControl(PacketPtr p){
    auto marker=dynamic_cast<FunctionalMarker*>(p->senderState);
    if(!marker)return 0;
    panic_if(marker->mode!=1&&marker->mode!=2,"Invalid functional control phase");
    return marker->mode;
}
void PactSliccGate::requireFunctionalIdle(){
    panic_if(drainState()!=DrainState::Drained||store->inFlight()||pinned||
        reservedResponses||reservedCommands||backingBlocked,
        "Coherent functional access requires drain before debug operation");
    for(const auto &s:slots)panic_if(s.live,"Functional access over live data identity");
    for(const auto &f:flights)panic_if(f.live,"Functional access over live victim transport");
    for(const auto &q:probes)panic_if(q.live,"Functional access over live metadata query");
    unsigned l1=0,directory=0;
    for(auto peer:functionalPeers){l1+=peer->getType()==MachineType_L1Cache;directory+=peer->getType()==MachineType_Directory;}
    panic_if(l1!=cores||directory!=1,"Bind all actual L1 peers and one real directory for functional access");
}
void PactSliccGate::functionalPeersControl(Addr address,unsigned mode){
    auto req=std::make_shared<Request>(address,64,0,functionalRequestor());
    Packet control(req,MemCmd::InvalidateReq);control.pushSenderState(new FunctionalMarker(mode));
    for(auto peer:functionalPeers){
        panic_if(peer->isBlocked(address),"Functional operation over blocked private address");
        peer->functionalWrite(address,&control);
    }
    delete control.popSenderState();
}
void PactSliccGate::functionalRead(Addr address,PacketPtr packet){
    requireFunctionalIdle();functionalPeersControl(address,1);
    AbstractController *readable=nullptr;unsigned writable=0;
    for(auto peer:functionalPeers)if(peer->getType()==MachineType_L1Cache){
        auto permission=peer->getAccessPermission(address);
        if(permission==AccessPermission_Read_Write){readable=peer;++writable;}
        else if(permission==AccessPermission_Read_Only&&!readable)readable=peer;
    }
    panic_if(writable>1,"Functional read has multiple private writable owners");
    if(readable){
        readable->functionalRead(address,packet);
        functionalTrace<<"private-read,"<<curTick()<<','<<address<<','<<readable->getVersion()<<'\n';
    }else{
        auto image=cache->protocolFunctionalRead(address,this);
        panic_if(packet->getAddr()<address||packet->getAddr()+packet->getSize()>address+64,
            "Coherent functional read crosses physical line");
        std::copy_n(image.begin()+(packet->getAddr()-address),packet->getSize(),packet->getPtr<uint8_t>());
        functionalTrace<<"encoded-read,"<<curTick()<<','<<address<<",8\n";
    }
    functionalTrace.flush();
}
int PactSliccGate::functionalWrite(Addr address,PacketPtr packet){
    requireFunctionalIdle();
    panic_if(!packet->isWrite()||packet->getAddr()<address||packet->getAddr()+packet->getSize()>address+64,
        "Coherent functional write requires one real write line");
    const auto &mask=packet->req->getByteEnable();
    if(!mask.empty()&&std::none_of(mask.begin(),mask.end(),[](bool bit){return bit;})){
        functionalTrace<<"write-noop,"<<curTick()<<','<<address<<",8\n";functionalTrace.flush();return 0;
    }
    // Validate every private/dir TBE before changing memory or any cache tag.
    functionalPeersControl(address,1);
    auto req=std::make_shared<Request>(address,64,0,packet->requestorId());
    Packet latest(req,MemCmd::ReadReq);latest.allocate();
    auto rs=controller->params().ruby_system;
    panic_if(!rs->functionalRead(&latest),"Cannot obtain actual latest image for coherent functional write");
    // Ruby's controller traversal can already have turned the ORIGINAL
    // request into WriteResp. Packet::isMaskedWrite then returns false.
    // The semantic mask comes from Request, never from the mutable command.
    auto bytes=latest.getPtr<uint8_t>();auto input=packet->getConstPtr<uint8_t>();
    for(unsigned i=0;i<packet->getSize();i++)if(mask.empty()||mask.at(i))
        bytes[packet->getAddr()-address+i]=input[i];
    Packet write(req,MemCmd::WriteReq);write.dataStatic(latest.getPtr<uint8_t>());
    auto directory=*std::find_if(functionalPeers.begin(),functionalPeers.end(),
        [](AbstractController *peer){return peer->getType()==MachineType_Directory;});
    directory->functionalMemoryWrite(&write);
    panic_if(write.isError(),"Actual functional backing write failed; do not invalidate caches");
    Packet verify(req,MemCmd::ReadReq);verify.allocate();directory->functionalMemoryRead(&verify);
    panic_if(verify.isError()||!std::equal(latest.getConstPtr<uint8_t>(),latest.getConstPtr<uint8_t>()+64,
        verify.getConstPtr<uint8_t>()),"Actual functional memory readback differs before invalidation");
    functionalTrace<<"memory-written,"<<curTick()<<','<<address<<",8\n";
    // Untimed debug invalidation, not a fabricated timing ACK /NoC message.
    functionalPeersControl(address,2);
    cache->protocolFunctionalRelease(address,this);
    functionalTrace<<"target-released,"<<curTick()<<','<<address<<",8\n";functionalTrace.flush();
    return 1;
}
int PactSliccGate::functionalPrivateWrite(Addr address,PacketPtr packet){
    requireFunctionalIdle();
    auto permission=controller->getAccessPermission(address);
    panic_if(!packet->isWrite()||(permission!=AccessPermission_Read_Only&&
        permission!=AccessPermission_Read_Write&&permission!=AccessPermission_Maybe_Stale),
        "Private functional write requires stable inclusive native LLC tag");
    // Official testAndWrite ignores byte-enable. Leave private data untouched
    // until the LLC snapshots the real latest owner and merges the actual mask.
    // Its drain-only transaction then invalidates all copies of this address.
    functionalTrace<<"private-write-deferred,"<<curTick()<<','<<address<<",8\n";functionalTrace.flush();
    return 0;
}
int PactSliccGate::functionalDirectoryWrite(Addr address,PacketPtr packet){
    // Initial ELF/fixture loads at tick0 have no timing/cache state. All later
    // debug writes must be drained BEFORE even the first directory callback.
    panic_if(!controller||functionalPeers.empty(),
        "Bind actual functional controller/peers BEFORE initial ELF or fixture loading");
    bool fresh=false;
#if USE_X86_ISA
    if(curTick()!=0){
        auto workload=dynamic_cast<PactX86SEWorkload*>(checkpointSystem->params().system->workload);
        fresh=workload&&workload->authorizesInitialization(address,64);
    }
#endif
    if(curTick()!=0&&!fresh)requireFunctionalIdle();
    if(curTick()==0||fresh)panic_if(controller->getAccessPermission(address)!=AccessPermission_NotPresent&&
        controller->getAccessPermission(address)!=AccessPermission_Invalid,
        "Initial functional seed cannot bypass a resident coherent tag");
    if(fresh){
        // All timing work may continue for OTHER addresses. These pages were
        // not exposed to any user CPU before this synchronous clone loader.
        // Still reject any actual private or L2 transaction/copy at the target.
        checkpointValidate(address);
        for(auto peer:functionalPeers)if(peer->getType()==MachineType_L1Cache){
            auto permission=peer->getAccessPermission(address);
            panic_if(peer->isBlocked(address)||(permission!=AccessPermission_NotPresent&&
                permission!=AccessPermission_Invalid),"Fresh clone page already has private cache responsibility");
        }
        functionalTrace<<"fresh-clone-init,"<<curTick()<<','<<address<<",8\n";functionalTrace.flush();
    }
    panic_if(!packet->isWrite()||packet->getAddr()<address||packet->getAddr()+packet->getSize()>address+64,
        "Directory functional update requires one real write line");
    const auto &mask=packet->req->getByteEnable();
    if(!mask.empty()&&std::none_of(mask.begin(),mask.end(),[](bool bit){return bit;}))return 0;
    auto it=std::find_if(functionalPeers.begin(),functionalPeers.end(),
        [](AbstractController *peer){return peer->getType()==MachineType_Directory;});
    panic_if(it==functionalPeers.end(),"Directory functional callback lacks its real peer");
    auto req=std::make_shared<Request>(address,64,0,packet->requestorId());
    Packet old(req,MemCmd::ReadReq);old.allocate();(*it)->functionalMemoryRead(&old);
    auto bytes=old.getPtr<uint8_t>();auto input=packet->getConstPtr<uint8_t>();
    for(unsigned i=0;i<packet->getSize();i++)if(mask.empty()||mask.at(i))
        bytes[packet->getAddr()-address+i]=input[i];
    Packet write(req,MemCmd::WriteReq);write.dataStatic(bytes);(*it)->functionalMemoryWrite(&write);
    panic_if(old.isError()||write.isError(),"Actual directory functional RMW failed");
    // Do NOT turn the original packet into a response mid-controller traversal.
    return 1;
}
void PactSliccGate::yieldHead(int owner){
    auto queue=queues.at(owner-1);
    panic_if(!queue||!queue->isReady(curTick()),"SLICC yield requires a ready real queue head");
    // Reanalyzed messages can precede a pending head even in an ordered
    // buffer. Delay the conflicting newcomer so the held message can regain
    // the head and consume its own completion. Charge the retry cycle.
    queue->delayHead(curTick(),clockPeriod(),false,false);
    controller->scheduleEvent(Cycles(1));
}
PactSliccGate::Slot *PactSliccGate::find(Addr a){
    for(auto &s:slots)if(s.live&&s.address==a)return &s;
    return nullptr;
}
void PactSliccGate::log(const char *phase,const Slot &s){
    trace<<phase<<','<<curTick()<<','<<s.address<<','<<s.token<<','<<s.owner<<','<<unsigned(s.kind)<<'\n';trace.flush();
}
bool PactSliccGate::permits(Addr a,int owner){
    if(frozen(a)){yieldHead(owner);return false;}
    if(reservedResponses){
        if(!outResponse->areNSlotsAvailable(reservedResponses+1,curTick())){
            yieldHead(owner);return false;
        }
    }
    auto s=find(a);if(!s)return true;
    auto queue=queues.at(owner-1);
    if(s->owner==owner&&queue->peekMsgPtr().get()==s->head)return true;
    log("head-conflict",*s);yieldHead(owner);return false;
}
void PactSliccGate::pinCandidate(Addr target,Addr victim){
    panic_if(pinned,"SLICC replaced a live victim selection");
    pinned=true;pinnedTarget=target;pinnedVictim=victim;
}
Addr PactSliccGate::candidate(Addr target){
    panic_if(!pinned,"SLICC victim has no held request head");
    // A different reanalyzed head is routed to the held victim only to hit
    // permits()' identity check; it cannot consume/replan that transaction.
    return pinnedVictim;
}
bool PactSliccGate::prepare(Addr a,int owner,Kind kind,const DataBlock *data,bool semantic,bool dirty){
    panic_if(!controller||!queues[0],"Native SLICC endpoint lacks Consumer /queue bindings");
    if(auto s=find(a)){
        if(s->owner!=owner)return false;
        panic_if(s->kind!=kind,"SLICC changed a live native operation before retiring its buffer head");
        return store->ready(a,s->token);
    }
    auto empty=std::find_if(slots.begin(),slots.end(),[](const Slot &s){return !s.live;});
    if(empty==slots.end()){controller->scheduleEvent(Cycles(1));return false;}
    panic_if(generation==std::numeric_limits<uint64_t>::max(),"SLICC gate token exhausted");
    uint64_t token=++generation;bool accepted=false;
    // Publish authority before the adapter can send the actual packet.
    *empty=Slot{true,kind==Kind::Release,false,a,token,owner,kind,queues.at(owner-1)->peekMsgPtr().get()};
    if(kind==Kind::Read)accepted=store->submitRead(a,token);
    else if(kind==Kind::Write)accepted=store->submitWrite(a,token,*data,semantic,dirty);
    else accepted=store->submitRelease(a,token);
    if(!accepted){empty->live=false;controller->scheduleEvent(Cycles(1));return false;}
    log("submit",*empty);return false;
}
bool PactSliccGate::ready(Addr a){auto s=find(a);return s&&store->ready(a,s->token);}
DataBlock PactSliccGate::data(Addr a){
    auto s=find(a);panic_if(!s||s->kind==Kind::Release,"SLICC data has no live physical completion");
    return store->getData(a,s->token);
}
void PactSliccGate::consume(Addr a){
    for(auto &q:probes)if(q.live&&q.target==a)q.live=false;
    if(pinned&&pinnedVictim==a)pinned=false;
    auto s=find(a);if(!s)return;
    panic_if(!store->ready(a,s->token)||(s->kind==Kind::Release&&(!s->nativeAck||s->authorized)),
        "SLICC transition retired before actual native completion /accepted release ACK");
    log("consume",*s);store->retire(a,s->token);s->live=false;
    // A different port may be waiting on this address. It must re-evaluate
    // metadata after the completed transition, not inherit a cached decision.
    controller->scheduleEvent(Cycles(1));
    if(drainState()==DrainState::Draining&&!store->inFlight())signalDrainDone();
}
std::optional<std::vector<pact::VictimDrain::Resident>> PactSliccGate::retirementPreflight(
    unsigned slot,uint64_t token,uint64_t target,const std::vector<VictimInfo> &proposals){
    using namespace PACT_MLC_NATIVE;
    panic_if(!commands||proposals.empty()||proposals.size()>2||slot>=flights.size()||flights[slot].live,
        "Malformed actual SLICC retirement preflight");
    auto &q=probes[slot];bool matches=q.live&&q.nativeToken==token&&q.count==proposals.size();
    for(unsigned i=0;i<proposals.size()&&matches;i++)matches=q.addresses[i]==proposals[i].address;
    if(!matches){
        if(!commands->areNSlotsAvailable(reservedCommands+proposals.size(),curTick()))return std::nullopt;
        panic_if(metadataGeneration==std::numeric_limits<uint64_t>::max(),"Native metadata generation exhausted");
        q={};q.live=true;q.token=++metadataGeneration;q.nativeToken=token;q.target=target;q.count=proposals.size();
        auto rs=controller->params().ruby_system;
        for(unsigned i=0;i<q.count;i++){
            q.addresses[i]=proposals[i].address;
            auto msg=std::make_shared<NativeCmd>(curTick(),rs->getBlockSizeBytes(),rs);
            msg->m_addr=q.addresses[i];msg->m_slot=slot;msg->m_token=q.token;msg->m_Type=NativeCmdType_Query;
            nextMetadataIssue=std::max(nextMetadataIssue,curTick())+clockPeriod();
            commands->enqueue(msg,curTick(),nextMetadataIssue-curTick(),false,false);
        }
        kickRetirement();
        return std::nullopt; // No permissions, reservations or INV published.
    }
    for(unsigned i=0;i<q.count;i++)if(!q.done[i])return std::nullopt;
    std::vector<pact::VictimDrain::Resident> grant;unsigned invMessages=0;
    for(unsigned i=0;i<q.count;i++){
        panic_if(!q.present[i],"Native resident has no logical SLICC directory tag");
        if(!q.usable[i]||frozen(q.addresses[i])||find(q.addresses[i])){q.live=false;return std::nullopt;}
        auto r=q.rows[i];r.dirty|=proposals[i].dirty;
        if(r.sharers||r.owner)++invMessages;
        grant.push_back(r);
    }
    // All-or-none: reserve response notification slots before publishing any
    // freeze or INV. Ordinary SLICC output respects this reservation below.
    if(!outInv->areNSlotsAvailable(invMessages,curTick())||
       !outResponse->areNSlotsAvailable(reservedResponses+grant.size(),curTick())||
       !commands->areNSlotsAvailable(reservedCommands+grant.size(),curTick()))return std::nullopt;
    auto &f=flights[slot];f={};f.live=true;f.slot=slot;f.token=token;f.target=target;f.count=grant.size();
    for(unsigned i=0;i<grant.size();i++)f.victims[i].resident=grant[i];
    q.live=false;reservedResponses+=f.count;reservedCommands+=f.count;
    retirementLog("preflight-granted",f,0);return grant;
}
void PactSliccGate::retirementStart(unsigned slot,uint64_t token){
    using namespace PACT_MLC_NATIVE;
    auto rs=controller->params().ruby_system;
    auto &f=flights.at(slot);panic_if(!f.live||f.token!=token,"SLICC native retirement start token mismatch");
    for(unsigned i=0;i<f.count;i++){
        const auto &r=f.victims[i].resident;if(!r.sharers&&!r.owner)continue;
        auto msg=std::make_shared<RequestMsg>(curTick(),rs->getBlockSizeBytes(),rs);
        msg->m_addr=r.address;msg->m_Type=CoherenceRequestType_INV;msg->m_Requestor=controller->getMachineID();
        for(unsigned source=0;source<cores;source++)if((r.sharers&(1u<<source))||r.owner==std::optional<unsigned>(source)){
            MachineID id(MachineType_L1Cache,source);msg->m_Destination.add(id);
        }
        msg->m_MessageSize=MessageSizeType_Request_Control;
        outInv->enqueue(msg,curTick(),clockPeriod(),rs->getRandomization(),rs->getWarmupEnabled());
        retirementLog("inv-enqueued",f,r.address);
    }
    kickRetirement();
}
void PactSliccGate::retirementFinish(unsigned slot,uint64_t token){
    using namespace PACT_MLC_NATIVE;
    auto &f=flights.at(slot);auto rs=controller->params().ruby_system;
    panic_if(!f.live||f.token!=token,"SLICC native retirement finish token mismatch");
    for(unsigned i=0;i<f.count;i++){
        auto &v=f.victims[i];panic_if(!v.sent||!v.notified||v.packet,"Physical destruction before actual directory reply");
        auto msg=std::make_shared<NativeCmd>(curTick(),rs->getBlockSizeBytes(),rs);
        msg->m_addr=v.resident.address;msg->m_slot=slot;msg->m_token=token;msg->m_Type=NativeCmdType_Drop;
        panic_if(!reservedCommands,"Native tag removal lost reserved command credit");--reservedCommands;
        nextMetadataIssue=std::max(nextMetadataIssue,curTick())+clockPeriod();
        commands->enqueue(msg,curTick(),nextMetadataIssue-curTick(),false,false);
    }
    f.destroyAuthorized=true;controller->scheduleEvent(Cycles(1));
}
void PactSliccGate::replyMeta(Addr a,int slot,Tick token,bool usable,bool dirty,bool hasOwner,
                             const NetDest &sharers,const MachineID &owner){
    auto &q=probes.at(slot);if(!q.live||q.token!=token)return; // Canceled speculative query, never a grant.
    unsigned index=0;while(index<q.count&&q.addresses[index]!=a)++index;
    panic_if(index==q.count||q.done[index],"Native metadata query identity /duplicate reply");
    auto &r=q.rows[index];r={};r.address=a;r.dirty=dirty;r.notifyDirectory=true;
    for(unsigned source=0;source<cores;source++)if(sharers.isElement(MachineID(MachineType_L1Cache,source)))r.sharers|=1u<<source;
    if(hasOwner){
        panic_if(owner.getType()!=MachineType_L1Cache||unsigned(owner.getNum())>=cores,"Invalid actual exclusive metadata owner");
        r.owner=owner.getNum();r.arrayCurrent=false;r.sharers&=uint8_t(~(1u<<*r.owner));
    }
    q.present[index]=true;q.usable[index]=usable;q.done[index]=true;
}
void PactSliccGate::replyMissing(Addr a,int slot,Tick token){
    auto &q=probes.at(slot);if(!q.live||q.token!=token)return;
    for(unsigned i=0;i<q.count;i++)if(q.addresses[i]==a){q.done[i]=true;q.present[i]=false;return;}
    panic("Native absent metadata reply changed address");
}
void PactSliccGate::invalidateQueries(Addr a){
    for(auto &q:probes)if(q.live)for(unsigned i=0;i<q.count;i++)
        if(q.addresses[i]==a&&q.done[i])q.usable[i]=false;
}
bool PactSliccGate::canDrop(Addr a,int slot,Tick token){
    auto &f=flights.at(slot);if(!f.live||!f.destroyAuthorized||f.token!=token)return false;
    for(unsigned i=0;i<f.count;i++)if(f.victims[i].resident.address==a)
        return f.victims[i].sent&&f.victims[i].notified&&!f.victims[i].removed;
    return false;
}
void PactSliccGate::tagDropped(Addr a,int slot,Tick token){
    panic_if(!canDrop(a,slot,token),"SLICC tag removal has no authorized completed flight");
    if(pinned&&pinnedVictim==a)pinned=false;
    auto &f=flights.at(slot);bool all=true;
    for(unsigned i=0;i<f.count;i++){
        if(f.victims[i].resident.address==a)f.victims[i].removed=true;
        all&=f.victims[i].removed;
    }
    invalidateQueries(a);retirementLog("tag-removed",f,a);if(all)f.live=false;
}
PactSliccGate::FrozenVictim *PactSliccGate::frozen(Addr a,Flight **parent){
    for(auto &f:flights)if(f.live)for(unsigned i=0;i<f.count;i++)if(!f.victims[i].removed&&f.victims[i].resident.address==a){
        if(parent)*parent=&f;return &f.victims[i];
    }
    return nullptr;
}
void PactSliccGate::retirementLog(const char *phase,const Flight &f,Addr a,unsigned source){
    retirementTrace<<phase<<','<<curTick()<<','<<f.slot<<','<<f.token<<','<<f.target<<','<<a<<','<<source<<'\n';retirementTrace.flush();
}
void PactSliccGate::kickRetirement(){
    if(!retirementEvent.scheduled())schedule(retirementEvent,clockEdge(Cycles(1)));
}
bool PactSliccGate::backingRequest(PacketPtr p){
    using namespace PACT_MLC_NATIVE;
    Flight *f=nullptr;auto v=frozen(p->getAddr(),&f);
    panic_if(!v||v->packet||v->sent||p->getSize()!=64||(p->getAddr()&63)||
        (p->cmd!=MemCmd::WriteReq&&p->cmd!=MemCmd::InvalidateReq),"Native victim transport has no live SLICC freeze");
    bool control=p->cmd==MemCmd::InvalidateReq;
    panic_if(control==v->resident.dirty,"Native data/control handoff disagrees with authoritative dirty state");
    auto rs=controller->params().ruby_system;
    if(!outResponse->areNSlotsAvailable(1,curTick())){backingBlocked=true;kickRetirement();return false;}
    auto msg=std::make_shared<ResponseMsg>(curTick(),rs->getBlockSizeBytes(),rs);
    msg->m_addr=p->getAddr();msg->m_Type=control?CoherenceResponseType_ACK:CoherenceResponseType_MEMORY_DATA;
    msg->m_Sender=controller->getMachineID();
    msg->m_Destination.add(controller->mapAddressToMachine(msg->m_addr,MachineType_Directory));
    msg->m_MessageSize=control?MessageSizeType_Response_Control:MessageSizeType_Response_Data;
    msg->m_Dirty=!control;if(!control)msg->m_DataBlk.setData(p->getConstPtr<uint8_t>(),0,64);
    v->packet=p;v->sent=true;panic_if(!reservedResponses,"Native victim lost reserved notification credit");--reservedResponses;
    outResponse->enqueue(msg,curTick(),2*clockPeriod(),rs->getRandomization(),rs->getWarmupEnabled());
    retirementLog(control?"clean-notify-enqueued":"dirty-data-enqueued",*f,p->getAddr());kickRetirement();return true;
}
void PactSliccGate::retirementPoll(){
    using namespace PACT_MLC_NATIVE;
    bool active=false;for(const auto &f:flights)active|=f.live;
    bool probing=false;for(const auto &q:probes)probing|=q.live;
    panic_if(nativeReplies&&nativeReplies->isReady(curTick())&&!active,"Orphan native escape reply");
    for(auto incoming:{nativeReplies,queues[1]})if((active||probing)&&incoming&&incoming->isReady(curTick())){
        auto msg=dynamic_cast<const ResponseMsg*>(incoming->peek());
        panic_if(!msg,"Native reply transport encountered another protocol message type");
        Flight *f=nullptr;auto v=frozen(msg->m_addr,&f);
        if(v){
            if(incoming==nativeReplies)retirementLog("escape-arrival",*f,msg->m_addr,msg->m_Sender.getNum());
            panic_if(!msg->m_Destination.isElement(controller->getMachineID()),"Native reply addressed another LLC");
            unsigned source=msg->m_Sender.getNum();
            if(msg->m_Sender.getType()==MachineType_L1Cache){
                panic_if(source>=cores,"Native reply outside actual L1 peers");
                if(msg->m_Type==CoherenceResponseType_DATA){
                    panic_if(v->resident.owner!=std::optional<unsigned>(source),"Native reply is not the frozen exclusive owner");
                    pact::Line data{};std::copy_n(msg->m_DataBlk.getData(0,64),64,data.begin());
                    cache->retirementOwnerData(f->slot,f->token,msg->m_addr,source,data,msg->m_Dirty);
                    v->resident.owner.reset();v->resident.dirty|=msg->m_Dirty;
                    retirementLog("owner-data",*f,msg->m_addr,source);
                }else{
                    panic_if(msg->m_Type!=CoherenceResponseType_ACK||msg->m_AckCount!=1||msg->m_Dirty,
                        "Malformed native clean acknowledgement");
                    if(v->resident.owner==std::optional<unsigned>(source)){
                        cache->retirementOwnerCleanAck(f->slot,f->token,msg->m_addr,source);
                        v->resident.owner.reset();v->resident.arrayCurrent=true;
                        retirementLog("owner-clean-ack",*f,msg->m_addr,source);
                    }else{
                        panic_if(!(v->resident.sharers&(1u<<source)),"Unexpected /duplicate native sharer acknowledgement");
                        cache->retirementAck(f->slot,f->token,msg->m_addr,source);v->resident.sharers&=uint8_t(~(1u<<source));
                        retirementLog("sharer-ack",*f,msg->m_addr,source);
                    }
                }
                incoming->dequeue(curTick());
            }else{
                panic_if(msg->m_Type!=CoherenceResponseType_MEMORY_ACK||
                    msg->m_Sender!=controller->mapAddressToMachine(msg->m_addr,MachineType_Directory)||!v->packet||v->notified,
                    "Unexpected /duplicate actual directory handoff ACK");
                Addr address=msg->m_addr;PacketPtr packet=v->packet;v->packet=nullptr;v->notified=true;
                retirementLog("directory-ack",*f,address);incoming->dequeue(curTick());
                packet->makeResponse();panic_if(!backing.sendTimingResp(packet),"Native retirement rejected actual directory ACK");
            }
            controller->scheduleEvent(Cycles(1));
        }else{
            panic_if(incoming==nativeReplies,"Ordinary message in native escape return network");
            // A held root fill /ordinary response cannot hide replies needed
            // to release its physical reservation. Preserve, don't drop, it.
            bool held=false;
            for(const auto &s:slots)if(s.live&&s.owner==2&&s.head==msg&&!store->ready(s.address,s.token))held=true;
            if(held)incoming->delayHead(curTick(),clockPeriod(),false,false);
            controller->scheduleEvent(Cycles(1));
        }
    }
    if(backingBlocked&&outResponse->areNSlotsAvailable(1,curTick())){
        backingBlocked=false;backing.sendRetryReq();
    }
    if(active||probing||backingBlocked)kickRetirement();
    else if(drainState()==DrainState::Draining){
        bool live=false;for(const auto &s:slots)live|=s.live;
        if(!live)signalDrainDone();
    }
}
bool PactSliccGate::releaseAuthorized(uint64_t a,uint64_t ticket){
    auto s=find(a);bool yes=s&&s->kind==Kind::Release&&s->authorized&&s->token==ticket;
    if(yes)log("release-authorized",*s);
    return yes;
}
void PactSliccGate::releaseFinished(uint64_t a,uint64_t ticket){
    auto s=find(a);panic_if(!s||s->kind!=Kind::Release||!s->authorized||s->token!=ticket,
        "SLICC release completion has no matching directory authority");
    s->authorized=false;s->nativeAck=true;log("release-native-ack",*s);
}
DrainState PactSliccGate::drain(){
    for(const auto &f:flights)if(f.live)return DrainState::Draining;
    if(backingBlocked||retirementEvent.scheduled())return DrainState::Draining;
    for(const auto &s:slots)if(s.live)return DrainState::Draining;
    return DrainState::Drained;
}
}

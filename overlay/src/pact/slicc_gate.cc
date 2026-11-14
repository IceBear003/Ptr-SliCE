#include "pact/slicc_gate.hh"
#include "pact/checkpoint_ruby.hh"
#include "pact/cold_checkpoint_ruby.hh"
#include "base/output.hh"
#include <algorithm>
#include <limits>
#include "mem/ruby/protocol/PACT_MLC_NATIVE/NativeCmd.hh"
#include "mem/ruby/protocol/PACT_MLC_NATIVE/RequestMsg.hh"
#include "mem/ruby/protocol/PACT_MLC_NATIVE/ResponseMsg.hh"
#include "mem/ruby/protocol/PACT_MLC_NATIVE/L2Cache_Entry.hh"
#include "mem/ruby/system/RubySystem.hh"
#include "mem/ruby/network/Network.hh"
#include "mem/ruby/network/BasicLink.hh"
#include "params/RubyController.hh"
#include "sim/system.hh"
#include "config/use_x86_isa.hh"
#if USE_X86_ISA
#include "pact/se_workload.hh"
#endif

namespace gem5::ruby {
PactSliccGate::PactSliccGate(const PactSliccGateParams &p):ClockedObject(p),backing(name()+".backing",*this),
    store(p.store),cache(p.cache),slots(p.slots),serializeNativeSets(p.serialize_native_sets),admissionVictimHeadEscape(p.admission_victim_head_escape),coherenceLeases(p.slots),ranges(p.ranges.begin(),p.ranges.end()),cores(p.cores),
    checkpointSystem(p.ruby_system),llcControllerVersion(p.llc_controller_version),bindFunctionalAtInit(p.bind_functional_at_init),cleanSupplyReads(p.clean_supply_reads),
    cleanSupplyControlOnly(p.clean_supply_control_only),requestProvenance(p.request_provenance),
    privateResponsibilityEnabled(p.private_responsibility),forcePrivateReturnData(p.force_private_return_data),
    exclusiveDataDrop(p.exclusive_data_drop),sharedDataDropEnabled(p.shared_data_drop),llcTags(p.llc_tags),
    readReuseEvent([this]{readReuseStep();},name()+".read_reuse"),
    cleanControlEvent([this]{cleanControlStep();},name()+".clean_control"),
    flights(cache->retirementSlots()),probes(cache->retirementSlots()),
    retirementEvent([this]{retirementPoll();},name()+".retirement"){
    coherenceHeadTrace.open(simout.resolve(name()+".coherence-held-head.csv"));
    coherenceHeadTrace<<"tick,target,native_address,owner,token\n";
    fatal_if(!p.slots||p.slots>64,"SLICC gate requires 1..64 finite slots");
    fatal_if(!cores||cores>8||ranges.empty(),"SLICC gate requires actual 1..8 cores and address ranges");
    fatal_if(cleanSupplyControlOnly&&!cleanSupplyReads,"Control-only clean completion requires clean-supply handling");
    fatal_if(p.private_responsibility||p.exclusive_data_drop||p.shared_data_drop||p.request_provenance||p.read_reuse||p.clean_supply_reads||p.clean_supply_control_only,
        "Three-level canonical bring-up has not adapted private tag-only/provenance/RRD/clean controls");
    fatal_if(forcePrivateReturnData&&!privateResponsibilityEnabled,"Forced private DATA requires retained private responsibility");
    fatal_if(exclusiveDataDrop&&(!privateResponsibilityEnabled||!llcTags),
        "Exclusive data-only drop requires private responsibility and the actual LLC tags");
    fatal_if(sharedDataDropEnabled&&!exclusiveDataDrop,"Shared data-only custody requires exclusive data-drop foundation");
    if(sharedDataDropEnabled){
        sharedTrace.open(simout.resolve(name()+".shared-tag-only.csv"));
        sharedTrace<<"phase,tick,address,source_type,source,sharers,pending,dirty,data_hex\n";
    }
    if(exclusiveDataDrop){
        tagOnlyTrace.open(simout.resolve(name()+".tag-only.csv"));
        tagOnlyTrace<<"phase,tick,address,source_type,source,dirty,index,data_hex\n";
    }
    if(privateResponsibilityEnabled){
        privateTrace.open(simout.resolve(name()+".private-return.csv"));
        privateTrace<<"phase,tick,address,core,shared,private_dirty,remaining,data_hex\n";
    }
    fatal_if(p.read_reuse&&!requestProvenance,"Read-reuse requires actual charged PC/origin provenance");
    if(p.read_reuse){
        readReuse=std::make_unique<pact::ReadReuse>(pact::ReadReuse::Config{
            p.rrd_period,p.rrd_maximum,p.rrd_entries,p.rrd_lanes,p.rrd_confidence});
        readReuseTrace.open(simout.resolve(name()+".read-reuse.csv"));
        readReuseTrace<<"phase,tick,sequence,address,origin,wire_type,wire_bytes,dirty,read,pc_valid,pc,clock,slot,pc32,bucket,confidence,valid,censored\n";
    }
    if(requestProvenance){
        provenanceTrace.open(simout.resolve(name()+".provenance.csv"));
        provenanceTrace<<"phase,tick,sequence,address,source,wire_type,origin,pc_valid,pc,packet_pc_valid,packet_pc\n";
    }
    if(serializeNativeSets){
        coherenceTrace.open(simout.resolve(name()+".coherence-admission.csv"));
        coherenceTrace<<"phase,tick,address,set,blocked_count\n";
    }
    trace.open(simout.resolve(name()+".gate.csv"));
    trace<<"phase,tick,address,token,owner,kind\n";
    retirementTrace.open(simout.resolve(name()+".native-victim-peer.csv"));
    retirementTrace<<"phase,tick,slot,token,target,address,source\n";
    functionalTrace.open(simout.resolve(name()+".coherent-functional.csv"));
    functionalTrace<<"phase,tick,address,source\n";
    if(cleanSupplyReads){
        cleanSupplyTrace.open(simout.resolve(name()+".clean-supply.csv"));
        cleanSupplyTrace<<"phase,tick,address,token,source,source_dirty,inherited_dirty,bytes_equal\n";
    }
    if(cleanSupplyControlOnly){
        cleanControlTrace.open(simout.resolve(name()+".clean-control.csv"));
        cleanControlTrace<<"phase,tick,address,token,source,source_dirty,inherited_dirty,accepted,issue,done\n";
    }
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
        fatal_if(l2.size()!=directory.size()||l1.size()!=cores||!l2.count(llcControllerVersion)||!directory.count(llcControllerVersion),
            "Initial functional binding requires matching actual LLC/directory bank versions and every private L2 peer");
        bindController(l2.at(llcControllerVersion));
        for(auto &[id,peer]:l1)bindFunctionalPeer(peer);
        bindFunctionalPeer(directory.at(llcControllerVersion));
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
    queues={request,response,unblock,nullptr};log("bind-queues",Slot{});
}
void PactSliccGate::bindMemoryInvQueue(MessageBuffer *incoming){
    panic_if(!incoming||queues[3],"Bind the finite directory invalidation queue once");
    queues[3]=incoming;log("bind-memory-inv",Slot{});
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
void PactSliccGate::bindUpperPeer(AbstractController *p){
    panic_if(!p||p->getType()!=MachineType_L0Cache||std::find(upperPeers.begin(),upperPeers.end(),p)!=upperPeers.end(),"Bind distinct actual upper private caches");upperPeers.push_back(p);
}
RequestorID PactSliccGate::functionalRequestor() const {
    panic_if(!controller,"Functional requestor requires real bound controller");
    return controller->getRequestorId();
}
bool PactSliccGate::coldProbe(PacketPtr packet) const {
    return dynamic_cast<PactColdProbe*>(packet->senderState)!=nullptr;
}
void PactSliccGate::assertColdCheckpointFresh() const {
    panic_if(generation||metadataGeneration||provenanceAccessCount||nextMetadataIssue||
        !coherenceIdle()||!readReuseIdle()||cleanControl.live||cleanControlEvent.scheduled()||
        store->inFlight()||pinned||reservedResponses||reservedCommands||backingBlocked||
        flushing||flushScanQueued||flushTagPending||retirementEvent.scheduled(),
        "Cold checkpoint requires pristine native gate/control state");
    for(const auto &s:slots)panic_if(s.live,"Cold checkpoint over live data identity");
    for(const auto &f:flights)panic_if(f.live,"Cold checkpoint over live victim transport");
    for(const auto &q:probes)panic_if(q.live,"Cold checkpoint over live metadata query");
    cache->assertColdCheckpointFresh();
}
bool PactSliccGate::coldCheckpointPrepared() const {
    auto system=dynamic_cast<PactColdRubySystem*>(checkpointSystem);
    return system&&system->prepared()&&drainState()==DrainState::Drained;
}
bool PactSliccGate::coldRestoreValidated() const {
    auto system=dynamic_cast<PactColdRubySystem*>(checkpointSystem);
    return system&&system->restoringCold();
}
bool PactSliccGate::checkpointCapable() const {
    return dynamic_cast<PactCheckpointRubySystem*>(checkpointSystem)||dynamic_cast<PactColdRubySystem*>(checkpointSystem);
}
bool PactSliccGate::checkpointPrepared() const {
    auto system=dynamic_cast<PactCheckpointRubySystem*>(checkpointSystem);
    return (system&&system->prepared()&&drainState()==DrainState::Drained)||coldCheckpointPrepared();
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
    if(coldCheckpointPrepared()) {
        assertColdCheckpointFresh();ClockedObject::serialize(cp);
        paramOut(cp,"pact_cold_fresh",true);return;
    }
    ClockedObject::serialize(cp);paramOut(cp,"generation",generation);paramOut(cp,"metadata_generation",metadataGeneration);
    paramOut(cp,"next_metadata_issue",nextMetadataIssue);
    paramOut(cp,"clean_supply_reads",cleanSupplyReads);
    paramOut(cp,"clean_supply_control_only",cleanSupplyControlOnly);
    paramOut(cp,"request_provenance",requestProvenance);
    paramOut(cp,"provenance_access_count",provenanceAccessCount);
    paramOut(cp,"read_reuse",bool(readReuse));
    if(readReuse){pact::StateWriter w(0x52524431);readReuse->writeState(w);paramOut(cp,"read_reuse_state",pact::stateHex(w.finish()));}
    paramOut(cp,"private_responsibility",privateResponsibilityEnabled);
    paramOut(cp,"force_private_return_data",forcePrivateReturnData);
    paramOut(cp,"exclusive_data_drop",exclusiveDataDrop);
    paramOut(cp,"shared_data_drop",sharedDataDropEnabled);
}
void PactSliccGate::unserialize(CheckpointIn &cp){
    panic_if(!checkpointCapable(),"Bound gate restore requires exact protocol RubySystem");
    if(coldRestoreValidated()) {
        bool fresh=false;paramIn(cp,"pact_cold_fresh",fresh);
        fatal_if(!fresh,"Cold checkpoint gate section is not fresh");
        assertColdCheckpointFresh();ClockedObject::unserialize(cp);return;
    }
    ClockedObject::unserialize(cp);paramIn(cp,"generation",generation);paramIn(cp,"metadata_generation",metadataGeneration);
    paramIn(cp,"next_metadata_issue",nextMetadataIssue);
    bool savedClean=false;optParamIn(cp,"clean_supply_reads",savedClean,false);
    fatal_if(savedClean!=cleanSupplyReads,"Checkpoint clean-supply policy differs");
    bool savedControl=false;optParamIn(cp,"clean_supply_control_only",savedControl,false);
    fatal_if(savedControl!=cleanSupplyControlOnly,"Checkpoint clean-control policy differs");
    bool savedProvenance=false;optParamIn(cp,"request_provenance",savedProvenance,false);
    fatal_if(savedProvenance!=requestProvenance,"Checkpoint request-provenance policy differs");
    optParamIn(cp,"provenance_access_count",provenanceAccessCount,uint64_t(0));
    fatal_if(!requestProvenance&&provenanceAccessCount,"Disabled provenance has a live access counter");
    bool savedReadReuse=false;optParamIn(cp,"read_reuse",savedReadReuse,false);
    fatal_if(savedReadReuse!=bool(readReuse),"Checkpoint read-reuse policy differs");
    if(readReuse){std::string hex;paramIn(cp,"read_reuse_state",hex);auto bytes=pact::stateUnhex(hex);
        pact::StateReader r(bytes,0x52524431);readReuse->readState(r);r.end();}
    bool savedShared=false;optParamIn(cp,"shared_data_drop",savedShared,false);
    fatal_if(savedShared!=sharedDataDropEnabled,"Checkpoint shared data-drop policy differs");
    bool savedDrop=false;optParamIn(cp,"exclusive_data_drop",savedDrop,false);
    fatal_if(savedDrop!=exclusiveDataDrop,"Checkpoint exclusive data-drop policy differs");
    bool savedPrivate=false,savedForce=false;
    optParamIn(cp,"private_responsibility",savedPrivate,false);optParamIn(cp,"force_private_return_data",savedForce,false);
    fatal_if(savedPrivate!=privateResponsibilityEnabled||savedForce!=forcePrivateReturnData,"Checkpoint private-responsibility policy differs");
}
void PactSliccGate::traceProvenance(const char *phase,Addr a,unsigned source,int wire,
    int origin,bool valid,Addr pc,uint64_t sequence,int packetValid,Addr packetPC){
    panic_if(!requestProvenance||origin<0||origin>7||(!valid&&pc),"Invalid actual request provenance");
    provenanceTrace<<phase<<','<<curTick()<<','<<sequence<<','<<a<<','<<source<<','<<wire<<','
        <<origin<<','<<valid<<','<<pc<<','<<packetValid<<','<<packetPC<<'\n';provenanceTrace.flush();
}
void PactSliccGate::bindProvenanceNetwork(Network *network){
    fatal_if(!requestProvenance||provenanceNetworkBound||!controller||!network||
        network->getRubySystem()!=checkpointSystem,"Bind the actual owning provenance NoC exactly once after instantiate");
    bool owns=false;
    for(auto link:network->params().ext_links)owns|=link->params().ext_node==controller;
    fatal_if(!owns||network->params().control_msg_size!=17||network->params().data_msg_size!=64,
        "Request provenance requires actual NoC control/data sizes 17/64 (nine charged header bytes)");
    provenanceNetworkBound=true;
}
void PactSliccGate::stampRequest(PACT_MLC_NATIVE::RequestMsg &out,const RubyRequest &in,bool prefetch){
    if(!requestProvenance)return;
    panic_if(!provenanceNetworkBound,"Bind the actual charged provenance NoC before timing");
    using namespace PACT_MLC_NATIVE;
    panic_if(out.m_Requestor.getType()!=MachineType_L1Cache||unsigned(out.m_Requestor.num)>=cores||
        out.m_PactObserved||out.m_PactAccessID,"Provenance must start from an actual fresh L1 request");
    int origin=4;bool valid=false;Addr pc=0;
    if(!prefetch){
        panic_if(!in.m_pkt||(in.m_pkt->getAddr()&~Addr(63))!=out.m_addr,
            "Mandatory provenance lost its actual CPU packet/address");
        valid=in.m_pkt->req->hasPC();pc=valid?in.m_pkt->req->getPC():0;
        panic_if(in.m_ProgramCounter!=pc,"Ruby PC differs from actual CPU packet");
        if(in.m_Type==RubyRequestType_LD||in.m_Type==RubyRequestType_Load_Linked)origin=1;
        else if(in.m_Type==RubyRequestType_ST||in.m_Type==RubyRequestType_ATOMIC)origin=2;
        else if(in.m_Type==RubyRequestType_IFETCH)origin=3;
        else panic("Unsupported actual mandatory Ruby request origin");
    }
    out.m_PactPC=pc;out.m_PactPCValid=valid;out.m_PactOrigin=origin;
    traceProvenance("L1-send",out.m_addr,out.m_Requestor.num,int(out.m_Type),origin,valid,pc,0,valid,pc);
}
void PactSliccGate::stampMaintenance(PACT_MLC_NATIVE::RequestMsg &out){
    if(!requestProvenance)return;
    panic_if(!provenanceNetworkBound,"Bind the actual charged provenance NoC before timing");
    using namespace PACT_MLC_NATIVE;
    panic_if(out.m_Requestor.getType()!=MachineType_L1Cache||unsigned(out.m_Requestor.num)>=cores||
        out.m_PactObserved||out.m_PactAccessID,"Maintenance provenance requires a fresh actual L1 request");
    out.m_PactPC=0;out.m_PactPCValid=false;out.m_PactOrigin=(out.m_Type==CoherenceRequestType_PUTX||out.m_Type==CoherenceRequestType_PUTS)?5:6;
    traceProvenance("L1-send",out.m_addr,out.m_Requestor.num,int(out.m_Type),out.m_PactOrigin,false,0,0,0,0);
}
PACT_MLC_NATIVE::RequestMsg *PactSliccGate::provenanceRequest(Addr a){
    using namespace PACT_MLC_NATIVE;
    panic_if(!requestProvenance||!provenanceNetworkBound||!queues[0]||!queues[0]->isReady(curTick()),"No real request at provenance observation");
    auto msg=const_cast<RequestMsg*>(dynamic_cast<const RequestMsg*>(queues[0]->peekMsgPtr().get()));
    validateProvenanceRequest(msg,a);return msg;
}
void PactSliccGate::validateProvenanceRequest(const PACT_MLC_NATIVE::RequestMsg *msg,Addr a) const {
    using namespace PACT_MLC_NATIVE;
    panic_if(!msg||msg->m_addr!=a||msg->m_Requestor.getType()!=MachineType_L1Cache||
        unsigned(msg->m_Requestor.num)>=cores||msg->m_PactOrigin<1||msg->m_PactOrigin>6||
        (!msg->m_PactPCValid&&msg->m_PactPC),"Malformed actual L1 provenance at L2");
    auto type=msg->m_Type;int origin=msg->m_PactOrigin;
    bool match=(type==CoherenceRequestType_GETS&&(origin==1||origin==4))||
        (type==CoherenceRequestType_GET_INSTR&&(origin==3||origin==4))||
        (type==CoherenceRequestType_GETX&&(origin==2||origin==4))||
        (type==CoherenceRequestType_UPGRADE&&origin==2)||
        ((type==CoherenceRequestType_PUTX||type==CoherenceRequestType_PUTS)&&origin==5)||
        ((type==CoherenceRequestType_FLUSH||type==CoherenceRequestType_FLUSH_NP||type==CoherenceRequestType_FLUSH_DATA)&&origin==6);
    panic_if(!match||((origin>=4)&&msg->m_PactPCValid),"PC or origin leaked into prefetch/writeback/maintenance");
}
void PactSliccGate::observeRequest(Addr a){
    if(!requestProvenance)return;auto msg=provenanceRequest(a);
    if(msg->m_PactObserved){
        panic_if(!msg->m_PactAccessID||msg->m_PactAccessID>provenanceAccessCount,"Stale L2 provenance replay identity");return;
    }
    panic_if(msg->m_PactAccessID||provenanceAccessCount==std::numeric_limits<uint64_t>::max(),"Provenance access identity exhausted or forged");
    msg->m_PactObserved=true;msg->m_PactAccessID=++provenanceAccessCount;
    traceProvenance("L2-admit",a,msg->m_Requestor.num,int(msg->m_Type),msg->m_PactOrigin,
        msg->m_PactPCValid,msg->m_PactPC,msg->m_PactAccessID);
}
void PactSliccGate::consumeRequest(Addr a){
    if(!requestProvenance)return;auto msg=provenanceRequest(a);
    panic_if(!msg->m_PactObserved||!msg->m_PactAccessID,"L2 request consumed without original provenance admission");
    panic_if(readReuse&&!msg->m_PactRRDServiced,"L2 consumed before actual finite read-reuse service");
    traceProvenance("L2-consume",a,msg->m_Requestor.num,int(msg->m_Type),msg->m_PactOrigin,
        msg->m_PactPCValid,msg->m_PactPC,msg->m_PactAccessID);
}
void PactSliccGate::traceReadReuse(const char *phase,const pact::ReadReuse::Event *e){
    auto msg=readReuseHead;panic_if(!readReuse||!msg,"Read-reuse trace needs actual held message");
    using namespace PACT_MLC_NATIVE;
    bool read=msg->m_Type==CoherenceRequestType_GETS||msg->m_Type==CoherenceRequestType_GET_INSTR||msg->m_Type==CoherenceRequestType_GETX;
    readReuseTrace<<phase<<','<<curTick()<<','<<msg->m_PactAccessID<<','<<msg->m_addr<<','<<msg->m_PactOrigin<<','
        <<int(msg->m_Type)<<','<<Network::MessageSizeType_to_int(msg->m_MessageSize)<<','<<msg->m_Dirty<<','
        <<read<<','<<msg->m_PactPCValid<<','<<msg->m_PactPC<<','<<readReuse->accessClock()<<','
        <<(e?e->slot:0)<<','<<(e?e->pc:0)<<','<<unsigned(e?e->bucket:0)<<','<<unsigned(e?e->confidence:0)<<','
        <<(e?e->valid:false)<<','<<(e?e->censored:false)<<'\n';readReuseTrace.flush();
}
bool PactSliccGate::readReuseReady(Addr a){
    if(!readReuse)return true;using namespace PACT_MLC_NATIVE;
    auto msg=provenanceRequest(a);
    panic_if(!msg->m_PactObserved,"Read-reuse input must have real provenance admission");
    if(msg->m_PactRRDServiced)return true;
    if(readReuseHead){controller->scheduleEvent(Cycles(1));return false;}
    bool read=msg->m_Type==CoherenceRequestType_GETS||msg->m_Type==CoherenceRequestType_GET_INSTR||msg->m_Type==CoherenceRequestType_GETX;
    // Explicit Ruby mapping: GETX is a read-for-ownership, UPGRADE has no data
    // access. Only actual data-bearing L1 returns enter as write placeholders.
    // A clean PUTX's host DataBlk is NOT a free data payload. Memory responses
    // and coherence controls do not create second logical demand accesses.
    bool write=msg->m_MessageSize==MessageSizeType_Writeback_Data;
    readReuseHead=msg;
    if(!read&&!write){traceReadReuse("bypass");msg->m_PactRRDServiced=true;readReuseHead=nullptr;return true;}
    panic_if(!readReuse->accept({read,read&&msg->m_PactPCValid,read?msg->m_PactPC:0}),"Read-reuse one-slot overflow");
    readReuseMessage=queues[0]->peekMsgPtr();
    panic_if(readReuseMessage.get()!=msg,"Read-reuse must retain the actual queued input identity");
    traceReadReuse("accept");schedule(readReuseEvent,clockEdge(Cycles(1)));return false;
}
void PactSliccGate::readReuseStep(){
    using namespace PACT_MLC_NATIVE;
    auto msg=dynamic_cast<RequestMsg*>(readReuseMessage.get());
    panic_if(!requestProvenance||!provenanceNetworkBound||!msg||msg!=readReuseHead||msg->m_PactRRDServiced||
        !msg->m_PactObserved||!msg->m_PactAccessID,"Read-reuse lost held actual message identity");
    validateProvenanceRequest(msg,msg->m_addr);
    bool ready=queues[0]->isReady(curTick());
    auto visible=ready?dynamic_cast<const RequestMsg*>(queues[0]->peekMsgPtr().get()):nullptr;
    if(visible!=msg){
        if(!readReuseReplayTrace.is_open()){
            readReuseReplayTrace.open(simout.resolve(name()+".read-reuse-replay.csv"));
            readReuseReplayTrace<<"tick,held_sequence,held_address,head_ready,visible_sequence,visible_address\n";
        }
        readReuseReplayTrace<<curTick()<<','<<msg->m_PactAccessID<<','<<msg->m_addr<<','<<ready<<','
            <<(visible?visible->m_PactAccessID:0)<<','<<(visible?visible->m_addr:0)<<'\n';readReuseReplayTrace.flush();
    }
    for(auto &e:readReuse->step())traceReadReuse(pact::ReadReuse::name(e.kind),&e);
    if(readReuse->busy()){schedule(readReuseEvent,clockEdge(Cycles(1)));return;}
    msg->m_PactRRDServiced=true;readReuseHead=nullptr;readReuseMessage.reset();controller->scheduleEvent(Cycles(1));
    if(drainState()==DrainState::Draining&&coherenceIdle()&&flushIdle())signalDrainDone();
}
void PactSliccGate::markMissCause(Addr a){
    if(!requestProvenance)return;auto msg=provenanceRequest(a);
    panic_if(!msg->m_PactObserved||!msg->m_PactAccessID,"Miss TBE lost actual provenance admission");
    traceProvenance("L2-miss-cause",a,msg->m_Requestor.num,int(msg->m_Type),msg->m_PactOrigin,
        msg->m_PactPCValid,msg->m_PactPC,msg->m_PactAccessID);
}
void PactSliccGate::observeResponse(Addr a,int owner){
    if(!requestProvenance)return;using namespace PACT_MLC_NATIVE;
    panic_if((owner!=2&&owner!=3)||!queues[owner-1]||!queues[owner-1]->isReady(curTick()),"No actual response at provenance observation");
    auto msg=dynamic_cast<const ResponseMsg*>(queues[owner-1]->peekMsgPtr().get());
    panic_if(!msg||msg->m_addr!=a||msg->m_PactPCValid||msg->m_PactPC||msg->m_PactOrigin,
        "Maintenance response must not masquerade as a CPU instruction");
    traceProvenance(owner==3?"L2-unblock":"L2-response",a,msg->m_Sender.num,int(msg->m_Type),
        msg->m_Type==CoherenceResponseType_MEMORY_DATA?7:6,false,0,0);
}
void PactSliccGate::observeFillCause(Addr a,Tick sequence,int origin,bool valid,Addr pc){
    if(!requestProvenance)return;using namespace PACT_MLC_NATIVE;
    panic_if(!sequence||sequence>provenanceAccessCount||origin<1||origin>4||(!valid&&pc),"Real fill lost its finite first-miss provenance");
    panic_if(!queues[1]||!queues[1]->isReady(curTick()),"No actual memory response for causal provenance");
    auto msg=dynamic_cast<const ResponseMsg*>(queues[1]->peekMsgPtr().get());
    panic_if(!msg||msg->m_addr!=a||msg->m_Type!=CoherenceResponseType_MEMORY_DATA,"Fill provenance requires actual directory memory DATA");
    traceProvenance("L2-fill-cause",a,msg->m_Sender.num,int(msg->m_Type),origin,valid,pc,sequence);
}
void PactSliccGate::sharedNote(int phase,Addr a,const MachineID &source,const NetDest &holders,int pending,bool dirty){
    panic_if(!sharedDataDropEnabled||phase<1||phase>13||pending<0||pending>int(cores),"Invalid actual shared metadata event");
    static const char *names[]={"","custody-granted","data-absent","read-forward","exclusive-collect","exclusive-grant",
        "retire-request","sharer-ack","source-capture","member-return","last-return-request","restored","upgrade-handoff","read-sharer-added"};
    unsigned mask=0;for(unsigned c=0;c<cores;c++)if(holders.isElement(MachineID(MachineType_L1Cache,c)))mask|=1u<<c;
    sharedTrace<<names[phase]<<','<<curTick()<<','<<a<<','<<int(source.getType())<<','<<source.num<<','<<mask<<','<<pending<<','<<dirty<<",\n";
    sharedTrace.flush();
}
void PactSliccGate::maintenanceRow(int phase,Addr a,const MachineID &source,int length,bool dirty,const DataBlock *data){
    static const char *names[]={"","dma-read-request","dma-write-request","directory-invalidation","clean-permission-return",
        "directory-data-capture","ram-read-issued","ram-merged-write","ram-partial-write","dma-read-data","dma-write-ack",
        "l1-flush-request","l2-flush-accepted","l2-flush-ack","l1-flush-complete","ram-owner-write","l1-flush-capture","l1-flush-source","l1-flush-invalidated","ram-complete"};
    panic_if(phase<1||phase>19||length<0||length>64||source.num<0,"Invalid actual maintenance diagnostic");
    if(data)panic_if(data->getBlockSize()!=64,"Maintenance DATA is not an actual full-line message block");
    if(!maintenanceTrace.is_open()){
        maintenanceTrace.open(simout.resolve(name()+".maintenance.csv"));
        maintenanceTrace<<"phase,tick,address,source_type,source,length,dirty,data_hex\n";
    }
    maintenanceTrace<<names[phase]<<','<<curTick()<<','<<a<<','<<int(source.getType())<<','<<source.num<<','<<length<<','<<dirty<<',';
    if(data){static const char hex[]="0123456789abcdef";for(unsigned i=0;i<64;i++){auto b=data->getByte(i);maintenanceTrace<<hex[b>>4]<<hex[b&15];}}
    maintenanceTrace<<'\n';maintenanceTrace.flush();
}
void PactSliccGate::maintenanceNote(int p,Addr a,const MachineID &s,int n){maintenanceRow(p,a,s,n,false,nullptr);}
void PactSliccGate::maintenanceDataNote(int p,Addr a,const MachineID &s,int n,bool d,const DataBlock &b){maintenanceRow(p,a,s,n,d,&b);}
bool PactSliccGate::maintenanceReleased(Addr a) const {
    panic_if(a&63,"Maintenance observation requires a complete line");
    if(!controller||!flushIdle()||cache->hasResident(a))return false;
    auto absent=[](AccessPermission p){return p==AccessPermission_NotPresent||p==AccessPermission_Invalid;};
    if(!absent(controller->getAccessPermission(a)))return false;
    bool directory=false;
    for(auto peer:functionalPeers){
        if(peer->getType()==MachineType_L1Cache&&!absent(peer->getAccessPermission(a)))return false;
        if(peer->getType()==MachineType_Directory){
            directory=true;if(peer->getAccessPermission(a)!=AccessPermission_Read_Write)return false;
            auto queue=peer->getMemReqQueue();if(queue&&!queue->isEmpty())return false;
        }
    }
    return directory;
}
void PactSliccGate::noteFlushRequest(Addr a,const MachineID &source,const RubyRequest &request){
    auto packet=request.m_pkt;
    panic_if(!packet||request.m_Type!=RubyRequestType_FLUSH||
        (!packet->isFlush()&&!packet->isCleanInvalidateRequest())||(packet->getAddr()&~Addr(63))!=a||
        source.getType()!=MachineType_L1Cache||unsigned(source.num)>=cores,
        "Flush provenance requires the actual CPU/recorder packet");
    bool valid=packet->req->hasPC();Addr pc=valid?packet->req->getPC():0;
    panic_if(request.m_ProgramCounter!=pc,"Flush packet and Ruby PC disagree");
    if(!flushPacketTrace.is_open()){
        flushPacketTrace.open(simout.resolve(name()+".flush-packets.csv"));
        flushPacketTrace<<"tick,line_address,core,packet_address,size,command,packet_pc_valid,packet_pc\n";
    }
    flushPacketTrace<<curTick()<<','<<a<<','<<source.num<<','<<packet->getAddr()<<','<<packet->getSize()<<','<<packet->cmdString()<<','<<valid<<','<<pc<<'\n';
    flushPacketTrace.flush();
}
std::string PactSliccGate::maintenanceMemoryHex(Addr a){
    auto bytes=readFlushedMemory(a);std::string result;result.reserve(128);static const char hex[]="0123456789abcdef";
    for(auto b:bytes){result+=hex[b>>4];result+=hex[b&15];}return result;
}
void PactSliccGate::sharedDataNote(int phase,Addr a,const MachineID &source,bool dirty,const DataBlock &data){
    panic_if(!sharedDataDropEnabled||phase<13||phase>16||data.getBlockSize()!=64,"Invalid actual shared DATA event");
    static const char *names[]={"source-upgrade-data-inv","source-held-forward","exclusive-data-grant","shared-data-retained"};
    if(phase==16){
        using namespace PACT_MLC_NATIVE;
        auto msg=dynamic_cast<const ResponseMsg*>(queues[1]->peekMsgPtr().get());
        panic_if(!msg||msg->m_addr!=a||msg->m_Type!=CoherenceResponseType_DATA||msg->m_Sender!=source||
            (msg->m_MessageSize!=MessageSizeType_Response_Data&&msg->m_MessageSize!=MessageSizeType_Writeback_Data)||
            !std::equal(data.getData(0,64),data.getData(0,64)+64,msg->m_DataBlk.getData(0,64)),
            "Retained sharing requires real queued private DATA");
    }
    if(phase==14&&cache->hasResident(a))return;
    panic_if(cache->hasResident(a),"Shared tag-only DATA unexpectedly used canonical storage");
    static constexpr char digits[]="0123456789abcdef";std::string hex;hex.reserve(128);
    for(unsigned i=0;i<64;i++){auto v=data.getByte(i);hex+=digits[v>>4];hex+=digits[v&15];}
    sharedTrace<<names[phase-13]<<','<<curTick()<<','<<a<<','<<int(source.getType())<<','<<source.num<<",0,0,"<<dirty<<','<<hex<<'\n';sharedTrace.flush();
}
void PactSliccGate::retainShared(Addr a,const MachineID &source,bool dirty,const DataBlock &data){
    panic_if(dataBusy(a),"Retained shared DATA cannot inherit a live native frame");
    sharedDataNote(16,a,source,dirty,data);
}
bool PactSliccGate::privateDataRequired(Addr a,bool present) const {
    return privateResponsibilityEnabled&&(forcePrivateReturnData||!present);
}
void PactSliccGate::privateNote(int phase,Addr a,const MachineID &core,bool shared,bool dirty,int remaining){
    if(phase>=9){
        using namespace PACT_MLC_NATIVE;
        panic_if(!exclusiveDataDrop||phase>11,"Tag-only metadata tracing requires enabled actual path");
        const char *name=phase==9?"data-inv-enqueued":phase==10?"directory-ack-retire":shared?"tag-scan-retire":"tag-scan-empty";
        if(phase==10){
            auto msg=dynamic_cast<const ResponseMsg*>(queues[1]->peekMsgPtr().get());
            panic_if(!msg||msg->m_addr!=a||msg->m_Type!=CoherenceResponseType_MEMORY_ACK||msg->m_Sender!=core||
                core!=controller->mapAddressToMachine(a,MachineType_Directory)||!released(a),
                "Tag-only removal requires actual directory ACK and completed timed release");
        }
        tagOnlyTrace<<name<<','<<curTick()<<','<<a<<','<<int(core.getType())<<','<<core.num<<','<<dirty<<','<<remaining<<",\n";
        tagOnlyTrace.flush();return;
    }
    if(!privateResponsibilityEnabled)return;
    panic_if(core.getType()!=MachineType_L1Cache||unsigned(core.num)>=cores||remaining<-1||remaining>int(cores),
        "Private responsibility needs actual bounded L1 identity/metadata");
    const char *name=nullptr;
    switch(phase){case 1:name="L1-held";break;case 2:name="L1-ack-release";break;
        case 3:name="L2-control-ack";break;case 4:name="L2-shared-remove";break;
        case 5:name="L2-data-request";break;case 8:name="L2-data-ack";break;
        default:panic("Unknown private responsibility metadata event");}
    privateTrace<<name<<','<<curTick()<<','<<a<<','<<core.num<<','<<shared<<','<<dirty<<','<<remaining<<",\n";privateTrace.flush();
}
void PactSliccGate::privateDataNote(int phase,Addr a,const MachineID &core,bool dirty,const DataBlock &data){
    if(phase>=9){
        using namespace PACT_MLC_NATIVE;
        panic_if(!exclusiveDataDrop||phase>11||data.getBlockSize()!=64,"Invalid actual tag-only DATA event");
        const char *name=phase==9?"private-data-captured":phase==10?"native-data-restored":"memory-data-enqueued";
        panic_if(cache->hasResident(a)!=(phase==10),"Tag-only DATA phase disagrees with actual physical ownership");
        if(phase==9){
            auto msg=dynamic_cast<const ResponseMsg*>(queues[1]->peekMsgPtr().get());
            panic_if(!msg||msg->m_addr!=a||msg->m_Type!=CoherenceResponseType_DATA||msg->m_Sender!=core||
                msg->m_MessageSize!=MessageSizeType_Writeback_Data||
                !std::equal(data.getData(0,64),data.getData(0,64)+64,msg->m_DataBlk.getData(0,64)),
                "Missing LLC retirement image requires actual private DATA bytes");
        }
        if(phase==10){auto s=find(a);panic_if(!s||s->kind!=Kind::Write||!store->ready(a,s->token),
            "Tag-only reinstall before actual native programming");}
        static constexpr char digits[]="0123456789abcdef";std::string hex;hex.reserve(128);
        for(unsigned i=0;i<64;i++){auto value=data.getByte(i);hex+=digits[value>>4];hex+=digits[value&15];}
        tagOnlyTrace<<name<<','<<curTick()<<','<<a<<','<<int(core.getType())<<','<<core.num<<','<<dirty<<",-1,"<<hex<<'\n';
        tagOnlyTrace.flush();return;
    }
    panic_if(!privateResponsibilityEnabled||core.getType()!=MachineType_L1Cache||unsigned(core.num)>=cores,
        "Private data event lacks actual retained L1 source");
    const char *name=phase==6?"L1-data-send":phase==7?"L2-data-programmed":nullptr;
    panic_if(!name,"Unknown private data event");
    if(phase==7){
        using namespace PACT_MLC_NATIVE;
        auto msg=dynamic_cast<const ResponseMsg*>(queues[1]->peekMsgPtr().get());auto slot=find(a);
        panic_if(!msg||msg->m_addr!=a||msg->m_Type!=CoherenceResponseType_RETURN_DATA||msg->m_Sender!=core||
            !slot||slot->kind!=Kind::Write||!store->ready(a,slot->token)||msg->m_Dirty!=dirty,
            "Private return ACK precedes actual data-bearing native programming");
    }
    static constexpr char digits[]="0123456789abcdef";std::string hex;hex.reserve(128);
    for(unsigned i=0;i<64;i++){auto value=data.getByte(i);hex+=digits[value>>4];hex+=digits[value&15];}
    privateTrace<<name<<','<<curTick()<<','<<a<<','<<core.num<<",-1,"<<dirty<<",-1,"<<hex<<'\n';privateTrace.flush();
}
bool PactSliccGate::privateReturnWrite(Addr a,const DataBlock &data,bool inherited,const MachineID &source){
    using namespace PACT_MLC_NATIVE;
    panic_if(!privateResponsibilityEnabled||!queues[1]||!queues[1]->isReady(curTick()),"Private return requires actual response input");
    auto msg=dynamic_cast<const ResponseMsg*>(queues[1]->peekMsgPtr().get());
    panic_if(!msg||msg->m_addr!=a||msg->m_Type!=CoherenceResponseType_RETURN_DATA||msg->m_Sender!=source||
        msg->m_MessageSize!=MessageSizeType_Writeback_Data||msg->m_PactPCValid||msg->m_PactPC||msg->m_PactOrigin,
        "Private return requires real charged TBE DATA, never control-only hidden payload");
    return prepare(a,2,Kind::Write,&data,false,inherited||msg->m_Dirty);
}
unsigned PactSliccGate::functionalControl(PacketPtr p){
    auto marker=dynamic_cast<FunctionalMarker*>(p->senderState);
    if(!marker)return 0;
    panic_if(marker->mode!=1&&marker->mode!=2,"Invalid functional control phase");
    return marker->mode;
}
void PactSliccGate::requireFunctionalIdle(){
    panic_if(!coherenceIdle(),"Functional/checkpoint access over live coherence admission");
    panic_if(!readReuseIdle(),"Functional/checkpoint access over pending read-reuse service");
    panic_if(cleanControl.live||cleanControlEvent.scheduled(),"Functional/checkpoint access over pending clean control");
    panic_if(drainState()!=DrainState::Drained||store->inFlight()||pinned||
        reservedResponses||reservedCommands||backingBlocked,
        "Coherent functional access requires drain before debug operation");
    for(const auto &s:slots)panic_if(s.live,"Functional access over live data identity");
    for(const auto &f:flights)panic_if(f.live,"Functional access over live victim transport");
    for(const auto &q:probes)panic_if(q.live,"Functional access over live metadata query");
    unsigned l1=0,directory=0;
    for(auto peer:functionalPeers){l1+=peer->getType()==MachineType_L1Cache;directory+=peer->getType()==MachineType_Directory;}
    panic_if(!upperPeers.empty()&&upperPeers.size()!=cores,"Bind all actual upper private peers");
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
    if(cache->hasResident(address))cache->protocolFunctionalRelease(address,this);
    else {
        auto e=llcTags?dynamic_cast<PACT_MLC_NATIVE::L2Cache_Entry*>(llcTags->lookup(address)):nullptr;
        panic_if(!exclusiveDataDrop||!e||e->m_DataPresent||(e->m_CacheState!=PACT_MLC_NATIVE::L2Cache_State_MT&&
                !(sharedDataDropEnabled&&e->m_CacheState==PACT_MLC_NATIVE::L2Cache_State_SS)),
            "Functional release has neither native data nor actual tag-only custody");
    }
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
bool PactSliccGate::coherenceIdle() const {
    return std::none_of(coherenceLeases.begin(),coherenceLeases.end(),
                        [](const CoherenceLease &x){return x.live;});
}
bool PactSliccGate::coherenceReady(Addr a,int owner,bool stable){
    if(!serializeNativeSets||!stable)return true; // Returns/ACK/unblocks escape.
    const auto set=cache->nativeSet(a);bool empty=false,own=false,conflict=false;
    for(const auto &x:coherenceLeases){
        empty|=!x.live;
        if(x.live){own|=x.address==a;conflict|=x.address!=a&&cache->nativeSet(x.address)==set;}
    }
    // Native service may have started before a successful coherence state
    // transition. It occupies this set too, including writebacks without TBE.
    for(const auto &x:slots)if(x.live&&x.address!=a&&cache->nativeSet(x.address)==set){
        // A tag replacement reads its victim under the ORIGINAL target's
        // actual queue head. Rechecking target admission must let that same
        // message consume its own completion. Other messages stay excluded.
        auto q=queues.at(owner-1);
        bool held=admissionVictimHeadEscape&&x.owner==owner&&q&&q->isReady(curTick())&&q->peekMsgPtr().get()==x.head;
        if(held){coherenceHeadTrace<<curTick()<<','<<a<<','<<x.address<<','<<owner<<','<<x.token<<'\n';coherenceHeadTrace.flush();}
        else conflict=true;
    }
    if(cleanControl.live&&cleanControl.address!=a&&cache->nativeSet(cleanControl.address)==set)conflict=true;
    if(!conflict&&(own||empty))return true;
    ++coherenceBlocked;
    if(coherenceBlocked<=32){coherenceTrace<<"blocked,"<<curTick()<<','<<a<<','<<set<<','<<coherenceBlocked<<'\n';coherenceTrace.flush();}
    yieldHead(owner);return false; // Preserve queued input and pay retry cycle.
}
void PactSliccGate::coherenceState(Addr a,bool stable){
    if(!serializeNativeSets)return;
    auto own=std::find_if(coherenceLeases.begin(),coherenceLeases.end(),
                         [a](const CoherenceLease &x){return x.live&&x.address==a;});
    if(stable){
        if(own==coherenceLeases.end())return;
        own->live=false;
        coherenceTrace<<"release,"<<curTick()<<','<<a<<','<<cache->nativeSet(a)<<','<<coherenceBlocked<<'\n';coherenceTrace.flush();
        if(controller)controller->scheduleEvent(Cycles(1));
        if(drainState()==DrainState::Draining&&drain()==DrainState::Drained)signalDrainDone();
        return;
    }
    if(own!=coherenceLeases.end())return;
    for(const auto &x:coherenceLeases)panic_if(x.live&&cache->nativeSet(x.address)==cache->nativeSet(a),
        "Conflicting native set coherence transaction passed admission");
    auto empty=std::find_if(coherenceLeases.begin(),coherenceLeases.end(),
                           [](const CoherenceLease &x){return !x.live;});
    panic_if(empty==coherenceLeases.end(),"Finite coherence admission exhausted");
    *empty=CoherenceLease{true,a};
    coherenceTrace<<"acquire,"<<curTick()<<','<<a<<','<<cache->nativeSet(a)<<','<<coherenceBlocked<<'\n';coherenceTrace.flush();
}
bool PactSliccGate::permits(Addr a,int owner){
    if(frozen(a)){yieldHead(owner);return false;}
    if(reservedResponses){
        if(!outResponse->areNSlotsAvailable(reservedResponses+1,curTick())){
            yieldHead(owner);return false;
        }
    }
    if(cleanControl.live&&cleanControl.address==a){
        if(owner==2&&queues[1]->peekMsgPtr().get()==cleanControl.head)return true;
        yieldHead(owner);return false;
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
    panic_if(flushing&&!(kind==Kind::Release&&owner==2&&flushTagPending&&a==flushTagAddress),
        "Timed flush permits only its actual tag-only directory ACK release");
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
    *empty=Slot{true,kind==Kind::Release||kind==Kind::CleanSupply,false,a,token,owner,kind,queues.at(owner-1)->peekMsgPtr().get()};
    if(kind==Kind::Read)accepted=store->submitRead(a,token);
    else if(kind==Kind::Write)accepted=store->submitWrite(a,token,*data,semantic,dirty);
    else if(kind==Kind::CleanSupply)accepted=store->submitCleanSupply(a,token);
    else accepted=store->submitRelease(a,token);
    if(!accepted){empty->live=false;controller->scheduleEvent(Cycles(1));return false;}
    log("submit",*empty);return false;
}
bool PactSliccGate::cleanSupply(Addr a,int owner,const DataBlock &incoming,bool inheritedDirty){
    if(!cleanSupplyReads)return prepare(a,owner,Kind::Write,&incoming,false,inheritedDirty);
    using namespace PACT_MLC_NATIVE;
    panic_if(owner!=2||!queues[1],"Clean supply requires the actual response input");
    auto msg=dynamic_cast<const ResponseMsg*>(queues[1]->peekMsgPtr().get());
    panic_if(!msg||msg->m_addr!=a||msg->m_Type!=CoherenceResponseType_DATA||msg->m_Dirty||
        msg->m_Sender.getType()!=MachineType_L1Cache||unsigned(msg->m_Sender.num)>=cores,
        "Clean supply requires actual clean L1 DATA, never a fill/dirty reply");
    if(cleanSupplyControlOnly){
        if(cleanControl.live){
            if(cleanControl.address!=a||cleanControl.head!=msg){yieldHead(2);return false;}
            panic_if(cleanControl.inheritedDirty!=inheritedDirty,"Clean control changed inherited dirty responsibility");
            if(!cleanControl.ready)return false;
            // Inclusion is an assertion-only model invariant. No data are
            // fetched and no equality test selects this control completion.
            panic_if(!cache->hasResident(a),"Clean control lost inclusive native tag");
            if(!cleanControl.validated){cleanControl.validated=true;traceCleanControl("validated");}
            return true;
        }
        panic_if(find(a)||flushing||cleanControlEvent.scheduled(),"Clean control overlaps incompatible native/flush state");
        panic_if(!cache->hasResident(a),"Clean control has no inclusive native tag");
        panic_if(generation==std::numeric_limits<uint64_t>::max(),"SLICC gate token exhausted");
        cleanControl={};cleanControl.live=true;cleanControl.address=a;cleanControl.token=++generation;
        cleanControl.head=msg;cleanControl.accepted=curTick();cleanControl.inheritedDirty=inheritedDirty;
        // Share the existing finite metadata issue timeline with Query,
        // Drop and Keep. One service cycle, then the real consumer wakeup.
        nextMetadataIssue=std::max(nextMetadataIssue,clockEdge(Cycles(0)))+clockPeriod();
        cleanControl.issue=nextMetadataIssue;cleanControl.done=cleanControl.issue+clockPeriod();
        traceCleanControl("start");schedule(cleanControlEvent,cleanControl.issue);return false;
    }
    bool fresh=!find(a);bool ready=prepare(a,owner,Kind::CleanSupply,nullptr,false,false);
    auto slot=find(a);
    if(fresh&&slot){
        cleanSupplyTrace<<"start,"<<curTick()<<','<<a<<','<<slot->token<<','<<msg->m_Sender.num<<",0,"<<inheritedDirty<<",-1\n";
        cleanSupplyTrace.flush();
    }
    if(ready&&!slot->nativeAck){
        // Conformance assertion, not an equality-based placement decision:
        // selection used ONLY the actual clean private reply. The native read
        // already paid array/ECC/decode/protected TBE/response ports. This
        // observer catches any violation of the coherence clean-copy contract.
        auto canonical=store->getData(a,slot->token);
        panic_if(!std::equal(canonical.getData(0,64),canonical.getData(0,64)+64,msg->m_DataBlk.getData(0,64))||
            !std::equal(incoming.getData(0,64),incoming.getData(0,64)+64,msg->m_DataBlk.getData(0,64)),
            "Clean private DATA differs from the actual decoded canonical array");
        slot->nativeAck=true;
        cleanSupplyTrace<<"validated,"<<curTick()<<','<<a<<','<<slot->token<<','<<msg->m_Sender.num<<",0,"<<inheritedDirty<<",1\n";
        cleanSupplyTrace.flush();log("clean-supply-validated",*slot);
    }
    return ready;
}
bool PactSliccGate::cleanSupplyAuthorized(uint64_t a,uint64_t ticket){
    auto slot=find(a);
    if(!cleanSupplyReads||cleanSupplyControlOnly||!slot||slot->kind!=Kind::CleanSupply||!slot->authorized||slot->token!=ticket)return false;
    using namespace PACT_MLC_NATIVE;
    // The held message cannot be dequeued while its own native operation is
    // pending. A different reanalyzed head may temporarily precede it.
    auto msg=dynamic_cast<const ResponseMsg*>(slot->head);
    panic_if(!msg||msg->m_addr!=a||msg->m_Type!=CoherenceResponseType_DATA||msg->m_Dirty||
        msg->m_Sender.getType()!=MachineType_L1Cache||unsigned(msg->m_Sender.num)>=cores,
        "Clean supply authority lost its actual private response identity");
    cleanSupplyTrace<<"authorized,"<<curTick()<<','<<a<<','<<ticket<<','<<msg->m_Sender.num<<",0,-1,-1\n";
    cleanSupplyTrace.flush();return true;
}
void PactSliccGate::traceCleanControl(const char *phase){
    using namespace PACT_MLC_NATIVE;
    auto msg=dynamic_cast<const ResponseMsg*>(cleanControl.head);
    panic_if(!cleanControl.live||!msg||msg->m_addr!=cleanControl.address||msg->m_Dirty||
        msg->m_Type!=CoherenceResponseType_DATA||msg->m_Sender.getType()!=MachineType_L1Cache||
        unsigned(msg->m_Sender.num)>=cores,"Clean control lost actual clean private source");
    cleanControlTrace<<phase<<','<<curTick()<<','<<cleanControl.address<<','<<cleanControl.token<<','
        <<msg->m_Sender.num<<",0,"<<cleanControl.inheritedDirty<<','<<cleanControl.accepted<<','
        <<cleanControl.issue<<','<<cleanControl.done<<'\n';cleanControlTrace.flush();
}
void PactSliccGate::cleanControlStep(){
    panic_if(!cleanSupplyControlOnly||!cleanControl.live||cleanControl.ready,"Unowned clean-control event");
    if(!cleanControl.issued){
        panic_if(curTick()!=cleanControl.issue,"Clean-control metadata issue time changed");
        cleanControl.issued=true;traceCleanControl("issue");schedule(cleanControlEvent,cleanControl.done);return;
    }
    panic_if(curTick()!=cleanControl.done||!cache->hasResident(cleanControl.address),"Clean-control completion/inclusion mismatch");
    cleanControl.ready=true;traceCleanControl("ready");controller->scheduleEvent(Cycles(1));
}
void PactSliccGate::diagnosticControlMisuse(unsigned mode){
    panic_if(!cleanControl.live,"Diagnostic requires an actual pending clean control");
    if(mode==1){data(cleanControl.address);panic("Control data diagnostic was accepted");}
    if(mode==2){panic_if(cleanControl.ready,"Diagnostic requires unfinished control");consume(cleanControl.address);panic("Early control consume was accepted");}
    if(mode==3){
        using namespace PACT_MLC_NATIVE;
        auto msg=const_cast<ResponseMsg*>(dynamic_cast<const ResponseMsg*>(cleanControl.head));
        panic_if(!msg,"No actual queued reply for source fault diagnostic");msg->m_Dirty=true;
        cleanSupply(cleanControl.address,2,msg->m_DataBlk,cleanControl.inheritedDirty);
        panic("Dirty control source was accepted");
    }
    panic("Unknown control misuse diagnostic");
}
bool PactSliccGate::ready(Addr a){
    if(cleanControl.live&&cleanControl.address==a)return cleanControl.ready&&cleanControl.validated;
    auto s=find(a);return s&&store->ready(a,s->token);
}
DataBlock PactSliccGate::data(Addr a){
    panic_if(cleanControl.live&&cleanControl.address==a,"Control-only clean completion has no data payload");
    auto s=find(a);panic_if(!s||s->kind==Kind::Release,"SLICC data has no live physical completion");
    return store->getData(a,s->token);
}
void PactSliccGate::consume(Addr a){
    if(cleanControl.live&&cleanControl.address==a){
        panic_if(!cleanControl.ready||!cleanControl.validated||cleanControlEvent.scheduled(),
            "Control-only clean completion consumed before real metadata completion");
        // The real response was dequeued by the SLICC action before this
        // callback. Do not dereference its old Message pointer after pop.
        cleanControlTrace<<"consume,"<<curTick()<<','<<a<<','<<cleanControl.token<<",-1,0,"
            <<cleanControl.inheritedDirty<<','<<cleanControl.accepted<<','<<cleanControl.issue<<','<<cleanControl.done<<'\n';
        cleanControlTrace.flush();cleanControl={};invalidateQueries(a);controller->scheduleEvent(Cycles(1));
        if(drainState()==DrainState::Draining&&coherenceIdle()&&flushIdle())signalDrainDone();return;
    }
    for(auto &q:probes)if(q.live&&q.target==a)q.live=false;
    if(pinned&&pinnedVictim==a)pinned=false;
    auto s=find(a);if(!s)return;
    panic_if(s->kind==Kind::CleanSupply&&!s->nativeAck,"Consuming clean supply without actual canonical-read conformance check");
    panic_if(!store->ready(a,s->token)||(s->kind==Kind::Release&&(!s->nativeAck||s->authorized)),
        "SLICC transition retired before actual native completion /accepted release ACK");
    log("consume",*s);store->retire(a,s->token);s->live=false;
    // A different port may be waiting on this address. It must re-evaluate
    // metadata after the completed transition, not inherit a cached decision.
    controller->scheduleEvent(Cycles(1));
    if(drainState()==DrainState::Draining&&!store->inFlight()&&!cleanControl.live&&!cleanControlEvent.scheduled()&&readReuseIdle()&&coherenceIdle())signalDrainDone();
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
        if(!q.usable[i]||frozen(q.addresses[i])||dataBusy(q.addresses[i])){q.live=false;return std::nullopt;}
        auto r=q.rows[i];r.dirty|=proposals[i].dirty;r.retained=proposals[i].retained;
        r.dataOnly=exclusiveDataDrop&&proposals[i].dataOnlyEligible&&proposals.size()==1&&
            !r.retained&&((r.owner.has_value()&&!r.sharers)||(sharedDataDropEnabled&&!r.owner&&r.sharers));
        panic_if(r.retained&&proposals.size()!=1,"Retained restore freezes exactly one sibling");
        if(!r.dataOnly&&(r.sharers||r.owner))++invMessages;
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
    auto &f=flights.at(slot);panic_if(!f.live||f.token!=token||f.started,"SLICC native retirement start token mismatch");
    f.started=true;
    for(unsigned i=0;i<f.count;i++){
        const auto &r=f.victims[i].resident;
        if(r.dataOnly){
            retirementLog(r.owner?"data-only-custody-granted":"shared-data-only-custody-granted",f,r.address,r.custodian());
            if(!r.owner){NetDest holders(rs);for(unsigned c=0;c<cores;c++)if(r.sharers&(1u<<c))holders.add(MachineID(MachineType_L1Cache,c));
                sharedNote(1,r.address,MachineID(MachineType_L1Cache,r.custodian()),holders,holders.count(),r.dirty);}
            continue;
        }
        if(!r.sharers&&!r.owner)continue;
        auto msg=std::make_shared<RequestMsg>(curTick(),rs->getBlockSizeBytes(),rs);
        msg->m_addr=r.address;msg->m_Type=CoherenceRequestType_NATIVE_INV;msg->m_Requestor=controller->getMachineID();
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
        auto &v=f.victims[i];panic_if(v.resident.retained||!v.sent||!v.notified||v.packet,"Physical destruction before actual directory reply");
        auto msg=std::make_shared<NativeCmd>(curTick(),rs->getBlockSizeBytes(),rs);
        msg->m_addr=v.resident.address;msg->m_slot=slot;msg->m_token=token;msg->m_Type=NativeCmdType_Drop;
        panic_if(!reservedCommands,"Native tag removal lost reserved command credit");--reservedCommands;
        nextMetadataIssue=std::max(nextMetadataIssue,curTick())+clockPeriod();
        commands->enqueue(msg,curTick(),nextMetadataIssue-curTick(),false,false);
    }
    f.destroyAuthorized=true;controller->scheduleEvent(Cycles(1));
}
void PactSliccGate::retentionDecline(unsigned slot,uint64_t token){
    auto &f=flights.at(slot);auto &v=f.victims[0];
    panic_if(!f.live||f.token!=token||f.count!=1||f.started||f.destroyAuthorized||!v.resident.retained||
        v.packet||v.sent||v.notified,"Invalid pre-recall retained selection");
    v.resident.retained=false;retirementLog("keep-selection-exit",f,v.resident.address);
}
void PactSliccGate::retentionAbandon(unsigned slot,uint64_t token){
    auto &f=flights.at(slot);auto &v=f.victims[0];
    panic_if(!f.live||f.token!=token||f.count!=1||f.destroyAuthorized||!v.resident.retained||
        v.resident.owner||v.resident.sharers||v.packet||v.sent,"Invalid retained-to-exit handoff");
    v.resident.retained=false;retirementLog("keep-fallback-exit",f,v.resident.address);
}
void PactSliccGate::retentionFinish(unsigned slot,uint64_t token){
    using namespace PACT_MLC_NATIVE;
    auto &f=flights.at(slot);auto &v=f.victims[0];
    panic_if(!f.live||f.token!=token||f.count!=1||f.destroyAuthorized||!v.resident.retained||
        v.resident.owner||v.resident.sharers||v.packet||v.sent||!reservedResponses||!reservedCommands,
        "Retained metadata before complete actual recall / protected physical commit");
    // Exit credit remains reserved until this point: RAW fallback must not
    // allocate a new resource while holding the physical tile reservation.
    --reservedResponses;--reservedCommands;f.destroyAuthorized=true;
    auto rs=controller->params().ruby_system;
    auto msg=std::make_shared<NativeCmd>(curTick(),rs->getBlockSizeBytes(),rs);
    msg->m_addr=v.resident.address;msg->m_slot=slot;msg->m_token=token;msg->m_Type=NativeCmdType_Keep;
    nextMetadataIssue=std::max(nextMetadataIssue,curTick())+clockPeriod();
    commands->enqueue(msg,curTick(),nextMetadataIssue-curTick(),false,false);
    retirementLog("keep-enqueued",f,v.resident.address);controller->scheduleEvent(Cycles(1));
}
void PactSliccGate::dataOnlyFinish(unsigned slot,uint64_t token){
    using namespace PACT_MLC_NATIVE;
    auto &f=flights.at(slot);auto &v=f.victims[0];
    panic_if(!exclusiveDataDrop||!f.live||f.token!=token||f.count!=1||!f.started||f.destroyAuthorized||
        !v.resident.dataOnly||(!v.resident.owner&&!v.resident.sharers)||v.packet||v.sent||
        cache->hasResident(v.resident.address)||!reservedResponses||!reservedCommands,
        "Data-only metadata before actual physical removal / frozen exclusive custody");
    --reservedResponses;--reservedCommands;f.destroyAuthorized=true;
    auto rs=controller->params().ruby_system;
    auto msg=std::make_shared<NativeCmd>(curTick(),rs->getBlockSizeBytes(),rs);
    msg->m_addr=v.resident.address;msg->m_slot=slot;msg->m_token=token;msg->m_Type=NativeCmdType_DataAbsent;
    nextMetadataIssue=std::max(nextMetadataIssue,curTick())+clockPeriod();
    commands->enqueue(msg,curTick(),nextMetadataIssue-curTick(),false,false);
    retirementLog("data-absent-enqueued",f,v.resident.address,v.resident.custodian());
    controller->scheduleEvent(Cycles(1));
}
bool PactSliccGate::canMarkAbsent(Addr a,int slot,Tick token){
    auto &f=flights.at(slot);if(!exclusiveDataDrop||!f.live||!f.destroyAuthorized||f.token!=token||f.count!=1)return false;
    const auto &v=f.victims[0];return v.resident.dataOnly&&v.resident.address==a&&(v.resident.owner||v.resident.sharers)&&
        !v.removed&&!v.sent&&!v.packet&&!cache->hasResident(a);
}
void PactSliccGate::dataMarkedAbsent(Addr a,int slot,Tick token){
    panic_if(!canMarkAbsent(a,slot,token),"Tag-only metadata lacks actual exclusive custody / physical commit");
    auto &f=flights.at(slot);f.victims[0].removed=true;
    invalidateQueries(a);retirementLog("data-absent-published",f,a,f.victims[0].resident.custodian());f.live=false;
    cache->retentionComplete(slot,token);controller->scheduleEvent(Cycles(1));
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
bool PactSliccGate::canKeep(Addr a,int slot,Tick token){
    auto &f=flights.at(slot);if(!f.live||!f.destroyAuthorized||f.token!=token||f.count!=1)return false;
    auto &v=f.victims[0];return v.resident.address==a&&v.resident.retained&&!v.removed&&
        !v.resident.owner&&!v.resident.sharers&&!v.packet&&!v.sent;
}
bool PactSliccGate::keptDirty(Addr a,int slot,Tick token){
    panic_if(!canKeep(a,slot,token),"Retained dirty state has no completed physical commit");
    return flights.at(slot).victims[0].resident.dirty;
}
void PactSliccGate::tagKept(Addr a,int slot,Tick token){
    panic_if(!canKeep(a,slot,token),"Retained metadata has no complete recall / physical restore");
    auto &f=flights.at(slot);f.victims[0].removed=true;
    invalidateQueries(a);retirementLog("tag-kept",f,a);f.live=false;
    cache->retentionComplete(slot,token);controller->scheduleEvent(Cycles(1));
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
        if(!live&&!cleanControl.live&&!cleanControlEvent.scheduled()&&readReuseIdle()&&coherenceIdle())signalDrainDone();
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
void PactSliccGate::beginFlush(){
    requireFunctionalIdle();panic_if(flushing,"Overlapping coherent timed flush");flushing=true;
    flushTagIndex=0;flushScanQueued=false;flushTagPending=false;flushTagAddress=0;
}
pact::Line PactSliccGate::readFlushedMemory(Addr address){
    requireFunctionalIdle();panic_if(flushing||!flushIdle()||cache->hasResident(address),"Memory oracle before physical flush completion");
    auto absent=[](AccessPermission p){return p==AccessPermission_NotPresent||p==AccessPermission_Invalid;};
    panic_if(!absent(controller->getAccessPermission(address)),"Flushed line still has actual L2 tag");
    AbstractController *directory=nullptr;
    for(auto peer:functionalPeers){
        if(peer->getType()==MachineType_L1Cache)
            panic_if(!absent(peer->getAccessPermission(address)),"Flushed line still has private cache responsibility");
        else if(peer->getType()==MachineType_Directory)directory=peer;
    }
    for(auto p:upperPeers)panic_if(!absent(p->getAccessPermission(address)),"Flushed line still present in actual upper private cache");
    panic_if(!directory,"Flush oracle lacks actual memory controller");
    auto memoryQueue=directory->getMemReqQueue();
    panic_if(memoryQueue&&!memoryQueue->isEmpty(),"Flush oracle cannot forward data from pending memory messages");
    Packet packet(std::make_shared<Request>(address,64,0,functionalRequestor()),MemCmd::ReadReq);packet.allocate();
    directory->functionalMemoryRead(&packet);pact::Line result;
    std::copy_n(packet.getConstPtr<uint8_t>(),64,result.begin());return result;
}
bool PactSliccGate::flushIdle() const {
    if(flushScanQueued||!coherenceIdle())return false;
    if(!readReuseIdle())return false;
    if(cleanControl.live||cleanControlEvent.scheduled())return false;
    if(store->inFlight()||pinned||reservedResponses||reservedCommands||backingBlocked||retirementEvent.scheduled())return false;
    for(const auto &s:slots)if(s.live)return false;
    for(const auto &f:flights)if(f.live)return false;
    for(const auto &q:probes)if(q.live)return false;
    return true;
}
bool PactSliccGate::flushTagsReady(){
    using namespace PACT_MLC_NATIVE;
    panic_if(!flushing,"Logical flush scan outside actual timed flush");
    if(!exclusiveDataDrop)return flushIdle();
    if(!flushIdle())return false;
    if(flushTagPending){
        auto p=controller->getAccessPermission(flushTagAddress);
        if(p!=AccessPermission_NotPresent&&p!=AccessPermission_Invalid)return false;
        flushValidateAbsent(flushTagAddress);
        flushTagPending=false;++flushTagIndex;
    }
    if(flushTagIndex==unsigned(llcTags->getNumBlocks()))return true;
    if(!commands->areNSlotsAvailable(1,curTick()))return false;
    auto rs=controller->params().ruby_system;
    auto msg=std::make_shared<NativeCmd>(curTick(),rs->getBlockSizeBytes(),rs);
    msg->m_addr=0;msg->m_slot=flushTagIndex;msg->m_token=0;msg->m_Type=NativeCmdType_Scan;
    nextMetadataIssue=std::max(nextMetadataIssue,curTick())+clockPeriod();
    commands->enqueue(msg,curTick(),nextMetadataIssue-curTick(),false,false);
    flushScanQueued=true;controller->scheduleEvent(Cycles(1));return false;
}
Addr PactSliccGate::scanAddress(int index){
    panic_if(!flushing||!exclusiveDataDrop||!flushScanQueued||index<0||unsigned(index)!=flushTagIndex||
        index>=llcTags->getNumBlocks(),"Invalid finite LLC tag scan identity");
    return llcTags->getAddressAtIdx(index);
}
bool PactSliccGate::scanTag(int index){
    using namespace PACT_MLC_NATIVE;
    Addr a=scanAddress(index);auto entry=llcTags->lookup(a);
    // getAddressAtIdx uses zero as its absent sentinel. Check the actual way,
    // preserving the valid physical address zero without duplicate scans.
    if(!entry||entry->getSet()*llcTags->getCacheAssoc()+entry->getWay()!=index||
        entry->m_Permission==AccessPermission_Invalid||entry->m_Permission==AccessPermission_NotPresent)return false;
    auto e=dynamic_cast<L2Cache_Entry*>(entry);
    panic_if(!e||(e->m_CacheState!=L2Cache_State_MT&&!(sharedDataDropEnabled&&e->m_CacheState==L2Cache_State_SS))||e->m_DataPresent||cache->hasResident(a),
        "Physical flush left a tag outside admitted exclusive tag-only custody");
    return true;
}
void PactSliccGate::scanComplete(int index,bool retiring,Addr a){
    scanAddress(index);panic_if(flushTagPending,"Overlapping tag-only retirement");
    flushScanQueued=false;
    privateNote(11,a,controller->getMachineID(),retiring,false,index);
    if(retiring){
        flushTagPending=true;flushTagAddress=a;
        retirementTrace<<"tag-only-flush-start,"<<curTick()<<','<<index<<",0,0,"<<a<<",8\n";
    }else ++flushTagIndex;
    retirementTrace.flush();controller->scheduleEvent(Cycles(1));
}
void PactSliccGate::endFlush(){
    panic_if(!flushing||!flushIdle(),"Timed flush ended before protocol metadata/ACK completion");flushing=false;
}
void PactSliccGate::flushValidateAbsent(uint64_t address){
    // Assertion-only observation after real tag-drop/ACK completion. This
    // cannot supply data, alter placement or bypass a timed protocol action.
    panic_if(!flushing||!flushIdle()||cache->hasResident(address),"Flush line still has native responsibility");
    auto absent=[](AccessPermission p){return p==AccessPermission_NotPresent||p==AccessPermission_Invalid;};
    panic_if(!absent(controller->getAccessPermission(address)),"Flush left an actual L2 copy");
    for(auto peer:functionalPeers)if(peer->getType()==MachineType_L1Cache)
        panic_if(!absent(peer->getAccessPermission(address)),"Flush left an actual private copy");
}
DrainState PactSliccGate::drain(){
    if(!coherenceIdle())return DrainState::Draining;
    if(!readReuseIdle())return DrainState::Draining;
    if(cleanControl.live||cleanControlEvent.scheduled())return DrainState::Draining;
    for(const auto &f:flights)if(f.live)return DrainState::Draining;
    if(backingBlocked||retirementEvent.scheduled())return DrainState::Draining;
    for(const auto &s:slots)if(s.live)return DrainState::Draining;
    return DrainState::Drained;
}
}

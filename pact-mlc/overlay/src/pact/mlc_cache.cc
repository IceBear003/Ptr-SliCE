#include "pact/mlc_cache.hh"
#include "pact/write_info.hh"
#include "pact/release_info.hh"
#include "base/logging.hh"
#include "base/output.hh"
#include "sim/serialize.hh"
#include <algorithm>
#include <cstring>
namespace gem5 {
PactMlcCache::Stats::Stats(statistics::Group *p):statistics::Group(p),
 ADD_STAT(reads,statistics::units::Count::get(),"Read requests"),
 ADD_STAT(writes,statistics::units::Count::get(),"Write requests"),
 ADD_STAT(hits,statistics::units::Count::get(),"Logical hits"),
 ADD_STAT(misses,statistics::units::Count::get(),"Logical misses"),
 ADD_STAT(retries,statistics::units::Count::get(),"Admission backpressure"),
 ADD_STAT(evictions,statistics::units::Count::get(),"Owner evictions"),
 ADD_STAT(hardWrites,statistics::units::Count::get(),"Physical H programs"),
 ADD_STAT(softWrites,statistics::units::Count::get(),"Physical S programs"),
 ADD_STAT(hardReads,statistics::units::Count::get(),"Physical inclusive H senses"),
 ADD_STAT(softReads,statistics::units::Count::get(),"Physical S senses"),
 ADD_STAT(deltaSuccess,statistics::units::Count::get(),"Fixed-base patches"),
 ADD_STAT(deltaFail,statistics::units::Count::get(),"Patch overflow fallback"),
 ADD_STAT(maxConcurrent,statistics::units::Count::get(),"Maximum active independent banks"),
 ADD_STAT(sharing,statistics::units::Count::get(),"H-only to independent H/S sharing"),
 ADD_STAT(strictExits,statistics::units::Count::get(),"Sibling exits before H program"),
 ADD_STAT(maxInFlight,statistics::units::Count::get(),"Maximum active transactions"),
 ADD_STAT(maxBankInFlight,statistics::units::Count::get(),"Maximum transactions in one bank"),
 ADD_STAT(lockWaitCycles,statistics::units::Cycle::get(),"Tile reservation retry cycles"),
 ADD_STAT(arrayWaitCycles,statistics::units::Cycle::get(),"Array scheduling wait cycles"),
 ADD_STAT(exitWaitCycles,statistics::units::Cycle::get(),"Exit credit wait cycles"),
 ADD_STAT(predictorQueries,statistics::units::Count::get(),"Completed clocked prediction reads"),
 ADD_STAT(predictorTraining,statistics::units::Count::get(),"Completed prediction updates"),
 ADD_STAT(predictorSweeps,statistics::units::Count::get(),"Background prediction aging reads"),
 ADD_STAT(predictorDropped,statistics::units::Count::get(),"Finite training queue drops"),
 ADD_STAT(predictorAliasDropped,statistics::units::Count::get(),"Old-region training discarded"),
 ADD_STAT(predictorEpochDropped,statistics::units::Count::get(),"Expired epoch feedback discarded"),
 ADD_STAT(predictorWaitCycles,statistics::units::Cycle::get(),"Policy read/queue wait cycles"),
 ADD_STAT(sampleEccCorrected,statistics::units::Count::get(),"Corrected protected sample records"),
 ADD_STAT(sampleEccUncorrectable,statistics::units::Count::get(),"Uncorrectable sample hints discarded"),
 ADD_STAT(sampleFaultFlips,statistics::units::Count::get(),"Test-only actual sample codeword flips"),
 ADD_STAT(backingReads,statistics::units::Count::get(),"Accepted actual backing ReadReqs"),
 ADD_STAT(backingWrites,statistics::units::Count::get(),"Accepted actual backing dirty WriteReqs"),
 ADD_STAT(backingControls,statistics::units::Count::get(),"Accepted control-only clean directory notifications"),
 ADD_STAT(fullWriteNoRead,statistics::units::Count::get(),"Full-overwrite misses installed without a backing read"),
 ADD_STAT(partialMerges,statistics::units::Count::get(),"Timing byte-enable merges into acquired old images"),
 ADD_STAT(invalidWrites,statistics::units::Count::get(),"Zero-enable writes rejected without data modification"),
 ADD_STAT(functionalReads,statistics::units::Count::get(),"Functional read calls; not timing hardware requests"),
 ADD_STAT(functionalWrites,statistics::units::Count::get(),"Functional write calls; not timing hardware requests"),
 ADD_STAT(functionalReadHits,statistics::units::Count::get(),"Functional reads reconstructed from actual encoded cache domains"),
 ADD_STAT(functionalWriteHits,statistics::units::Count::get(),"Functional writes merged into actual encoded cache domains"),
 ADD_STAT(rmwRequests,statistics::units::Count::get(),"Accepted single-packet SwapReq attempts"),
 ADD_STAT(rmwUpdates,statistics::units::Count::get(),"Swap / AMO operations that update the current image"),
 ADD_STAT(rmwFailedCompare,statistics::units::Count::get(),"Conditional swaps returning old bytes without an update"),
 ADD_STAT(invalidAtomicRequests,statistics::units::Count::get(),"Unsupported reservation, masked or malformed atomic requests"),
 ADD_STAT(responseBlockedEvents,statistics::units::Count::get(),"Cache sendTimingResp actually rejected by its immediate upstream peer"),
 ADD_STAT(rmwAluOperations,statistics::units::Count::get(),"Jobs actually issued to finite per-bank RMW ALUs"),
 ADD_STAT(rmwWaitCycles,statistics::units::Cycle::get(),"RMW readiness-to-issue queue cycles summed across TBE jobs"),
 ADD_STAT(maxRmwQueued,statistics::units::Count::get(),"Peak waiting RMW TBE indexes in one bank"),
 ADD_STAT(maxRmwInFlight,statistics::units::Count::get(),"Peak simultaneously executing RMW ALUs across banks"),
 ADD_STAT(encoderJobs,statistics::units::Count::get(),"Jobs issued to finite B-delta encoders"),
 ADD_STAT(eccDecoderJobs,statistics::units::Count::get(),"Jobs issued to finite physical-data ECC decoders"),
 ADD_STAT(decoderJobs,statistics::units::Count::get(),"Jobs issued to shared ordinary / delta decoders"),
 ADD_STAT(patchJobs,statistics::units::Count::get(),"Jobs issued to finite fixed-base patch encoders"),
 ADD_STAT(eccEncoderJobs,statistics::units::Count::get(),"Jobs issued to finite target ECC encoders"),
 ADD_STAT(xorJobs,statistics::units::Count::get(),"Jobs issued to shared patch-update / delta-read XOR ports"),
 ADD_STAT(pipelineInputWaitCycles,statistics::units::Cycle::get(),"Summed pipeline ready-to-issue queue cycles"),
 ADD_STAT(pipelineOutputWaitCycles,statistics::units::Cycle::get(),"Summed nominal-compute-to-return queue cycles"),
 ADD_STAT(maxPipelineQueued,statistics::units::Count::get(),"Peak waiting indexes at any single pipeline input"),
 ADD_STAT(maxPipelineInFlight,statistics::units::Count::get(),"Peak occupied slots at any single pipeline including return buffering"),
 ADD_STAT(dataEccCorrected,statistics::units::Count::get(),"Actual domain ECC corrections, including functional accesses"),
 ADD_STAT(tbeReadPlanes,statistics::units::Count::get(),"Actual accepted TBE plane reads"),
 ADD_STAT(tbeWritePlanes,statistics::units::Count::get(),"Actual accepted TBE plane writes"),
 ADD_STAT(tbeWaitCycles,statistics::units::Cycle::get(),"Summed TBE access ready-to-issue wait"),
 ADD_STAT(maxTbeQueued,statistics::units::Count::get(),"Peak finite TBE access descriptors in one bank"),
 ADD_STAT(tbeEccCorrected,statistics::units::Count::get(),"Corrected protected TBE words at consumers"),
 ADD_STAT(responseCycles,statistics::units::Cycle::get(),"Bank-arrival to response cycles") {
    responseCycles.init(32);
}
static pact::Config configuration(const PactMlcCacheParams &p) {
    pact::Config c;c.banks=p.banks;c.sets=p.sets_per_bank;c.ways=p.ways;c.extra=p.extra_tags;
    c.hybrid=p.hybrid;c.delta=p.delta;c.predictor=p.predictor;
    c.rs=p.read_soft;c.rh=p.read_hard;c.wh=p.write_hard;c.ws=p.write_soft;return c;
}
PactMlcCache::PactMlcCache(const PactMlcCacheParams &p):ClockedObject(p),
 cpu(name()+".cpu_side",*this),mem(name()+".mem_side",*this),manager(configuration(p)),
 rid(p.system->getRequestorId(this)),protocolStore(p.protocol_store),tbesPerBank(p.tbes_per_bank),reservedTbes(p.reserved_tbes),
 exitPerBank(p.exit_buffers_per_bank),rmwCycles(p.rmw_cycles),sampleFaultCycle(p.sample_fault_cycle),
 sampleFaultBank(p.sample_fault_bank),sampleFaultSlot(p.sample_fault_slot),sampleFaultBits(p.sample_fault_bits),
 bankActive(p.banks),exitUsed(p.banks),
 arrayFree(p.banks),commitFree(p.banks),tagReadFree(p.banks),rmwWaiting(p.banks),rmwOwner(p.banks,-1),
 predictorBeginEvent([this]{predictorBegin();},name()+".predictionComplete",false,Event::Priority(-10)),
 predictorEndEvent([this]{predictorEnd();},name()+".predictionArbitrate",false,Event::Priority(10)),stats(this) {
    fatal_if(tbesPerBank<1||tbesPerBank>64||(tbesPerBank&(tbesPerBank-1))||reservedTbes>=tbesPerBank||exitPerBank<2,
             "Invalid Pact finite resource configuration");
    fatal_if(rmwCycles<1,"Pact RMW ALU latency must be positive");
    for(unsigned b=0;b<p.banks;b++)for(unsigned slot=0;slot<tbesPerBank;slot++)
        contexts.emplace_back(new Context(*this,b*tbesPerBank+slot,b));
    for(unsigned b=0;b<p.banks;b++)for(unsigned kind=0;kind<unsigned(PipeKind::Count);kind++) {
        const unsigned capacity[]={2,1,2,3,1,1};
        pipelines.emplace_back(new Pipeline(*this,pipelines.size(),b,PipeKind(kind),capacity[kind]));
    }
    for(unsigned b=0;b<p.banks;b++)tbeBanks.emplace_back(new TbeBank(*this,b,tbesPerBank));
    trace.open(simout.directory()+name()+".commands.csv");
    trace<<"tick,bank,set,tile,address,operation,duration_cycles,transaction,origin_tick,mode,main_valid,main_owner,side_valid,side_owner\n";
    allocationTrace.open(simout.directory()+name()+".allocation.csv");
    allocationTrace<<"phase,tick,transaction,address,subject,bank,set,tile,encoded_length,new_owner,write,hazard,support,mode,victims\n";
    requestTrace.open(simout.directory()+name()+".requests.csv");
    requestTrace<<"tick,transaction,origin_tick,address,size,byte_mask,action,byte_enable_empty,permission_rmw,semantic_update,data_dirty\n";
    backingTrace.open(simout.directory()+name()+".backing.csv");
    backingTrace<<"tick,transaction,origin_tick,address,fill,control\n";
    functionalTrace.open(simout.directory()+name()+".functional.csv");
    functionalTrace<<"tick,address,size,write,action,byte_enable_empty\n";
    rmwTrace.open(simout.directory()+name()+".rmw.csv");
    rmwTrace<<"tick,transaction,origin_tick,address,size,kind,updated,hit\n";
    rmwPortTrace.open(simout.directory()+name()+".rmw-port.csv");
    rmwPortTrace<<"phase,cycle,bank,transaction,origin_tick,address,ready,start,done\n";
    pipelineTrace.open(simout.directory()+name()+".pipeline.csv");
    pipelineTrace<<"phase,cycle,bank,kind,transaction,origin_tick,address,step,operation,latency,ready,start,compute,done\n";
    tbeTrace.open(simout.directory()+name()+".tbe.csv");
    tbeTrace<<"phase,cycle,bank,transaction,origin_tick,address,kind,read_mask,write_mask,ready,start,done,serial,purpose,source,source_address,codec,pair,delta,read_op\n";
    retirementTrace.open(simout.resolve(name()+".retirement.csv"));
    retirementTrace<<"phase,tick,transaction,token,target,victim,source,dirty\n";
    manager.predictor.enableClocked(p.predictor_timing&&p.predictor&&p.hybrid);
    if(!sampleFaultBits.empty()) {
        fatal_if(!manager.predictor.isClocked()||sampleFaultBank>=p.banks||sampleFaultSlot>=32,
                 "Sample injection requires an enabled clocked predictor and a valid bank/slot");
        std::array<bool,72> used{};
        for(auto bit:sampleFaultBits){fatal_if(bit>=72||used[bit],"Sample injection bits must be distinct 0..71");used[bit]=true;}
    }
    predictorTrace.open(simout.directory()+name()+".predictor.csv");
    predictorTrace<<"phase,cycle,bank,kind,index,token,region,start,done\n";
    sampleFaultTrace.open(simout.directory()+name()+".sample-fault.csv");
    sampleFaultTrace<<"cycle,bank,slot,bit,initial_record_valid\n";
}
void PactMlcCache::startup() {
    if(manager.predictor.isClocked()) {
        if(checkpointRestored&&checkpointStarted) {
            fatal_if((restoredBeginPending&&restoredBeginTick<curTick())||
                (restoredEndPending&&restoredEndTick<curTick()),"Checkpoint predictor edge is in the past");
            if(restoredBeginPending)schedule(predictorBeginEvent,restoredBeginTick);
            if(restoredEndPending)schedule(predictorEndEvent,restoredEndTick);
        }else {
            schedule(predictorBeginEvent,clockEdge(Cycles(0)));
            schedule(predictorEndEvent,clockEdge(Cycles(0)));
        }
    }
    checkpointStarted=true;
}
void PactMlcCache::predictorBegin() {
    uint64_t cycle=curTick()/clockPeriod();
    if(!sampleFaultBits.empty()&&!sampleFaultInjected&&cycle==sampleFaultCycle) {
        fatal_if(!manager.predictor.sampleLive(sampleFaultBank,sampleFaultSlot),"Injection target must be a live sample");
        for(auto bit:sampleFaultBits) {
            manager.predictor.injectSampleBit(sampleFaultBank,sampleFaultSlot,bit);++stats.sampleFaultFlips;
            sampleFaultTrace<<cycle<<','<<sampleFaultBank<<','<<sampleFaultSlot<<','<<bit<<",1\n";
        }
        sampleFaultInjected=true;
    }
    manager.predictor.beginCycle(cycle);
    for(unsigned bank=0;bank<bankActive.size();bank++)if(auto op=manager.predictor.completed(bank))
        predictorTrace<<"done,"<<cycle<<','<<bank<<','<<op->kind<<','<<op->index<<','
            <<op->token<<','<<op->region<<','<<op->start<<','<<op->done<<'\n';
    schedule(predictorBeginEvent,clockEdge(Cycles(1)));
}
void PactMlcCache::predictorEnd() {
    uint64_t cycle=curTick()/clockPeriod();manager.predictor.endCycle(cycle);
    for(unsigned bank=0;bank<bankActive.size();bank++)if(auto op=manager.predictor.issued(bank))
        predictorTrace<<"issue,"<<cycle<<','<<bank<<','<<op->kind<<','<<op->index<<','
            <<op->token<<','<<op->region<<','<<op->start<<','<<op->done<<'\n';
    schedule(predictorEndEvent,clockEdge(Cycles(1)));
}
void PactMlcCache::init() {
    ClockedObject::init();
    fatal_if(!cpu.isConnected()||!mem.isConnected(),"Connect both Pact ports");
    cpu.sendRangeChange();
}
Port &PactMlcCache::getPort(const std::string &n,PortID id) {
    if(n=="cpu_side")return cpu;
    if(n=="mem_side")return mem;
    return ClockedObject::getPort(n,id);
}
bool PactMlcCache::CpuPort::recvTimingReq(PacketPtr p) {
    if(!owner.receive(p)){retry=true;return false;}return true;
}
static bool zeroEnabledWrite(PacketPtr p) {
    const auto &mask=p->req->getByteEnable();
    // gem5's empty vector means "unmasked", NOT "zero enabled bytes".
    return p->isWrite()&&!mask.empty()&&
        std::none_of(mask.begin(),mask.end(),[](bool enabled){return enabled;});
}
static bool singlePacketRmw(PacketPtr p) {return p->cmd==MemCmd::SwapReq;}
static bool unsupportedAtomic(PacketPtr p) {
    // Split LL/SC and locked-RMW need reservation/protocol state not present
    // in this noncoherent controller. Never silently execute them as stores.
    if(p->isLLSC()||p->req->isLLSC()||p->isLockedRMW()||p->req->isLockedRMW())return true;
    // READ_MODIFY_WRITE alone is a permission-check hint (x86 Ldst), not a
    // lock. Ordinary non-locked load/store sequences remain ordinary accesses.
    if(!singlePacketRmw(p))return p->isAtomicOp()||p->req->isSwap();
    if(!p->getSize()||p->req->isMasked())return true;
    if(p->isAtomicOp()&&!p->req->hasAtomicOpFunctor())return true;
    return p->req->isCondSwap()&&(p->isAtomicOp()||(p->getSize()!=4&&p->getSize()!=8));
}
void PactMlcCache::CpuPort::recvRespRetry() {owner.responseBlocked=false;owner.respond();}
void PactMlcCache::MemPort::recvReqRetry() {owner.memoryBlocked=false;owner.sendMemory();}
Tick PactMlcCache::CpuPort::recvAtomic(PacketPtr) {panic("PactMlcCache requires timing mode");}
Tick PactMlcCache::inputEdge(Tick arrival) const {
    Tick edge=clockEdge(Cycles(0)),period=clockPeriod();
    if(arrival<=edge)return edge;
    return edge+((arrival-edge+period-1)/period)*period;
}
static bool semanticWrite(PacketPtr p) {
    auto info=p->req->getExtension<PactWriteInfo>();
    return p->isWrite()&&(info?info->semanticUpdate:true);
}
static bool dirtyWrite(PacketPtr p) {
    auto info=p->req->getExtension<PactWriteInfo>();
    return p->isWrite()&&(info?info->dataDirty:true);
}
bool PactMlcCache::receive(PacketPtr p) {
    auto releaseInfo=p->req->getExtension<PactReleaseInfo>();
    bool releasing=bool(releaseInfo);
    panic_if(releasing&&(!retirementClient||!releaseInfo->ticket||p->cmd!=MemCmd::InvalidateReq||
        p->getSize()!=64||(p->getAddr()&63)||(p->getAddr()>>48)||p->req->isMasked()||
        p->req->getExtension<PactWriteInfo>()),"Invalid protocol-authorized release request");
    panic_if(retirementClient&&(p->getSize()!=64||(p->getAddr()&63)||p->req->isMasked()||
        (!releasing&&p->cmd!=MemCmd::ReadReq&&p->cmd!=MemCmd::WriteReq)),
        "Bound retirement interface requires aligned full-line data or authorized release");
    if(auto info=p->req->getExtension<PactWriteInfo>())
        panic_if(!p->isWrite()||p->isRead()||p->getSize()!=64||(p->getAddr()&63)||p->req->isMasked()||
            (info->semanticUpdate&&!info->dataDirty),"Invalid full-line PactWriteInfo");
    unsigned b=manager.bank(p->getAddr()),id=contexts.size();
    Addr address=p->getAddr()&~Addr(63);
    for(unsigned slot=0;slot<tbesPerBank;slot++) {
        auto &c=*contexts[b*tbesPerBank+slot];
        if(c.active&&c.lineAddress==address){++stats.retries;return false;}
        if(!c.active&&slot<tbesPerBank-reservedTbes&&id==contexts.size())id=b*tbesPerBank+slot;
    }
    if(id==contexts.size()){++stats.retries;return false;}
    panic_if(!releasing&&!p->isRead()&&!p->isWrite(),"Unsupported Pact opcode %s",p->cmdString());
    panic_if((p->getAddr()&63)+p->getSize()>64,"Pact request crosses a line");
    Tick arrived=inputEdge(curTick()+p->headerDelay+p->payloadDelay);
    p->headerDelay=0;p->payloadDelay=0;
    auto &c=*contexts[id];c.active=true;c.request=p;c.lineAddress=address;c.startTick=arrived;
    c.locked=false;c.executing=false;c.wait=Wait::None;c.exitReserved=0;
    c.inputObserved=false;c.rmwApplied=false;c.rmwModified=false;c.rmwHit=false;
    c.imageReady=false;c.encodingReady=false;c.encodingPending=false;c.candidateScanDone=false;
    c.sensedReady=false;c.eccReady=false;c.baseReady=false;c.hardEccReady=false;c.softEccReady=false;
    c.patchXorReady=false;c.deltaExpandReady=false;
    c.tbeBusy=false;c.tbeInputReady=false;c.tbePlanReady=false;c.tbeSemanticUpdate=false;c.tbeDataDirty=false;
    c.readBacking=false;c.responseFetched=false;c.tbeSerial=0;c.readMeta={};c.plan={};
    c.readOwner=false;c.memoryPending=false;c.retirement.reset();c.retirementToken=0;
    c.releasing=releasing;c.releaseTicket=releasing?releaseInfo->ticket:0;
    c.retirementReleased=false;c.retirementImageLoading=false;
    c.retirementExternal={};c.retirementCapturing={};c.retirementNotify={};
    c.targetTbeStep=unsigned(-1);
    c.plan.address=address;c.plan.bank=b;
    c.victimReady.clear();
    c.rmwReadyTick=c.rmwStartTick=0;
    ++activeCount;++bankActive[b];
    unsigned banks=0;for(auto count:bankActive)banks+=count!=0;
    stats.maxConcurrent=std::max(double(stats.maxConcurrent.value()),double(banks));
    stats.maxInFlight=std::max(double(stats.maxInFlight.value()),double(activeCount));
    stats.maxBankInFlight=std::max(double(stats.maxBankInFlight.value()),double(bankActive[b]));
    if(p->isRead())++stats.reads;
    if(p->isWrite())++stats.writes;
    if(singlePacketRmw(p))++stats.rmwRequests;
    if(arrived==curTick())ingress(id);
    else schedule(new EventFunctionWrapper([this,id]{ingress(id);},name()+".ingress",true),arrived);
    return true;
}
void PactMlcCache::ingress(unsigned id) {
    auto &c=*contexts[id];
    if(unsupportedAtomic(c.request)) {
        ++stats.invalidAtomicRequests;traceRequest(id,"invalid-atomic");requestTrace.flush();
        c.request->makeResponse();c.request->setBadCommand();responses.push_back(id);respond();return;
    }
    if(zeroEnabledWrite(c.request)) {
        ++stats.invalidWrites;traceRequest(id,"invalid");requestTrace.flush();
        if(!c.request->needsResponse()){delete c.request;release(id);return;}
        c.request->makeResponse();c.request->setBadCommand();responses.push_back(id);respond();return;
    }
    if(manager.predictor.isClocked()&&semanticWrite(c.request)&&!singlePacketRmw(c.request)) {
        manager.predictor.update(c.bank,c.lineAddress,curTick()/clockPeriod());c.inputObserved=true;
    }
    begin(id);
}
static bool fullOverwrite(PacketPtr p) {
    return p->isWrite()&&!p->isRead()&&p->getSize()==64&&(p->getAddr()&63)==0&&!p->req->isMasked();
}
void PactMlcCache::traceRequest(unsigned id,const char *action) {
    auto &c=*contexts.at(id);auto p=c.request;uint64_t mask=0;
    const auto &enabled=p->req->getByteEnable();
    for(unsigned i=0;i<p->getSize();i++)if(enabled.empty()||enabled.at(i))
        mask|=uint64_t(1)<<(i+(p->getAddr()&63));
    // Context IDs are finite slot identities; arrival distinguishes reuse.
    requestTrace<<curTick()<<','<<id<<','<<c.startTick<<','<<p->getAddr()<<','
        <<unsigned(p->getSize())<<','<<mask<<','<<action<<','<<enabled.empty()<<','
        <<p->req->getFlags().isSet(Request::READ_MODIFY_WRITE)<<','<<semanticWrite(p)<<','<<dirtyWrite(p)<<'\n';
}
void PactMlcCache::mergeWrite(Context &c) {
    c.request->writeDataToBlock(c.image.data(),64);++stats.partialMerges;
}
void PactMlcCache::readyRmw(unsigned id,Tick ready) {
    auto &c=*contexts.at(id);
    panic_if(c.rmwApplied||c.event.scheduled()||ready<curTick(),"Invalid RMW readiness transition");
    c.rmwReadyTick=ready;c.wait=Wait::Rmw;
    // Zero-delay gem5 events need not preserve incoming callback order.
    // Already-decoded returns enter the FIFO immediately on their arrival.
    if(ready==curTick())enqueueRmw(id);
    else schedule(c.event,ready);
}
void PactMlcCache::enqueueRmw(unsigned id) {
    auto &c=*contexts.at(id);auto &queue=rmwWaiting.at(c.bank);
    panic_if(!c.imageReady,"RMW entered ALU before its staged old image was ready");
    panic_if(queue.size()>=tbesPerBank||c.rmwApplied||c.event.scheduled(),
             "Invalid or over-capacity RMW enqueue");
    c.wait=Wait::RmwQueued;queue.push_back(id);startRmw(c.bank);
    stats.maxRmwQueued=std::max(double(stats.maxRmwQueued.value()),double(queue.size()));
}
void PactMlcCache::startRmw(unsigned bank) {
    auto &queue=rmwWaiting.at(bank);
    if(rmwOwner.at(bank)>=0||queue.empty())return;
    unsigned id=queue.front();queue.pop_front();auto &c=*contexts.at(id);
    panic_if(!c.active||c.bank!=bank||c.wait!=Wait::RmwQueued||c.rmwApplied||c.event.scheduled(),
             "RMW FIFO lost its live TBE identity");
    rmwOwner[bank]=id;c.rmwStartTick=curTick();c.wait=Wait::RmwDone;
    ++stats.rmwAluOperations;stats.rmwWaitCycles+=(curTick()-c.rmwReadyTick)/clockPeriod();
    unsigned active=0;for(auto owner:rmwOwner)active+=owner>=0;
    stats.maxRmwInFlight=std::max(double(stats.maxRmwInFlight.value()),double(active));
    Tick done=curTick()+rmwCycles*clockPeriod();
    rmwPortTrace<<"issue,"<<curTick()/clockPeriod()<<','<<bank<<','<<id<<','<<c.startTick<<','
        <<c.lineAddress<<','<<c.rmwReadyTick/clockPeriod()<<','<<c.rmwStartTick/clockPeriod()<<','<<done/clockPeriod()<<'\n';
    schedule(c.rmwEvent,done);
}
void PactMlcCache::applyRmw(unsigned id) {
    auto &c=*contexts[id];auto p=c.request;
    panic_if(!singlePacketRmw(p)||c.rmwApplied,"RMW applied more than once or to a non-SwapReq");
    const unsigned offset=p->getAddr()&63,size=p->getSize();
    // The response Packet itself retains the old value through commit and
    // caller backpressure. No new persistent 64B shadow is added to the TBE.
    alignas(64) pact::Line value{};
    if(p->isAtomicOp())std::copy_n(c.image.begin()+offset,size,value.begin());
    else std::copy_n(p->getConstPtr<uint8_t>(),size,value.begin());
    c.rmwModified=true;
    if(p->req->isCondSwap()) {
        uint64_t condition64=p->req->getExtraData();uint32_t condition32=condition64;
        c.rmwModified=std::memcmp(c.image.data()+offset,size==8?static_cast<void*>(&condition64):
            static_cast<void*>(&condition32),size)==0;
    }
    std::copy_n(c.image.begin()+offset,size,p->getPtr<uint8_t>());
    if(c.rmwModified) {
        if(p->isAtomicOp())(*(p->getAtomicOp()))(value.data());
        std::copy_n(value.begin(),size,c.image.begin()+offset);
        ++stats.rmwUpdates;
        if(manager.predictor.isClocked()) {
            manager.predictor.update(c.bank,c.lineAddress,curTick()/clockPeriod());c.inputObserved=true;
        }
    }else ++stats.rmwFailedCompare;
    c.rmwApplied=true;
    rmwTrace<<curTick()<<','<<id<<','<<c.startTick<<','<<p->getAddr()<<','<<size<<','
        <<(p->isAtomicOp()?"amo":p->req->isCondSwap()?"cas":"swap")<<','<<c.rmwModified<<','<<c.rmwHit<<'\n';
}
unsigned PactMlcCache::pipelineIndex(unsigned bank,PipeKind kind) const {
    return bank*unsigned(PipeKind::Count)+unsigned(kind);
}
void PactMlcCache::tracePipeline(const char *phase,unsigned index,const PipeJob &job) {
    auto &unit=*pipelines.at(index);auto &c=*contexts.at(job.id);
    pipelineTrace<<phase<<','<<curTick()/clockPeriod()<<','<<unit.bank<<','<<unsigned(unit.kind)<<','
        <<job.id<<','<<job.origin<<','<<c.lineAddress<<','<<job.step<<','
        <<(job.step==FrontStep?-1:int(c.plan.steps.at(job.step).op))<<','<<job.latency<<','
        <<job.ready/clockPeriod()<<','<<job.start/clockPeriod()<<','<<job.compute/clockPeriod()<<','
        <<(std::strcmp(phase,"done")==0?curTick()/clockPeriod():0)<<'\n';
}
void PactMlcCache::enqueuePipeline(unsigned id,PipeKind kind,unsigned step,unsigned latency) {
    auto &c=*contexts.at(id);unsigned index=pipelineIndex(c.bank,kind);auto &unit=*pipelines.at(index);
    panic_if(!c.active||!latency||latency>unit.capacity||unit.waiting.size()>=tbesPerBank,
             "Invalid finite pipeline admission");
    PipeJob job;job.id=id;job.step=step;job.latency=latency;job.origin=c.startTick;job.ready=curTick();
    if(step!=FrontStep) {
        panic_if(c.event.scheduled()||c.executing||step!=c.stepIndex,"Pipeline step already executing");
        c.wait=Wait::Pipeline;
    }
    unit.waiting.push_back(job);tracePipeline("ready",index,job);
    stats.maxPipelineQueued=std::max(double(stats.maxPipelineQueued.value()),double(unit.waiting.size()));
    kickPipeline(index);
}
void PactMlcCache::kickPipeline(unsigned index) {
    auto &unit=*pipelines.at(index);
    if(!unit.waiting.empty()&&unit.inFlight<unit.capacity&&!unit.issueEvent.scheduled())
        schedule(unit.issueEvent,inputEdge(std::max(curTick(),unit.nextIssue)));
}
void PactMlcCache::pipelineIssue(unsigned index) {
    auto &unit=*pipelines.at(index);
    if(unit.waiting.empty()||unit.inFlight==unit.capacity)return;
    panic_if(curTick()<unit.nextIssue,"Pipeline violated II=1");
    PipeJob job=unit.waiting.front();unit.waiting.pop_front();auto &c=*contexts.at(job.id);
    panic_if(!c.active||c.startTick!=job.origin||(job.step!=FrontStep&&
        (c.wait!=Wait::Pipeline||c.stepIndex!=job.step)),"Pipeline lost live TBE identity");
    job.start=curTick();job.compute=curTick()+job.latency*clockPeriod();
    ++unit.inFlight;unit.nextIssue=curTick()+clockPeriod();
    if(job.step!=FrontStep)c.executing=true;
    stats.pipelineInputWaitCycles+=(job.start-job.ready)/clockPeriod();
    stats.maxPipelineInFlight=std::max(double(stats.maxPipelineInFlight.value()),double(unit.inFlight));
    switch(unit.kind) {
      case PipeKind::Encode:++stats.encoderJobs;break;
      case PipeKind::EccDecode:++stats.eccDecoderJobs;break;
      case PipeKind::Decode:++stats.decoderJobs;break;
      case PipeKind::Patch:++stats.patchJobs;break;
      case PipeKind::EccEncode:++stats.eccEncoderJobs;break;
      case PipeKind::Xor:++stats.xorJobs;break;
      case PipeKind::Count:panic("Invalid pipeline kind");
    }
    tracePipeline("issue",index,job);
    schedule(new EventFunctionWrapper([this,index,job]{pipelineCompute(index,job);},
        name()+".pipelineCompute",true,Event::Priority(0)),job.compute);
    kickPipeline(index);
}
void PactMlcCache::publishDecoded(Context &c,const pact::Line &value) {
    switch(c.readMeta.purpose) {
      case pact::ReadPurpose::Target:c.image=value;c.imageReady=true;break;
      case pact::ReadPurpose::Base:c.baseImage=value;c.baseReady=true;break;
      case pact::ReadPurpose::Victim:
        c.plan.victims.at(c.readMeta.victimIndex).data=value;
        c.victimReady.at(c.readMeta.victimIndex)=true;break;
    }
    c.sensedReady=false;c.eccReady=false;
}
void PactMlcCache::pipelineCompute(unsigned index,PipeJob job) {
    auto &unit=*pipelines.at(index);auto &c=*contexts.at(job.id);
    panic_if(!c.active||c.startTick!=job.origin||!unit.inFlight||curTick()!=job.compute,
             "Orphan or mistimed pipeline compute");
    if(job.step==FrontStep) {
        panic_if(!c.encodingPending||c.encodingReady||!c.imageReady,"Encoder lost its input image");
        c.inputEncoding=pact::encode(c.image);
    }else {
        panic_if(c.stepIndex!=job.step||c.wait!=Wait::Pipeline||!c.executing,
                 "Pipeline compute crossed transaction stage");
        const auto step=c.plan.steps.at(job.step); // pack resolution may insert future steps
        switch(step.op) {
          case pact::Op::EccDecode: {
            panic_if(!c.sensedReady||c.eccReady,"ECC before physical sense or repeated ECC");
            if(c.readMeta.op==pact::Op::ReadS)c.sensed.soft.bytes=c.sensed.soft.read(manager.stats.eccCorrected);
            else {
                c.sensed.hard.bytes=c.sensed.hard.read(manager.stats.eccCorrected);
                if(c.readMeta.pair||c.readMeta.delta)
                    c.sensed.soft.bytes=c.sensed.soft.read(manager.stats.eccCorrected);
            }
            c.eccReady=true;
            panic_if(c.readMeta.pair&&c.readMeta.delta,"Delta incorrectly classified as RAW pair");
            if(c.readMeta.pair) {
                pact::Line value;std::copy(c.sensed.hard.bytes.begin(),c.sensed.hard.bytes.end(),value.begin());
                std::copy(c.sensed.soft.bytes.begin(),c.sensed.soft.bytes.end(),value.begin()+32);
                publishDecoded(c,value);
            }
            break;
          }
          case pact::Op::Decode:case pact::Op::DecodeDelta: {
            panic_if(!c.sensedReady||!c.eccReady,"Logical decode before corrected encoded words");
            const auto &bytes=c.readMeta.op==pact::Op::ReadS?c.sensed.soft.bytes:c.sensed.hard.bytes;
            auto value=pact::decode(c.readMeta.codec,bytes.data());
            if(step.op==pact::Op::DecodeDelta) {
                panic_if(!c.readMeta.delta,"Delta decoder received an ordinary domain");
                c.baseImage=value;
                // After planning, packed input bytes are no longer needed;
                // reuse that existing 64B TBE role for expanded XOR differences.
                c.inputEncoding.bytes=pact::unpatch(pact::Line{},c.sensed.soft.bytes);
                c.deltaExpandReady=true;
            }else publishDecoded(c,value);
            break;
          }
          case pact::Op::DeltaXor: {
            panic_if(!c.deltaExpandReady,"Delta XOR before base / patch expansion");
            pact::Line value;
            for(unsigned i=0;i<64;++i)value[i]=c.baseImage[i]^c.inputEncoding.bytes[i];
            c.deltaExpandReady=false;publishDecoded(c,value);break;
          }
          case pact::Op::PatchXor: {
            panic_if(!c.baseReady||!c.imageReady||!c.plan.deferredDelta,"Patch XOR before frozen-base decode");
            for(unsigned i=0;i<64;++i)c.inputEncoding.bytes[i]=c.baseImage[i]^c.image[i];
            c.baseReady=false;c.patchXorReady=true;break;
          }
          case pact::Op::PatchEncode: {
            panic_if(!c.patchXorReady||!c.imageReady||!c.plan.deferredDelta,"Pack before shared XOR completion");
            pact::Bytes patch;bool fit=pact::patch(pact::Line{},c.inputEncoding.bytes,patch);
            manager.resolveDelta(c.plan,c.image,patch,fit,job.step);c.patchXorReady=false;break;
          }
          case pact::Op::EccEncode: {
            c.hardEccReady=false;c.softEccReady=false;unsigned targets=0;
            for(unsigned i=job.step+1;i<c.plan.steps.size();++i) {
                const auto &target=c.plan.steps[i];
                if(target.op!=pact::Op::WriteH&&target.op!=pact::Op::WriteS)break;
                auto &checks=target.op==pact::Op::WriteH?c.hardEcc:c.softEcc;
                for(unsigned lane=0;lane<4;++lane)
                    checks[lane]=pact::eccEncode(pact::word(target.bytes.data()+lane*8,8));
                (target.op==pact::Op::WriteH?c.hardEccReady:c.softEccReady)=true;++targets;
            }
            panic_if(!targets||targets>2,"ECC encoder lost bounded target bytes");break;
          }
          default:panic("Non-codec operation issued to pipeline");
        }
    }
    tracePipeline("compute",index,job);
    if(job.step==FrontStep){enqueueTbe(job.id,TbeKind::EncodedWrite,job,index);return;}
    const auto operation=c.plan.steps.at(job.step).op;
    if(operation==pact::Op::Decode||operation==pact::Op::DeltaXor||
       (operation==pact::Op::EccDecode&&c.readMeta.pair)) {
        enqueueTbe(job.id,TbeKind::ImageWrite,job,index);return;
    }
    if(operation==pact::Op::DecodeDelta){enqueueTbe(job.id,TbeKind::ExpandWrite,job,index);return;}
    if(operation==pact::Op::PatchXor){enqueueTbe(job.id,TbeKind::PatchWrite,job,index);return;}
    queuePipelineReturn(index,job);
}
void PactMlcCache::queuePipelineReturn(unsigned index,const PipeJob &job) {
    auto &unit=*pipelines.at(index);
    tracePipeline("eligible",index,job);
    // Variable-latency ordinary / Delta decode can finish on the same edge.
    // Preserve finite slots until a single II=1 return port transfers each result.
    auto where=std::upper_bound(unit.completed.begin(),unit.completed.end(),job,
        [](const PipeJob &a,const PipeJob &b){return a.compute<b.compute||
            (a.compute==b.compute&&(a.start<b.start||(a.start==b.start&&a.id<b.id)));});
    unit.completed.insert(where,job);
    panic_if(unit.completed.size()>unit.capacity,"Pipeline return buffer overflow");
    if(!unit.returnEvent.scheduled())schedule(unit.returnEvent,inputEdge(std::max(curTick(),unit.nextReturn)));
}
void PactMlcCache::encodedReady(unsigned id) {
    auto &c=*contexts.at(id);c.encodingPending=false;c.encodingReady=true;
    if(!c.event.scheduled()&&c.wait==Wait::Frontend) {
        c.wait=Wait::None;
        if(manager.predictor.isClocked())policy(id);else prepareWrite(id);
    }
}
void PactMlcCache::pipelineReturn(unsigned index) {
    auto &unit=*pipelines.at(index);
    panic_if(unit.completed.empty()||!unit.inFlight||curTick()<unit.nextReturn,"Invalid pipeline return edge");
    PipeJob job=unit.completed.front();unit.completed.pop_front();auto &c=*contexts.at(job.id);
    panic_if(!c.active||c.startTick!=job.origin,"Pipeline returned to a retired TBE");
    --unit.inFlight;unit.nextReturn=curTick()+clockPeriod();
    stats.pipelineOutputWaitCycles+=(curTick()-job.compute)/clockPeriod();tracePipeline("done",index,job);
    if(job.step==FrontStep) {
        encodedReady(job.id);
    }else {
        panic_if(c.stepIndex!=job.step||c.wait!=Wait::Pipeline,"Pipeline result crossed a stage");
        c.planTick+=curTick()-job.ready-job.latency*clockPeriod();c.wait=Wait::None;
        completeStep(job.id);
    }
    if(!unit.completed.empty())schedule(unit.returnEvent,unit.nextReturn);
    kickPipeline(index);
}
pact::Line PactMlcCache::tbeControl(const Context &c,bool encoded) const {
    panic_if(c.lineAddress>>48,"Pact TBE address exceeds 48-bit geometry");
    pact::Line value{};pact::put(value.data(),c.lineAddress,6);uint64_t mask=0;
    const auto &enabled=c.request->req->getByteEnable();
    for(unsigned i=0;i<c.request->getSize();i++)if(enabled.empty()||enabled.at(i))
        mask|=uint64_t(1)<<(i+(c.request->getAddr()&63));
    pact::put(value.data()+6,mask,8);
    value[14]=singlePacketRmw(c.request)?unsigned(c.rmwModified)*3:
        unsigned(semanticWrite(c.request))|(unsigned(dirtyWrite(c.request))<<1);
    value[15]=uint8_t(c.bank);
    value[16]=encoded?c.inputEncoding.format:15;value[17]=encoded?c.inputEncoding.length:64;
    value[18]=c.request->cmd.toInt();value[19]=encoded?0xa2:0xa1;value[20]=2;
    return value;
}
void PactMlcCache::validateTbeControl(Context &c,const pact::Line &value,bool encoded,bool auxiliary) {
    const auto expected=tbeControl(c,encoded);
    panic_if(!std::equal(value.begin(),value.begin()+16,expected.begin())||value[18]!=expected[18]||
        value[19]!=expected[19]||value[20]!=2,"TBE protected control identity / semantics mismatch");
    if(!auxiliary)for(unsigned i=21;i<64;i++)panic_if(value[i],"Noncanonical TBE control padding");
    panic_if((value[16]>4&&value[16]!=15)||pact::length(value[16])!=value[17],"Invalid protected TBE codec");
    if(encoded) {
        c.lineAddress=pact::word(value.data(),6);c.tbeSemanticUpdate=value[14]&1;c.tbeDataDirty=value[14]&2;
        c.inputEncoding.format=value[16];c.inputEncoding.length=value[17];
    }
}
pact::ImageDescriptor PactMlcCache::imageDescriptor(const Context &c) const {
    pact::ImageDescriptor d;d.op=c.readMeta.op;d.codec=c.readMeta.codec;d.pair=c.readMeta.pair;d.delta=c.readMeta.delta;
    d.purpose=c.readMeta.purpose;d.victim=c.readMeta.victimIndex;
    d.source=c.readOwner?pact::ImageSource::Owner:
        c.readBacking?pact::ImageSource::Backing:pact::ImageSource::Mlc;
    d.address=d.purpose==pact::ReadPurpose::Victim?c.plan.victims.at(d.victim).address:c.lineAddress;
    return d;
}
void PactMlcCache::restoreDescriptor(Context &c,const pact::ImageDescriptor &d) {
    const auto expected=imageDescriptor(c);
    panic_if(d.op!=expected.op||d.codec!=expected.codec||d.pair!=expected.pair||d.delta!=expected.delta||
        d.purpose!=expected.purpose||d.victim!=expected.victim||d.source!=expected.source||d.address!=expected.address,
        "TBE image source /role identity mismatch");
    c.readMeta.op=d.op;c.readMeta.codec=d.codec;c.readMeta.pair=d.pair;c.readMeta.delta=d.delta;
    c.readMeta.purpose=d.purpose;c.readMeta.victimIndex=d.victim;c.readBacking=d.source==pact::ImageSource::Backing;
    c.readOwner=d.source==pact::ImageSource::Owner;
}
void PactMlcCache::traceTbe(const char *phase,const TbeAccess &access) {
    const auto &c=*contexts.at(access.id);
    tbeTrace<<phase<<','<<curTick()/clockPeriod()<<','<<c.bank<<','<<access.id<<','<<access.origin<<','
        <<c.lineAddress<<','<<unsigned(access.kind)<<','<<access.readMask<<','<<access.writeMask<<','
        <<access.ready/clockPeriod()<<','<<access.start/clockPeriod()<<','
        <<(std::strcmp(phase,"done")==0?curTick()/clockPeriod():0)<<','<<access.serial<<','
        <<unsigned(access.descriptor.purpose)<<','<<unsigned(access.descriptor.source)<<','<<access.descriptor.address<<','
        <<unsigned(access.descriptor.codec)<<','<<access.descriptor.pair<<','<<access.descriptor.delta<<','<<unsigned(access.descriptor.op)<<'\n';
}
void PactMlcCache::enqueueTbe(unsigned id,TbeKind kind,std::optional<PipeJob> encoder,unsigned producer) {
    auto &c=*contexts.at(id);auto &bank=*tbeBanks.at(c.bank);
    panic_if(c.tbeBusy||!c.active||bank.waiting.size()>=tbesPerBank,"Invalid finite TBE access admission");
    TbeAccess access;access.id=id;access.kind=kind;access.encoder=encoder;access.producer=producer;access.serial=c.tbeSerial++;
    if(kind==TbeKind::TargetWrite||kind==TbeKind::TargetRead||(kind==TbeKind::ResponseRead&&c.plan.write)) {
        access.descriptor.address=c.lineAddress;access.descriptor.source=pact::ImageSource::Generated;
    }else if(kind>=TbeKind::SenseWrite)access.descriptor=imageDescriptor(c);else access.descriptor.address=c.lineAddress;
    access.origin=c.startTick;access.ready=curTick();
    switch(kind) {
      case TbeKind::InputWrite:access.writeMask=9;break;
      case TbeKind::InputRead:access.readMask=9;break;
      case TbeKind::EncodedWrite:access.writeMask=12;break;
      case TbeKind::PlanRead:access.readMask=13;break;
      case TbeKind::SenseWrite:case TbeKind::ImageWrite:access.writeMask=10;break;
      case TbeKind::SenseRead:case TbeKind::ImageRead:access.readMask=10;break;
      case TbeKind::ResponseRead:access.readMask=c.plan.write?9:10;break;
      case TbeKind::ExpandWrite:access.writeMask=14;break;
      case TbeKind::ExpandRead:access.readMask=14;break;
      case TbeKind::PatchWrite:case TbeKind::TargetWrite:access.writeMask=12;break;
      case TbeKind::PatchRead:access.readMask=13;break;
      case TbeKind::TargetRead:access.readMask=12;break;
    }
    c.tbeBusy=true;bank.waiting.push_back(access);traceTbe("ready",access);
    stats.maxTbeQueued=std::max(double(stats.maxTbeQueued.value()),double(bank.waiting.size()));
    if(!bank.event.scheduled())schedule(bank.event,inputEdge(std::max(curTick(),bank.nextIssue)));
}
void PactMlcCache::tbeIssue(unsigned number) {
    auto &bank=*tbeBanks.at(number);pact::TbeRam::Input input;
    unsigned readUsed=0,writeUsed=0,blockedReads=0,blockedWrites=0;
    std::vector<TbeAccess> accepted;
    for(auto it=bank.waiting.begin();it!=bank.waiting.end();) {
        const auto &job=*it;
        if((job.readMask&(readUsed|blockedReads))||(job.writeMask&(writeUsed|blockedWrites))) {
            blockedReads|=job.readMask;blockedWrites|=job.writeMask;++it;continue;
        }
        auto &c=*contexts.at(job.id);
        panic_if(!c.active||c.startTick!=job.origin||!c.tbeBusy,"TBE port lost live transaction");
        unsigned slot=job.id%tbesPerBank;
        for(unsigned p=0;p<4;p++) {
            if(job.readMask&(1u<<p))input.readIndex[p]=slot;
            if(job.writeMask&(1u<<p))input.writeIndex[p]=slot;
        }
        if(job.kind==TbeKind::InputWrite) {
            panic_if(!c.imageReady,"Storing TBE input before complete image");
            input.writeData[0]=c.image;input.writeData[3]=tbeControl(c,false);
            c.image.fill(0);c.imageReady=false;
        }else if(job.kind==TbeKind::EncodedWrite) {
            input.writeData[2]=c.inputEncoding.bytes;input.writeData[3]=tbeControl(c,true);
            c.inputEncoding.bytes.fill(0);
        }else if(job.kind==TbeKind::SenseWrite) {
            auto stored=pact::storeSense(tbeControl(c,c.encodingReady),job.descriptor,c.sensed);
            input.writeData[1]=stored.bytes;input.writeData[3]=stored.control;
            c.sensed={};c.sensedReady=false;
        }else if(job.kind==TbeKind::ImageWrite) {
            pact::Line *value=nullptr;bool *ready=nullptr;
            switch(job.descriptor.purpose) {
              case pact::ReadPurpose::Target:value=&c.image;ready=&c.imageReady;break;
              case pact::ReadPurpose::Base:value=&c.baseImage;ready=&c.baseReady;break;
              case pact::ReadPurpose::Victim:value=&c.plan.victims.at(job.descriptor.victim).data;break;
            }
            if(ready)panic_if(!*ready,"Storing an unavailable logical image");
            else panic_if(!c.victimReady.at(job.descriptor.victim),"Storing unavailable victim image");
            input.writeData[1]=*value;input.writeData[3]=pact::imageControl(tbeControl(c,c.encodingReady),job.descriptor,0xb2);
            value->fill(0);if(ready)*ready=false;else c.victimReady.at(job.descriptor.victim)=false;
        }else if(job.kind==TbeKind::ExpandWrite) {
            panic_if(!c.deltaExpandReady,"Storing an unavailable expansion");
            input.writeData[1]=c.baseImage;input.writeData[2]=c.inputEncoding.bytes;
            input.writeData[3]=pact::imageControl(tbeControl(c,c.encodingReady),job.descriptor,0xb3);
            c.baseImage.fill(0);c.inputEncoding.bytes.fill(0);c.sensed={};c.sensedReady=false;c.eccReady=false;c.deltaExpandReady=false;
        }else if(job.kind==TbeKind::PatchWrite) {
            panic_if(!c.patchXorReady,"Storing unavailable XOR differences");
            input.writeData[2]=c.inputEncoding.bytes;
            input.writeData[3]=pact::imageControl(tbeControl(c,c.encodingReady),job.descriptor,0xb4);
            c.inputEncoding.bytes.fill(0);c.baseImage.fill(0);c.image.fill(0);c.imageReady=false;c.patchXorReady=false;
        }else if(job.kind==TbeKind::TargetWrite) {
            unsigned mask=0;
            for(unsigned i=c.stepIndex+1;i<c.plan.steps.size();++i) {
                auto &target=c.plan.steps[i];
                if(target.op!=pact::Op::WriteH&&target.op!=pact::Op::WriteS)break;
                unsigned soft=target.op==pact::Op::WriteS;mask|=1u<<soft;
                std::copy(target.bytes.begin(),target.bytes.end(),input.writeData[2].begin()+32*soft);target.bytes.fill(0);
            }
            panic_if(!mask,"No bounded target to store before ECC");
            input.writeData[3]=pact::imageControl(tbeControl(c,c.encodingReady),job.descriptor,0xb5);input.writeData[3][34]=mask;
        }
        readUsed|=job.readMask;writeUsed|=job.writeMask;
        TbeAccess issuing=job;issuing.start=curTick();accepted.push_back(issuing);
        stats.tbeWaitCycles+=(curTick()-job.ready)/clockPeriod();
        stats.tbeReadPlanes+=__builtin_popcount(job.readMask);stats.tbeWritePlanes+=__builtin_popcount(job.writeMask);
        traceTbe("issue",issuing);++bank.inFlight;it=bank.waiting.erase(it);
    }
    input.readMask=readUsed;input.writeMask=writeUsed;
    const auto output=bank.ram.tick(input);bank.nextIssue=curTick()+clockPeriod();
    for(const auto &access:accepted)schedule(new EventFunctionWrapper([this,access,output]{tbeDone(access,output);},
        name()+".tbeComplete",true,Event::Priority(0)),bank.nextIssue);
    if(!bank.waiting.empty())schedule(bank.event,bank.nextIssue);
}
void PactMlcCache::tbeDone(TbeAccess access,pact::TbeRam::Output output) {
    auto &c=*contexts.at(access.id);auto &bank=*tbeBanks.at(c.bank);
    panic_if(!c.active||c.startTick!=access.origin||!c.tbeBusy||!bank.inFlight||
        curTick()!=access.start+clockPeriod(),"TBE completion identity / latency mismatch");
    --bank.inFlight;c.tbeBusy=false;traceTbe("done",access);
    panic_if((output.valid&access.readMask)!=access.readMask,"TBE response lost a requested plane");
    if(access.kind==TbeKind::InputWrite)enqueueTbe(access.id,TbeKind::InputRead);
    else if(access.kind==TbeKind::InputRead) {
        auto control=output.words[3].decode(tbeCorrected);validateTbeControl(c,control,false);
        c.image=output.words[0].decode(tbeCorrected);c.imageReady=true;c.tbeInputReady=true;
        if(manager.config().hybrid)enqueuePipeline(access.id,PipeKind::Encode,FrontStep,2);
        else {c.inputEncoding={15,64,c.image};enqueueTbe(access.id,TbeKind::EncodedWrite);}
    }else if(access.kind==TbeKind::EncodedWrite) {
        if(access.encoder)queuePipelineReturn(access.producer,*access.encoder);
        else encodedReady(access.id);
    }else if(access.kind==TbeKind::PlanRead) {
        auto control=output.words[3].decode(tbeCorrected);validateTbeControl(c,control,true);
        c.image=output.words[0].decode(tbeCorrected);c.inputEncoding.bytes=output.words[2].decode(tbeCorrected);
        c.imageReady=true;c.tbePlanReady=true;c.wait=Wait::None;prepareWrite(access.id);
    }else if(access.kind==TbeKind::SenseWrite)enqueueTbe(access.id,TbeKind::SenseRead);
    else if(access.kind==TbeKind::SenseRead) {
        pact::StoredImage stored;stored.bytes=output.words[1].decode(tbeCorrected);stored.control=output.words[3].decode(tbeCorrected);
        validateTbeControl(c,stored.control,c.encodingReady,true);
        restoreDescriptor(c,pact::imageDescriptor(stored.control,0xb1));c.sensed=pact::restoreSense(stored);
        c.sensedReady=true;c.eccReady=false;c.planTick+=curTick()-c.sensePauseTick;scheduleNext(access.id);
    }else if(access.kind==TbeKind::ImageWrite)enqueueTbe(access.id,TbeKind::ImageRead,access.encoder,access.producer);
    else if(access.kind==TbeKind::ImageRead) {
        auto control=output.words[3].decode(tbeCorrected);validateTbeControl(c,control,c.encodingReady,true);
        restoreDescriptor(c,pact::imageDescriptor(control,0xb2));publishDecoded(c,output.words[1].decode(tbeCorrected));
        if(c.retirement&&c.readMeta.purpose==pact::ReadPurpose::Victim&&!c.readOwner)
            c.retirement->arrayData(c.retirementToken,c.plan.victims.at(c.readMeta.victimIndex).address,
                                   c.plan.victims.at(c.readMeta.victimIndex).data);
        if(access.encoder)queuePipelineReturn(access.producer,*access.encoder);
        else if(c.retirementImageLoading){
            panic_if(!c.retirement||!c.readOwner||c.readMeta.purpose!=pact::ReadPurpose::Victim,
                "Owner image crossed retirement /TBE identity");
            c.retirementImageLoading=false;c.planTick+=curTick()-c.retirementImagePause;
            traceRetirement(access.id,"owner-image-read",c.plan.victims.at(c.readMeta.victimIndex).address);
            scheduleNext(access.id);
        }
        else {
            panic_if(!c.readBacking,"Non-pipeline logical image is not a backing return");
            if(c.request->isWrite()&&!singlePacketRmw(c.request)) {
                mergeWrite(c);
                schedule(new EventFunctionWrapper([this,id=access.id]{beginWrite(id);},name()+".missMerge",true),clockEdge(Cycles(1)));
            }else if(singlePacketRmw(c.request))readyRmw(access.id,curTick());else beginWrite(access.id);
        }
    }else if(access.kind==TbeKind::ExpandWrite)enqueueTbe(access.id,TbeKind::ExpandRead,access.encoder,access.producer);
    else if(access.kind==TbeKind::ExpandRead) {
        auto control=output.words[3].decode(tbeCorrected);validateTbeControl(c,control,c.encodingReady,true);
        restoreDescriptor(c,pact::imageDescriptor(control,0xb3));
        c.baseImage=output.words[1].decode(tbeCorrected);c.inputEncoding.bytes=output.words[2].decode(tbeCorrected);
        c.deltaExpandReady=true;panic_if(!access.encoder,"Expansion lost producer");
        queuePipelineReturn(access.producer,*access.encoder);
    }else if(access.kind==TbeKind::PatchWrite)enqueueTbe(access.id,TbeKind::PatchRead,access.encoder,access.producer);
    else if(access.kind==TbeKind::PatchRead) {
        auto control=output.words[3].decode(tbeCorrected);validateTbeControl(c,control,c.encodingReady,true);
        restoreDescriptor(c,pact::imageDescriptor(control,0xb4));c.image=output.words[0].decode(tbeCorrected);c.imageReady=true;
        c.inputEncoding.bytes=output.words[2].decode(tbeCorrected);c.patchXorReady=true;
        panic_if(!access.encoder,"Patch lost producer");queuePipelineReturn(access.producer,*access.encoder);
    }else if(access.kind==TbeKind::TargetWrite)enqueueTbe(access.id,TbeKind::TargetRead);
    else if(access.kind==TbeKind::TargetRead) {
        auto control=output.words[3].decode(tbeCorrected);validateTbeControl(c,control,c.encodingReady,true);
        auto descriptor=pact::imageDescriptor(control,0xb5);
        panic_if(descriptor.address!=c.lineAddress||descriptor.purpose!=pact::ReadPurpose::Target,"Target identity mismatch");
        auto bytes=output.words[2].decode(tbeCorrected);unsigned mask=0;
        for(unsigned i=c.stepIndex+1;i<c.plan.steps.size();++i) {
            auto &target=c.plan.steps[i];if(target.op!=pact::Op::WriteH&&target.op!=pact::Op::WriteS)break;
            unsigned soft=target.op==pact::Op::WriteS;mask|=1u<<soft;
            std::copy_n(bytes.begin()+32*soft,32,target.bytes.begin());
        }
        panic_if(mask!=control[34],"Target domain mask mismatch");c.targetTbeStep=c.stepIndex;
        c.planTick+=curTick()-c.targetPauseTick;scheduleNext(access.id);
    }else if(access.kind==TbeKind::ResponseRead) {
        auto control=output.words[3].decode(tbeCorrected);validateTbeControl(c,control,c.encodingReady,true);
        if(!c.plan.write)restoreDescriptor(c,pact::imageDescriptor(control,0xb2));
        else panic_if(pact::imageDescriptor(control,0xb5).address!=c.lineAddress,"Fill response source mismatch");
        c.image=output.words[c.plan.write?0:1].decode(tbeCorrected);c.imageReady=true;c.responseFetched=true;finish(access.id);
    }
}
void PactMlcCache::retry(unsigned id,Wait reason) {
    auto &c=*contexts[id];c.wait=reason;
    schedule(c.event,clockEdge(Cycles(1)));
}
void PactMlcCache::begin(unsigned id) {
    auto &c=*contexts[id];auto p=c.request;
    if(tagReadFree[c.bank]>curTick()) {
        c.wait=Wait::Lookup;schedule(c.event,tagReadFree[c.bank]);return;
    }
    tagReadFree[c.bank]=curTick()+clockPeriod();
    if(c.releasing){
        panic_if(!retirementClient->releaseAuthorized(c.lineAddress,c.releaseTicket),
            "Protocol release lacks completed latest-data responsibility transfer");
        auto found=manager.lookup(c.lineAddress);
        if(found){
            if(!manager.lockTile(c.bank,manager.set(c.lineAddress),found->first)){
                ++stats.lockWaitCycles;retry(id,Wait::Lookup);return;
            }
            c.locked=true;c.set=manager.set(c.lineAddress);c.tile=found->first;
            auto plan=manager.releasePlan(c.lineAddress,curTick()/clockPeriod(),true,c.tile);
            panic_if(!plan,"Release lookup changed while native tile reserved");
            c.plan=*plan;traceRequest(id,"release-hit");
            c.planTick=curTick();c.stepIndex=0;c.executing=false;scheduleNext(id);
        }else{
            traceRequest(id,"release-miss");c.plan={};c.stepIndex=0;
            // Lookup /idempotent ACK is timed, but never refetches backing.
            schedule(c.event,clockEdge(Cycles(2)));
        }
        requestTrace.flush();return;
    }
    auto found=manager.lookup(p->getAddr());
    if(found) {
        if(!manager.lockTile(c.bank,manager.set(p->getAddr()),found->first)) {
            ++stats.lockWaitCycles;retry(id,Wait::Lookup);return;
        }
        c.locked=true;c.set=manager.set(p->getAddr());c.tile=found->first;++stats.hits;
        c.rmwHit=singlePacketRmw(p);
        traceRequest(id,singlePacketRmw(p)?"rmw-hit":p->isRead()?"read-hit":fullOverwrite(p)?"full-hit":"partial-hit");
        if(p->isRead()||!fullOverwrite(p)) {
            c.plan=manager.readPlan(p->getAddr());c.planTick=curTick();c.stepIndex=0;
            c.executing=false;scheduleNext(id);
        }else {
            std::copy_n(p->getConstPtr<uint8_t>(),64,c.image.begin());c.imageReady=true;beginWrite(id);
        }
    }else {
        panic_if(protocolStore&&!fullOverwrite(p),
            "Strict encoded LLC read lacks a physical resident; never bypass Ruby to backing memory");
        ++stats.misses;
        traceRequest(id,singlePacketRmw(p)?"rmw-miss":p->isRead()?"read-miss":fullOverwrite(p)?"full-miss":"partial-miss");
        if(fullOverwrite(p)) {
            ++stats.fullWriteNoRead;std::copy_n(p->getConstPtr<uint8_t>(),64,c.image.begin());c.imageReady=true;
            // The plan already charges tag/encode stages. Full X is present
            // at ingress, so policy and encoding can overlap the tag lookup.
            beginWrite(id);
        }else schedule(new EventFunctionWrapper([this,id]{queueMemory(id,true);},name()+".miss",true),
                      clockEdge(Cycles(2)));
    }
}
void PactMlcCache::beginWrite(unsigned id) {
    auto &c=*contexts[id];
    panic_if(!c.imageReady,"Write planning before the latest complete image");
    c.policyStart=curTick();c.ownPrediction.reset();c.queryPending=false;
    c.hardCandidates.clear();c.hardPredictions.clear();c.candidateScanDone=false;
    if(!c.tbeInputReady&&!c.encodingPending){c.encodingPending=true;enqueueTbe(id,TbeKind::InputWrite);}
    if(manager.predictor.isClocked())policy(id);
    else if(c.encodingReady)prepareWrite(id);
    else c.wait=Wait::Frontend;
}
void PactMlcCache::policy(unsigned id) {
    auto &c=*contexts[id];auto &predictor=manager.predictor;
    if(c.queryPending) {
        auto result=predictor.take(c.bank,id);
        if(!result){++stats.predictorWaitCycles;retry(id,Wait::Policy);return;}
        c.queryPending=false;
        if(!c.ownPrediction) {
            c.ownPrediction=*result;
        }else c.hardPredictions.push_back({c.hardCandidates.at(c.hardPredictions.size()),*result});
    }
    if(c.ownPrediction&&!c.encodingReady){c.wait=Wait::Frontend;return;}
    if(c.ownPrediction&&!c.candidateScanDone) {
        c.candidateScanDone=true;
        if(!c.locked&&c.ownPrediction->write>=5&&c.inputEncoding.length<=32) {
            unsigned set=manager.set(c.lineAddress);
            for(unsigned tile=0;tile<manager.config().ways&&c.hardCandidates.size()<4;tile++) {
                auto &entry=manager.tile(c.bank,set,tile);
                if(entry.mode==pact::H&&!manager.locked(c.bank,set,tile))c.hardCandidates.push_back(entry.main.address);
            }
        }
    }
    if(c.ownPrediction&&c.hardPredictions.size()==c.hardCandidates.size()){prepareWrite(id);return;}
    uint64_t address=c.ownPrediction?c.hardCandidates.at(c.hardPredictions.size()):c.lineAddress;
    if(predictor.submit(c.bank,address,id))c.queryPending=true;
    ++stats.predictorWaitCycles;retry(id,Wait::Policy);
}
void PactMlcCache::prepareWrite(unsigned id) {
    auto &c=*contexts[id];
    panic_if(!c.encodingReady||c.encodingPending||!c.imageReady,"Write policy bypassed the encoder return");
    if(!c.tbePlanReady){c.wait=Wait::Tbe;enqueueTbe(id,TbeKind::PlanRead);return;}
    try {
        c.plan=manager.writePlan(c.lineAddress,c.image,curTick()/clockPeriod(),
            c.tbeSemanticUpdate,{},false,c.locked?std::optional<unsigned>(c.tile):std::nullopt,
            c.ownPrediction,manager.predictor.isClocked()?&c.hardPredictions:nullptr,c.inputObserved,&c.inputEncoding,true,c.tbeDataDirty);
        if(!c.locked) {
            manager.reserve(c.plan);c.locked=true;c.set=c.plan.set;c.tile=c.plan.tile;
        }
    }catch(const pact::Blocked &) {++stats.lockWaitCycles;retry(id,Wait::Write);return;}
    // Diagnostic snapshots of actual completed predictor queries / planner
    // decisions. No policy input, logical-data storage, or simulated shortcut.
    auto record=[&](const char *phase,Addr subject,const pact::Prediction &prediction){
        allocationTrace<<phase<<','<<curTick()<<','<<id<<','<<c.lineAddress<<','<<subject
            <<','<<c.bank<<','<<c.plan.set<<','<<c.plan.tile<<','<<unsigned(c.inputEncoding.length)
            <<','<<c.plan.newOwner<<','<<unsigned(prediction.write)<<','<<unsigned(prediction.hazard)
            <<','<<unsigned(prediction.support)<<','<<unsigned(c.plan.mode)<<','<<c.plan.victims.size()<<'\n';
    };
    record("planned",c.lineAddress,c.ownPrediction.value_or(pact::Prediction{}));
    for(const auto &[address,prediction]:c.hardPredictions)record("candidate",address,prediction);
    allocationTrace.flush();
    if(manager.predictor.isClocked())for(const auto &v:c.plan.victims)manager.predictor.censor(c.bank,v.address);
    c.victimReady.assign(c.plan.victims.size(),false);c.baseReady=false;
    c.sensedReady=false;c.eccReady=false;c.hardEccReady=false;c.softEccReady=false;
    c.patchXorReady=false;c.deltaExpandReady=false;
    // Own prediction overlaps the initial two-cycle tag/encode stage. Extra
    // candidate queries and port contention extend the real local schedule.
    Tick overlapped=curTick()-std::min(curTick(),2*clockPeriod());
    c.planTick=(manager.config().hybrid||manager.predictor.isClocked())?std::max(c.policyStart,overlapped):curTick();
    c.stepIndex=0;c.executing=false;c.creditWaitTick=curTick();
    c.targetTbeStep=unsigned(-1);
    if(retirementClient&&!c.plan.victims.empty())beginRetirement(id);
    else acquireExit(id);
}
void PactMlcCache::bindRetirementClient(PactRetirementClient *client){
    panic_if(!client||activeCount||(checkpointRestored&&!client->checkpointCapable())||(retirementClient&&retirementClient!=client),
        "Bind one retirement client only while quiescent");
    retirementClient=client;
}
void PactMlcCache::traceRetirement(unsigned id,const char *phase,Addr victim,unsigned source,bool dirty){
    const auto &c=*contexts.at(id);
    retirementTrace<<phase<<','<<curTick()<<','<<id<<','<<c.retirementToken<<','<<c.lineAddress<<','
        <<victim<<','<<source<<','<<dirty<<'\n';retirementTrace.flush();
}
PactMlcCache::Context &PactMlcCache::retirementContext(unsigned id,uint64_t token){
    panic_if(id>=contexts.size(),"Retirement reply slot outside finite native frames");
    auto &c=*contexts[id];
    panic_if(!c.active||!c.retirement||c.retirementToken!=token,
        "Stale native retirement slot /token");return c;
}
unsigned PactMlcCache::retirementVictim(Context &c,Addr address){
    for(unsigned i=0;i<c.plan.victims.size();i++)if(c.plan.victims[i].address==address)return i;
    panic("Native retirement reply address mismatch");
}
void PactMlcCache::beginRetirement(unsigned id){
    auto &c=*contexts.at(id);
    panic_if(!c.locked||c.executing||c.retirement||c.plan.victims.size()>2||c.startTick==MaxTick,
        "Invalid native retirement preflight");
    c.retirementToken=c.startTick+1;
    std::vector<PactRetirementClient::VictimInfo> proposal;
    for(const auto &v:c.plan.victims)proposal.push_back({v.address,v.dirty});
    auto grant=retirementClient->retirementPreflight(id,c.retirementToken,c.lineAddress,proposal);
    if(!grant){
        traceRetirement(id,"preflight-rejected");
        // No command has executed and the client reserved nothing. Never hold
        // a tile while waiting for a protocol transaction that may need it.
        manager.unlockTile(c.bank,c.set,c.tile);c.locked=false;
        retry(id,Wait::Write);return;
    }
    panic_if(grant->size()!=proposal.size(),"Retirement grant omitted a physical victim");
    for(unsigned i=0;i<proposal.size();i++){
        panic_if((*grant)[i].address!=proposal[i].address,"Retirement grant changed victim identity");
        (*grant)[i].dirty=(*grant)[i].dirty||proposal[i].dirty;
        c.retirementExternal[i]=!(*grant)[i].arrayCurrent;
        c.retirementNotify[i]=(*grant)[i].notifyDirectory;
    }
    auto draining=std::make_unique<pact::VictimDrain>();draining->begin(c.retirementToken,*grant);
    c.retirement=std::move(draining);c.wait=Wait::Retirement;
    for(const auto &r:*grant)traceRetirement(id,"begin",r.address,r.owner.value_or(8),r.dirty);
    retirementClient->retirementStart(id,c.retirementToken);
    retirementReady(id);
}
void PactMlcCache::retirementReady(unsigned id){
    auto &c=*contexts.at(id);
    if(c.wait==Wait::Retirement&&c.retirement->repliesComplete(c.retirementToken)&&!c.event.scheduled())
        schedule(c.event,clockEdge(Cycles(1)));
}
void PactMlcCache::retirementAck(unsigned id,uint64_t token,Addr address,unsigned source){
    auto &c=retirementContext(id,token);
    panic_if(clockEdge(Cycles(0))!=curTick(),"Retirement replies require a native clock edge");
    c.retirement->invalidateAck(token,address,source);traceRetirement(id,"ack",address,source);
    retirementReady(id);
}
void PactMlcCache::retirementOwnerCleanAck(unsigned id,uint64_t token,Addr address,unsigned source){
    auto &c=retirementContext(id,token);unsigned victim=retirementVictim(c,address);
    panic_if(clockEdge(Cycles(0))!=curTick()||c.retirementCapturing[victim],"Exclusive clean ACK on invalid native edge");
    c.retirement->ownerCleanAck(token,address,source);c.retirementExternal[victim]=false;
    traceRetirement(id,"owner-clean-ack",address,source);retirementReady(id);
}
void PactMlcCache::retirementOwnerData(unsigned id,uint64_t token,Addr address,unsigned source,
                                      const pact::Line &latest,bool dirty){
    auto &c=retirementContext(id,token);unsigned victim=retirementVictim(c,address);
    panic_if(clockEdge(Cycles(0))!=curTick()||c.retirementCapturing[victim]||
        !c.retirement->ownerExpected(token,address,source),"Unexpected native exclusive-owner reply");
    c.retirementCapturing[victim]=true;traceRetirement(id,"owner-arrival",address,source,dirty);
    // Bounded: at most one 64B capture event per admitted exclusive victim.
    // Capture takes one clock; the retained word is the actual protected data.
    schedule(new EventFunctionWrapper([this,id,token,address,source,latest,dirty,victim]{
        auto &live=retirementContext(id,token);
        panic_if(!live.retirementCapturing[victim],"Owner capture lost its live record");
        live.retirement->ownerData(token,address,source,latest,dirty);live.retirementCapturing[victim]=false;
        if(dirty&&manager.config().hybrid&&manager.config().predictor){
            manager.predictor.privateDirtyRecall(manager.bank(address),address,curTick()/clockPeriod());
            traceRetirement(id,"private-write-training",address,source,true);
        }
        traceRetirement(id,"owner-captured",address,source,dirty);retirementReady(id);
    },name()+".ownerCapture",true),clockEdge(Cycles(1)));
}
void PactMlcCache::injectRetirementBit(unsigned id,uint64_t token,Addr address,unsigned bit){
    auto &c=retirementContext(id,token);c.retirement->injectImageBit(token,address,bit);
}
void PactMlcCache::continueRetirement(unsigned id){
    auto &c=*contexts.at(id);
    panic_if(!c.retirement||!c.retirement->repliesComplete(c.retirementToken),"Retirement resumed before replies");
    // Rebuild victim reads from authoritative dirty/source state. Remote
    // latest data never goes through a stale local-array sense. Local images
    // still use real MRAM sense /ECC /decode and TBE write/read.
    std::vector<pact::Step> rebuilt;unsigned time=c.plan.steps.front().start;
    for(unsigned i=0;i<c.plan.steps.size();i++){
        auto step=c.plan.steps[i];
        if((step.op==pact::Op::ReadH||step.op==pact::Op::ReadS)&&step.purpose==pact::ReadPurpose::Victim){
            const unsigned victim=step.victimIndex;
            while(i<c.plan.steps.size()&&c.plan.steps[i].op!=pact::Op::Evict)++i;
            panic_if(i==c.plan.steps.size()||c.plan.steps[i].victimIndex!=victim,"Malformed victim read group");
            step=c.plan.steps[i];
        }
        if(step.op==pact::Op::Evict){
            auto &v=c.plan.victims.at(step.victimIndex);v.dirty=c.retirement->dirty(c.retirementToken,v.address);
            if(v.dirty&&!c.retirementExternal[step.victimIndex]){
                auto read=manager.readPlan(v.address);
                panic_if(read.bank!=c.bank||read.set!=c.set||read.tile!=c.tile,"Local victim moved during retirement");
                for(auto sense:read.steps){
                    sense.start=time;sense.purpose=pact::ReadPurpose::Victim;sense.victimIndex=step.victimIndex;
                    rebuilt.push_back(sense);time+=sense.duration;
                }
            }
        }
        step.start=time;rebuilt.push_back(step);time+=step.duration;
    }
    c.plan.steps=std::move(rebuilt);c.plan.cycles=time;
    traceRetirement(id,"replies-ready");acquireExit(id);
}
void PactMlcCache::authorizeDestruction(unsigned id){
    auto &c=*contexts.at(id);
    if(!c.retirement)return;
    panic_if(!c.retirement->canDestroy(c.retirementToken),"Physical destruction before coherence retirement");
    c.retirement->retire(c.retirementToken);c.retirement.reset();c.retirementReleased=true;
    traceRetirement(id,"destroy-authorized");retirementClient->retirementFinish(id,c.retirementToken);
}
void PactMlcCache::acquireExit(unsigned id) {
    auto &c=*contexts[id];unsigned needed=0;
    for(auto &v:c.plan.victims)needed+=v.dirty;
    if(exitUsed[c.bank]+needed>exitPerBank) {
        ++stats.exitWaitCycles;retry(id,Wait::ExitCredits);return;
    }
    c.exitReserved=needed;exitUsed[c.bank]+=needed;
    c.planTick+=curTick()-c.creditWaitTick;scheduleNext(id);
}
void PactMlcCache::scheduleNext(unsigned id) {
    auto &c=*contexts[id];c.wait=Wait::None;
    auto &s=c.plan.steps.at(c.stepIndex);
    Tick when=c.planTick+s.start*clockPeriod();
    panic_if(when<curTick(),"Pact stage dependency scheduled in the past");
    schedule(c.event,when);
}
void PactMlcCache::queueMemory(unsigned id,bool fill,const pact::Victim *v) {
    auto &c=*contexts[id];Addr addr=fill?(c.request->getAddr()&~Addr(63)):v->address;
    panic_if(c.memoryPending,"Two backing packets in one finite native frame");
    unsigned victim=fill?unsigned(-1):c.plan.steps.at(c.stepIndex-1).victimIndex;
    auto req=std::make_shared<Request>(addr,64,0,rid);
    bool control=!fill&&!v->dirty;
    auto p=new Packet(req,fill?MemCmd::ReadReq:control?MemCmd::InvalidateReq:MemCmd::WriteReq);
    if(!control)p->allocate();
    if(!fill&&!control)std::copy(v->data.begin(),v->data.end(),p->getPtr<uint8_t>());
    p->pushSenderState(new MemoryState(id,fill,c.startTick,addr,victim,control));c.memoryPending=true;memoryQueue.push_back(p);
    panic_if(memoryQueue.size()>contexts.size(),"Memory queue exceeded transaction credit");
    sendMemory();
}
void PactMlcCache::sendMemory() {
    if(memoryBlocked)return;
    while(!memoryQueue.empty()) {
        auto p=memoryQueue.front();auto state=dynamic_cast<MemoryState*>(p->senderState);
        panic_if(!state,"Missing backing request identity");
        unsigned slot=state->slot;bool fill=state->fill,control=state->control;
        Tick origin=contexts.at(slot)->startTick;Addr address=p->getAddr();
        if(!mem.sendTimingReq(p)){memoryBlocked=true;return;}
        // Ownership has transferred; do not dereference p or its sender state.
        if(fill)++stats.backingReads;else if(control)++stats.backingControls;else ++stats.backingWrites;
        backingTrace<<curTick()<<','<<slot<<','<<origin<<','<<address<<','<<fill<<','<<control<<'\n';
        memoryQueue.pop_front();
    }
}
void PactMlcCache::memoryDone(PacketPtr p) {
    Tick delay=p->headerDelay+p->payloadDelay;p->headerDelay=0;p->payloadDelay=0;
    Tick ready=inputEdge(curTick()+delay);
    if(ready>curTick())schedule(new EventFunctionWrapper([this,p]{processMemoryDone(p);},name()+".memoryIngress",true),ready);
    else processMemoryDone(p);
}
void PactMlcCache::processMemoryDone(PacketPtr p) {
    auto state=dynamic_cast<MemoryState*>(p->popSenderState());
    panic_if(!state,"Missing Pact memory transaction identity");
    unsigned id=state->slot;auto &c=*contexts.at(id);
    panic_if(!c.active||!c.memoryPending||c.startTick!=state->origin||p->getAddr()!=state->address||
        p->getSize()!=64||p->isError()||p->cmd!=(state->fill?MemCmd::ReadResp:state->control?MemCmd::InvalidateResp:MemCmd::WriteResp),
        "Stale /malformed /failed backing response");
    c.memoryPending=false;
    if(state->fill) {
        std::copy_n(p->getConstPtr<uint8_t>(),64,c.image.begin());c.imageReady=true;
        delete state;delete p;
        c.readMeta={};c.readMeta.op=pact::Op::ReadH;c.readMeta.codec=15;c.readMeta.pair=true;c.readMeta.purpose=pact::ReadPurpose::Target;
        c.readBacking=true;c.readOwner=false;enqueueTbe(id,TbeKind::ImageWrite);
    }else {
        panic_if(!state->control&&(!c.exitReserved||!exitUsed[c.bank]),"Writeback without exit responsibility credit");
        panic_if(!c.stepIndex||c.plan.steps.at(c.stepIndex-1).op!=pact::Op::Evict||
            c.plan.steps.at(c.stepIndex-1).victimIndex!=state->victim||
            c.plan.victims.at(state->victim).address!=state->address,"Writeback ACK changed victim");
        if(c.retirement){
            if(state->control)c.retirement->cleanNotification(c.retirementToken,state->address,true);
            else c.retirement->handoff(c.retirementToken,state->address,true);
            traceRetirement(id,state->control?"clean-notification":"dirty-handoff",state->address,8,!state->control);
        }
        if(!state->control){--c.exitReserved;--exitUsed[c.bank];}
        delete state;delete p;c.planTick+=curTick()-c.pauseTick;scheduleNext(id);
    }
}
void PactMlcCache::advance(unsigned id) {
    auto &c=*contexts[id];
    if(c.wait!=Wait::None) {
        Wait reason=c.wait;c.wait=Wait::None;
        if(reason==Wait::Lookup)begin(id);
        else if(reason==Wait::Write)beginWrite(id);
        else if(reason==Wait::Policy)policy(id);
        else if(reason==Wait::Rmw) {
            // Retain the decoded old image in its existing TBE BEFORE waiting
            // for the ALU. The compute completion does not re-read the array.
            enqueueRmw(id);
        }
        else if(reason==Wait::RmwDone) {
            panic_if(rmwOwner.at(c.bank)!=int(id)||curTick()!=c.rmwStartTick+rmwCycles*clockPeriod(),
                     "RMW completion has wrong owner or latency");
            applyRmw(id);
            rmwPortTrace<<"done,"<<curTick()/clockPeriod()<<','<<c.bank<<','<<id<<','<<c.startTick<<','
                <<c.lineAddress<<','<<c.rmwReadyTick/clockPeriod()<<','<<c.rmwStartTick/clockPeriod()<<','<<curTick()/clockPeriod()<<'\n';
            rmwOwner[c.bank]=-1;startRmw(c.bank);
            if(c.rmwModified||!c.rmwHit)beginWrite(id);
            else {
                // Failed hit CAS skips programming; issue+queue delay is
                // already paid. Keep the existing two-cycle output transfer.
                schedule(c.event,clockEdge(Cycles(2)));
            }
        }
        else if(reason==Wait::ExitCredits)acquireExit(id);
        else if(reason==Wait::Retirement)continueRetirement(id);
        else if(reason==Wait::RetirementImage){
            const auto &step=c.plan.steps.at(c.stepIndex);auto &v=c.plan.victims.at(step.victimIndex);
            panic_if(step.op!=pact::Op::Evict||!c.retirement||!c.retirementExternal[step.victimIndex],
                "Owner image fetched outside its retirement stage");
            v.data=c.retirement->image(c.retirementToken,v.address);c.victimReady.at(step.victimIndex)=true;
            c.readMeta={};c.readMeta.op=pact::Op::ReadH;c.readMeta.codec=15;c.readMeta.pair=true;
            c.readMeta.purpose=pact::ReadPurpose::Victim;c.readMeta.victimIndex=step.victimIndex;
            c.readBacking=false;c.readOwner=true;c.retirementImageLoading=true;c.wait=Wait::Tbe;
            enqueueTbe(id,TbeKind::ImageWrite);
        }
        else panic("Context event fired while a pipeline exclusively owns its continuation");
        return;
    }
    if(c.stepIndex==c.plan.steps.size()) {finish(id);return;}
    const auto &s=c.plan.steps[c.stepIndex];
    if(!c.executing) {
        if(c.retirement&&s.op==pact::Op::Evict&&c.plan.victims.at(s.victimIndex).dirty&&
            c.retirementExternal[s.victimIndex]&&!c.victimReady.at(s.victimIndex)){
            c.retirementImagePause=curTick();c.wait=Wait::RetirementImage;
            schedule(c.event,clockEdge(Cycles(1)));return;
        }
        if(s.op==pact::Op::WriteH||s.op==pact::Op::WriteS||s.op==pact::Op::DropSide||s.op==pact::Op::Commit)
            authorizeDestruction(id);
        if(s.op==pact::Op::EccEncode&&c.targetTbeStep!=c.stepIndex) {
            c.wait=Wait::Tbe;c.targetPauseTick=curTick();enqueueTbe(id,TbeKind::TargetWrite);return;
        }
        std::optional<PipeKind> kind;
        switch(s.op) {
          case pact::Op::EccDecode:kind=PipeKind::EccDecode;break;
          case pact::Op::Decode:case pact::Op::DecodeDelta:kind=PipeKind::Decode;break;
          case pact::Op::PatchEncode:kind=PipeKind::Patch;break;
          case pact::Op::EccEncode:kind=PipeKind::EccEncode;break;
          case pact::Op::PatchXor:case pact::Op::DeltaXor:kind=PipeKind::Xor;break;
          default:break;
        }
        if(kind){enqueuePipeline(id,*kind,c.stepIndex,s.duration);return;}
        if(s.op==pact::Op::WriteH||s.op==pact::Op::WriteS)
            panic_if(c.plan.deferredDelta||!(s.op==pact::Op::WriteH?c.hardEccReady:c.softEccReady),
                     "Physical program issue before fit / target ECC return");
        bool array=s.op==pact::Op::ReadS||s.op==pact::Op::ReadH||
                   s.op==pact::Op::WriteH||s.op==pact::Op::WriteS;
        bool metadata=s.op==pact::Op::Commit||s.op==pact::Op::DropSide;
        Tick *free=array?&arrayFree[c.bank]:metadata?&commitFree[c.bank]:nullptr;
        if(free&&*free>curTick()) {
            Tick waiting=*free-curTick();c.planTick+=waiting;
            if(array)stats.arrayWaitCycles+=waiting/clockPeriod();
            schedule(c.event,*free);return;
        }
        if(free)*free=curTick()+s.duration*clockPeriod();
        c.executing=true;schedule(c.event,curTick()+s.duration*clockPeriod());return;
    }
    completeStep(id);
}
void PactMlcCache::completeStep(unsigned id) {
    auto &c=*contexts.at(id);const auto s=c.plan.steps.at(c.stepIndex);
    panic_if(!c.executing,"Completing a stage without actual issue");
    c.executing=false;++c.stepIndex;
    if(s.op==pact::Op::ReadS||s.op==pact::Op::ReadH) {
        panic_if(c.sensedReady,"Overwriting an unconsumed physical sense result");
        c.sensed=manager.sense(c.plan,s);c.readMeta=s;c.sensedReady=true;c.eccReady=false;c.readBacking=false;c.readOwner=false;
    }else if(s.op==pact::Op::WriteH||s.op==pact::Op::WriteS) {
        bool &ready=s.op==pact::Op::WriteH?c.hardEccReady:c.softEccReady;
        panic_if(!ready,"Programming before target ECC computation");
        manager.execute(c.plan,s,curTick()/clockPeriod(),s.op==pact::Op::WriteH?&c.hardEcc:&c.softEcc);
        ready=false;
    }else manager.execute(c.plan,s,curTick()/clockPeriod());
    // Read actual published ownership AFTER the command, not SELECT's plan.
    // This is observation only; never used as data or placement authority.
    const auto &actual=manager.tile(c.plan.bank,c.plan.set,c.plan.tile);
    trace<<curTick()<<','<<c.plan.bank<<','<<c.plan.set<<','<<c.plan.tile<<','<<c.plan.address
         <<','<<unsigned(s.op)<<','<<s.duration<<','<<id<<','<<c.startTick
         <<','<<unsigned(actual.mode)<<','<<actual.main.valid<<','<<actual.main.address
         <<','<<actual.side.valid<<','<<actual.side.address<<'\n';
    if(retirementClient)trace.flush(); // preserve all actual commands in fail-stop diagnostics
    if(s.op==pact::Op::ReadS||s.op==pact::Op::ReadH) {
        c.sensePauseTick=curTick();c.wait=Wait::Tbe;enqueueTbe(id,TbeKind::SenseWrite);return;
    }
    if(s.op==pact::Op::Evict&&(c.plan.victims[s.victimIndex].dirty||c.retirementNotify[s.victimIndex])) {
        panic_if(c.plan.victims[s.victimIndex].dirty&&!c.victimReady.at(s.victimIndex),"Dirty writeback before physical decode");
        c.pauseTick=curTick();queueMemory(id,false,&c.plan.victims[s.victimIndex]);
        c.plan.victims[s.victimIndex].data.fill(0);c.victimReady[s.victimIndex]=false;return;
    }
    if(c.stepIndex<c.plan.steps.size()){scheduleNext(id);return;}
    if(!c.plan.write&&c.request->isWrite()) {
        if(singlePacketRmw(c.request)) {
            readyRmw(id,c.planTick+(c.plan.cycles-2)*clockPeriod());return;
        }
        panic_if(!c.imageReady,"Partial merge before staged logical decode");
        mergeWrite(c);
        schedule(new EventFunctionWrapper([this,id]{beginWrite(id);},name()+".merge",true),
                 c.planTick+(c.plan.cycles-1)*clockPeriod());return;
    }
    Tick completion=c.planTick+(c.plan.cycles+(c.plan.write&&c.request->isRead()?2:0))*clockPeriod();
    if(curTick()<completion){schedule(c.event,completion);return;}
    finish(id);
}
void PactMlcCache::finish(unsigned id) {
    auto &c=*contexts[id];auto p=c.request;
    if(p->isRead()&&!singlePacketRmw(p)&&!c.responseFetched) {
        c.wait=Wait::Tbe;enqueueTbe(id,TbeKind::ResponseRead);return;
    }
    syncStats();trace.flush();predictorTrace.flush();sampleFaultTrace.flush();requestTrace.flush();backingTrace.flush();rmwTrace.flush();rmwPortTrace.flush();pipelineTrace.flush();tbeTrace.flush();
    panic_if(singlePacketRmw(p)&&!c.rmwApplied,"Swap response before the old value was captured");
    if(p->isRead()&&!singlePacketRmw(p)) {
        panic_if(!c.imageReady,"Read response bypassed staged physical decode / fill image");
        std::copy_n(c.image.begin()+(p->getAddr()&63),p->getSize(),p->getPtr<uint8_t>());
    }
    if(!p->needsResponse()){delete p;release(id);return;}
    p->makeResponse();responses.push_back(id);
    panic_if(responses.size()>contexts.size(),"Response queue exceeded transaction credit");
    respond();
}
void PactMlcCache::release(unsigned id) {
    auto &c=*contexts[id];
    panic_if(c.exitReserved,"Retiring before dirty responsibility handoff");
    panic_if(c.tbeBusy,"Retiring before protected TBE handoff");
    panic_if(c.memoryPending||c.retirement||c.retirementImageLoading||
        c.retirementCapturing[0]||c.retirementCapturing[1],"Retiring before coherence /backing completion");
    if(c.locked)manager.unlockTile(c.bank,c.set,c.tile);
    c.request=nullptr;c.active=false;c.locked=false;--activeCount;--bankActive[c.bank];
    if(c.releasing)retirementClient->releaseFinished(c.lineAddress,c.releaseTicket);
    if(activeCount==0)manager.validate();
    if(cpu.retry){cpu.retry=false;cpu.sendRetryReq();}
    if(activeCount==0)signalDrainDone();
}
void PactMlcCache::respond() {
    if(responseBlocked)return;
    while(!responses.empty()) {
        unsigned id=responses.front();auto &c=*contexts[id];
        if(!cpu.sendTimingResp(c.request)){++stats.responseBlockedEvents;responseBlocked=true;return;}
        stats.responseCycles.sample((curTick()-c.startTick)/clockPeriod());
        responses.pop_front();release(id);
    }
}
void PactMlcCache::syncStats() {
    stats.hardWrites=manager.stats.wh;stats.softWrites=manager.stats.ws;
    stats.hardReads=manager.stats.rh;stats.softReads=manager.stats.rs;
    stats.evictions=manager.stats.evictions;stats.deltaSuccess=manager.stats.deltaSuccess;
    stats.deltaFail=manager.stats.deltaFail;
    stats.sharing=manager.stats.sharing;stats.strictExits=manager.stats.exits;
    stats.dataEccCorrected=manager.stats.eccCorrected;
    stats.tbeEccCorrected=tbeCorrected;
    auto &p=manager.predictor.stats;stats.predictorQueries=p.queries;stats.predictorTraining=p.trains;
    stats.predictorSweeps=p.sweeps;stats.predictorDropped=p.dropped;stats.predictorAliasDropped=p.aliasDropped;
    stats.predictorEpochDropped=p.epochDropped;
    auto s=manager.predictor.sampleMetrics();stats.sampleEccCorrected=s.corrected;stats.sampleEccUncorrectable=s.uncorrectable;
}
void PactMlcCache::functional(PacketPtr p) {
    panic_if(retirementClient,"Bound coherent store requires protocol-aware functional access");
    panic_if(activeCount,"Drain timing transactions before functional accesses");
    panic_if((p->getAddr()&63)+p->getSize()>64,"Pact functional request crosses a line");
    panic_if(unsupportedAtomic(p),"Unsupported Pact functional atomic opcode %s",p->cmdString());
    panic_if(p->isRead()==p->isWrite(),"Unsupported Pact functional opcode %s",p->cmdString());
    if(p->isRead())++stats.functionalReads;else ++stats.functionalWrites;
    auto report=[&](const char *action){
        functionalTrace<<curTick()<<','<<p->getAddr()<<','<<unsigned(p->getSize())<<','<<p->isWrite()<<','<<action<<','
            <<p->req->getByteEnable().empty()<<'\n';
        functionalTrace.flush();
    };
    if(zeroEnabledWrite(p)) {report("invalid");p->makeResponse();p->setBadCommand();return;}
    if(!manager.lookup(p->getAddr())){report("miss");mem.sendFunctional(p);return;}
    report("hit");
    auto image=manager.load(p->getAddr());
    if(p->isRead()) {
        ++stats.functionalReadHits;
        std::copy_n(image.begin()+(p->getAddr()&63),p->getSize(),p->getPtr<uint8_t>());p->makeResponse();
    }else {
        ++stats.functionalWriteHits;
        p->writeDataToBlock(image.data(),64);
        std::vector<std::pair<uint64_t,pact::Prediction>> noCandidates;
        auto pl=manager.writePlan(p->getAddr(),image,curTick()/clockPeriod(),true,{},false,{},
            manager.predictor.isClocked()?std::optional<pact::Prediction>(pact::Prediction{}):std::nullopt,
            manager.predictor.isClocked()?&noCandidates:nullptr);
        for(auto &v:pl.victims)if(v.dirty) {
            auto req=std::make_shared<Request>(v.address,64,0,rid);
            Packet wb(req,MemCmd::WriteReq);wb.dataStatic(v.data.data());mem.sendFunctional(&wb);
        }
        manager.run(pl);p->makeResponse();
    }
}
// Functional debug operations do not issue timing array commands or charge
// their latency. Timing accesses after a release still use the real fill path.
pact::Line PactMlcCache::protocolFunctionalRead(Addr address,PactRetirementClient *authority){
    panic_if(!protocolStore||authority!=retirementClient||!authority||
        drainState()!=DrainState::Drained||activeCount||!manager.quiescent()||
        (address&63)||(address>>48),"Protocol functional read requires drained bound authority");
    panic_if(!manager.lookup(address),"Protocol functional read has no physical resident");
    ++stats.functionalReads;++stats.functionalReadHits;
    functionalTrace<<curTick()<<','<<address<<",64,0,coherent-read,1\n";functionalTrace.flush();
    return manager.load(address); // Real H/S + ECC + codec /Delta decode.
}
void PactMlcCache::protocolFunctionalRelease(Addr address,PactRetirementClient *authority){
    panic_if(!protocolStore||authority!=retirementClient||!authority||
        drainState()!=DrainState::Drained||activeCount||!manager.quiescent(),
        "Protocol functional release requires drained bound authority");
    auto plan=manager.releasePlan(address,curTick()/clockPeriod(),true);
    panic_if(!plan,"Protocol functional release has no physical resident");
    for(const auto &step:plan->steps)manager.execute(*plan,step,curTick()/clockPeriod());
    manager.validate();++stats.functionalWrites;++stats.functionalWriteHits;
    functionalTrace<<curTick()<<','<<address<<",64,1,coherent-release,1\n";functionalTrace.flush();
    syncStats();
}
DrainState PactMlcCache::drain() {
    // Background predictor operations need not be flushed: the checkpoint
    // preserves them and the two event positions. Keep their clocks running
    // while other objects drain, including late upstream arrivals.
    if(activeCount)return DrainState::Draining;
    for(unsigned bank=0;bank<rmwWaiting.size();bank++)
        panic_if(!rmwWaiting[bank].empty()||rmwOwner[bank]>=0,"Pact drain has orphan RMW jobs");
    for(const auto &unit:pipelines)
        panic_if(!unit->waiting.empty()||!unit->completed.empty()||unit->inFlight||
            unit->issueEvent.scheduled()||unit->returnEvent.scheduled(),"Pact drain has orphan pipeline jobs");
    for(const auto &bank:tbeBanks)
        panic_if(!bank->waiting.empty()||bank->inFlight||bank->event.scheduled(),"Pact drain has orphan TBE port jobs");
    panic_if(!memoryQueue.empty()||!responses.empty()||memoryBlocked||responseBlocked||!manager.quiescent(),
             "Pact drain has orphan data / reservation state");
    return DrainState::Drained;
}
void PactMlcCache::serialize(CheckpointOut&cp) const {
    panic_if(retirementClient&&!retirementClient->checkpointPrepared(),"Bound coherent store checkpoint needs protocol state serialization");
    panic_if(activeCount||cpu.retry||!memoryQueue.empty()||!responses.empty()||!manager.quiescent(),"Checkpoint before Pact drain");
    ClockedObject::serialize(cp);
    trace.flush();predictorTrace.flush();sampleFaultTrace.flush();requestTrace.flush();backingTrace.flush();functionalTrace.flush();rmwTrace.flush();rmwPortTrace.flush();pipelineTrace.flush();tbeTrace.flush();
    for(unsigned bank=0;bank<rmwWaiting.size();bank++)
        panic_if(!rmwWaiting[bank].empty()||rmwOwner[bank]>=0,"Checkpoint has orphan RMW jobs");
    for(const auto &unit:pipelines)
        panic_if(!unit->waiting.empty()||!unit->completed.empty()||unit->inFlight||
            unit->issueEvent.scheduled()||unit->returnEvent.scheduled(),"Checkpoint has orphan pipeline jobs");
    for(const auto &bank:tbeBanks)
        panic_if(!bank->waiting.empty()||bank->inFlight||bank->event.scheduled(),"Checkpoint has orphan TBE jobs");
    paramOut(cp,"pact_state",pact::stateHex(manager.saveState()));
    paramOut(cp,"pact_clock_period",clockPeriod());
    paramOut(cp,"pact_tbes",tbesPerBank);paramOut(cp,"pact_reserved",reservedTbes);paramOut(cp,"pact_exits",exitPerBank);
    paramOut(cp,"pact_rmw_cycles",rmwCycles);
    paramOut(cp,"pact_pipeline_version",unsigned(1));
    paramOut(cp,"pact_tbe_port_version",unsigned(3));
    paramOut(cp,"pact_started",checkpointStarted);paramOut(cp,"pact_sample_fault_injected",sampleFaultInjected);
    paramOut(cp,"pact_begin_pending",predictorBeginEvent.scheduled());
    paramOut(cp,"pact_end_pending",predictorEndEvent.scheduled());
    paramOut(cp,"pact_begin_tick",predictorBeginEvent.scheduled()?predictorBeginEvent.when():Tick(0));
    paramOut(cp,"pact_end_tick",predictorEndEvent.scheduled()?predictorEndEvent.when():Tick(0));
}
void PactMlcCache::unserialize(CheckpointIn&cp) {
    panic_if(retirementClient&&!retirementClient->checkpointCapable(),"Bound coherent store restore needs protocol state serialization");
    ClockedObject::unserialize(cp);std::string encoded;Tick period;unsigned tbes,reserved,exits,rmw_cycles;
    paramIn(cp,"pact_clock_period",period);paramIn(cp,"pact_tbes",tbes);paramIn(cp,"pact_reserved",reserved);paramIn(cp,"pact_exits",exits);
    fatal_if(period!=clockPeriod()||tbes!=tbesPerBank||reserved!=reservedTbes||exits!=exitPerBank,"Checkpoint controller resources differ");
    paramIn(cp,"pact_rmw_cycles",rmw_cycles);fatal_if(rmw_cycles!=rmwCycles,"Checkpoint RMW latency differs");
    unsigned pipeline_version;paramIn(cp,"pact_pipeline_version",pipeline_version);
    fatal_if(pipeline_version!=1,"Checkpoint pipeline resources differ");
    unsigned tbe_version;paramIn(cp,"pact_tbe_port_version",tbe_version);
    fatal_if(tbe_version!=3,"Checkpoint TBE ports differ");
    paramIn(cp,"pact_state",encoded);manager.restoreState(pact::stateUnhex(encoded));
    paramIn(cp,"pact_started",checkpointStarted);paramIn(cp,"pact_sample_fault_injected",sampleFaultInjected);
    paramIn(cp,"pact_begin_pending",restoredBeginPending);paramIn(cp,"pact_end_pending",restoredEndPending);
    paramIn(cp,"pact_begin_tick",restoredBeginTick);paramIn(cp,"pact_end_tick",restoredEndTick);
    std::fill(arrayFree.begin(),arrayFree.end(),curTick());std::fill(commitFree.begin(),commitFree.end(),curTick());
    std::fill(tagReadFree.begin(),tagReadFree.end(),curTick());checkpointRestored=true;
    for(auto &queue:rmwWaiting)queue.clear();
    std::fill(rmwOwner.begin(),rmwOwner.end(),-1);
    for(auto &unit:pipelines) {
        panic_if(unit->issueEvent.scheduled()||unit->returnEvent.scheduled(),"Restoring over live pipeline events");
        unit->waiting.clear();unit->completed.clear();unit->inFlight=0;
        unit->nextIssue=curTick();unit->nextReturn=curTick();
    }
    for(auto &bank:tbeBanks) {
        panic_if(bank->event.scheduled(),"Restoring over live TBE port events");
        bank->waiting.clear();bank->inFlight=0;bank->nextIssue=curTick();
        bank->ram.tick(pact::TbeRam::Input{},true);
    }
}
void PactMlcCache::resetStats() {
    ClockedObject::resetStats();manager.resetMetrics();
    tbeCorrected=0;
    stats.maxInFlight=activeCount;unsigned banks=0,peak=0;
    for(auto count:bankActive){banks+=count!=0;peak=std::max(peak,count);}
    stats.maxConcurrent=banks;stats.maxBankInFlight=peak;
    unsigned activeAlus=0;size_t waiting=0;
    for(unsigned bank=0;bank<rmwWaiting.size();bank++) {
        waiting=std::max(waiting,rmwWaiting[bank].size());activeAlus+=rmwOwner[bank]>=0;
    }
    stats.maxRmwQueued=waiting;stats.maxRmwInFlight=activeAlus;
    unsigned pipeQueued=0,pipeActive=0;
    for(const auto &unit:pipelines) {
        pipeQueued=std::max(pipeQueued,unsigned(unit->waiting.size()));
        pipeActive=std::max(pipeActive,unit->inFlight);
    }
    stats.maxPipelineQueued=pipeQueued;stats.maxPipelineInFlight=pipeActive;
    unsigned tbeQueued=0;for(const auto &bank:tbeBanks)tbeQueued=std::max(tbeQueued,unsigned(bank->waiting.size()));
    stats.maxTbeQueued=tbeQueued;
}
void PactMlcCache::loadState(CheckpointIn&cp){
    fatal_if(!cp.sectionExists(name()),"Missing Pact cache checkpoint section: %s",name());
    SimObject::loadState(cp);
}
}

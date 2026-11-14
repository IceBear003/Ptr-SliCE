#pragma once
#include "mem/port.hh"
#include "base/statistics.hh"
#include "params/PactMlcCache.hh"
#include "sim/clocked_object.hh"
#include "sim/system.hh"
#include "../../../core/manager.hh"
#include "../../../core/tbe_ram.hh"
#include "../../../core/tbe_image.hh"
#include "../../../core/restore_selector.hh"
#include "pact/retirement_client.hh"
#include <deque>
#include <fstream>
#include <memory>
namespace gem5 {
class PactMlcCache : public ClockedObject {
    class CpuPort : public ResponsePort {
        PactMlcCache &owner;
      public:
        bool retry=false;
        CpuPort(const std::string &n,PactMlcCache &o):ResponsePort(n),owner(o){}
        AddrRangeList getAddrRanges() const override {return owner.mem.getAddrRanges();}
        bool recvTimingReq(PacketPtr p) override;
        void recvRespRetry() override;
        Tick recvAtomic(PacketPtr) override;
        void recvFunctional(PacketPtr p) override {owner.functional(p);}
    };
    class MemPort : public RequestPort {
        PactMlcCache &owner;
      public:
        MemPort(const std::string &n,PactMlcCache &o):RequestPort(n),owner(o){}
        bool recvTimingResp(PacketPtr p) override {owner.memoryDone(p);return true;}
        void recvReqRetry() override;
        void recvRangeChange() override {owner.cpu.sendRangeChange();}
    };
    struct MemoryState:Packet::SenderState {
        unsigned slot,victim;bool fill,control;Tick origin;Addr address;
        MemoryState(unsigned id,bool f,Tick o,Addr a,unsigned v,bool c=false):
            slot(id),victim(v),fill(f),control(c),origin(o),address(a){}
    };
    enum class Wait {None,Lookup,Write,ExitCredits,Policy,Frontend,Pipeline,Tbe,Rmw,RmwQueued,RmwDone,RetainCommit,SelectionDone,RetirementStart,FlushPreflight,FlushCommit,
                     Retirement,RetirementImage,BackingCredit,BackingAck};
    enum class PipeKind {Encode,EccDecode,Decode,Patch,EccEncode,Xor,Count};
    static constexpr unsigned FrontStep=unsigned(-1);
    struct PipeJob {
        unsigned id=0,step=FrontStep,latency=0;
        Tick origin=0,ready=0,start=0,compute=0;
    };
    struct Pipeline {
        unsigned bank,capacity,inFlight=0;PipeKind kind;
        Tick nextIssue=0,nextReturn=0;
        std::deque<PipeJob> waiting,completed;
        EventFunctionWrapper issueEvent,returnEvent;
        Pipeline(PactMlcCache &owner,unsigned index,unsigned b,PipeKind k,unsigned slots):
          bank(b),capacity(slots),kind(k),
          issueEvent([&owner,index]{owner.pipelineIssue(index);},owner.name()+".pipeIssue"+std::to_string(index),false,Event::Priority(20)),
          returnEvent([&owner,index]{owner.pipelineReturn(index);},owner.name()+".pipeReturn"+std::to_string(index),false,Event::Priority(5)){}
    };
    enum class TbeKind {InputWrite,InputRead,EncodedWrite,PlanRead,SenseWrite,SenseRead,ImageWrite,ImageRead,ResponseRead,
                        ExpandWrite,ExpandRead,PatchWrite,PatchRead,TargetWrite,TargetRead,BackingRead,MigrationInputRead,PackInputRead};
    struct TbeAccess {
        unsigned id=0,readMask=0,writeMask=0,serial=0,producer=0;TbeKind kind=TbeKind::InputWrite;
        Tick origin=0,ready=0,start=0;std::optional<PipeJob> encoder;
        pact::ImageDescriptor descriptor{};
    };
    struct TbeBank {
        pact::TbeRam ram;unsigned inFlight=0;
        Tick nextIssue=0;std::deque<TbeAccess> waiting;
        EventFunctionWrapper event;
        TbeBank(PactMlcCache &owner,unsigned bank,unsigned slots):ram(slots),
          event([&owner,bank]{owner.tbeIssue(bank);},owner.name()+".tbeIssue"+std::to_string(bank),false,Event::Priority(30)){}
    };
    struct Context {
        PacketPtr request=nullptr;Addr lineAddress=0;bool active=false,locked=false,executing=false,inputObserved=false;
        bool rmwApplied=false,rmwModified=false,rmwHit=false;
        bool imageReady=false,encodingReady=false,encodingPending=false,candidateScanDone=false;
        bool sensedReady=false,eccReady=false,baseReady=false,hardEccReady=false,softEccReady=false;
        bool patchXorReady=false,deltaExpandReady=false;
        bool tbeBusy=false,tbeInputReady=false,tbePlanReady=false,tbeSemanticUpdate=false,tbeDataDirty=false;
        bool readBacking=false,responseFetched=false;
        bool readOwner=false,backingFillWaiting=false;
        unsigned memoryPending=0;
        bool siblingProtected=false;pact::SiblingPermit siblingPermit;
        bool migrationLocked=false,moveCommitted=false;
        std::array<bool,2> victimMemoryPending{};
        Tick backingAckPauseTick=0;
        bool releasing=false;uint64_t releaseTicket=0;
        bool retirementReleased=false,retirementImageLoading=false;
        bool retaining=false,retainFallback=false,retainedPrivateDirty=false,selectionCandidate=false;
        bool dataOnly=false;
        uint64_t retirementToken=0;Tick retirementImagePause=0;
        std::unique_ptr<pact::VictimDrain> retirement;
        std::array<bool,2> retirementExternal{},retirementCapturing{},retirementNotify{};
        unsigned tbeSerial=0,targetTbeStep=unsigned(-1);Tick sensePauseTick=0,targetPauseTick=0;
        pact::Encoded inputEncoding; pact::PhysicalImage sensed;pact::Step readMeta{};
        pact::Line baseImage{};std::array<uint8_t,4> hardEcc{},softEcc{};
        std::vector<bool> victimReady;
        bool queryPending=false;std::optional<pact::Prediction> ownPrediction;
        std::vector<uint64_t> hardCandidates;
        std::vector<std::pair<uint64_t,pact::Prediction>> hardPredictions;
        unsigned bank,set=0,tile=0,exitReserved=0;
        Tick startTick=0,planTick=0,pauseTick=0,creditWaitTick=0,policyStart=0;
        Tick rmwReadyTick=0,rmwStartTick=0;
        pact::Line image{};pact::Plan plan;size_t stepIndex=0;
        Wait wait=Wait::None;
        EventFunctionWrapper event,rmwEvent;
        Context(PactMlcCache &owner,unsigned id,unsigned b):bank(b),
          event([&owner,id]{owner.advance(id);},owner.name()+".transaction"+std::to_string(id)),
          rmwEvent([&owner,id]{owner.advance(id);},owner.name()+".rmwComplete"+std::to_string(id),false,Event::Priority(-5)){}
    };
    CpuPort cpu;MemPort mem;pact::Manager manager;RequestorID rid;System *system=nullptr;
    PactRetirementClient *retirementClient=nullptr;
    bool protocolStore,overlapWritebacks,restoreSibling,restoreDirtyOnly,migrateSibling,packPressure,softOnly;
    unsigned tbesPerBank,reservedTbes,exitPerBank,rmwCycles,restoreSelector,restoreMissCycles;
    unsigned sampleFaultCycle,sampleFaultBank,sampleFaultSlot;
    std::vector<unsigned> sampleFaultBits;
    bool sampleFaultInjected=false;
    std::vector<std::unique_ptr<Context>> contexts;
    std::vector<unsigned> bankActive,exitUsed,backingUsed;
    std::vector<Tick> arrayFree,commitFree,tagReadFree,backingAllocFree,backingReplyFree;
    std::vector<std::deque<unsigned>> rmwWaiting;
    std::vector<int> rmwOwner;
    std::vector<std::unique_ptr<Pipeline>> pipelines;
    std::vector<std::unique_ptr<TbeBank>> tbeBanks;
    uint64_t tbeCorrected=0;
    std::deque<PacketPtr> memoryQueue;
    std::deque<unsigned> responses;
    bool memoryBlocked=false,responseBlocked=false;
    bool flushActive=false;uint64_t flushCursor=0;
    EventFunctionWrapper flushEvent;
    std::ofstream flushTrace;
    void flushScan();void flushScanDone();
    unsigned activeCount=0;
    bool checkpointRestored=false,checkpointStarted=false;
    bool restoredBeginPending=false,restoredEndPending=false;
    Tick restoredBeginTick=0,restoredEndTick=0;
    mutable std::ofstream trace,predictorTrace,sampleFaultTrace,requestTrace,backingTrace,backingPortTrace,functionalTrace,rmwTrace,rmwPortTrace,pipelineTrace,tbeTrace,retirementTrace,allocationTrace,restoreTrace,responseTrace,migrationTrace,packingTrace,selectionTrace;
    EventFunctionWrapper predictorBeginEvent,predictorEndEvent;
    struct Stats : statistics::Group {
        statistics::Scalar siblingRestores,siblingMigrations,pressureShares,singlePromotions;
        statistics::Scalar reads,writes,hits,misses,retries,evictions,hardWrites,softWrites;
        statistics::Scalar hardReads,softReads,deltaSuccess,deltaFail,maxConcurrent,sharing,strictExits;
        statistics::Scalar maxInFlight,maxBankInFlight,lockWaitCycles,arrayWaitCycles,exitWaitCycles;
        statistics::Scalar predictorQueries,predictorTraining,predictorSweeps,predictorDropped;
        statistics::Scalar predictorAliasDropped,predictorEpochDropped,predictorWaitCycles;
        statistics::Scalar sampleEccCorrected,sampleEccUncorrectable,sampleFaultFlips;
        statistics::Scalar backingReads,backingWrites,backingControls,fullWriteNoRead,partialMerges,invalidWrites;
        statistics::Scalar backingCreditWaitCycles,maxBackingInFlight,maxBackingPerBank;
        statistics::Scalar functionalReads,functionalWrites,functionalReadHits,functionalWriteHits;
        statistics::Scalar rmwRequests,rmwUpdates,rmwFailedCompare,invalidAtomicRequests;
        statistics::Scalar responseBlockedEvents;
        statistics::Scalar rmwAluOperations,rmwWaitCycles,maxRmwQueued,maxRmwInFlight;
        statistics::Scalar encoderJobs,eccDecoderJobs,decoderJobs,patchJobs,eccEncoderJobs,xorJobs;
        statistics::Scalar pipelineInputWaitCycles,pipelineOutputWaitCycles,maxPipelineQueued,maxPipelineInFlight,dataEccCorrected;
        statistics::Scalar tbeReadPlanes,tbeWritePlanes,tbeWaitCycles,maxTbeQueued,tbeEccCorrected;
        statistics::Histogram responseCycles;
        Stats(statistics::Group *parent);
    } stats;
    bool receive(PacketPtr p);
    void ingress(unsigned id);void policy(unsigned id);void prepareWrite(unsigned id);
    Tick selectRetention(unsigned id,pact::VictimDrain::Resident *resident=nullptr);
    void traceRequest(unsigned id,const char *action);
    void mergeWrite(Context &c);
    void applyRmw(unsigned id);
    void readyRmw(unsigned id,Tick ready);
    void enqueueRmw(unsigned id);
    void startRmw(unsigned bank);
    unsigned pipelineIndex(unsigned bank,PipeKind kind) const;
    void enqueuePipeline(unsigned id,PipeKind kind,unsigned step,unsigned latency);
    void kickPipeline(unsigned index);
    void pipelineIssue(unsigned index);void pipelineCompute(unsigned index,PipeJob job);
    void pipelineReturn(unsigned index);void tracePipeline(const char *phase,unsigned index,const PipeJob &job);
    void queuePipelineReturn(unsigned index,const PipeJob &job);
    void enqueueTbe(unsigned id,TbeKind kind,std::optional<PipeJob> encoder={},unsigned producer=0);
    void traceBackingPort(const char *phase,unsigned id,Addr address,bool fill,unsigned victim);
    void tbeIssue(unsigned bank);void tbeDone(TbeAccess access,pact::TbeRam::Output output);
    void traceTbe(const char *phase,const TbeAccess &access);
    pact::Line tbeControl(const Context &c,bool encoded) const;
    void validateTbeControl(Context &c,const pact::Line &control,bool encoded,bool auxiliary=false);
    pact::ImageDescriptor imageDescriptor(const Context &c) const;
    void restoreDescriptor(Context &c,const pact::ImageDescriptor &descriptor);
    void encodedReady(unsigned id);
    void publishDecoded(Context &c,const pact::Line &value);
    void completeStep(unsigned id);
    void predictorBegin();void predictorEnd();
    void begin(unsigned id);void beginWrite(unsigned id);void advance(unsigned id);
    void retry(unsigned id,Wait reason);
    void scheduleNext(unsigned id);void acquireExit(unsigned id);
    void beginRetirement(unsigned id);void retirementReady(unsigned id);void continueRetirement(unsigned id);
    void abandonRetention(unsigned id);
    void authorizeDestruction(unsigned id);
    void traceRestore(unsigned id,const char *phase);
    void traceMove(unsigned id,const char *phase);
    void tracePack(unsigned id,const char *phase);
    Context &retirementContext(unsigned id,uint64_t token);
    unsigned retirementVictim(Context &c,Addr address);
    void traceRetirement(unsigned id,const char *phase,Addr victim=0,unsigned source=8,bool dirty=false);
    void finish(unsigned id);void respond();void release(unsigned id);
    void sendMemory();void queueMemory(unsigned id,bool fill,const pact::Victim *victim=nullptr);
    void memoryDone(PacketPtr p);void processMemoryDone(PacketPtr p);
    void functional(PacketPtr p);void syncStats();
    Tick inputEdge(Tick arrival) const;
  public:
    explicit PactMlcCache(const PactMlcCacheParams &p);
    Port &getPort(const std::string &n,PortID id=InvalidPortID) override;
    void init() override;
    void startup() override;
    DrainState drain() override;
    void assertColdCheckpointFresh() const;
    void serialize(CheckpointOut &cp) const override;
    void unserialize(CheckpointIn &cp) override;
    void loadState(CheckpointIn &cp) override;
    void resetStats() override;
    void startFlush();
    bool hasResident(Addr address) const {return manager.lookup(address).has_value();}
    unsigned nativeSet(Addr address) const {return manager.set(address);}
    // Full-line coherent-store boundary, not CPU/LLSC permission handling.
    void bindRetirementClient(PactRetirementClient *client);
    unsigned retirementSlots() const {return contexts.size();}
    // Untimed, drain-only debug hooks. Authority is the bound protocol adapter,
    // not an arbitrary packet or prediction. No resident logical data shadow.
    pact::Line protocolFunctionalRead(Addr address,PactRetirementClient *authority);
    void protocolFunctionalRelease(Addr address,PactRetirementClient *authority);
    void retirementAck(unsigned slot,uint64_t token,Addr address,unsigned source);
    void retirementOwnerCleanAck(unsigned slot,uint64_t token,Addr address,unsigned source);
    void retirementOwnerData(unsigned slot,uint64_t token,Addr address,unsigned source,
                             const pact::Line &latest,bool dirty);
    void retentionComplete(unsigned slot,uint64_t token);
    // Simulator diagnostic: corrupt the actual held protected retirement word.
    void injectRetirementBit(unsigned slot,uint64_t token,Addr address,unsigned bit);
};
}

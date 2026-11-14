#pragma once
#include "pact/ruby_data.hh"
#include "pact/mlc_cache.hh"
#include "params/PactSliccGate.hh"
#include "mem/ruby/slicc_interface/AbstractController.hh"
#include "mem/ruby/network/MessageBuffer.hh"
#include "mem/ruby/slicc_interface/RubyRequest.hh"
#include "mem/ruby/protocol/PACT_MLC_NATIVE/RequestMsg.hh"
#include "mem/ruby/network/Network.hh"
#include "mem/ruby/structures/CacheMemory.hh"
#include "../../../core/read_reuse.hh"

namespace gem5::ruby {
// Async SLICC transaction control only. No address->resident data map.
// Directory-driven release and native physical-victim transport share actual
// SLICC metadata. Latest victim images stay in native protected records.
class PactSliccGate : public ClockedObject, public PactRetirementClient {
    friend class PactCheckpointRubySystem;
    class BackingPort : public ResponsePort {
        PactSliccGate &owner;
      public:
        BackingPort(const std::string &n,PactSliccGate &o):ResponsePort(n),owner(o){}
        AddrRangeList getAddrRanges() const override {return owner.ranges;}
        bool recvTimingReq(PacketPtr p) override {return owner.backingRequest(p);}
        void recvRespRetry() override {panic("Native retirement response unexpectedly rejected");}
        Tick recvAtomic(PacketPtr) override {panic("SLICC victim backing requires timing");}
        void recvFunctional(PacketPtr) override {panic("SLICC victim backing is not a functional bypass");}
    } backing;
    struct FrozenVictim {
        pact::VictimDrain::Resident resident;
        PacketPtr packet=nullptr;
        bool sent=false,notified=false,removed=false;
    };
    struct Flight {
        bool live=false,destroyAuthorized=false,started=false;unsigned slot=0,count=0;uint64_t token=0;Addr target=0;
        std::array<FrozenVictim,2> victims{};
    };
    struct Probe {
        bool live=false;uint64_t token=0,nativeToken=0;Addr target=0;unsigned count=0;
        std::array<Addr,2> addresses{};
        std::array<bool,2> done{},present{},usable{};
        std::array<pact::VictimDrain::Resident,2> rows{};
    };
    enum class Kind {Read,Write,Release,CleanSupply};
    struct Slot {
        bool live=false,authorized=false,nativeAck=false;
        Addr address=0;uint64_t token=0;int owner=0;Kind kind=Kind::Read;
        const Message *head=nullptr; // Identity only; no extra payload copy.
    };
    PactRubyData *store;PactMlcCache *cache;AbstractController *controller=nullptr;
    std::vector<AbstractController*> upperPeers;
    std::vector<Slot> slots;uint64_t generation=0;std::ofstream trace;
    // Bounded identities for ordinary coherence, also covering forwarding
    // states with no TBE. No data, timestamps or unbounded address table.
    struct CoherenceLease {bool live=false;Addr address=0;};
    const bool serializeNativeSets,admissionVictimHeadEscape;
    std::vector<CoherenceLease> coherenceLeases;
    std::ofstream coherenceTrace,coherenceHeadTrace;uint64_t coherenceBlocked=0;
    bool coherenceIdle() const;
    bool pinned=false;Addr pinnedTarget=0,pinnedVictim=0;
    std::array<MessageBuffer*,4> queues{};
    AddrRangeList ranges;unsigned cores,reservedResponses=0,reservedCommands=0;
    RubySystem *checkpointSystem;
    const unsigned llcControllerVersion;
    const bool bindFunctionalAtInit,cleanSupplyReads,cleanSupplyControlOnly,requestProvenance;
    const bool privateResponsibilityEnabled,forcePrivateReturnData,exclusiveDataDrop,sharedDataDropEnabled;
    CacheMemory *llcTags;
    unsigned flushTagIndex=0;bool flushScanQueued=false,flushTagPending=false;Addr flushTagAddress=0;
    std::ofstream privateTrace,tagOnlyTrace,sharedTrace;
    std::ofstream maintenanceTrace;
    std::ofstream flushPacketTrace;
    void maintenanceRow(int,Addr,const MachineID&,int,bool,const DataBlock*);
    // Diagnostic sequence identity, not an AOS predictor timestamp/table.
    uint64_t provenanceAccessCount=0;
    bool provenanceNetworkBound=false;
    std::ofstream provenanceTrace;
    std::unique_ptr<pact::ReadReuse> readReuse;
    PACT_MLC_NATIVE::RequestMsg *readReuseHead=nullptr;
    // One reference to the ACTUAL queued message, no payload clone. Reanalysis
    // may insert an older serviced request ahead while this input is sampled.
    MsgPtr readReuseMessage;
    std::ofstream readReuseReplayTrace;
    EventFunctionWrapper readReuseEvent;
    std::ofstream readReuseTrace;
    bool readReuseIdle() const {return !readReuseHead&&!readReuseMessage&&!readReuseEvent.scheduled()&&(!readReuse||!readReuse->busy());}
    void readReuseStep();
    void traceReadReuse(const char *phase,const pact::ReadReuse::Event *event=nullptr);
    void traceProvenance(const char *phase,Addr address,unsigned source,int wire,
        int origin,bool valid,Addr pc,uint64_t sequence,int packetValid=-1,Addr packetPC=0);
    PACT_MLC_NATIVE::RequestMsg *provenanceRequest(Addr address);
    void validateProvenanceRequest(const PACT_MLC_NATIVE::RequestMsg *,Addr) const;
    std::ofstream cleanSupplyTrace;
    // One reserved control identity, no payload or native/data-endpoint TBE.
    // Timestamps below are simulator scheduling/diagnostic state, not a
    // claimed RTL implementation of wide hardware cycle counters.
    struct CleanControl {
        bool live=false,issued=false,ready=false,validated=false;
        Addr address=0;uint64_t token=0;const Message *head=nullptr;
        Tick accepted=0,issue=0,done=0;
        bool inheritedDirty=false;
    } cleanControl;
    EventFunctionWrapper cleanControlEvent;
    std::ofstream cleanControlTrace;
    bool backingBlocked=false;
    std::vector<Flight> flights;
    std::vector<Probe> probes;
    MessageBuffer *commands=nullptr,*outInv=nullptr,*outResponse=nullptr,*nativeReplies=nullptr;
    Tick nextMetadataIssue=0;
    uint64_t metadataGeneration=0;
    EventFunctionWrapper retirementEvent;
    std::ofstream retirementTrace;
    struct FunctionalMarker : Packet::SenderState {
        unsigned mode;
        explicit FunctionalMarker(unsigned value):mode(value){}
    };
    std::vector<AbstractController*> functionalPeers;
    std::ofstream functionalTrace;
    void requireFunctionalIdle();
    void functionalPeersControl(Addr address,unsigned mode);
    void checkpointValidate(Addr address);
    FrozenVictim *frozen(Addr address,Flight **parent=nullptr);
    bool backingRequest(PacketPtr p);
    void retirementPoll();void kickRetirement();
    void retirementLog(const char *phase,const Flight &f,Addr address,unsigned source=8);
    void yieldHead(int owner);
    Slot *find(Addr address);
    bool prepare(Addr address,int owner,Kind kind,const DataBlock *data,bool semantic,bool dirty);
    void log(const char *phase,const Slot &slot);
    void cleanControlStep();
    void traceCleanControl(const char *phase);
  public:
    explicit PactSliccGate(const PactSliccGateParams &p);
    void init() override;
    Port &getPort(const std::string &name,PortID id=InvalidPortID) override;
    void bindController(AbstractController *value);
    void bindQueues(MessageBuffer *request,MessageBuffer *response,MessageBuffer *unblock);
    void bindMemoryInvQueue(MessageBuffer *incoming);
    void bindTransport(MessageBuffer *cmd,MessageBuffer *inv,MessageBuffer *response,MessageBuffer *escape);
    void pollNativeReturns(){retirementPoll();}
    void bindFunctionalPeer(AbstractController *peer);
    void bindUpperPeer(AbstractController*);
    RequestorID functionalRequestor() const;
    unsigned functionalControl(PacketPtr packet);
    void functionalRead(Addr address,PacketPtr packet);
    int functionalWrite(Addr address,PacketPtr packet);
    int functionalPrivateWrite(Addr address,PacketPtr packet);
    int functionalDirectoryWrite(Addr address,PacketPtr packet);
    bool checkpointCapable() const override;
    bool checkpointPrepared() const override;
    bool coldCheckpointPrepared() const override;
    bool coldRestoreValidated() const override;
    bool coldProbe(PacketPtr packet) const;
    void assertColdCheckpointFresh() const;
    void serialize(CheckpointOut &cp) const override;
    void unserialize(CheckpointIn &cp) override;
    bool permits(Addr address,int owner);
    bool coherenceReady(Addr address,int owner,bool stable);
    void coherenceState(Addr address,bool stable);
    void stampRequest(PACT_MLC_NATIVE::RequestMsg &,const RubyRequest &,bool prefetch);
    void stampMaintenance(PACT_MLC_NATIVE::RequestMsg &);
    void observeRequest(Addr address);
    bool readReuseReady(Addr address);
    bool sharedDataDrop() const {return sharedDataDropEnabled;}
    void sharedNote(int,Addr,const MachineID &,const NetDest &,int,bool);
    void sharedDataNote(int,Addr,const MachineID &,bool,const DataBlock &);
    void retainShared(Addr,const MachineID &,bool,const DataBlock &);
    bool privateResponsibility() const {return privateResponsibilityEnabled;}
    bool privateDataRequired(Addr address,bool present) const;
    bool privateReturnWrite(Addr,const DataBlock &,bool,const MachineID &);
    void privateNote(int,Addr,const MachineID &,bool,bool,int);
    void privateDataNote(int,Addr,const MachineID &,bool,const DataBlock &);
    void markMissCause(Addr address);
    void consumeRequest(Addr address);
    void observeResponse(Addr address,int owner);
    void observeFillCause(Addr address,Tick sequence,int origin,bool valid,Addr pc);
    void bindProvenanceNetwork(Network *network);
    bool dataBusy(Addr address){return find(address)!=nullptr||(cleanControl.live&&cleanControl.address==address);}
    bool nativeFrozen(Addr address){return frozen(address)!=nullptr;}
    void replyMeta(Addr address,int slot,Tick token,bool usable,bool dirty,bool hasOwner,
                   const NetDest &sharers,const MachineID &owner);
    void replyMissing(Addr address,int slot,Tick token);
    void invalidateQueries(Addr address);
    bool canDrop(Addr address,int slot,Tick token);
    void tagDropped(Addr address,int slot,Tick token);
    bool canMarkAbsent(Addr address,int slot,Tick token);
    void dataMarkedAbsent(Addr address,int slot,Tick token);
    bool canKeep(Addr address,int slot,Tick token);
    bool keptDirty(Addr address,int slot,Tick token);
    void tagKept(Addr address,int slot,Tick token);
    bool hasCandidate(Addr){return pinned;}
    void pinCandidate(Addr target,Addr victim);
    Addr candidate(Addr target);
    bool read(Addr address,int owner){return prepare(address,owner,Kind::Read,nullptr,false,false);}
    bool write(Addr address,int owner,const DataBlock &data,bool semantic,bool dirty){
        return prepare(address,owner,Kind::Write,&data,semantic,dirty);
    }
    bool cleanSupply(Addr address,int owner,const DataBlock &data,bool inheritedDirty);
    bool cleanSupplyAuthorized(uint64_t address,uint64_t ticket) override;
    bool controlPending() const {return cleanControl.live&&!cleanControl.ready;}
    // Simulator diagnostics act only on an actually pending clean reply.
    void diagnosticControlMisuse(unsigned mode);
    // SLICC may call this ONLY after the directory's actual MEMORY_ACK, or
    // completed clean permission return. This is not an ISA/predictor hint.
    bool release(Addr address,int owner){return prepare(address,owner,Kind::Release,nullptr,false,false);}
    bool ready(Addr address);
    bool released(Addr address){auto s=find(address);return s&&s->kind==Kind::Release&&s->nativeAck&&ready(address);}
    DataBlock data(Addr address);
    void consume(Addr address);
    std::optional<std::vector<pact::VictimDrain::Resident>> retirementPreflight(
        unsigned slot,uint64_t token,uint64_t address,const std::vector<VictimInfo> &victims) override;
    void retirementStart(unsigned,uint64_t) override;
    void retirementFinish(unsigned,uint64_t) override;
    bool retentionCapable() const override {return true;}
    bool dataOnlyCapable() const override {return exclusiveDataDrop;}
    void dataOnlyFinish(unsigned,uint64_t) override;
    void retentionAbandon(unsigned,uint64_t) override;
    void retentionDecline(unsigned,uint64_t) override;
    void retentionFinish(unsigned,uint64_t) override;
    bool releaseAuthorized(uint64_t address,uint64_t ticket) override;
    pact::Line readFlushedMemory(Addr address);
    bool maintenanceReleased(Addr address) const;
    void maintenanceNote(int,Addr,const MachineID&,int);
    void maintenanceDataNote(int,Addr,const MachineID&,int,bool,const DataBlock&);
    void noteFlushRequest(Addr,const MachineID&,const RubyRequest&);
    std::string maintenanceMemoryHex(Addr);
    void releaseFinished(uint64_t address,uint64_t ticket) override;
    bool flushing=false;
    void beginFlush() override;
    bool flushIdle() const override;
    bool flushTagsReady() override;
    bool scanTag(int index);
    Addr scanAddress(int index);
    void scanComplete(int index,bool retiring,Addr address);
    void flushValidateAbsent(uint64_t address) override;
    void endFlush() override;
    DrainState drain() override;
};
}

#pragma once
#include "pact/ruby_data.hh"
#include "pact/mlc_cache.hh"
#include "params/PactSliccGate.hh"
#include "mem/ruby/slicc_interface/AbstractController.hh"
#include "mem/ruby/network/MessageBuffer.hh"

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
        bool live=false,destroyAuthorized=false;unsigned slot=0,count=0;uint64_t token=0;Addr target=0;
        std::array<FrozenVictim,2> victims{};
    };
    struct Probe {
        bool live=false;uint64_t token=0,nativeToken=0;Addr target=0;unsigned count=0;
        std::array<Addr,2> addresses{};
        std::array<bool,2> done{},present{},usable{};
        std::array<pact::VictimDrain::Resident,2> rows{};
    };
    enum class Kind {Read,Write,Release};
    struct Slot {
        bool live=false,authorized=false,nativeAck=false;
        Addr address=0;uint64_t token=0;int owner=0;Kind kind=Kind::Read;
        const Message *head=nullptr; // Identity only; no extra payload copy.
    };
    PactRubyData *store;PactMlcCache *cache;AbstractController *controller=nullptr;
    std::vector<Slot> slots;uint64_t generation=0;std::ofstream trace;
    bool pinned=false;Addr pinnedTarget=0,pinnedVictim=0;
    std::array<MessageBuffer*,3> queues{};
    AddrRangeList ranges;unsigned cores,reservedResponses=0,reservedCommands=0;
    RubySystem *checkpointSystem;
    const bool bindFunctionalAtInit;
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
  public:
    explicit PactSliccGate(const PactSliccGateParams &p);
    void init() override;
    Port &getPort(const std::string &name,PortID id=InvalidPortID) override;
    void bindController(AbstractController *value);
    void bindQueues(MessageBuffer *request,MessageBuffer *response,MessageBuffer *unblock);
    void bindTransport(MessageBuffer *cmd,MessageBuffer *inv,MessageBuffer *response,MessageBuffer *escape);
    void pollNativeReturns(){retirementPoll();}
    void bindFunctionalPeer(AbstractController *peer);
    RequestorID functionalRequestor() const;
    unsigned functionalControl(PacketPtr packet);
    void functionalRead(Addr address,PacketPtr packet);
    int functionalWrite(Addr address,PacketPtr packet);
    int functionalPrivateWrite(Addr address,PacketPtr packet);
    int functionalDirectoryWrite(Addr address,PacketPtr packet);
    bool checkpointCapable() const override;
    bool checkpointPrepared() const override;
    void serialize(CheckpointOut &cp) const override;
    void unserialize(CheckpointIn &cp) override;
    bool permits(Addr address,int owner);
    bool dataBusy(Addr address){return find(address)!=nullptr;}
    bool nativeFrozen(Addr address){return frozen(address)!=nullptr;}
    void replyMeta(Addr address,int slot,Tick token,bool usable,bool dirty,bool hasOwner,
                   const NetDest &sharers,const MachineID &owner);
    void replyMissing(Addr address,int slot,Tick token);
    void invalidateQueries(Addr address);
    bool canDrop(Addr address,int slot,Tick token);
    void tagDropped(Addr address,int slot,Tick token);
    bool hasCandidate(Addr){return pinned;}
    void pinCandidate(Addr target,Addr victim);
    Addr candidate(Addr target);
    bool read(Addr address,int owner){return prepare(address,owner,Kind::Read,nullptr,false,false);}
    bool write(Addr address,int owner,const DataBlock &data,bool semantic,bool dirty){
        return prepare(address,owner,Kind::Write,&data,semantic,dirty);
    }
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
    bool releaseAuthorized(uint64_t address,uint64_t ticket) override;
    void releaseFinished(uint64_t address,uint64_t ticket) override;
    DrainState drain() override;
};
}

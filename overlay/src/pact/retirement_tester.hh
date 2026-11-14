#pragma once
#include "pact/mlc_cache.hh"
#include "params/PactRetirementTester.hh"
#include <deque>
#include <map>

namespace gem5 {
// A simulated permission/owner peer plus independent byte oracle, NOT a Ruby
// coherence controller. Only the production native adapter owns its MRAM data.
class PactRetirementTester : public ClockedObject, public PactRetirementClient {
    enum class JobKind {Main,Probe,Progress};
    struct State : Packet::SenderState {
        JobKind kind;bool write;Addr address;pact::Line wanted;
        State(JobKind k,bool w,Addr a,const pact::Line &x):kind(k),write(w),address(a),wanted(x){}
    };
    struct Job {Addr address;bool write,semantic,dirty;pact::Line data{};unsigned pause=0;};
    class TestPort : public RequestPort {
        PactRetirementTester &owner;
      public:
        TestPort(const std::string &n,PactRetirementTester &o):RequestPort(n),owner(o){}
        bool recvTimingResp(PacketPtr p) override {return owner.received(p);}
        void recvReqRetry() override {owner.blocked=false;owner.send();}
    } port;
    class MemoryPort : public ResponsePort {
        PactRetirementTester &owner;
      public:
        MemoryPort(const std::string &n,PactRetirementTester &o):ResponsePort(n),owner(o){}
        AddrRangeList getAddrRanges() const override {return {AddrRange(0,(1<<20)-1)};}
        bool recvTimingReq(PacketPtr p) override {return owner.memoryRequest(p);}
        void recvRespRetry() override;
        Tick recvAtomic(PacketPtr p) override;
        void recvFunctional(PacketPtr p) override {owner.functionalMemory(p);}
    } memory;
    struct Frozen {uint64_t token;Addr target;std::vector<pact::VictimDrain::Resident> victims;};
    PactMlcCache *cache;RequestorID requestor;
    bool pairOnly,ownerFirst,holdFirstVictim;int faultBit;std::string negative;
    std::vector<Job> program;std::deque<PacketPtr> outgoing;
    std::map<Addr,pact::Line> expected,backing;
    std::map<unsigned,Frozen> frozen;
    unsigned position=0,checks=0,requests=0,completed=0,preflightRejects=0,maxVictims=0;
    unsigned memoryReads=0,memoryWrites=0,ownerReplies=0,invalidationAcks=0,retirements=0;
    bool blocked=false,pending=false,probeScheduled=false,probeDone=false;
    bool progressDone=false,held=false,heldReturned=false,rootFinished=false,remoteRetired=false;
    EventFunctionWrapper issueEvent;
    std::ofstream events;
    static constexpr Addr targetAddress=8192;
    Addr localVictim() const {return pairOnly?64:4224;}
    void check(bool value,const char *message);
    static pact::Line bytes(unsigned n,bool small);
    void issue();void queue(JobKind kind,const Job &job);void send();bool received(PacketPtr p);
    bool memoryRequest(PacketPtr p);void functionalMemory(PacketPtr p);
    void note(const char *phase,Addr address,uint64_t token=0);
    void finish();
  public:
    explicit PactRetirementTester(const PactRetirementTesterParams &p);
    Port &getPort(const std::string &name,PortID id=InvalidPortID) override;
    void init() override;void startup() override;
    std::optional<std::vector<pact::VictimDrain::Resident>>
        retirementPreflight(unsigned slot,uint64_t token,uint64_t target,
                            const std::vector<VictimInfo> &victims) override;
    void retirementStart(unsigned slot,uint64_t token) override;
    void retirementFinish(unsigned slot,uint64_t token) override;
};
}

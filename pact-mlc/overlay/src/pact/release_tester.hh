#pragma once
#include "pact/mlc_cache.hh"
#include "params/PactReleaseTester.hh"
#include <deque>
#include <map>

namespace gem5 {
// Finite simulated protocol peer, NOT a Ruby controller. Backing changes only
// through actual packets; native cache data are never injected or inspected.
class PactReleaseTester : public ClockedObject, public PactRetirementClient {
    enum class Kind {Write,Read,Transfer,Release,Probe};
    struct Job {Kind kind;Addr address;pact::Line data{};bool semantic=false,dirty=false;unsigned pause=0;};
    struct State : Packet::SenderState {
        Kind kind;Addr address;pact::Line wanted;uint64_t ticket;
        State(Kind k,Addr a,const pact::Line &x,uint64_t t=0):kind(k),address(a),wanted(x),ticket(t){}
    };
    class NativePort : public RequestPort {
        PactReleaseTester &owner;
      public:
        NativePort(const std::string &n,PactReleaseTester &o):RequestPort(n),owner(o){}
        bool recvTimingResp(PacketPtr p) override {return owner.received(p);}
        void recvReqRetry() override;
    } port;
    class HandoffPort : public RequestPort {
        PactReleaseTester &owner;
      public:
        HandoffPort(const std::string &n,PactReleaseTester &o):RequestPort(n),owner(o){}
        bool recvTimingResp(PacketPtr p) override {return owner.handoffReceived(p);}
        void recvReqRetry() override {owner.handoffBlocked=false;owner.sendHandoff();}
    } handoff;
    class MemoryPort : public ResponsePort {
        PactReleaseTester &owner;
      public:
        MemoryPort(const std::string &n,PactReleaseTester &o):ResponsePort(n),owner(o){}
        AddrRangeList getAddrRanges() const override {return {AddrRange(0,(1<<20)-1)};}
        bool recvTimingReq(PacketPtr p) override {return owner.memoryRequest(p);}
        void recvRespRetry() override;
        Tick recvAtomic(PacketPtr) override;
        void recvFunctional(PacketPtr) override;
    } memory;
    struct FrozenVictims {uint64_t token;std::vector<pact::VictimDrain::Resident> owners;};
    PactMlcCache *cache;RequestorID requestor;
    bool pairOnly,releaseSide;std::string negative;
    std::vector<Job> program;std::deque<PacketPtr> outgoing;PacketPtr handoffPacket=nullptr;
    std::map<Addr,pact::Line> expected,backing;
    std::map<unsigned,FrozenVictims> retiring;
    unsigned position=0,checks=0,nativeRequests=0,nativeCompleted=0;
    unsigned protocolWrites=0,nativeWrites=0,backingReads=0,refetches=0;
    unsigned releaseCompletions=0,requestRetries=0,responseRejects=0;
    bool pending=false,blocked=false,handoffBlocked=false;
    bool frozen=false,wbDone=false,ackAccepted=false,ackHeld=false,probeDone=false,probeAllowed=false;
    uint64_t nextTicket=0,liveTicket=0;Tick heldTick=0,wbResponseTick=0;
    EventFunctionWrapper issueEvent;std::ofstream events;
    Addr target() const {return releaseSide?4224:0;}
    Addr survivor() const {return pairOnly?64:releaseSide?0:4224;}
    void check(bool value,const char *message);
    static pact::Line bytes(unsigned n,bool small);
    void note(const char *phase,Addr address,uint64_t ticket=0);
    void issue();void queueNative(const Job &job,Kind kind);void send();void sendHandoff();
    bool received(PacketPtr p);bool handoffReceived(PacketPtr p);bool memoryRequest(PacketPtr p);
    void finish();
  public:
    explicit PactReleaseTester(const PactReleaseTesterParams &p);
    Port &getPort(const std::string &name,PortID id=InvalidPortID) override;
    void init() override;void startup() override;
    std::optional<std::vector<pact::VictimDrain::Resident>> retirementPreflight(
        unsigned slot,uint64_t token,uint64_t address,const std::vector<VictimInfo> &victims) override;
    void retirementStart(unsigned slot,uint64_t token) override;
    void retirementFinish(unsigned slot,uint64_t token) override;
    bool releaseAuthorized(uint64_t address,uint64_t ticket) override;
    void releaseFinished(uint64_t address,uint64_t ticket) override;
};
}

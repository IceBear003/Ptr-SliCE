#pragma once
#include "mem/port.hh"
#include "params/PactAtomicTester.hh"
#include "sim/clocked_object.hh"
#include "sim/system.hh"
#include <array>
#include <map>
#include <memory>
#include <random>
#include <vector>

namespace gem5 {
class PactAtomicTester : public ClockedObject {
    using Image=std::array<uint8_t,64>;
    enum class Kind {Read,Write,Swap,Cas,Add,Xor,NoReturnAdd,LL,SC,LockedRead,LockedWrite,
                     BadFunctorRead,NoFunctor,MaskedSwap,BadCasSize};
    enum class Phase {Serial,Contended,FinalRead,Done};
    struct Operation {
        Kind kind;Addr address;unsigned size;Image value{};
        uint64_t operand=1;bool match=true,implicit=false,permissionOnly=false;
    };
    class TestPort : public RequestPort {
        PactAtomicTester &owner;unsigned number;
      public:
        TestPort(const std::string &name,PactAtomicTester &o,unsigned n):
            RequestPort(name),owner(o),number(n){}
        bool recvTimingResp(PacketPtr p) override {return owner.received(p->req->contextId(),p);}
        void recvReqRetry() override {owner.requestRetry(number);}
    };
    class BurstMemoryPort : public ResponsePort {
        PactAtomicTester &owner;
      public:
        BurstMemoryPort(const std::string &n,PactAtomicTester &o):ResponsePort(n),owner(o){}
        AddrRangeList getAddrRanges() const override {return {AddrRange(0,(1<<20)-1)};}
        bool recvTimingReq(PacketPtr p) override {return owner.burstMemoryRequest(p);}
        void recvRespRetry() override;
        Tick recvAtomic(PacketPtr p) override;
        void recvFunctional(PacketPtr p) override {owner.burstMemoryFunctional(p);}
    } burstMemory;
    static constexpr Addr counterAddress=512;
    static constexpr unsigned perPort=64;
    std::array<std::unique_ptr<TestPort>,2> ports;
    RequestorID requestor;
    bool singlePort,burstProbe,pipelineProbe;
    std::vector<Operation> program;
    std::map<Addr,Image> expected;
    std::array<PacketPtr,2> pending{};
    std::array<bool,2> inFlight{},error{},holding{},retrying{};
    std::array<bool,2> portBlocked{};
    std::array<Image,2> wanted{},held{};
    std::array<unsigned,2> done{},sizes{};
    std::array<MemCmd,2> responseCommand{},heldCommand{};
    std::array<bool,2> heldError{};
    std::array<std::unique_ptr<EventFunctionWrapper>,2> retryEvents;
    Phase phase=Phase::Serial;
    unsigned position=0,completed=0,checks=0,responseHolds=0,functorCalls=0;
    unsigned expectedFunctors=0,rmwAttempts=0,rmwUpdates=0,casFailures=0,rejections=0;
    EventFunctionWrapper issueEvent;
    std::array<Addr,8> burstAddresses{};
    std::array<Image,8> burstOld{},burstNew{};
    std::array<unsigned,8> burstCalls{};
    std::array<bool,16> burstInFlight{};
    std::map<Addr,Image> burstBacking;
    std::vector<PacketPtr> burstResponses;
    PacketPtr burstPending=nullptr;
    unsigned burstSent=0,burstReceivedCount=0,burstBackingReads=0;
    Tick burstReturnTick=0;
    bool burstReadback=false,burstRequestBlocked=false;
    EventFunctionWrapper burstReturnEvent;
    void check(bool ok,const char *message);
    void buildProgram();void issue();void queue(unsigned port,const Operation &op);
    void send(unsigned port);bool received(unsigned port,PacketPtr packet);
    void requestRetry(unsigned physicalPort);
    void burstStartup();void burstIssue();void burstSend();
    bool burstReceived(PacketPtr p);
    bool burstMemoryRequest(PacketPtr p);void burstMemoryFunctional(PacketPtr p);
    void burstDeliver();
    void next();void finish();
  public:
    explicit PactAtomicTester(const PactAtomicTesterParams &p);
    Port &getPort(const std::string &name,PortID id=InvalidPortID) override;
    void startup() override;
};
}

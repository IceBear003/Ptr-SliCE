#pragma once
#include "mem/port.hh"
#include "params/PactTester.hh"
#include "sim/clocked_object.hh"
#include "sim/system.hh"
#include <array>
#include <map>
#include <random>
#include <vector>
#include <string>
namespace gem5 {
class PactTester:public ClockedObject {
    class TestPort:public RequestPort {
        PactTester &owner;
      public:
        TestPort(const std::string &n,PactTester &o):RequestPort(n),owner(o){}
        bool recvTimingResp(PacketPtr p) override {owner.received(p);return true;}
        void recvReqRetry() override {owner.send();}
    } port;
    RequestorID rid;unsigned total,count=0,stride;Addr base;bool directed,writeProbe,expectError=false,checkpointFixture;
    unsigned checkpointAt;bool inFlight=false,started=false,restored=false,barrierSeen=false;
    Tick resumeTick=0;
    std::mt19937_64 random;
    using Data=std::array<uint8_t,64>;
    struct TraceRequest {Addr address;bool write;uint64_t mask;Data data;unsigned gap=1;};
    std::vector<TraceRequest> traceRequests;std::string traceFile;uint64_t traceIdentity=0;
    void loadTrace();void issueTrace();
    std::map<Addr,Data> expected;
    Data current{};
    PacketPtr pending=nullptr;
    EventFunctionWrapper event;
    void issue();void send();void received(PacketPtr p);
    void issueWriteProbe();void functionalProbe();
  public:
    explicit PactTester(const PactTesterParams &p);
    Port &getPort(const std::string &n,PortID id=InvalidPortID) override;
    void startup() override;
    DrainState drain() override;
    void drainResume() override;
    void serialize(CheckpointOut &cp) const override;
    void unserialize(CheckpointIn &cp) override;
    void loadState(CheckpointIn &cp) override;
    unsigned verifyCheckpointData();
};
}

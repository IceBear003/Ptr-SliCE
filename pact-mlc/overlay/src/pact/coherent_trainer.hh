#pragma once
#include "params/PactCoherentTrainer.hh"
#include "mem/port.hh"
#include "sim/clocked_object.hh"
#include "sim/system.hh"
#include "pact/slicc_gate.hh"
#include <array>
#include <map>
#include <vector>
#include <fstream>

namespace gem5 {
class PactCoherentTrainer : public ClockedObject {
    using Line=std::array<uint8_t,64>;
    struct Job {unsigned core;Addr address;bool write;uint8_t value=0;unsigned pause=0;bool raw=false;unsigned rawPrefix=64;};
    struct State : Packet::SenderState {unsigned position;Line wanted;State(unsigned p,Line x):position(p),wanted(x){}};
    class CpuPort : public RequestPort {
        PactCoherentTrainer &owner;
      public:
        CpuPort(const std::string &n,PactCoherentTrainer &o):RequestPort(n),owner(o){}
        bool recvTimingResp(PacketPtr p) override {return owner.received(p);}
        void recvReqRetry() override {owner.send();}
    };
    std::vector<std::unique_ptr<CpuPort>> ports;
    std::vector<Job> jobs;std::map<Addr,Line> expected;
    PacketPtr pending=nullptr;unsigned position=0,checks=0,completed=0;
    bool twoVictims;
    bool functionalProbeMode,functionalTestDone=false;
    bool checkpointProbeMode,checkpointContinued=false,checkpointRestored=false;
    ruby::PactSliccGate *functionalGate=nullptr;
    RequestorID requestor;EventFunctionWrapper issueEvent;std::ofstream trace;
    void issue();void send();bool received(PacketPtr p);
    void check(bool value,const char *message);
  public:
    explicit PactCoherentTrainer(const PactCoherentTrainerParams &p);
    Port &getPort(const std::string &name,PortID id=InvalidPortID) override;
    void startup() override;
    void bindFunctionalGate(ruby::PactSliccGate *gate){functionalGate=gate;}
    void functionalSeed();void functionalProbe();
    unsigned verifyCheckpoint();void resumeCheckpoint();
    void serialize(CheckpointOut &cp) const override;void unserialize(CheckpointIn &cp) override;
};
}

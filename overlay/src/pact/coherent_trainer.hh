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
    struct RaceState : Packet::SenderState {unsigned job;Line wanted;RaceState(unsigned j,Line w):job(j),wanted(w){}};
    class CpuPort : public RequestPort {
        PactCoherentTrainer &owner;unsigned index;
      public:
        CpuPort(const std::string &n,PactCoherentTrainer &o,unsigned i):RequestPort(n),owner(o),index(i){}
        bool recvTimingResp(PacketPtr p) override {return owner.received(p);}
        void recvReqRetry() override {owner.retry(index);}
    };
    std::vector<std::unique_ptr<CpuPort>> ports;
    std::vector<Job> jobs;std::map<Addr,Line> expected;
    PacketPtr pending=nullptr;unsigned position=0,checks=0,completed=0;
    bool hierarchyCalibration,pairExpansionProbe,twoVictims,softOnlyProbe,restoreProbe;
    const bool pairImplicit32Values;
    bool functionalProbeMode,functionalTestDone=false;
    bool checkpointProbeMode,checkpointContinued=false,checkpointRestored=false;
    const bool pcProvenanceProbe;
    const bool privateReturnProbe;const unsigned privateReturnStride,tagOnlyScenario,sharedTagOnlyScenario;
    bool raceStarted=false,raceFinished=false;unsigned raceOutstanding=0;
    std::array<PacketPtr,8> racePending{};std::ofstream raceTrace;
    std::ofstream packetOriginTrace;
    ruby::PactSliccGate *functionalGate=nullptr;
    RequestorID requestor;EventFunctionWrapper issueEvent;std::ofstream trace;
    void issue();void send();bool received(PacketPtr p);
    void retry(unsigned);void startRace();void sendRace(unsigned);bool receivedRace(PacketPtr,RaceState *);
    void check(bool value,const char *message);
  public:
    explicit PactCoherentTrainer(const PactCoherentTrainerParams &p);
    Port &getPort(const std::string &name,PortID id=InvalidPortID) override;
    void startup() override;
    void bindFunctionalGate(ruby::PactSliccGate *gate){functionalGate=gate;}
    void functionalSeed();void functionalProbe();void seedSharedProbe();
    unsigned verifyCheckpoint();void resumeCheckpoint();
    unsigned verifyFlushedMemory();
    void prepareFlushOwners();
    void serialize(CheckpointOut &cp) const override;void unserialize(CheckpointIn &cp) override;
};
}

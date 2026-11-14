#pragma once
#include "params/PactMaintenanceProbe.hh"
#include "pact/slicc_gate.hh"
#include "mem/port.hh"
#include "sim/clocked_object.hh"
#include "sim/system.hh"
#include <array>
#include <fstream>
#include <memory>
#include <vector>
namespace gem5 {
class PactMaintenanceProbe : public ClockedObject {
    using Line=std::array<uint8_t,64>;
    class ProbePort : public RequestPort {
        PactMaintenanceProbe &owner;bool device;unsigned core;
      public:
        ProbePort(const std::string &n,PactMaintenanceProbe &o,bool d,unsigned c):RequestPort(n),owner(o),device(d),core(c){}
        bool recvTimingResp(PacketPtr p) override{return owner.received(p,device,core);}
        void recvReqRetry() override{owner.retry(device,core);}
    };
    std::vector<std::unique_ptr<ProbePort>> ports;ProbePort dma;
    const Addr target;const unsigned operation,flushCore,flushOffset,repetitions;RequestorID requestor;
    Line wanted{};unsigned phase=0,readIndex=0,checks=0,round=0;bool pendingDevice=false;
    unsigned pendingCore=0;PacketPtr pending=nullptr;bool outstanding=false;
    ruby::PactSliccGate *gate=nullptr;std::ofstream trace;
    EventFunctionWrapper issueEvent;
    void check(bool,const char*);void issueRead();void send();void retry(bool,unsigned);
    bool received(PacketPtr,bool,unsigned);void note(const char*,PacketPtr,bool,unsigned);
    std::string packetRow(PacketPtr,bool,unsigned) const;
    static Line raw(unsigned);
  public:
    explicit PactMaintenanceProbe(const PactMaintenanceProbeParams&);
    Port &getPort(const std::string&,PortID=InvalidPortID) override;
    void bindGate(ruby::PactSliccGate *g){gate=g;}
    void begin();unsigned verifyMemory();void resumeReads();void repeatFlush();
    bool targetReleased() const {return gate&&gate->maintenanceReleased(target);}
};
}

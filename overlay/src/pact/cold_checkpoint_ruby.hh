#pragma once
#include "mem/ruby/system/RubySystem.hh"
#include "mem/ruby/slicc_interface/AbstractController.hh"
#include "mem/ruby/network/MessageBuffer.hh"
#include "mem/packet.hh"
#include "params/PactColdRubySystem.hh"
#include "pact/slicc_gate.hh"
#include <vector>

namespace gem5::ruby {
class PactSliccGate;
// Assertion-only probe; never sent through the simulated memory system.
struct PactColdProbe : Packet::SenderState {};
class PactColdRubySystem : public RubySystem {
    std::vector<AddrRange> ranges;
    std::vector<AbstractController*> controls;
    std::vector<MessageBuffer*> queues;
    std::vector<PactSliccGate*> gates;
    bool bound=false,ready=false,restoredCold=false;
    void validateEmpty(const char *phase) const;
  public:
    PARAMS(PactColdRubySystem);
    explicit PactColdRubySystem(const Params &p);
    void bindColdController(AbstractController *c);
    void bindColdQueue(MessageBuffer *q);
    void bindColdGate(PactSliccGate *g);
    void finishColdBinding();
    bool prepared() const {return ready;}
    bool restoringCold() const {return restoredCold;}
    void startup() override;
    void memWriteback() override;
    void serialize(CheckpointOut &cp) const override;
    void unserialize(CheckpointIn &cp) override;
};
}

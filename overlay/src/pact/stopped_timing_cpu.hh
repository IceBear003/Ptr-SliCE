#pragma once
#include "cpu/simple/timing.hh"
#include "params/PactStoppedTimingCPU.hh"
#include "base/statistics.hh"

namespace gem5 {
class PactStoppedTimingCPU : public TimingSimpleCPU {
    statistics::Scalar stoppedContextActivations;
  public:
    using Params = PactStoppedTimingCPUParams;
    explicit PactStoppedTimingCPU(const Params &p);
    void activateContext(ThreadID tid) override;
};
}

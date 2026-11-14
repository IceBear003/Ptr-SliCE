#include "pact/stopped_timing_cpu.hh"

namespace gem5 {
PactStoppedTimingCPU::PactStoppedTimingCPU(const Params &p)
  : TimingSimpleCPU(p),
    stoppedContextActivations(this,"stoppedContextActivations",
      statistics::units::Count::get(),
      "Context activations on switched-out physical CPUs: preserve thread status, suppress fetch") {}

void PactStoppedTimingCPU::activateContext(ThreadID tid) {
    if (switchedOut()) {
        ++stoppedContextActivations;
        return;
    }
    TimingSimpleCPU::activateContext(tid);
}
}

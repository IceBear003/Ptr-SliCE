#pragma once
#include "arch/x86/linux/se_workload.hh"
#include "params/PactX86SEWorkload.hh"
#include <fstream>

namespace gem5 {
// Narrow SE initialization authority, NOT a functional cache bypass. Before
// any deallocation-capable/unknown syscall, the flat pool has allocated only
// its lowest physical pages. During a real 64-bit clone call, ELF writes may
// initialize ONLY the newly allocated pages. Never authorize old/live data.
class PactX86SEWorkload : public X86ISA::EmuLinux {
    bool virgin=true,inClone=false;
    Addr floor=0;
    std::ofstream trace;
  public:
    using Params=PactX86SEWorkloadParams;
    explicit PactX86SEWorkload(const Params &p);
    void setSystem(System *sys) override;
    void syscall(ThreadContext *tc) override;
    void serialize(CheckpointOut &cp) const override;
    void unserialize(CheckpointIn &cp) override;
    bool authorizesInitialization(Addr address,unsigned size) const;
};
}

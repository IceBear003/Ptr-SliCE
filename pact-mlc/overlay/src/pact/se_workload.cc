#include "pact/se_workload.hh"
#include "arch/x86/process.hh"
#include "base/output.hh"
#include "cpu/thread_context.hh"
#include "sim/system.hh"

namespace gem5 {
PactX86SEWorkload::PactX86SEWorkload(const Params &p):X86ISA::EmuLinux(p){
    trace.open(simout.resolve(name()+".clone-initialization.csv"));
    trace<<"phase,tick,cpu,floor,ceiling,syscall\n";
}
void PactX86SEWorkload::setSystem(System *sys){
    X86ISA::EmuLinux::setSystem(sys);
    const auto &ranges=sys->getPhysMem().getConfAddrRanges();
    fatal_if(ranges.size()!=1||ranges.front().start()!=0||
        ranges.front().interleaved()||ranges.front().size()!=memSize(),
        "Clone initialization authority requires one flat zero-based SE physical pool");
}
bool PactX86SEWorkload::authorizesInitialization(Addr address,unsigned size) const {
    if(!inClone||!virgin||!size||address<floor)return false;
    Addr ceiling=memSize()-freeMemSize();
    return address<=ceiling&&size<=ceiling-address;
}
void PactX86SEWorkload::syscall(ThreadContext *tc){
    const auto call=tc->getReg(X86ISA::int_reg::Rax);
    const bool clone=call==56&&dynamic_cast<X86ISA::X86_64Process*>(tc->getProcessPtr());
    if(!clone){
        // Unknown calls might free/reuse physical pages. We still execute the
        // standard syscall, but permanently revoke the contiguous virgin
        // allocation proof. write() does not allocate or deallocate SE pages.
        if(call!=1)virgin=false;
        X86ISA::EmuLinux::syscall(tc);return;
    }
    panic_if(inClone,"Nested clone initialization authority");
    floor=memSize()-freeMemSize();inClone=virgin;
    trace<<"begin,"<<curTick()<<','<<tc->cpuId()<<','<<floor<<','<<floor<<','<<call<<'\n';trace.flush();
    try{X86ISA::EmuLinux::syscall(tc);}catch(...){inClone=false;throw;}
    inClone=false;
    trace<<"end,"<<curTick()<<','<<tc->cpuId()<<','<<floor<<','<<memSize()-freeMemSize()<<','<<call<<'\n';trace.flush();
}
void PactX86SEWorkload::serialize(CheckpointOut &) const {
    panic("Clone SE workload checkpoint requires dynamic process and allocation authority support");
}
void PactX86SEWorkload::unserialize(CheckpointIn &) {
    panic("Clone SE workload checkpoint requires dynamic process and allocation authority support");
}
}

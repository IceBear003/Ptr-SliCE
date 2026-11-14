"""TimingSimpleCPU with an inactive physical-CPU fetch guard.

ThreadContext may become Active while a switched-out CPU still owns its
interrupt controller (for example during a paid final cache flush). Preserve
that architectural status for takeover, but do not schedule a fetch there.
"""
from m5.objects.X86CPU import X86TimingSimpleCPU

class PactStoppedTimingCPU(X86TimingSimpleCPU):
    type = 'PactStoppedTimingCPU'
    cxx_class = 'gem5::PactStoppedTimingCPU'
    cxx_header = 'pact/stopped_timing_cpu.hh'

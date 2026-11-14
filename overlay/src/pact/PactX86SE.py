from m5.objects.X86SeWorkload import X86EmuLinux

class PactX86SEWorkload(X86EmuLinux):
    type = 'PactX86SEWorkload'
    cxx_header = 'pact/se_workload.hh'
    cxx_class = 'gem5::PactX86SEWorkload'

    @classmethod
    def _is_compatible_with(cls, obj):
        # Explicit opt-in only. Do not make the official generic ELF selector
        # ambiguous, and do not change the legacy single-CPU workload.
        return False

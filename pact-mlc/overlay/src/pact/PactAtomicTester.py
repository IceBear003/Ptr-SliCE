from m5.objects.ClockedObject import ClockedObject
from m5.params import *
from m5.proxy import Parent

class PactAtomicTester(ClockedObject):
    type = 'PactAtomicTester'
    cxx_header = 'pact/atomic_tester.hh'
    cxx_class = 'gem5::PactAtomicTester'
    port0 = RequestPort('First independent atomic request stream')
    port1 = RequestPort('Second contending atomic request stream')
    memory = ResponsePort('Test-only batch-return backing memory for RMW port stress')
    system = Param.System(Parent.any, 'System')
    single_port = Param.Bool(False, 'Multiplex both logical streams onto port0 for direct-cache response retry testing')
    burst_probe = Param.Bool(False, 'Eight cold RMW misses, same-edge reverse returns, then physical full-line readback')
    pipeline_probe = Param.Bool(False, 'Use cold full-line reads instead of AMOs in the finite same-edge burst')

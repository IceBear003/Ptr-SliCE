from m5.objects.ClockedObject import ClockedObject
from m5.params import *
from m5.SimObject import PyBindMethod
from m5.proxy import Parent


class PactSliccGate(ClockedObject):
    type = 'PactSliccGate'
    cxx_header = 'pact/slicc_gate.hh'
    cxx_class = 'gem5::ruby::PactSliccGate'
    store = Param.PactRubyData('Finite protected asynchronous data endpoint')
    cache = Param.PactMlcCache('Encoded physical LLC store')
    ruby_system = Param.RubySystem(Parent.any, 'Actual owning RubySystem; checkpoint authority is typed')
    cxx_exports = [PyBindMethod('bindController'), PyBindMethod('bindQueues'), PyBindMethod('bindTransport'),
                   PyBindMethod('bindFunctionalPeer')]
    slots = Param.Unsigned(8, 'Finite control identities; no resident DataBlock')
    cores = Param.Unsigned(8, 'Actual L1 controllers, 1..8')
    bind_functional_at_init = Param.Bool(False,
        'Bind one actual L2 and its L1/directory peers before SE initState ELF loading')
    backing = ResponsePort('Native victim data/control to actual Ruby directory')
    ranges = VectorParam.AddrRange([], 'Ranges advertised to native encoded store')

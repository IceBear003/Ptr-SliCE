from m5.objects.ClockedObject import ClockedObject
from m5.params import *
from m5.proxy import Parent

class PactRetirementTester(ClockedObject):
    type = 'PactRetirementTester'
    cxx_header = 'pact/retirement_tester.hh'
    cxx_class = 'gem5::PactRetirementTester'
    cache = Param.PactMlcCache('Native encoded store under retirement test')
    port = RequestPort('Actual native full-line requests')
    memory = ResponsePort('Independent backing oracle, delayed real WriteResp')
    system = Param.System(Parent.any, 'System')
    pair_only = Param.Bool(False, 'Pair fixture instead of actual predictor-trained H/S fixture')
    owner_first = Param.Bool(False, 'Owner data before sharer acknowledgements')
    hold_first_victim = Param.Bool(False, 'Hold the first dirty victim ACK to force out-of-order two-victim completion')
    fault_bit = Param.Int(-1, 'Single held owner-word bit to corrupt, -1 disables')
    negative = Param.String('', 'Expected fail-stop: token, source, duplicate, double, command, address, error')

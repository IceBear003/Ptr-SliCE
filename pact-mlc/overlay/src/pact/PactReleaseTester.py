from m5.objects.ClockedObject import ClockedObject
from m5.params import *
from m5.proxy import Parent


class PactReleaseTester(ClockedObject):
    type = 'PactReleaseTester'
    cxx_header = 'pact/release_tester.hh'
    cxx_class = 'gem5::PactReleaseTester'
    cache = Param.PactMlcCache('Native encoded store under release test')
    port = RequestPort('Actual native data and InvalidateReq packets')
    handoff = RequestPort('Independent protocol latest-data WriteReq')
    memory = ResponsePort('Shared backing byte oracle behind a real crossbar')
    system = Param.System(Parent.any, 'System')
    pair_only = Param.Bool(False, 'Pair instead of predictor-trained H/S')
    release_side = Param.Bool(False, 'Release S owner instead of H owner')
    negative = Param.String('', 'Expected fail-stop release misuse')

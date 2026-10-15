from m5.objects.ClockedObject import ClockedObject
from m5.params import *
from m5.proxy import Parent

class PactRubyData(ClockedObject):
    type = 'PactRubyData'
    cxx_header = 'pact/ruby_data.hh'
    cxx_class = 'gem5::PactRubyData'
    port = RequestPort('Actual MLC data access; not a coherence or DRAM bypass')
    system = Param.System(Parent.any, 'System requestor identity')
    slots = Param.Unsigned(8, 'Finite outstanding full-line transactions')

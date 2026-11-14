from m5.objects.ClockedObject import ClockedObject
from m5.params import *
from m5.proxy import Parent

class PactRubyDataTester(ClockedObject):
    type = 'PactRubyDataTester'
    cxx_header = 'pact/ruby_data_tester.hh'
    cxx_class = 'gem5::PactRubyDataTester'
    endpoint = Param.PactRubyData('Finite MLC data endpoint under test')
    negative = Param.String('', 'Expected fatal: early, token, address, dirty, double, read-command or write-command')

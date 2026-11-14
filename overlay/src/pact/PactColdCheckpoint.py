from m5.objects.RubySystem import RubySystem
from m5.params import *
from m5.SimObject import PyBindMethod

class PactColdRubySystem(RubySystem):
    type='PactColdRubySystem'
    cxx_class='gem5::ruby::PactColdRubySystem'
    cxx_header='pact/cold_checkpoint_ruby.hh'
    ranges=VectorParam.AddrRange([], 'All RAM and boot-ROM ranges checked outside timing execution')
    expected_cores=Param.Unsigned(4, 'Actual source/receiver CPU count')
    expected_banks=Param.Unsigned(4, 'Actual source/receiver LLC count')
    cxx_exports=[PyBindMethod('bindColdController'),PyBindMethod('bindColdQueue'),
                 PyBindMethod('bindColdGate'),PyBindMethod('finishColdBinding')]

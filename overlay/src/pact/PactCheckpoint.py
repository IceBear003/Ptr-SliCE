from m5.objects.ReplacementPolicies import LRURP
from m5.objects.RubySystem import RubySystem
from m5.params import *
from m5.SimObject import PyBindMethod

class PactCheckpointLRU(LRURP):
    type='PactCheckpointLRU'
    cxx_class='gem5::PactCheckpointLRU'
    cxx_header='pact/checkpoint_ruby.hh'

class PactCheckpointRubySystem(RubySystem):
    type='PactCheckpointRubySystem'
    cxx_class='gem5::ruby::PactCheckpointRubySystem'
    cxx_header='pact/checkpoint_ruby.hh'
    ranges=VectorParam.AddrRange([], 'Memory ranges scanned only at drained checkpoints')
    cxx_exports=[PyBindMethod('bindCheckpoint'),PyBindMethod('addCheckpointCache'),PyBindMethod('finishCheckpointBinding')]

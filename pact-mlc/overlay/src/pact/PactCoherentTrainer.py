from m5.objects.ClockedObject import ClockedObject
from m5.params import *
from m5.proxy import Parent
from m5.SimObject import PyBindMethod

class PactCoherentTrainer(ClockedObject):
    type = 'PactCoherentTrainer'
    cxx_class = 'gem5::PactCoherentTrainer'
    cxx_header = 'pact/coherent_trainer.hh'
    ports = VectorRequestPort('Actual ordinary CPU requests to two Ruby sequencers')
    system = Param.System(Parent.any, 'System requestor identity')
    two_victims = Param.Bool(False, 'Ordinary traffic that replaces both independent H/S owners')
    functional_probe = Param.Bool(False, 'Drain, actual functional operations, then resume real timing reads')
    checkpoint_probe = Param.Bool(False, 'Stop with dirty private H/S owners and a real Delta line')
    cxx_exports = [PyBindMethod('bindFunctionalGate'),PyBindMethod('functionalSeed'),PyBindMethod('functionalProbe'),
                   PyBindMethod('verifyCheckpoint'),PyBindMethod('resumeCheckpoint')]

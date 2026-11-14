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
    hierarchy_calibration = Param.Bool(False, 'Uncontended private L1/private L2/LLC probes using actual CPU packets and full-line bytes')
    pair_expansion_probe = Param.Bool(False, 'Four-core simultaneous dirty H/S owner returns with independent RAW byte oracles')
    pair_implicit32_values = Param.Bool(False, 'In pair-expansion probe only, author8independent uint32values per64B line; ordinary CPU input, no placement override')
    two_victims = Param.Bool(False, 'Ordinary traffic that replaces both independent H/S owners')
    functional_probe = Param.Bool(False, 'Drain, actual functional operations, then resume real timing reads')
    checkpoint_probe = Param.Bool(False, 'Stop with dirty private H/S owners and a real Delta line')
    soft_only_probe = Param.Bool(False, 'Ordinary CPU data for compact/RAW/shrink and dirty private-owner physical replacement')
    restore_probe = Param.Bool(False, 'Ordinary CPU data for latest private sibling restore, RAW fallback, clean owner and sharer recall')
    pc_provenance_probe = Param.Bool(False, 'Synthetic actual packets with absent, valid-zero and full-width nonzero PCs for transport checks')
    private_return_probe = Param.Bool(False, 'Ordinary writes/sharing/last S eviction and normal replacement with independent nonzero/RAW byte oracle')
    shared_tag_only_scenario = Param.Unsigned(0, 'Three-core actual shared tag-only demands, returns, dirty/clean retirement, checkpoint and pending-upgrade race')
    tag_only_scenario = Param.Unsigned(0, 'Directed actual CPU input: 1 clean inherited-dirty GETS, 2 RAW GETS, 3 GETX, 4 clean E exit, 5 logical pressure, 6 leave RAW private for checkpoint/flush')
    private_return_stride = Param.Unsigned(256, 'Native same-set stride for directed pressure; CPU input geometry only')
    cxx_exports = [PyBindMethod('bindFunctionalGate'),PyBindMethod('functionalSeed'),PyBindMethod('functionalProbe'),
                   PyBindMethod('verifyCheckpoint'),PyBindMethod('resumeCheckpoint'),PyBindMethod('verifyFlushedMemory'),PyBindMethod('prepareFlushOwners'),PyBindMethod('seedSharedProbe')]

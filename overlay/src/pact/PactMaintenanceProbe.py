from m5.objects.ClockedObject import ClockedObject
from m5.params import *
from m5.proxy import Parent
from m5.SimObject import PyBindMethod

class PactMaintenanceProbe(ClockedObject):
    type = 'PactMaintenanceProbe'
    cxx_class = 'gem5::PactMaintenanceProbe'
    cxx_header = 'pact/maintenance_probe.hh'
    ports = VectorRequestPort('Ordinary requests to three actual CPU sequencers')
    dma = RequestPort('Actual Ruby DMASequencer, not a functional memory shortcut')
    system = Param.System(Parent.any, 'System requestor identity')
    target = Param.Addr(256, 'Directed ordinary workload line')
    operation = Param.Unsigned(1, '1 DMA read, 2 full DMA write, 3 offset DMA write, 4 CPU CleanInvalidReq')
    flush_offset = Param.Unsigned(0, 'Byte offset of actual clean-invalidate operand')
    repetitions = Param.Unsigned(1, 'Consecutive clean-invalidate requests before any demand refill')
    raw_initial = Param.Bool(False, 'Initial fixture uses actual RAW77 private bytes')
    flush_core = Param.Unsigned(2, 'Actual core issuing the clean-invalidate packet')
    cxx_exports = [PyBindMethod('bindGate'), PyBindMethod('begin'),
                   PyBindMethod('verifyMemory'), PyBindMethod('resumeReads'), PyBindMethod('targetReleased'), PyBindMethod('repeatFlush')]

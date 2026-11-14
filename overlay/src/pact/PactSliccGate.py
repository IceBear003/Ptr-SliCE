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
                   PyBindMethod('bindUpperPeer'), PyBindMethod('bindFunctionalPeer'), PyBindMethod('bindMemoryInvQueue'),
                   PyBindMethod('controlPending'),PyBindMethod('diagnosticControlMisuse'),
                   PyBindMethod('bindProvenanceNetwork'),PyBindMethod('maintenanceReleased'),PyBindMethod('maintenanceMemoryHex')]
    slots = Param.Unsigned(8, 'Finite control identities; no resident DataBlock')
    serialize_native_sets = Param.Bool(False,
        'Finite coherence admission across each native set, including forwards without a TBE; experimental progress fix')
    admission_victim_head_escape = Param.Bool(False, 'Let the same actual held request finish its own native victim read; no new transaction admitted')
    cores = Param.Unsigned(8, 'Actual L1 controllers, 1..8')
    llc_controller_version = Param.Unsigned(0, "Actual external bank controller/directory version for initial binding")
    bind_functional_at_init = Param.Bool(False,
        'Bind one actual L2 and its L1/directory peers before SE initState ELF loading')
    clean_supply_reads = Param.Bool(False,
        'Use paid canonical array reads for actual clean L1 DATA supplies; dirty returns still program')
    clean_supply_control_only = Param.Bool(False,
        'With clean_supply_reads enabled, use one finite metadata-only completion for qualifying clean replies')
    request_provenance = Param.Bool(False,
        'Carry actual packet PC validity/origin and observe each real L1 request once at L2')
    read_reuse = Param.Bool(False,
        'Timed finite AOS-derived read sampler on actual L2 inputs; observation only, no array policy')
    rrd_period = Param.Unsigned(128, 'Published AOS sampling period in mapped L2 input accesses')
    rrd_maximum = Param.Unsigned(4096, 'Explicit adaptation range; FIFO entries = maximum/period')
    rrd_entries = Param.Unsigned(512, 'Direct-mapped protected prediction entries; hash is disclosed')
    rrd_lanes = Param.Unsigned(8, 'Striped sample banks, each with one read-or-write port')
    rrd_confidence = Param.Unsigned(2, 'Explicit adaptation confidence threshold, 0..3')
    private_responsibility = Param.Bool(False,
        'Retain real shared-eviction TBE until actual PUTS/ACK; data-on-request return before ACK')
    force_private_return_data = Param.Bool(False,
        'Conservative directed coverage: recall and really program all eligible clean/shared returns, even when canonical data exist; not an AOS policy')
    exclusive_data_drop = Param.Bool(False,
        'Experimental MT-only sibling data drop with actual frozen private custody; not full shared noninclusion')
    shared_data_drop = Param.Bool(False,
        'Extend actual private custody to SS, retained shared demands, last-copy return and multi-source retirement')
    llc_tags = Param.RubyCache(NULL, 'Actual bounded LLC tag array for timed final tag-only scan')
    backing = ResponsePort('Native victim data/control to actual Ruby directory')
    ranges = VectorParam.AddrRange([], 'Ranges advertised to native encoded store')

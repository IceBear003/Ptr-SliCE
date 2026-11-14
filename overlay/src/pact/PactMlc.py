from m5.objects.ClockedObject import ClockedObject
from m5.params import *
from m5.proxy import Parent
from m5.SimObject import PyBindMethod

class PactMlcCache(ClockedObject):
    type = "PactMlcCache"
    cxx_header = "pact/mlc_cache.hh"
    cxx_class = "gem5::PactMlcCache"
    cxx_exports = [PyBindMethod('startFlush')]
    cpu_side = ResponsePort("Timing requests")
    mem_side = RequestPort("Backing memory and dirty evictions")
    system = Param.System(Parent.any, "System")
    banks = Param.Unsigned(8, "Physical banks")
    sets_per_bank = Param.Unsigned(128, "Sets per bank")
    external_bank_bits = Param.Unsigned(0, "Low line bits already selected by distinct external LLC bank endpoints")
    ways = Param.Unsigned(16, "Tiles per set")
    extra_tags = Param.Unsigned(4, "Shared S tags per set")
    tbes_per_bank = Param.Unsigned(8, "Finite transaction records per bank")
    reserved_tbes = Param.Unsigned(2, "Reserved escape records, not ordinary requests")
    exit_buffers_per_bank = Param.Unsigned(4, "Dirty victim responsibility credits")
    rmw_cycles = Param.Unsigned(1, "Non-pipelined per-bank RMW ALU latency and initiation interval")
    hybrid = Param.Bool(True, "Enable H/S mixed layout")
    delta = Param.Bool(True, "Enable fixed historical H base")
    implicit32 = Param.Bool(False, "Lossless format5: eight64bit values fitting unsigned32bits occupy32B; no added owner prefix state")
    predictor = Param.Bool(True, "Region predictor")
    local_policy = Param.Bool(False, "Explicit predictor-free per-owner policy; requires hybrid and predictor=false")
    overlap_writebacks = Param.Bool(False, "Overlap at most two victim transfers; retain all real ACKs before destructive commands, with a bounded backing packet pool")
    restore_sibling = Param.Bool(False, "Retain-and-restore with local policy; coherent clients must implement latest-owner recall, RAW exit fallback and metadata commit")
    restore_dirty_only = Param.Bool(False, "Restore only dirty siblings; simple strong R/E baseline")
    reuse_tracking = Param.Bool(False, "Two-bit per-owner LLC read/committed-update evidence; timed shared metadata and selection ports")
    restore_selector = Param.Unsigned(0, "0 static R/E, 1 reuse, 2 responsibility, 3 resources; adaptive requires tracking and restore_sibling")
    restore_miss_cycles = Param.Unsigned(64, "Fixed cycle estimate for online reuse/refill cost; no execution bypass")
    soft_only_compression = Param.Bool(False, "OMT rule adaptation: compact S or RAW Pair, one owner; local predictor-free mode; coherent victims use actual recall and ACK")
    pack_pressure = Param.Bool(False, "Experimental paid S-to-H promotion and aggressive H use only in physically full sets; noncoherent local baseline")
    migrate_sibling = Param.Bool(False, "Experimental same-set empty-tile migration on shared expansion; noncoherent array-current mode only")
    protocol_store = Param.Bool(False, "Strict LLC endpoint: never refetch a missing encoded resident behind Ruby")
    predictor_timing = Param.Bool(True, "Clocked finite shared query/training port")
    sample_fault_cycle = Param.Unsigned(128, "Test-only sample corruption edge; inactive if bit list is empty")
    sample_fault_bank = Param.Unsigned(0, "Test-only sample corruption bank")
    sample_fault_slot = Param.Unsigned(0, "Test-only sample corruption slot")
    sample_fault_bits = VectorParam.Unsigned([], "Test-only distinct codeword bit positions 0..71")
    read_soft = Param.Unsigned(4, "S sense cycles")
    read_hard = Param.Unsigned(8, "S then H sense cycles")
    write_hard = Param.Unsigned(20, "H program cycles")
    write_soft = Param.Unsigned(8, "S program cycles")

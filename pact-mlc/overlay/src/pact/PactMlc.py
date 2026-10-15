from m5.objects.ClockedObject import ClockedObject
from m5.params import *
from m5.proxy import Parent

class PactMlcCache(ClockedObject):
    type = "PactMlcCache"
    cxx_header = "pact/mlc_cache.hh"
    cxx_class = "gem5::PactMlcCache"
    cpu_side = ResponsePort("Timing requests")
    mem_side = RequestPort("Backing memory and dirty evictions")
    system = Param.System(Parent.any, "System")
    banks = Param.Unsigned(8, "Physical banks")
    sets_per_bank = Param.Unsigned(128, "Sets per bank")
    ways = Param.Unsigned(16, "Tiles per set")
    extra_tags = Param.Unsigned(4, "Shared S tags per set")
    tbes_per_bank = Param.Unsigned(8, "Finite transaction records per bank")
    reserved_tbes = Param.Unsigned(2, "Reserved escape records, not ordinary requests")
    exit_buffers_per_bank = Param.Unsigned(4, "Dirty victim responsibility credits")
    rmw_cycles = Param.Unsigned(1, "Non-pipelined per-bank RMW ALU latency and initiation interval")
    hybrid = Param.Bool(True, "Enable H/S mixed layout")
    delta = Param.Bool(True, "Enable fixed historical H base")
    predictor = Param.Bool(True, "Region predictor")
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

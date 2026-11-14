from m5.objects.ClockedObject import ClockedObject
from m5.SimObject import PyBindMethod
from m5.params import *
from m5.proxy import Parent

class PactTester(ClockedObject):
    type = 'PactTester'
    cxx_header = 'pact/tester.hh'
    cxx_class = 'gem5::PactTester'
    cxx_exports = [PyBindMethod('verifyCheckpointData')]
    port = RequestPort('Timing test requests')
    system = Param.System(Parent.any,'System')
    trace_file = Param.String('', 'Optional address/op/mask/64B-hex CSV; exact byte oracle, immutable across policy comparisons')
    operations = Param.Unsigned(20000,'Independent read/write oracle operations')
    seed = Param.Unsigned(20261013,'Deterministic workload seed')
    base_addr = Param.Addr(0,'Private oracle address range base')
    directed = Param.Bool(False,'Prefix that trains sharing, strict exit, delta and overflow')
    write_probe = Param.Bool(False,'46-operation full-overwrite / byte-enable / functional / eviction probe')
    checkpoint_at = Param.Unsigned(0,'Optional exit barrier after this completed operation; zero disables')
    checkpoint_fixture = Param.Bool(False,'Add a fresh H base and frozen patch at operations 10/11')
    address_stride = Param.Unsigned(1,'Stride in 64-byte lines; 8 pins requests to bank zero')

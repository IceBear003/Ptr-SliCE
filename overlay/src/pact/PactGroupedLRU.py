from m5.objects.ReplacementPolicies import BaseReplacementPolicy
from m5.params import *
from m5.SimObject import PyBindMethod

class PactGroupedLRU(BaseReplacementPolicy):
    type='PactGroupedLRU'
    cxx_class='gem5::replacement_policy::PactGroupedLRU'
    cxx_header='pact/grouped_lru_rp.hh'
    sets=Param.Unsigned('Actual CacheMemory set count')
    ways=Param.Unsigned('Actual CacheMemory associativity')
    reference_oracle=Param.Bool(False,'Test-only full timestamp shadow for order/tie assertions; never design state')
    cxx_exports=[PyBindMethod('stateSummary')]

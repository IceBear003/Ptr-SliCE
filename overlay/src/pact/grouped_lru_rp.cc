#include "pact/grouped_lru_rp.hh"
#include "base/logging.hh"
#include "sim/cur_tick.hh"
#include <sstream>

namespace gem5::replacement_policy {
PactGroupedLRU::PactGroupedLRU(const Params&p):Base(p),sets(p.sets),ways(p.ways),useOracle(p.reference_oracle),grouped(sets,ways),
    oracle(useOracle?sets:0,std::vector<uint64_t>(useOracle?ways:0)) {
    fatal_if(!sets||!ways||ways>32,"Grouped LRU needs explicit actual1..32way CacheMemory geometry");
}
const PactGroupedLRU::Data &PactGroupedLRU::data(const std::shared_ptr<ReplacementData>&p) const {
    // ReplacementData has no virtual members. As in upstream LRU, entry type
    // is guaranteed by the policy's instantiateEntry() contract; retain an
    // owner check to catch accidental sharing between grouped cache policies.
    auto typed=std::static_pointer_cast<Data>(p);
    panic_if(!typed||typed->owner!=this||typed->set>=sets||typed->way>=ways,"Foreign/out-of-range grouped replacement entry");return *typed;
}
void PactGroupedLRU::verify(unsigned set) const {
    if(useOracle){grouped.verify(set,oracle[set]);++checks;}
}
std::shared_ptr<ReplacementData> PactGroupedLRU::instantiateEntry() {
    panic_if(created>=sets*ways,"One grouped policy instance must belong to exactly one CacheMemory");
    unsigned index=created++;return std::make_shared<Data>(this,index/ways,index%ways);
}
void PactGroupedLRU::touch(const std::shared_ptr<ReplacementData>&p) const {
    const auto &e=data(p);grouped.touch(e.set,e.way,curTick());++touches;
    if(useOracle)oracle[e.set][e.way]=curTick();verify(e.set);
}
void PactGroupedLRU::reset(const std::shared_ptr<ReplacementData>&p) const {touch(p);}
void PactGroupedLRU::invalidate(const std::shared_ptr<ReplacementData>&p) {
    const auto &e=data(p);grouped.invalidate(e.set,e.way,curTick());++invalidates;
    if(useOracle)oracle[e.set][e.way]=0;verify(e.set);
}
ReplaceableEntry *PactGroupedLRU::getVictim(const ReplacementCandidates &candidates) const {
    panic_if(candidates.empty()||created!=sets*ways,"Grouped victim needs actual fully instantiated cache candidates");
    std::vector<unsigned> ids;unsigned set=data(candidates.front()->replacementData).set;
    for(auto c:candidates){const auto&e=data(c->replacementData);panic_if(e.set!=set,"Replacement candidates span actual sets");ids.push_back(e.way);}
    auto chosen=grouped.victim(set,ids);ReplaceableEntry *result=nullptr,*expected=candidates.front();
    for(auto c:candidates){const auto&e=data(c->replacementData);if(e.way==chosen&&!result)result=c;
        if(useOracle&&oracle[set][e.way]<oracle[set][data(expected->replacementData).way])expected=c;}
    panic_if(!result||(useOracle&&result!=expected),"Grouped victim differs from upstream strict-timestamp oracle");
    ++victims;verify(set);return result;
}
std::string PactGroupedLRU::stateSummary() const {
    std::ostringstream out;out<<"{\"sets\":"<<sets<<",\"ways\":"<<ways<<",\"entries\":"<<created
        <<",\"oracle_enabled\":"<<(useOracle?"true":"false")<<",\"touches\":"<<touches<<",\"invalidates\":"<<invalidates
        <<",\"victims\":"<<victims<<",\"oracle_checks\":"<<checks<<"}";return out.str();
}
}

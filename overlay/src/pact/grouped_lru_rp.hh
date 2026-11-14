#pragma once
#include "mem/cache/replacement_policies/base.hh"
#include "params/PactGroupedLRU.hh"
#include "../../../core/grouped_lru.hh"
#include <string>

namespace gem5::replacement_policy {
class PactGroupedLRU : public Base {
    struct Data : ReplacementData {
        const PactGroupedLRU *owner;
        unsigned set,way;
        Data(const PactGroupedLRU *o,unsigned s,unsigned w):owner(o),set(s),way(w){}
    };
    unsigned sets,ways,created=0;
    bool useOracle;
    mutable pact_cost::GroupedLRU grouped;
    mutable std::vector<std::vector<uint64_t>> oracle;
    mutable uint64_t touches=0,invalidates=0,victims=0,checks=0;
    void verify(unsigned set) const;
    const Data &data(const std::shared_ptr<ReplacementData>&) const;
  public:
    using Params=PactGroupedLRUParams;
    explicit PactGroupedLRU(const Params &p);
    void invalidate(const std::shared_ptr<ReplacementData>&) override;
    void touch(const std::shared_ptr<ReplacementData>&) const override;
    void reset(const std::shared_ptr<ReplacementData>&) const override;
    ReplaceableEntry *getVictim(const ReplacementCandidates&) const override;
    std::shared_ptr<ReplacementData> instantiateEntry() override;
    std::string stateSummary() const;
};
}

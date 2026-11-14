#pragma once
#include "mem/ruby/system/RubySystem.hh"
#include "mem/ruby/structures/CacheMemory.hh"
#include "mem/ruby/structures/DirectoryMemory.hh"
#include "mem/cache/replacement_policies/lru_rp.hh"
#include "params/PactCheckpointLRU.hh"
#include "params/PactCheckpointRubySystem.hh"
#include "pact/slicc_gate.hh"

namespace gem5 {
class PactCheckpointLRU : public replacement_policy::LRU {
  public:
    using Params=PactCheckpointLRUParams;
    explicit PactCheckpointLRU(const Params &p):LRU(p){}
    Tick savedTick(const ruby::AbstractCacheEntry &entry) const {
        return std::static_pointer_cast<LRUReplData>(entry.replacementData)->lastTouchTick;
    }
    void restoreTick(ruby::AbstractCacheEntry &entry,Tick tick) const {
        std::static_pointer_cast<LRUReplData>(entry.replacementData)->lastTouchTick=tick;
    }
};
namespace ruby {
// No CacheRecorder cooldown/warmup: the actual quiescent cache objects and
// native encoded arrays are saved. No logical data is supplied to timing paths.
class PactCheckpointRubySystem : public RubySystem {
    struct CacheBinding {CacheMemory *cache;bool llc;};
    std::vector<CacheBinding> caches;
    PactSliccGate *gate=nullptr;
    DirectoryMemory *directory=nullptr;
    AddrRangeList ranges;
    bool ready=false,restored=false;
    std::vector<uint8_t> pending;
    std::vector<uint8_t> capture() const;
    void restore(const std::vector<uint8_t> &bytes);
    bool inRange(Addr address) const;
  public:
    using Params=PactCheckpointRubySystemParams;
    explicit PactCheckpointRubySystem(const Params &p);
    void bindCheckpoint(PactSliccGate *value,DirectoryMemory *dir);
    void addCheckpointCache(CacheMemory *cache,bool llc);
    void finishCheckpointBinding();
    void memWriteback() override;
    void serialize(CheckpointOut &cp) const override;
    void unserialize(CheckpointIn &cp) override;
    bool prepared() const {return ready;}
};
}
}

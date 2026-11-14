#pragma once
#include "base/extensible.hh"
#include "mem/request.hh"
#include <memory>
namespace gem5 {
// Only an actual held clean L1 DATA reply can authorize this maintenance read.
// Neither a semantic=false write nor an ordinary CPU read carries this right.
class PactCleanSupplyInfo : public Extension<Request,PactCleanSupplyInfo> {
  public:
    uint64_t ticket;
    explicit PactCleanSupplyInfo(uint64_t value):ticket(value){}
    std::unique_ptr<ExtensionBase> clone() const override {
        return std::make_unique<PactCleanSupplyInfo>(*this);
    }
};
}

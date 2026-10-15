#pragma once
#include "base/extensible.hh"
#include "mem/request.hh"
#include <memory>
namespace gem5 {
// Not an ISA flag. The bound protocol client must independently recognize the
// ticket and retain its freeze until the actual InvalidateResp is accepted.
class PactReleaseInfo : public Extension<Request,PactReleaseInfo> {
  public:
    uint64_t ticket;
    explicit PactReleaseInfo(uint64_t value):ticket(value){}
    std::unique_ptr<ExtensionBase> clone() const override {
        return std::make_unique<PactReleaseInfo>(*this);
    }
};
}

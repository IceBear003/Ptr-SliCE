#pragma once
#include "base/extensible.hh"
#include "mem/request.hh"
#include <memory>
namespace gem5 {
// Full-line data-store writes distinguish application updates from fills,
// clean rewrites and dirty owner returns. Never overload an ISA request flag.
class PactWriteInfo : public Extension<Request,PactWriteInfo> {
  public:
    bool semanticUpdate,dataDirty;
    PactWriteInfo(bool update,bool dirty):semanticUpdate(update),dataDirty(dirty){}
    std::unique_ptr<ExtensionBase> clone() const override {
        return std::make_unique<PactWriteInfo>(*this);
    }
};
}

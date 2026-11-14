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
    // Optional full-line fill forwarding. Only the native store may publish
    // committed=true, after programming, metadata commit and a protected read
    // of the transient input TBE. This never supplies ordinary read hits.
    bool forwardOnCommit=false,committed=false;
    PactWriteInfo(bool update,bool dirty,bool forward=false):
        semanticUpdate(update),dataDirty(dirty),forwardOnCommit(forward){}
    std::unique_ptr<ExtensionBase> clone() const override {
        return std::make_unique<PactWriteInfo>(*this);
    }
};
}

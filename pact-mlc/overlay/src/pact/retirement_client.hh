#pragma once
#include "../../../core/victim_drain.hh"
#include <optional>
#include <vector>

namespace gem5 {
// Protocol-neutral native retirement boundary. A Ruby controller must supply
// actual ownership metadata and transport responses; this interface itself
// does NOT implement coherence or a directory/data shadow.
class PactRetirementClient {
  public:
    virtual ~PactRetirementClient()=default;
    virtual bool checkpointCapable() const {return false;}
    virtual bool checkpointPrepared() const {return false;}
    struct VictimInfo {uint64_t address;bool dirty;};
    // All-or-none: nullopt MUST leave no protocol reservations/messages.
    // A grant freezes every listed victim against new permission transactions.
    virtual std::optional<std::vector<pact::VictimDrain::Resident>>
        retirementPreflight(unsigned slot,uint64_t token,uint64_t target,
                            const std::vector<VictimInfo> &victims)=0;
    // Called only after native identity/state is published. Responses may use
    // the native ACK /ownerData API, including synchronously on this edge.
    virtual void retirementStart(unsigned slot,uint64_t token)=0;
    // Dirty handoffs and all replies are complete; directory victims can be
    // removed. Target installation still completes via the ordinary WriteResp.
    virtual void retirementFinish(unsigned slot,uint64_t token)=0;
    // Separate directory-driven retirement. Default DENY, including clean
    // lines: a release cannot infer that permissions/data were already drained.
    // A true result authorizes this address/ticket only and freezes it until
    // releaseFinished after the actual native InvalidateResp is accepted.
    virtual bool releaseAuthorized(uint64_t address,uint64_t ticket) {return false;}
    virtual void releaseFinished(uint64_t address,uint64_t ticket) {}
};
}

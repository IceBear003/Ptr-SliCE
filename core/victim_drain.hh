#pragma once
#include "tbe_ram.hh"
#include <optional>

namespace pact {
// Functional retirement contract for the future Ruby controller. No resident
// logical-data shadow: full images exist only for at most two retiring owners.
// The native adapter can bind a retirement client. SLICC binding is separate.
class VictimDrain {
  public:
    struct Resident {
        uint64_t address=0;
        uint8_t sharers=0;
        std::optional<unsigned> owner;
        bool arrayCurrent=true,dirty=false,notifyDirectory=false,retained=false;
        // Actual frozen exclusive private custody; no recall/image handoff.
        bool dataOnly=false;
        unsigned custodian() const {
            if(owner)return *owner;
            for(unsigned i=0;i<8;i++)if(sharers&(1u<<i))return i;
            throw std::runtime_error("private custody has no retained source");
        }
    };
  private:
    struct Pending {
        Resident resident;
        uint8_t acknowledgements=0;
        bool awaitOwner=false,imageValid=false,handedOff=false,notified=true;
        TbeWord image{};
    };
    std::array<Pending,2> victims{};
    uint64_t transaction=0,corrections=0;
    unsigned count=0;
    bool active=false;
    void identity(uint64_t token) const {
        if(!active||token!=transaction)throw std::runtime_error("stale retirement transaction");
    }
    Pending &find(uint64_t token,uint64_t address){
        identity(token);
        for(unsigned i=0;i<count;i++)if(victims[i].resident.address==address)return victims[i];
        throw std::runtime_error("retirement response address mismatch");
    }
    bool repliesComplete(const Pending &victim) const {
        return !victim.acknowledgements&&!victim.awaitOwner;
    }
    Line decoded(Pending &victim){
        auto bytes=victim.image.decode(corrections);
        victim.image=TbeWord::encode(bytes);return bytes;
    }
  public:
    void begin(uint64_t token,const std::vector<Resident> &residents){
        if(active||!token||residents.size()>2)throw std::runtime_error("invalid retirement admission");
        // Validate the complete request before publishing any live state.
        for(unsigned i=0;i<residents.size();i++){
            const auto &r=residents[i];
            if((r.address&63)||(r.address>>48)||(!r.arrayCurrent&&!r.owner)||
               (r.owner&&(*r.owner>=8||r.arrayCurrent||(r.sharers&(1u<<*r.owner)))))
                throw std::runtime_error("invalid retirement ownership metadata");
            if(r.dataOnly&&((!r.owner&&!r.sharers)||r.retained||!r.notifyDirectory))
                throw std::runtime_error("data-only drop requires frozen actual private custody");
            for(unsigned j=0;j<i;j++)if(residents[j].address==r.address)
                throw std::runtime_error("duplicate retirement owner");
        }
        transaction=token;count=residents.size();victims={};active=true;
        for(unsigned i=0;i<count;i++){
            victims[i].resident=residents[i];victims[i].acknowledgements=residents[i].dataOnly?0:residents[i].sharers;
            victims[i].awaitOwner=residents[i].owner.has_value()&&!residents[i].dataOnly;
            victims[i].notified=!residents[i].notifyDirectory;
        }
    }
    void invalidateAck(uint64_t token,uint64_t address,unsigned source){
        if(source>=8)throw std::runtime_error("invalid invalidation source");
        auto &v=find(token,address);auto bit=uint8_t(1u<<source);
        if(!(v.acknowledgements&bit))throw std::runtime_error("unexpected /duplicate invalidation ACK");
        v.acknowledgements&=uint8_t(~bit);
    }
    void ownerData(uint64_t token,uint64_t address,unsigned source,const Line &latest,bool dirty){
        auto &v=find(token,address);
        if(!v.awaitOwner||v.resident.owner!=std::optional<unsigned>(source))
            throw std::runtime_error("unexpected /duplicate exclusive-owner data");
        v.image=TbeWord::encode(latest);v.imageValid=true;v.awaitOwner=false;
        v.resident.dirty=v.resident.dirty||dirty;
    }
    void ownerCleanAck(uint64_t token,uint64_t address,unsigned source){
        auto &v=find(token,address);
        if(!v.awaitOwner||v.resident.owner!=std::optional<unsigned>(source)||v.imageValid)
            throw std::runtime_error("unexpected /duplicate exclusive clean ACK");
        // Actual protocol ACK from a clean exclusive owner, not prediction.
        // No modification since the LLC image was supplied; existing LLC
        // dirty responsibility remains and must still sense/WB when needed.
        v.awaitOwner=false;v.resident.arrayCurrent=true;
    }
    void arrayData(uint64_t token,uint64_t address,const Line &latest){
        auto &v=find(token,address);
        if(v.resident.dataOnly||!v.resident.arrayCurrent||v.awaitOwner||v.imageValid)
            throw std::runtime_error("stale /duplicate LLC retirement data");
        v.image=TbeWord::encode(latest);v.imageValid=true;
    }
    bool repliesComplete(uint64_t token) const {
        identity(token);for(unsigned i=0;i<count;i++)if(!repliesComplete(victims[i]))return false;
        return true;
    }
    bool ownerExpected(uint64_t token,uint64_t address,unsigned source){
        auto &v=find(token,address);
        return v.awaitOwner&&v.resident.owner==std::optional<unsigned>(source);
    }
    bool dirty(uint64_t token,uint64_t address){return find(token,address).resident.dirty;}
    Line image(uint64_t token,uint64_t address){
        auto &v=find(token,address);
        if(!repliesComplete(v)||!v.imageValid)throw std::runtime_error("retirement image not ready");
        return decoded(v);
    }
    bool handoff(uint64_t token,uint64_t address,bool downstreamAccepted){
        auto &v=find(token,address);
        if(v.resident.dataOnly||v.resident.retained||!repliesComplete(v)||!v.resident.dirty||!v.imageValid||v.handedOff)
            throw std::runtime_error("invalid dirty responsibility handoff");
        decoded(v); // Do not accept an uncorrectable protected latest image.
        if(!downstreamAccepted)return false;
        v.handedOff=true;v.notified=true;return true;
    }
    bool cleanNotification(uint64_t token,uint64_t address,bool downstreamAccepted){
        auto &v=find(token,address);
        if(v.resident.dataOnly||v.resident.retained||!v.resident.notifyDirectory||v.resident.dirty||!repliesComplete(v)||v.notified)
            throw std::runtime_error("invalid clean directory notification");
        if(!downstreamAccepted)return false;
        v.notified=true;return true;
    }
    bool canDestroy(uint64_t token) const {
        identity(token);
        for(unsigned i=0;i<count;i++){
            const auto &v=victims[i];
            if(!repliesComplete(v))return false;
            if(v.resident.dataOnly)continue;
            if(v.resident.retained){if(!v.imageValid)return false;}
            else if(!v.notified||(v.resident.dirty&&!v.handedOff))return false;
        }
        return true;
    }
    void abandonRetained(uint64_t token,uint64_t address){
        auto &v=find(token,address);
        if(!v.resident.retained||!repliesComplete(v)||!v.imageValid||v.handedOff)
            throw std::runtime_error("invalid retained-to-exit conversion");
        decoded(v);v.resident.retained=false;
    }
    void retire(uint64_t token){
        if(!canDestroy(token))throw std::runtime_error("early retirement /dirty data loss");
        for(unsigned i=0;i<count;i++)if(victims[i].resident.retained)decoded(victims[i]);
        active=false;count=0;transaction=0;victims={};
    }
    void injectImageBit(uint64_t token,uint64_t address,unsigned bit){
        auto &v=find(token,address);
        if(!v.imageValid||v.handedOff)throw std::runtime_error("inject only a held retirement image");
        v.image.flip(bit);
    }
    uint64_t correctedBits() const {return corrections;}
};
}

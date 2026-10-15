#pragma once
#include "codec.hh"
#include "state.hh"
#include <optional>

namespace pact {
// Actual serialized records. No persistent raw Sample/address/deadline shadow
// is consulted by timing policy. Packed fields match rtl/pact_sampler.sv.
class SampleStore {
  public:
    using Packed=std::array<uint8_t,9>;
    static constexpr unsigned Rows=32,RecordBits=72;
    struct Metrics {uint64_t corrected=0,uncorrectable=0,dropped=0,gapCensored=0;};
    struct Events {
        std::optional<uint64_t> update,censor,endShared,observe,observeShared;
        std::optional<std::pair<uint64_t,bool>> delta;
    };
    Metrics stats;
  private:
    std::array<Packed,Rows> records{};
    unsigned window;
    std::optional<uint64_t> lastFunctionalRetirement;
    static constexpr uint64_t AddressMask=(uint64_t(1)<<42)-1;
    static constexpr unsigned Deadline=42,Valid=58,Shared=59,Updated=60;
    uint64_t read(unsigned slot) {
        auto &raw=records.at(slot);uint64_t value=word(raw.data(),8);
        // The all-zero codeword is valid, including empty records. No ECC
        // work is skipped on an arbitrary "invalid" but damaged record.
        if(!value&&!raw[8])return 0;
        try {value=eccDecode(value,raw[8],stats.corrected);}
        catch(const std::runtime_error &) {++stats.uncorrectable;value=0;}
        write(slot,value);return value; // scrub corrected words / discard bad hints
    }
    void write(unsigned slot,uint64_t value) {
        auto &raw=records.at(slot);put(raw.data(),value,8);raw[8]=eccEncode(value);
    }
    static uint64_t line(uint64_t address) {
        if(address>>48)throw std::invalid_argument("sample physical address exceeds 48 bits");
        return address>>6;
    }
    static bool due(uint64_t value,uint64_t cycle) {
        uint16_t difference=uint16_t(uint16_t(cycle)-uint16_t(value>>Deadline));
        return !(difference&0x8000);
    }
    uint64_t restart(uint64_t value,uint64_t cycle) const {
        value&=~((uint64_t(0xffff)<<Deadline)|(uint64_t(1)<<Updated));
        return value|(uint64_t(uint16_t(cycle+window))<<Deadline);
    }
    void observe(std::array<uint64_t,Rows> &data,uint64_t address,bool shared,uint64_t cycle) {
        auto target=line(address);unsigned selected=Rows,free=Rows;
        for(unsigned i=0;i<Rows;i++) {
            if((data[i]&(uint64_t(1)<<Valid))&&(data[i]&AddressMask)==target)selected=i;
            if(!(data[i]&(uint64_t(1)<<Valid))&&free==Rows)free=i;
        }
        // Reuse an existing address's slot, rather than moving it into an
        // unrelated lower free slot and changing its background scan phase.
        if(selected==Rows)selected=free;
        if(selected==Rows){++stats.dropped;return;}
        data[selected]=target|(uint64_t(1)<<Valid)|(uint64_t(shared)<<Shared)|
            (uint64_t(uint16_t(cycle+window))<<Deadline);
    }
    template<class Offer>
    void processImpl(uint64_t cycle,const Events &events,Offer &&offer,bool scan,bool all) {
        std::array<uint64_t,Rows> data{};
        for(unsigned i=0;i<Rows;i++) {
            auto value=read(i);
            if(value&(uint64_t(1)<<Valid)) {
                uint64_t address=(value&AddressMask)<<6;
                if(events.censor&&line(*events.censor)==(value&AddressMask))value&=~(uint64_t(1)<<Valid);
                else {
                    bool update=events.update&&line(*events.update)==(value&AddressMask);
                    if(due(value,cycle)&&(all||(scan&&i==cycle%Rows)||update)) {
                        if(!(value&(uint64_t(1)<<Updated)))offer(address,(value>>Shared)&1?3u:0u);
                        value=restart(value,cycle);
                    }
                    if(update&&!(value&(uint64_t(1)<<Updated))) {
                        offer(address,(value>>Shared)&1?2u:1u);value|=uint64_t(1)<<Updated;
                    }
                    if(events.endShared&&line(*events.endShared)==(value&AddressMask)&&((value>>Shared)&1)) {
                        value&=~(uint64_t(1)<<Shared);value=restart(value,cycle);
                    }
                }
            }
            data[i]=value;
        }
        if(events.observeShared)observe(data,*events.observeShared,true,cycle);
        if(events.observe)observe(data,*events.observe,false,cycle);
        for(unsigned i=0;i<Rows;i++)write(i,data[i]);
        if(events.delta)offer(events.delta->first,events.delta->second?4u:5u);
    }
  public:
    explicit SampleStore(unsigned horizon=2048):window(horizon) {
        if(window<32||window>=32768)throw std::invalid_argument("sample window must be 32..32767 cycles");
        static_assert(sizeof(records)==Rows*9,"sample records are exactly 288 serialized bytes");
    }
    template<class Offer>
    void process(uint64_t cycle,const Events &events,Offer &&offer,bool scan=true) {
        processImpl(cycle,events,offer,scan,false);
    }
    // Functional-only accesses can skip arbitrarily many clock edges. Such
    // an ambiguous long gap is censored, not silently inferred stable after
    // a modulo wrap. Timing calls never use this bookkeeping or this path.
    template<class Offer>
    void retireFunctional(uint64_t cycle,Offer &&offer) {
        if(lastFunctionalRetirement&&cycle>=*lastFunctionalRetirement&&
           cycle-*lastFunctionalRetirement>=32768) {
            for(unsigned i=0;i<Rows;i++) {
                auto value=read(i);if((value>>Valid)&1)++stats.gapCensored;
                write(i,0);
            }
        }
        lastFunctionalRetirement=cycle;processImpl(cycle,{},offer,false,true);
    }
    void censor(uint64_t address) {
        auto ignore=[](uint64_t,unsigned){};Events e;e.censor=address;process(0,e,ignore,false);
    }
    bool live(unsigned slot) const {return (word(records.at(slot).data(),8)>>Valid)&1;}
    const Packed &raw(unsigned slot) const {return records.at(slot);}
    void injectBit(unsigned slot,unsigned bit) {
        if(bit>=RecordBits)throw std::invalid_argument("sample ECC bit");
        records.at(slot)[bit/8]^=uint8_t(1u<<(bit%8));
    }
    void writeState(StateWriter&w) const {
        w.u64(window);w.boolean(lastFunctionalRetirement.has_value());
        if(lastFunctionalRetirement)w.u64(*lastFunctionalRetirement);
        for(const auto&r:records)w.raw(r);
        for(auto member:{&Metrics::corrected,&Metrics::uncorrectable,&Metrics::dropped,&Metrics::gapCensored})w.u64(stats.*member);
    }
    void readState(StateReader&r) {
        if(r.integer(32767)!=window)throw std::runtime_error("checkpoint sample window mismatch");
        if(r.boolean())lastFunctionalRetirement=r.u64();else lastFunctionalRetirement.reset();
        for(auto &record:records)r.raw(record);
        for(auto member:{&Metrics::corrected,&Metrics::uncorrectable,&Metrics::dropped,&Metrics::gapCensored})stats.*member=r.u64();
    }
};
}

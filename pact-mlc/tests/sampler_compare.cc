#include "Vpact_sampler_probe.h"
#include "../core/sample_store.hh"
#include "verilated.h"
#include <array>
#include <cstdint>
#include <iostream>
#include <map>
#include <optional>
#include <random>
#include <stdexcept>
using Dut=Vpact_sampler_probe;

// Independent absolute-time address map: no RTL packed fields, modular
// deadline arithmetic or ECC helpers are used to derive expected labels.
struct Sample {unsigned slot;uint64_t deadline;bool shared,updated;};
struct Label {uint64_t region;unsigned event,epoch;};
struct Reference {
    std::map<uint64_t,Sample> lines;
    std::optional<Label> queued;
    unsigned drops=0,sampleDrops=0;
    static bool adverse(unsigned e){return e==1||e==2||e==5;}
    void offer(uint64_t address,unsigned event,uint64_t now) {
        Label next{address>>12,event,unsigned((now/16384)%16)};
        if(!queued)queued=next;
        else {++drops;if(adverse(event)&&!adverse(queued->event))queued=next;}
    }
    void observe(uint64_t address,bool shared,uint64_t now) {
        auto it=lines.find(address);
        if(it!=lines.end()){it->second={it->second.slot,now+2048,shared,false};return;}
        std::array<bool,32> used{};for(const auto &item:lines)used[item.second.slot]=true;
        for(unsigned slot=0;slot<32;slot++)if(!used[slot]){lines[address]={slot,now+2048,shared,false};return;}
        ++sampleDrops;
    }
    void step(Dut &d,uint64_t now) {
        drops=sampleDrops=0;
        if(queued&&queued->epoch!=(now/16384)%16){queued.reset();++drops;}
        else if(queued&&d.train_ready)queued.reset();
        // Sort by physical scan slot, not map address order, to define simultaneous label arbitration.
        std::array<uint64_t,32> address{};std::array<bool,32> exists{};
        for(const auto &entry:lines){address[entry.second.slot]=entry.first;exists[entry.second.slot]=true;}
        for(unsigned slot=0;slot<32;slot++)if(exists[slot]) {
            auto a=address[slot];auto &s=lines.at(a);
            if(d.censor_valid&&(d.censor_addr&~uint64_t(63))==a){lines.erase(a);continue;}
            bool update=d.update_valid&&(d.update_addr&~uint64_t(63))==a;
            if(now>=s.deadline&&(slot==now%32||update)) {
                if(!s.updated)offer(a,s.shared?3:0,now);
                s.deadline=now+2048;s.updated=false;
            }
            if(update&&!s.updated){offer(a,s.shared?2:1,now);s.updated=true;}
            if(d.end_shared_valid&&(d.end_shared_addr&~uint64_t(63))==a&&s.shared) {
                s.shared=false;s.updated=false;s.deadline=now+2048;
            }
        }
        if(d.observe_shared_valid)observe(d.observe_shared_addr&~uint64_t(63),true,now);
        if(d.observe_valid)observe(d.observe_addr&~uint64_t(63),false,now);
        if(d.delta_valid)offer(d.delta_addr&~uint64_t(63),d.delta_fit?4:5,now);
    }
};
int main(int argc,char **argv) {
    Verilated::commandArgs(argc,argv);Dut d;Reference r;std::mt19937_64 random(20261014);
    pact::SampleStore samples;std::optional<Label> cppLabel;
    uint64_t checks=0,labels=0,drops=0,sampleDrops=0,events=0,packedChecks=0;
    auto tick=[&]{d.clk=0;d.eval();d.clk=1;d.eval();};
    d.reset=1;for(unsigned i=0;i<3;i++)tick();d.reset=0;
    for(uint64_t now=0;now<100000;now++) {
        auto address=[&]{return (random()%80)*64+(random()%3)*(uint64_t(1)<<46);};
        d.update_valid=random()%7==0;d.update_addr=address();
        d.censor_valid=random()%41==0;d.censor_addr=address();
        d.end_shared_valid=random()%17==0;d.end_shared_addr=address();
        d.observe_valid=random()%19==0;d.observe_addr=address();
        d.observe_shared_valid=random()%53==0;d.observe_shared_addr=address();
        d.delta_valid=random()%23==0;d.delta_addr=address();d.delta_fit=random()%2;
        d.train_ready=(now%120<80)&&(random()%3!=0);
        d.clk=0;d.eval();
        bool expected=bool(r.queued)&&r.queued->epoch==(now/16384)%16;
        if(bool(d.train_valid)!=expected||(expected&&(d.train_region!=r.queued->region||
           d.train_event!=r.queued->event||d.train_epoch!=r.queued->epoch)))
            throw std::runtime_error("label/credit mismatch at cycle "+std::to_string(now));
        if(d.train_valid&&d.train_ready)++labels;
        events+=d.update_valid+d.observe_valid+d.observe_shared_valid+d.censor_valid+d.end_shared_valid+d.delta_valid;
        unsigned cppDrops=0;auto oldSampleDrops=samples.stats.dropped;
        if(cppLabel&&cppLabel->epoch!=(now/16384)%16){cppLabel.reset();++cppDrops;}
        else if(cppLabel&&d.train_ready)cppLabel.reset();
        pact::SampleStore::Events e;
        if(d.update_valid)e.update=d.update_addr;if(d.censor_valid)e.censor=d.censor_addr;
        if(d.end_shared_valid)e.endShared=d.end_shared_addr;
        if(d.observe_valid)e.observe=d.observe_addr;if(d.observe_shared_valid)e.observeShared=d.observe_shared_addr;
        if(d.delta_valid)e.delta=std::make_pair(d.delta_addr,bool(d.delta_fit));
        samples.process(now,e,[&](uint64_t address,unsigned event){
            Label next{address>>12,event,unsigned((now/16384)%16)};
            if(!cppLabel)cppLabel=next;
            else {++cppDrops;if(Reference::adverse(event)&&!Reference::adverse(cppLabel->event))cppLabel=next;}
        });
        r.step(d,now);
        if(cppDrops!=r.drops||samples.stats.dropped-oldSampleDrops!=r.sampleDrops||
           bool(cppLabel)!=bool(r.queued)||(cppLabel&&(cppLabel->region!=r.queued->region||
           cppLabel->event!=r.queued->event||cppLabel->epoch!=r.queued->epoch)))
            throw std::runtime_error("protected C++ sample / label mismatch at cycle "+std::to_string(now));
        d.clk=1;d.eval();
        if(d.feedback_drop_count!=r.drops||d.sample_drop_count!=r.sampleDrops||d.cycle_count!=(now+1)%262144)
            throw std::runtime_error("clock/drop mismatch at cycle "+std::to_string(now));
        if(d.ecc_corrected_count||d.ecc_error_count)throw std::runtime_error("spurious sample ECC error");
        for(unsigned slot=0;slot<pact::SampleStore::Rows;slot++) {
            d.debug_slot=slot;d.eval();const auto &raw=samples.raw(slot);
            if(d.debug_word[0]!=pact::word(raw.data(),4)||d.debug_word[1]!=pact::word(raw.data()+4,4)||
               (d.debug_word[2]&255)!=raw[8])
                throw std::runtime_error("actual protected record mismatch at cycle "+std::to_string(now));
            ++packedChecks;
        }
        drops+=r.drops;sampleDrops+=r.sampleDrops;checks+=3;
    }
    if(!labels||!drops||!sampleDrops)throw std::runtime_error("missing constrained-resource coverage");
    std::cout<<"{\"status\":\"passed\",\"cycles\":100000,\"checks\":"<<checks
      <<",\"packed_record_checks\":"<<packedChecks<<",\"semantic_events\":"<<events<<",\"labels_handed_off\":"<<labels
      <<",\"feedback_dropped\":"<<drops<<",\"sample_dropped\":"<<sampleDrops<<"}\n";
}

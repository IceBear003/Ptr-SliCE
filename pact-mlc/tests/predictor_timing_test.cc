#include "../core/predictor.hh"
#include <functional>
#include <iostream>
#include <stdexcept>
using namespace pact;
static unsigned checks=0;
static void check(bool value,const char *message) {
    ++checks;if(!value)throw std::runtime_error(message);
}
struct Harness {
    Predictor p;
    uint64_t cycle=0;
    unsigned banks;
    std::vector<uint64_t> free;
    explicit Harness(unsigned n=1):p(n),banks(n),free(n) {p.enableClocked();}
    void step(const std::function<void()> &atEdge={}) {
        p.beginCycle(cycle);
        for(unsigned b=0;b<banks;b++)if(auto op=p.completed(b))
            check(op->done==cycle&&op->done-op->start==2,"exact two-cycle completion");
        if(atEdge)atEdge();
        p.endCycle(cycle);
        for(unsigned b=0;b<banks;b++)if(auto op=p.issued(b)) {
            check(op->start==cycle&&op->start>=free[b],"single SRAM operation per bank");
            free[b]=op->done;
        }
        ++cycle;
    }
    void until(uint64_t target) {while(cycle<target)step();}
    Prediction query(uint64_t address,unsigned token=0,unsigned bank=0) {
        bool accepted=false;std::optional<Prediction> result;
        for(unsigned wait=0;wait<70&&!result;wait++)step([&]{
            if(!accepted)accepted=p.submit(bank,address,token);
            if(accepted)result=p.take(bank,token);
        });
        check(result.has_value(),"bounded query eventually completes");return *result;
    }
};
int main() {
    {
        Harness h;h.query(0);h.p.observe(0,0,false,h.cycle);h.p.censor(0,0);
        auto before=h.p.stats.trains;
        h.step([&]{h.p.privateDirtyRecall(0,0,h.cycle);});
        check(h.p.stats.trains==before,"private recall cannot update a predictor in zero cycles");
        h.until(h.cycle+4);auto p=h.query(0);
        check(p.write==5&&h.p.stats.trains==before+1,"censored private dirty recall trains actual bounded port");
        check(!h.p.sampleLive(0,0),"private recall must not recreate a fictitious residency sample");
        constexpr uint64_t alias=uint64_t(257)<<12;
        h.query(alias);auto dropped=h.p.stats.aliasDropped;
        h.step([&]{h.p.privateDirtyRecall(0,0,h.cycle);});h.until(h.cycle+4);
        p=h.query(alias);
        check(p.write==3&&h.p.stats.aliasDropped==dropped+1,"late dirty recall must not poison an aliased region");
    }
    {
        Harness h(2);bool threw=false;
        try {h.p.query(0,0,0);}catch(const std::runtime_error &){threw=true;}
        check(threw,"no zero-cycle prediction bypass");
        h.step([&]{check(h.p.submit(0,0,11)&&h.p.submit(1,4096,12),"independent bank queues");});
        check(h.p.issued(0)->kind==2,"mandatory cycle-zero sweep precedes query");
        h.step([&]{check(!h.p.submit(0,8192,13),"one pending query, no hidden queue");});
        h.step();check(h.p.issued(0)->kind==0&&h.p.issued(1)->kind==0,"parallel banks issue");
        h.step([&]{check(!h.p.take(0,11),"not ready after one cycle");});
        h.step([&]{
            check(!h.p.take(0,99),"token mismatch does not consume result");
            auto a=h.p.take(0,11),b=h.p.take(1,12);
            check(a&&b&&a->write==3&&b->hazard==4,"two-cycle neutral results");
        });
    }
    {
        Harness h;h.query(0,1);
        h.step([&]{check(h.p.submit(0,4096,2),"second request accepted");});
        h.until(9); // Result is deliberately held, rather than consumed.
        h.step([&]{check(h.p.submit(0,8192,3),"one request may wait behind held result");});
        h.until(70);
        check(h.p.stats.queries==2&&h.p.stats.sweeps==2,"result backpressure, sweep still progresses");
        h.step([&]{check(bool(h.p.take(0,2)),"consume held result");});
        check(h.p.issued(0)&&h.p.issued(0)->token==3,"held request issues only after result credit");
        h.until(72);h.step([&]{check(bool(h.p.take(0,3)),"queued query eventually returns");});
    }
    {
        Harness h;h.query(0);
        h.step([&]{h.p.deltaResult(0,0,true,h.cycle);h.p.deltaResult(0,0,false,h.cycle);
                  h.p.deltaResult(0,0,true,h.cycle);});
        h.until(8);auto p=h.query(0);
        check(p.fit==1&&h.p.stats.dropped==2&&h.p.stats.trains==1,
              "one training credit, adverse label replaces favorable label");
    }
    {
        Harness h;h.query(0);h.p.observe(0,0,false,h.cycle);
        constexpr uint64_t alias=uint64_t(257)<<12; // 257 xor (257 >> 8) maps to index zero.
        h.query(alias);h.step([&]{h.p.update(0,0,h.cycle);});h.until(h.cycle+3);
        auto p=h.query(alias);
        check(h.p.stats.aliasDropped==1&&p.write==3,"late old-region training cannot poison alias");
    }
    {
        Harness h;h.query(0);h.p.observe(0,0,true,h.cycle);
        h.step([&]{h.p.update(0,0,h.cycle);});h.until(h.cycle+3);
        h.p.endSharing(0,0,h.cycle);
        h.step([&]{h.p.update(0,0,h.cycle);});h.until(h.cycle+3);
        auto p=h.query(0);check(p.write==7&&p.hazard==6,"H-only update after split exit is not shared hazard");
    }
    {
        Harness h;h.query(0);h.p.observe(0,0,false,h.cycle);
        h.until(2120);auto p=h.query(0);
        check(p.write==2&&p.support==1,"only a completed observation produces stability");
        h.p.observe(0,4096,false,h.cycle);h.p.censor(0,4096);auto trains=h.p.stats.trains;
        h.until(4200);check(h.p.stats.trains==trains+1,"censored victim is not a stable sample");
        for(unsigned i=1;i<=32;i++)h.p.observe(0,uint64_t(i)<<12,false,h.cycle);
        check(h.p.stats.sampleDropped==1,"exactly 32 sampling slots");
    }
    {
        Harness h;h.query(0);h.p.injectBit(0,0,13);auto p=h.query(0);
        check(p.write==3&&h.p.stats.corrected==1,"single-bit protected SRAM correction");
        h.p.injectBit(0,0,0);h.p.injectBit(0,0,1);p=h.query(0);
        check(p.write==3&&p.hazard==4&&p.support==0&&h.p.stats.uncorrectable==1,
              "double error returns conservative unknown prediction");
    }
    {
        Harness h;h.query(0);
        h.step([&]{h.p.deltaResult(0,0,true,h.cycle);});h.until(h.cycle+3);
        check(h.query(0).fit==4,"fit label committed before age test");
        h.until(262160);auto p=h.query(0);
        check(p.fit==3&&h.p.stats.sweeps>=4096,"mandatory sweeps prevent four-bit epoch wrap alias");
    }
    {
        Harness h;h.until(63);h.step([&]{check(h.p.submit(0,0,1),"odd-phase query");});
        check(h.p.issued(0)->kind==0,"query starts before sweep boundary");
        h.step();h.step([&]{check(bool(h.p.take(0,1)),"query crossing sweep boundary completes");});
        check(h.p.issued(0)->kind==2,"busy-port sweep request is retained");
    }
    {
        Harness h;h.query(0);h.until(16383);
        h.step([&]{h.p.deltaResult(0,0,true,h.cycle);check(h.p.submit(0,0,7),"query delays queued training");});
        h.until(16387);check(h.p.stats.epochDropped==1,"pending feedback cannot cross epoch");
        check(bool(h.p.take(0,7)),"boundary query returns");
        check(h.query(0).fit==3,"expired favorable label was not applied");
    }
    {
        constexpr uint64_t address=(uint64_t(1)<<47)+128;
        for(unsigned bit=0;bit<72;bit++) {
            Harness h;h.query(address);h.p.observe(0,address,true,h.cycle);
            h.p.injectSampleBit(0,0,bit);
            h.step([&]{h.p.update(0,address+7,h.cycle);});h.until(h.cycle+3);
            auto p=h.query(address);auto metrics=h.p.sampleMetrics();
            check(p.write==5&&p.hazard==6&&metrics.corrected==1&&metrics.uncorrectable==0,
                  "every protected sample bit corrected before high-address broadcast match");
        }
    }
    {
        Harness h;h.query(0);h.p.observe(0,0,true,h.cycle);
        h.p.injectSampleBit(0,0,0);h.p.injectSampleBit(0,0,1);
        h.step([&]{h.p.update(0,0,h.cycle);});h.until(2200);
        auto p=h.query(0);auto metrics=h.p.sampleMetrics();
        check(p.write==3&&p.hazard==4&&p.support==0&&metrics.uncorrectable==1,
              "double sample error is discarded, not updated or inferred stable");
    }
    {
        Harness h;h.until(65530);h.query(0);h.p.observe(0,0,false,h.cycle);
        h.until(67680);auto p=h.query(0);
        check(p.write==2&&p.support==1,"16-bit deadline wrap retires at actual future boundary");
    }
    {
        Predictor p(1);p.query(0,0,0);p.observe(0,0,false,0);
        auto value=p.query(0,0,65536+1024);auto metrics=p.sampleMetrics();
        check(value.write==3&&value.support==0&&metrics.gapCensored==1,
              "long functional-only idle gap is censored rather than modulo-stable");
    }
    std::cout<<"{\"status\":\"passed\",\"checks\":"<<checks
             <<",\"directed_scenarios\":14,\"sample_single_bit_positions\":72,\"epoch_wrap_cycles\":262160}\n";
}

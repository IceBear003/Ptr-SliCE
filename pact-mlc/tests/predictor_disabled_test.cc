#include "../core/manager.hh"
#include <iostream>
#include <map>
#include <random>
using namespace pact;
static std::vector<uint8_t> state(const Manager &m){
    StateWriter w(3);m.predictor.writeState(w);return w.finish();
}
int main(){
    uint64_t checks=0;auto check=[&](bool x,const char *message){++checks;if(!x)throw std::runtime_error(message);};
    for(unsigned variant=0;variant<2;variant++){
        Config cfg;cfg.banks=1;cfg.sets=1;cfg.ways=4;cfg.extra=1;
        cfg.hybrid=variant==1;cfg.predictor=variant==0;
        Manager m(cfg);auto blank=state(m);std::map<uint64_t,Line> latest;std::mt19937_64 rng{20261014};
        for(unsigned n=0;n<500;n++){
            uint64_t a=64*(rng()%8);Line x{};
            if(n%3==1)x.fill(uint8_t(n));else if(n%3==2)for(auto &b:x)b=uint8_t(rng());
            auto p=m.writePlan(a,x,2048*n,true);
            for(auto &v:p.victims)check(v.dirty&&v.data==latest.at(v.address),"disabled predictor victim image / responsibility");
            m.run(p);latest[a]=x;check(m.load(a)==x,"disabled predictor logical data");
            if(variant==0)check(p.mode==P&&!p.main.delta,"Pair-only enabled split / Delta");
            // Includes counters, actual words, samples, retire timestamp,
            // queues and phases: even untimed auxiliary state must stay blank.
            check(state(m)==blank,"disabled predictor still queried / trained / sampled / retired");
            check(m.stats.wh+m.stats.ws>0,"disabled predictor bypassed physical programming");
        }
        check(m.stats.evictions>0,"disabled predictor did not exercise eviction");
    }
    std::cout<<"{\"status\":\"passed\",\"configurations\":2,\"operations\":1000,\"checks\":"<<checks<<"}\n";
}

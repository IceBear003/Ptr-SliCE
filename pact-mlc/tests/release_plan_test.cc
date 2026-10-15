#include "../core/manager.hh"
#include <iostream>
#include <random>
using namespace pact;
static unsigned checks=0;
static void check(bool ok,const char *why){++checks;if(!ok)throw std::runtime_error(why);}
template<class F>static void rejects(F f){bool bad=false;try{f();}catch(const std::runtime_error&){bad=true;}check(bad,"unsafe release accepted");}
static bool same(const Domain &a,const Domain &b){return a.bytes==b.bytes&&a.ecc==b.ecc&&a.valid==b.valid;}
int main(){
    Config cfg;cfg.banks=cfg.sets=1;cfg.ways=2;cfg.extra=1;cfg.predictor=false;
    Line zero{},small{},raw{},delta{};small.fill(5);
    for(unsigned i=0;i<64;i++)raw[i]=uint8_t(37*i+i*i+19);
    for(unsigned i=0;i<24;i++)delta[i]=uint8_t(31*i+11);
    for(unsigned scenario=0;scenario<6;scenario++){
        Manager m(cfg);
        bool shared=scenario>=4;
        auto installed=m.writePlan(0,scenario==0?raw:zero,0,true,scenario==2);
        m.run(installed);
        if(scenario==3){m.run(m.writePlan(0,delta,1));check(m.tile(0,0,0).main.delta,"delta fixture");}
        if(shared)m.run(m.writePlan(64,small,2,true,true,true));
        uint64_t address=scenario==5?64:0;
        auto original=m.saveState();auto tile=m.tile(0,0,0);
        rejects([&]{m.releasePlan(address,3,false);});
        rejects([&]{m.releasePlan(1,3,true);});
        rejects([&]{m.releasePlan(uint64_t(1)<<48,3,true);});
        check(m.saveState()==original,"rejected release mutated saved state");
        auto release=m.releasePlan(address,3,true);
        check(release&&release->release&&release->steps.size()==1&&release->steps[0].op==Op::Commit,
            "release must be metadata-only");
        check(release->steps[0].start==2&&release->steps[0].duration==2&&release->cycles==4,"release timing");
        check(!release->advanceCursor&&!release->advancePhase&&!release->newOwner&&!release->deltaAttempt,
            "release advanced install policy");
        check(m.saveState()==original,"release planning read/scrubbed/changed state");
        m.reserve(*release);rejects([&]{m.releasePlan(address,4,true);});
        check(bool(m.releasePlan(address,4,true,release->tile)),"owned reservation was not reusable");
        m.unlockTile(0,0,release->tile);check(m.saveState()==original,"cancelled release changed state");
        auto writes=m.stats.wh+m.stats.ws,reads=m.stats.rh+m.stats.rs,evictions=m.stats.evictions;
        m.run(*release);
        check(!m.lookup(address)&&!m.releasePlan(address,5,true),"released tag remained /miss was not idempotent");
        const auto &after=m.tile(0,0,0);
        check(same(after.hard,tile.hard)&&same(after.soft,tile.soft),"release programmed or repaired an array domain");
        check(m.stats.wh+m.stats.ws==writes&&m.stats.rh+m.stats.rs==reads,"release performed physical data work");
        check(m.stats.evictions==evictions+1,"release eviction count");
        if(shared){
            uint64_t survivor=address==0?64:0;
            check(m.load(survivor)==(survivor==0?zero:small),"release damaged the independent survivor");
            check(after.mode==(address==0?S:H)&&!after.side.valid,"HS release routing not normalized");
        }else check(after.mode==E&&!after.main.valid&&!after.side.valid,"single owner release did not empty tile");
    }
    // Full-tag randomized remove/reinsert, including dirty records. The oracle
    // models only externally transferred bytes; no implicit WB is requested.
    Manager m(cfg);std::mt19937 rng(20261014);
    for(unsigned n=0;n<1000;n++){
        Line value{};for(auto &b:value)b=uint8_t(rng());
        m.run(m.writePlan(0,value,10*n,true));
        auto p=m.releasePlan(0,10*n+1,true);check(bool(p),"random release miss");
        m.run(*p);check(!m.lookup(0)&&m.tile(0,0,0).mode==E,"random dirty tag remained");
    }
    std::cout<<"{\"status\":\"passed\",\"checks\":"<<checks
        <<",\"scope\":\"metadata release contract /HS survivor; external authority is caller responsibility\"}\n";
}

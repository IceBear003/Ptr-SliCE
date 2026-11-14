#include "../core/manager.hh"
#include <cstdlib>
#include <iostream>
#include <utility>
using namespace pact;
static unsigned checks=0;
static void check(bool value,const char *message){
    ++checks;if(!value){std::cerr<<message<<'\n';std::exit(1);}
}
// Read the actual portable policy words, not a mirror of the intended values.
static std::pair<unsigned,unsigned> policy(const Manager &manager){
    auto state=manager.saveState();StateReader reader(state,1);
    for(unsigned i=0;i<9;i++)reader.u64(); // Includes externalBankBits.
    for(unsigned i=0;i<3;i++)reader.boolean();
    const auto &cfg=manager.config();
    for(unsigned i=0;i<cfg.banks*cfg.sets*cfg.ways*104;i++)reader.byte();
    auto cursor=reader.integer();auto phase=reader.integer();return {cursor,phase};
}
static Plan prepare(Manager &manager,uint64_t address,const Line &value,uint64_t cycle,
                    std::optional<bool> hot={}){
    auto encoded=encode(value);
    return manager.writePlan(address,value,cycle,false,hot,false,{}, {},nullptr,
                             false,&encoded,true,false);
}
int main(){
    Config cfg;cfg.banks=cfg.sets=1;cfg.ways=4;cfg.extra=1;
    cfg.predictor=false;cfg.delta=false;Line zero{};
    {
        Manager manager(cfg);auto original=manager.saveState();
        for(unsigned i=0;i<100;i++){
            auto plan=prepare(manager,0,zero,i);
            check(manager.saveState()==original,"uncommitted small allocation changed persistent state");
            check(policy(manager)==std::make_pair(0u,0u),"plan advanced allocation phase");
            manager.reserve(plan);manager.unlockTile(plan.bank,plan.set,plan.tile);
            check(manager.saveState()==original,"cancelled reservation changed persistent state");
        }
        auto plan=prepare(manager,0,zero,200);
        for(const auto &step:plan.steps)if(step.op!=Op::Commit)manager.execute(plan,step);
        check(policy(manager)==std::make_pair(0u,0u),"programming advanced policy before commit");
        manager.execute(plan,plan.steps.back());
        check(policy(manager)==std::make_pair(0u,1u),"commit did not advance phase once");
        check(manager.load(0)==zero,"committed compressed data differs");
        auto hit=prepare(manager,0,zero,201);manager.run(hit);
        check(policy(manager)==std::make_pair(0u,1u),"hit rewrite advanced new-owner phase");
    }
    {
        Manager manager(cfg);auto a=prepare(manager,0,zero,0);manager.reserve(a);
        auto b=prepare(manager,64,zero,1);manager.reserve(b);
        check(a.tile!=b.tile,"two reservations alias a tile");
        manager.run(b);manager.unlockTile(b.bank,b.set,b.tile);
        manager.run(a);manager.unlockTile(a.bank,a.set,a.tile);
        check(policy(manager).second==2,"out-of-order commits lost a phase advance");
        check(manager.load(0)==zero&&manager.load(64)==zero,"out-of-order images differ");
    }
    {
        Manager manager(cfg);Line raw{};
        for(unsigned i=0;i<64;i++)raw[i]=uint8_t(i*i+37*i+19);
        check(encode(raw).length==64,"raw replacement fixture accidentally compressed");
        for(unsigned i=0;i<4;i++)manager.run(prepare(manager,i*64,raw,i));
        auto original=manager.saveState();
        for(unsigned i=0;i<100;i++){
            auto plan=prepare(manager,256,raw,100+i);
            check(plan.tile==0&&plan.victims.size()==1&&plan.victims[0].address==0,
                  "rejected replacement changed the next candidate");
            check(manager.saveState()==original,"replacement planning advanced cursor / read data");
            manager.reserve(plan);manager.unlockTile(plan.bank,plan.set,plan.tile);
            check(manager.saveState()==original,"rejected replacement left a reservation side effect");
        }
        auto plan=prepare(manager,256,raw,300);manager.run(plan);
        check(policy(manager)==std::make_pair(1u,0u),"replacement cursor not committed once");
        check(manager.load(256)==raw&&!manager.lookup(0),"committed replacement mapping differs");
        check(prepare(manager,320,raw,301).tile==1,"next replacement ignored committed cursor");
    }
    std::cout<<"{\"status\":\"passed\",\"checks\":"<<checks
             <<",\"scope\":\"commit-only allocator cursor /phase, not a coherent LLC\"}\n";
}

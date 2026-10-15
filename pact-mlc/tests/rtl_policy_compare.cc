#include "Vpact_manager.h"
#include "Vpact_manager___024root.h"
#include "verilated.h"
#include "../core/manager.hh"
#include <iostream>
#include <random>
#include <algorithm>
using namespace pact;
struct PolicyFixture {
    Vpact_manager d;Manager reference;std::mt19937_64 rng{20261014};
    uint64_t checks=0,cycles=0,commands=0,shares=0,probations=0;
    unsigned commandTicks=0;bool candidatePending=false;
    Prediction candidatePrediction{};std::vector<std::pair<uint64_t,Prediction>> candidates;
    std::vector<unsigned> writes;std::vector<uint64_t> victims;
    static Config configuration(){Config c;c.banks=1;c.sets=2;c.ways=16;c.extra=4;c.delta=false;return c;}
    PolicyFixture():reference(configuration()){
        d.reset=1;d.req_valid=0;d.req_update=0;d.cmd_done=0;d.cmd_error=0;d.cmd_corrected=0;
        d.victim_error=0;d.delta_result_valid=0;d.delta_result_fit=0;d.req_delta_enable=0;
        for(unsigned n=0;n<3;n++)tick();d.reset=0;settle();
    }
    void check(bool x,const char *s){++checks;if(!x)throw std::runtime_error(std::string(s)+" cycle "+std::to_string(cycles));}
    void settle(){d.clk=0;d.eval();}
    void tick(){
        d.cmd_ready=rng()%4!=0;d.victim_ready=rng()%4!=0;d.resp_ready=0;
        d.cmd_done=commandTicks==1;if(commandTicks)--commandTicks;
        d.candidate_ready=!candidatePending;d.candidate_result_valid=candidatePending;
        d.candidate_known=candidatePrediction.support>=2;d.candidate_write_risk=candidatePrediction.write;
        d.candidate_hazard_risk=candidatePrediction.hazard;d.candidate_support=candidatePrediction.support;
        settle();bool issue=d.candidate_valid&&d.candidate_ready;
        bool result=d.candidate_result_valid&&d.candidate_result_ready;
        if(issue){
            auto found=std::find_if(candidates.begin(),candidates.end(),[&](const auto&p){return p.first==d.candidate_addr;});
            check(found!=candidates.end(),"unexpected fifth / stale H candidate");candidatePrediction=found->second;
        }
        if(d.cmd_valid&&d.cmd_ready){check(!commandTicks,"overlapping policy commands");
            commandTicks=d.cmd_op==0?4:d.cmd_op==2?20:8;++commands;if(d.cmd_op>=2)writes.push_back(d.cmd_op);}
        if(d.victim_valid&&d.victim_ready)victims.push_back(d.victim_addr);
        d.clk=1;d.eval();++cycles;if(issue)candidatePending=true;if(result)candidatePending=false;
    }
    template<class P>void wait(P condition){unsigned n=0;while(!condition()){tick();check(++n<3000,"policy handshake timeout");}}
    template<class Word>static uint64_t decode(const Word &raw){uint64_t corrections=0;
        return eccDecode(uint64_t(raw[0])|(uint64_t(raw[1])<<32),uint8_t(raw[2]),corrections);}
    void compare(){
        auto *r=d.rootp;
        for(unsigned set=0;set<2;set++){
            unsigned prob=0;
            for(unsigned tile=0;tile<16;tile++){
                auto value=decode(r->pact_manager__DOT__main_words[set*16+tile]);auto &t=reference.tile(0,set,tile);
                check(((value>>42)&7)==t.mode,"primary ownership mode differs");
                if(t.main.valid){
                    check((((value&((uint64_t(1)<<41)-1))<<7)|(uint64_t(set)<<6))==t.main.address,"primary address differs");
                    check(((value>>41)&1)==t.main.dirty&&((value>>47)&15)==t.main.codec&&
                        ((value>>51)&3)==t.main.writes&&bool((value>>53)&1)==t.probation,"primary attributes / probation differ");
                }
                if(t.probation)++prob;
                bool seen=false;
                for(unsigned side=0;side<4;side++){
                    auto sv=decode(r->pact_manager__DOT__side_words[set*4+side]);
                    if(((sv>>42)&1)&&((sv>>43)&15)==tile){
                        check(t.side.valid&&!seen,"orphan / duplicate side record");seen=true;
                        check((((sv&((uint64_t(1)<<41)-1))<<7)|(uint64_t(set)<<6))==t.side.address,"side address differs");
                        check(((sv>>41)&1)==t.side.dirty&&((sv>>47)&15)==t.side.codec&&((sv>>51)&3)==t.side.writes,"side attributes differ");
                    }
                }
                check(seen==t.side.valid,"side missing from actual directory");
            }
            check(prob<=2,"probation quota exceeded");
        }
        // Compare only hardware-relevant modulo state, not host sizeof/u32.
        auto blob=reference.saveState();StateReader reader(blob,1);
        for(unsigned n=0;n<8;n++)reader.u64();for(unsigned n=0;n<3;n++)reader.boolean();
        for(unsigned n=0;n<32*104;n++)reader.byte();
        uint64_t cursor[2];for(auto &v:cursor)v=reader.u64();
        for(unsigned set=0;set<2;set++){
            auto phase=reader.u64(),value=decode(r->pact_manager__DOT__set_words[set]);
            check((value&15)==cursor[set]%16&&((value>>4)&3)==phase%4,"protected cursor / allocation phase differs");
        }
    }
    void release(){d.resp_ready=1;settle();d.clk=1;d.eval();++cycles;d.resp_ready=0;wait([&]{return bool(d.req_ready);});}
    void write(uint64_t a,const Line &x,bool update,Prediction own,bool acceptCandidates){
        candidates.clear();unsigned set=reference.set(a);
        for(unsigned tile=0;tile<16&&candidates.size()<4;tile++){
            auto &t=reference.tile(0,set,tile);if(t.mode==H)candidates.push_back({t.main.address,
                acceptCandidates?Prediction{0,0,3,3}:Prediction{}});
        }
        auto plan=reference.writePlan(a,x,cycles,update,{},false,{},own,&candidates,true);
        auto encoded=encode(x);writes.clear();victims.clear();d.req_addr=a;d.req_write=1;d.req_update=update;
        d.req_dirty=update;d.req_compressed=encoded.length<=32;d.req_codec=encoded.format;
        d.req_hot=own.write>=5;d.req_stable=own.write<=1&&own.hazard<=1&&own.support>=2;
        d.req_valid=1;settle();wait([&]{return bool(d.req_ready);});tick();d.req_valid=0;
        wait([&]{return bool(d.resp_valid);});
        check(!d.resp_error&&d.resp_mode==plan.mode&&d.resp_tile==plan.tile,"placement differs from native policy");
        std::vector<unsigned> expected;
        for(auto &s:plan.steps)if(s.op==Op::WriteH)expected.push_back(2);else if(s.op==Op::WriteS)expected.push_back(3);
        check(writes==expected,"policy program sequence differs");
        std::vector<uint64_t> expectedVictims;for(auto &v:plan.victims)expectedVictims.push_back(v.address);
        std::sort(victims.begin(),victims.end());std::sort(expectedVictims.begin(),expectedVictims.end());
        check(victims==expectedVictims,"policy victim identity differs");
        reference.run(plan);if(plan.probation)++probations;if(plan.mode==HS&&!expectedVictims.size())++shares;
        compare();release();
    }
    void read(uint64_t a,bool error,bool corrected){
        d.req_addr=a;d.req_write=0;d.req_update=0;d.req_compressed=1;d.req_codec=0;d.req_valid=1;
        settle();wait([&]{return bool(d.req_ready);});auto before=commands;tick();d.req_valid=0;
        wait([&]{return bool(d.resp_valid);});check(bool(d.resp_error)==error&&bool(d.resp_corrected)==corrected,"set-control ECC response");
        if(error)check(commands==before,"uncorrectable set control issued physical command");
        else compare();release();
    }
};
int main(int argc,char **argv){
    Verilated::commandArgs(argc,argv);PolicyFixture f;Line zero{};
    // Twelve new cold compressed owners in ONE set: 1/4 opportunities, but
    // only two probations. Sharing releases a probation before the next probe.
    for(unsigned n=0;n<12;n++)f.write(128*n,zero,true,{},false);
    f.write(128*12,zero,true,{7,4,3,3},true);f.write(128*13,zero,true,{},false);
    for(unsigned n=0;n<1200;n++){
        uint64_t a=64*(f.rng()%48);Line x{};
        if(n%5==0)for(auto &b:x)b=uint8_t(f.rng());else x.fill(uint8_t(n));
        Prediction own=n%7==0?Prediction{0,0,3,3}:n%3==0?Prediction{7,4,3,3}:Prediction{};
        f.write(a,x,n%6!=0,own,n%4==0);
    }
    unsigned singles=0,doubles=0;
    for(unsigned bit=0;bit<72;bit++){
        auto &raw=f.d.rootp->pact_manager__DOT__set_words[0];raw[bit/32]^=uint32_t(1u<<(bit%32));
        f.read(0,false,true);++singles;
    }
    for(unsigned a=0;a<72;a++)for(unsigned b=a+1;b<72;b++){
        auto &raw=f.d.rootp->pact_manager__DOT__set_words[0];
        raw[a/32]^=uint32_t(1u<<(a%32));raw[b/32]^=uint32_t(1u<<(b%32));
        f.read(0,true,false);
        raw[a/32]^=uint32_t(1u<<(a%32));raw[b/32]^=uint32_t(1u<<(b%32));++doubles;
    }
    f.compare();f.check(f.probations>2&&f.shares>0,"missing cold / shared policy coverage");
    std::cout<<"{\"status\":\"passed\",\"transactions\":1214,\"checks\":"<<f.checks<<",\"cycles\":"<<f.cycles
        <<",\"probation_plans\":"<<f.probations<<",\"shared_plans\":"<<f.shares
        <<",\"set_control_singles\":"<<singles<<",\"set_control_double_pairs\":"<<doubles<<"}\n";
}

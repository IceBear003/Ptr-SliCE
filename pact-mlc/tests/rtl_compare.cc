#include "Vpact_manager.h"
#include "verilated.h"
#include "../core/manager.hh"
#include <random>
#include <iostream>
#include <vector>
#include <algorithm>
using namespace pact;
int main(int argc,char **argv) {
    Verilated::commandArgs(argc,argv);Vpact_manager dut;
    std::mt19937_64 random(20261013);
    unsigned checks=0,ticks=0,pending=0,patchPending=0,requestsAccepted=0;
    bool patchValid=false;
    std::vector<unsigned> commands;
    std::vector<uint64_t> victims;
    auto tick=[&]() {
        dut.clk=0;dut.eval();
        dut.cmd_ready=(random()%4)!=0;dut.victim_ready=(random()%4)!=0;
        dut.resp_ready=(random()%4)!=0;dut.cmd_done=pending==1;
        if(dut.delta_result_ready&&!patchValid&&!patchPending)patchPending=6;
        if(patchPending&&!--patchPending)patchValid=true;
        dut.delta_result_valid=patchValid;
        bool patchAccepted=dut.delta_result_valid&&dut.delta_result_ready;
        if(dut.delta_result_ready&&dut.cmd_valid){std::cerr<<"program before delta result\n";std::exit(1);}
        if(pending)--pending;dut.eval();
        if(dut.cmd_valid&&dut.cmd_ready){
            if(pending){std::cerr<<"overlapping command\n";std::exit(1);}
            commands.push_back(dut.cmd_op);
            pending=dut.cmd_op==0?4:dut.cmd_op==2?20:8;
        }
        if(dut.victim_valid&&dut.victim_ready)victims.push_back(dut.victim_addr);
        if(dut.req_valid&&dut.req_ready)++requestsAccepted;
        dut.clk=1;dut.eval();++ticks;
        if(patchAccepted)patchValid=false;
    };
    dut.reset=1;for(unsigned i=0;i<3;i++)tick();dut.reset=0;
    dut.candidate_ready=0;dut.candidate_result_valid=0;dut.candidate_known=0;
    dut.candidate_write_risk=3;dut.candidate_hazard_risk=4;dut.candidate_support=0;
    dut.cmd_error=0;dut.cmd_corrected=0;dut.victim_error=0;
    Config cfg;cfg.banks=1;cfg.sets=2;cfg.ways=4;cfg.extra=1;
    Manager reference(cfg);
    for(unsigned n=0;n<10000;n++) {
        uint64_t address=(random()%16)*64;Line x{};
        if(n%3==0)for(auto &b:x)b=random();
        else if(n%7==0 && reference.lookup(address)) {
            x=reference.load(address);x[random()%64]^=uint8_t(random()|1);
        }else for(unsigned i=0;i<8;i++)put(x.data()+i*8,1000+n,8);
        bool hot=(random()%2)==0;
        bool hit=bool(reference.lookup(address));
        auto plan=reference.writePlan(address,x,n*100,true,hot,true);
        commands.clear();victims.clear();
        dut.req_addr=address;dut.req_write=1;dut.req_compressed=encode(x).length<=32;
        dut.req_dirty=1;
        dut.req_update=1;
        dut.req_hot=hot;dut.req_stable=1;dut.req_delta_enable=1;
        dut.req_codec=encode(x).format;
        dut.delta_result_fit=plan.main.delta;dut.req_valid=1;
        // Settle new reset/request inputs before inspecting the combinational
        // ready signal. Otherwise a reset-gated ready may replay the first req.
        dut.clk=0;dut.eval();unsigned acceptedBefore=requestsAccepted;
        while(!dut.req_ready)tick();tick();dut.req_valid=0;
        unsigned timeout=0;
        while(!dut.resp_valid) {tick();if(++timeout>1000){std::cerr<<"timeout\n";return 1;}}
        if(dut.resp_hit!=hit||dut.resp_mode!=plan.mode||dut.resp_tile!=plan.tile||
           dut.resp_delta!=plan.main.delta) {
            std::cerr<<"metadata mismatch n="<<n<<" addr="<<address<<" got="<<unsigned(dut.resp_mode)
              <<" tile="<<unsigned(dut.resp_tile)<<" expected="<<unsigned(plan.mode)<<" tile="<<plan.tile<<"\n";
            return 1;
        }
        if(requestsAccepted!=acceptedBefore+1){std::cerr<<"request replay / loss "<<n<<"\n";return 1;}
        const auto &owner=plan.side?plan.other:plan.main;
        if(dut.resp_codec!=owner.codec||dut.resp_soft!=(plan.side||plan.mode==S)) {
            std::cerr<<"codec/domain metadata mismatch "<<n<<"\n";return 1;
        }
        std::vector<unsigned> expected;
        for(auto &s:plan.steps) {
            if(s.op==Op::ReadS)expected.push_back(0);
            if(s.op==Op::ReadH)expected.push_back(1);
            if(s.op==Op::WriteH)expected.push_back(2);
            if(s.op==Op::WriteS)expected.push_back(3);
        }
        // Victim data read is owned by the external drain datapath in RTL.
        std::vector<unsigned> actualWrites,expectedWrites;
        for(auto op:commands)if(op>=2)actualWrites.push_back(op);
        for(auto op:expected)if(op>=2)expectedWrites.push_back(op);
        if(actualWrites!=expectedWrites){std::cerr<<"program sequence mismatch "<<n<<"\n";return 1;}
        std::vector<uint64_t> expectedVictims;for(auto &v:plan.victims)expectedVictims.push_back(v.address);
        std::sort(victims.begin(),victims.end());std::sort(expectedVictims.begin(),expectedVictims.end());
        if(victims!=expectedVictims){std::cerr<<"victim mismatch "<<n<<"\n";return 1;}
        checks+=5;reference.run(plan);
        while(!dut.req_ready)tick();
    }
    std::cout<<"{\"status\":\"passed\",\"transactions\":10000,\"checks\":"<<checks
       <<",\"rtl_cycles\":"<<ticks<<"}\n";
}

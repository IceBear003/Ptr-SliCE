#include "Vpact_exit_buffer.h"
#include "Vpact_exit_buffer___024root.h"
#include "verilated.h"
#include "../core/codec.hh"
#include <deque>
#include <iostream>
#include <optional>
#include <random>
#include <stdexcept>
using namespace pact;
#ifndef PACT_EXIT_SLOTS
#define PACT_EXIT_SLOTS 4
#endif
struct Image {uint64_t address;bool dirty;Line data;};
template<class T>void drive(T &s,const Line &x){for(unsigned i=0;i<16;i++)s[i]=word(x.data()+4*i,4);}
template<class T>Line read(const T &s){Line x{};for(unsigned i=0;i<16;i++)put(x.data()+4*i,s[i],4);return x;}
struct Fixture {
    Vpact_exit_buffer d;std::deque<Image> queue;std::mt19937_64 rng{20261014};
    unsigned reserved=0;uint64_t checks=0,cycles=0,grants=0,denials=0,pushes=0,pops=0,releases=0;
    void check(bool ok,const char *s){++checks;if(!ok)throw std::runtime_error(std::string(s)+" cycle "+std::to_string(cycles));}
    void settle(){d.clk=0;d.eval();}
    Line noise(){Line x{};for(auto &b:x)b=rng();return x;}
    Fixture(){d.reset=1;d.in_valid=0;d.out_ready=0;d.external_halt=0;d.lookup_addr=0;
        d.reserve_valid=0;d.reserve_need=0;d.release_valid=0;d.in_addr=0;d.in_dirty=0;
        for(unsigned i=0;i<3;i++){settle();d.clk=1;d.eval();}d.reset=0;settle();}
    void tick(bool request=false,unsigned need=0,bool offer=false,bool ready=false,bool release=false){
        Image input{uint64_t(rng()%8)*64,bool(rng()%3),noise()};
        d.reserve_valid=request;d.reserve_need=need;d.in_valid=offer;d.in_addr=input.address;
        d.in_dirty=input.dirty;drive(d.in_data,input.data);d.out_ready=ready;d.release_valid=release;
        d.lookup_addr=uint64_t(rng()%8)*64;settle();
        check(!d.fatal_error,"unexpected reservation fault");
        bool take=ready&&!queue.empty();unsigned free=PACT_EXIT_SLOTS-queue.size()-reserved+take;
        check(d.free_credits==free,"free includes occupied AND reserved entries / same-edge pop");
        check(bool(d.reserve_ready)==(reserved==0&&need<=free),"all-or-none reservation readiness");
        check(bool(d.in_ready)==(reserved!=0&&(queue.size()<PACT_EXIT_SLOTS||take)),"unreserved victim accepted / reserved victim blocked");
        check(bool(d.out_valid)==!queue.empty(),"FIFO output validity");
        if(!queue.empty()){
            auto &x=queue.front();check(d.out_addr==x.address&&bool(d.out_dirty)==x.dirty,"FIFO metadata");
            check(read(d.out_data)==(x.dirty?x.data:Line{}),"FIFO exact payload under reservation");
        }
        bool put=offer&&d.in_ready,grant=request&&d.reserve_ready;
        std::optional<Image> newest;for(auto &x:queue)if(x.dirty&&x.address==d.lookup_addr)newest=x;
        if(put&&input.dirty&&input.address==d.lookup_addr)newest=input;
        check(bool(d.lookup_hit)==bool(newest)&&read(d.lookup_data)==(newest?newest->data:Line{}),"newest pending version");
        if(take){queue.pop_front();++pops;}if(put){queue.push_back(input);--reserved;++pushes;}
        if(release){reserved=0;++releases;}if(grant){reserved=need;++grants;}else if(request)++denials;
        check(queue.size()+reserved<=PACT_EXIT_SLOTS,"oracle credit overcommit");
        d.clk=1;d.eval();++cycles;
    }
    void flip(unsigned bit){d.rootp->pact_exit_buffer__DOT__control_word[bit/32]^=uint32_t(1u<<(bit%32));settle();}
    void closed(){d.reserve_valid=1;d.reserve_need=2;d.release_valid=1;d.in_valid=1;d.out_ready=1;
        for(unsigned n=0;n<8;n++){settle();check(d.fatal_error&&!d.reserve_ready&&!d.in_ready&&!d.out_valid&&d.free_credits==0,
            "fatal credit released or accepted work");d.clk=1;d.eval();}}
};
int main(int argc,char **argv){
    Verilated::commandArgs(argc,argv);Fixture f;
    // A producer cannot sneak in before its complete victim list is reserved.
    f.tick(false,0,true);f.check(f.queue.empty(),"unreserved put mutated queue");
    f.tick(true,2);f.tick(false,0,true);f.check(f.reserved==1,"first of two victims lost remaining credit");
    f.tick(true,1);f.check(f.reserved==1,"another reservation stole active ownership");
    f.tick(false,0,true);f.check(f.reserved==0&&f.queue.size()==2,"two-victim commit");
    while(f.queue.size()<PACT_EXIT_SLOTS){f.tick(true,1);f.tick(false,0,true);}
    f.tick(true,2);f.check(f.denials>=2,"full queue accepted complete two-victim list");
    f.tick(false,0,false,true); // One free entry is insufficient for a pair.
    auto denied=f.denials;f.tick(true,2);f.check(f.denials==denied+1,"partial credit grant");
    f.tick(true,2,false,true);f.check(f.reserved==2,"same-edge pop not usable for all-or-none grant");
    f.tick(false,0,true);f.tick(false,0,false,false,true);
    f.check(f.reserved==0,"unused grant not released on engine completion");
    for(unsigned n=0;n<12000;n++)f.tick(f.rng()%3==0,1+f.rng()%2,f.rng()%2,f.rng()%3==0,f.rng()%17==0);
    f.tick(false,0,false,false,true);while(!f.queue.empty())f.tick(false,0,false,true);
    f.check(f.grants>100&&f.denials>100&&f.pushes==f.pops,"random reservation coverage / drain");
    uint64_t faultChecks=0,singles=0,doubles=0;
    {
        Fixture e;e.tick(true,2);
        for(unsigned b=0;b<72;b++){
            e.flip(b);e.check(e.d.corrected&&!e.d.fatal_error,"reserved scheduling single bit not corrected");
            e.tick();e.settle();e.check(!e.d.corrected&&e.reserved==2,"reservation scrub changed ownership");++singles;
        }
        for(unsigned a=0;a<72;a++)for(unsigned b=a+1;b<72;b++){
            e.flip(a);e.flip(b);e.check(e.d.fatal_error&&!e.d.reserve_ready&&!e.d.in_ready&&e.d.free_credits==0,
                "two-bit reserved control error not fail-closed");e.flip(a);e.flip(b);++doubles;
        }
        faultChecks+=e.checks;
    }
    {
        Fixture e;e.tick(true,2);e.flip(0);e.flip(1);e.closed();e.flip(0);e.flip(1);e.closed();faultChecks+=e.checks;
    }
    {
        Fixture e;unsigned indexBits=0,countBits=0;
        while((1u<<indexBits)<PACT_EXIT_SLOTS)++indexBits;
        while((1u<<countBits)<PACT_EXIT_SLOTS+1)++countBits;
        // Valid ECC but count + reserved > capacity must also seal the bank.
        uint64_t value=uint64_t(PACT_EXIT_SLOTS)<<(2*indexBits);
        value|=uint64_t(1)<<(2*indexBits+countBits);
        auto &raw=e.d.rootp->pact_exit_buffer__DOT__control_word;
        raw[0]=value;raw[1]=value>>32;raw[2]=eccEncode(value);e.settle();e.closed();faultChecks+=e.checks;
    }
    std::cout<<"{\"status\":\"passed\",\"slots\":"<<PACT_EXIT_SLOTS<<",\"checks\":"<<f.checks
        <<",\"cycles\":"<<f.cycles<<",\"grants\":"<<f.grants<<",\"denials\":"<<f.denials
        <<",\"pushes\":"<<f.pushes<<",\"pops\":"<<f.pops<<",\"single_faults\":"<<singles
        <<",\"double_pairs\":"<<doubles<<",\"fault_checks\":"<<faultChecks<<"}\n";
}

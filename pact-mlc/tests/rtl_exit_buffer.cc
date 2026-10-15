#include "Vpact_exit_buffer.h"
#include "Vpact_exit_buffer___024root.h"
#include "verilated.h"
#include "../core/codec.hh"
#include <deque>
#include <optional>
#include <random>
#include <iostream>
#include <stdexcept>
using namespace pact;
#ifndef PACT_EXIT_SLOTS
#define PACT_EXIT_SLOTS 4
#endif
struct ExitImage {uint64_t address;bool dirty;Line data;};
template<class T>static void drive(T &signal,const Line &x){for(unsigned i=0;i<16;i++)signal[i]=word(x.data()+4*i,4);}
template<class T>static Line read(const T &signal){Line x{};for(unsigned i=0;i<16;i++)put(x.data()+4*i,signal[i],4);return x;}
struct ExitFixture {
    Vpact_exit_buffer d;std::mt19937_64 rng{20261014};std::deque<ExitImage> queue;
    uint64_t checks=0,cycles=0,pushes=0,pops=0,forwards=0,simultaneous=0,blocked=0;
    void check(bool value,const char *message){++checks;if(!value)throw std::runtime_error(std::string(message)+" cycle "+std::to_string(cycles));}
    void settle(){d.clk=0;d.eval();}
    Line noise(){Line x{};for(auto &b:x)b=rng();return x;}
    ExitFixture(){d.reset=1;d.in_valid=0;d.out_ready=0;d.external_halt=0;d.lookup_addr=0;d.in_addr=0;d.in_dirty=0;
        d.reserve_valid=0;d.reserve_need=0;d.release_valid=0;
        for(unsigned i=0;i<3;i++){settle();d.clk=1;d.eval();}d.reset=0;settle();}
    void tick(bool offer=false,const ExitImage &input={},bool ready=false){
        d.in_valid=offer;d.in_addr=input.address;d.in_dirty=input.dirty;drive(d.in_data,input.data);d.out_ready=ready;settle();
        check(!d.fatal_error,"unexpected exit fatal");
        check(bool(d.out_valid)==!queue.empty(),"exit output validity");
        bool take=ready&&!queue.empty();check(bool(d.in_ready)==(queue.size()<PACT_EXIT_SLOTS||take),"finite exit credit / simultaneous pop");
        bool push=offer&&d.in_ready;std::optional<ExitImage> newest;
        for(auto &p:queue)if(p.dirty&&p.address==d.lookup_addr)newest=p;
        if(push&&input.dirty&&input.address==d.lookup_addr)newest=input;
        check(bool(d.lookup_hit)==bool(newest),"exit newest lookup validity");
        check(read(d.lookup_data)==(newest?newest->data:Line{}),"exit newest lookup bytes");
        if(newest)++forwards;
        if(!queue.empty()){
            auto &p=queue.front();check(d.out_addr==p.address&&bool(d.out_dirty)==p.dirty,"exit FIFO address / dirty");
            check(read(d.out_data)==(p.dirty?p.data:Line{}),"exit FIFO exact version bytes");
        }
        if(take){queue.pop_front();++pops;}if(push){queue.push_back(input);++pushes;}
        if(take&&push)++simultaneous;if(offer&&!push)++blocked;
        d.clk=1;d.eval();++cycles;
    }
    void fill(){for(unsigned n=0;n<PACT_EXIT_SLOTS;n++)tick(true,{64*n,true,noise()});d.in_valid=0;settle();}
    void flip(unsigned kind,unsigned slot,unsigned bit){
        if(kind==0)d.rootp->pact_exit_buffer__DOT__data_words[slot][bit/32]^=uint32_t(1u<<(bit%32));
        else if(kind==1)d.rootp->pact_exit_buffer__DOT__metadata_words[slot][bit/32]^=uint32_t(1u<<(bit%32));
        else d.rootp->pact_exit_buffer__DOT__control_word[bit/32]^=uint32_t(1u<<(bit%32));
        settle();
    }
    void close(){
        check(d.fatal_error,"exit double error not detected");d.in_valid=1;d.out_ready=1;
        for(unsigned n=0;n<8;n++){
            settle();check(d.fatal_error&&!d.in_ready&&!d.out_valid&&!d.lookup_hit,"exit fatal released responsibility");
            d.clk=1;d.eval();
        }
    }
};
int main(int argc,char **argv){
    Verilated::commandArgs(argc,argv);uint64_t singles=0,doubles=0,fatals=0,faultChecks=0;
    ExitFixture f;f.fill();auto held=f.queue.front();
    for(unsigned n=0;n<64;n++)f.tick(true,{4096,true,f.noise()},false);
    f.check(f.queue.front().data==held.data&&f.blocked==64,"held full FIFO or bounded credit changed");
    // Simultaneous full pop / push wraps tail onto the old head, but output
    // must remain the OLD registered packet until its acceptance edge.
    f.d.lookup_addr=4096;f.tick(true,{4096,true,f.noise()},true);
    for(unsigned n=0;n<12000;n++){
        auto a=64*(f.rng()%8);bool dirty=f.rng()%5!=0;
        f.d.lookup_addr=64*(f.rng()%8);f.tick(f.rng()%3!=0,{a,dirty,f.noise()},f.rng()%3!=0);
    }
    while(!f.queue.empty())f.tick(false,{},true);
    f.check(f.pushes==f.pops&&f.simultaneous>100&&f.forwards>100,"exit random traffic / lookup coverage");
    // Every physical single-bit position, including ECC, metadata and all
    // scheduling bits. Actual consumer bytes stay equal to the independent
    // deque; a clock scrubs the word, rather than toggling the fault back.
    {
        ExitFixture e;e.fill();
        for(unsigned slot=0;slot<PACT_EXIT_SLOTS;slot++)for(unsigned kind=0;kind<2;kind++)
            for(unsigned bit=0;bit<(kind==0?576:72);bit++){
                e.d.lookup_addr=64*slot;e.flip(kind,slot,bit);e.check(e.d.corrected&&!e.d.fatal_error,"exit single bit not corrected");
                e.tick();e.settle();e.check(!e.d.corrected,"exit single error not scrubbed");++singles;
            }
        for(unsigned bit=0;bit<72;bit++){
            e.flip(2,0,bit);e.check(e.d.corrected&&!e.d.fatal_error,"exit scheduling single bit");
            e.tick();e.settle();e.check(!e.d.corrected,"exit scheduling not scrubbed");++singles;
        }
        faultChecks+=e.checks;
    }
    // Exhaustive C(72,2) for all eight data beats, metadata, and scheduling.
    // Combinational detection is inspected before returning raw bits; sticky
    // post-edge containment is separately tested below without reset repair.
    {
        ExitFixture e;e.fill();e.d.lookup_addr=0;
        for(unsigned kind=0;kind<3;kind++)for(unsigned beat=0;beat<(kind==0?8:1);beat++)
            for(unsigned a=0;a<72;a++)for(unsigned b=a+1;b<72;b++){
                unsigned x=kind==0?(a<64?beat*64+a:512+beat*8+a-64):a;
                unsigned y=kind==0?(b<64?beat*64+b:512+beat*8+b-64):b;
                e.flip(kind,0,x);e.flip(kind,0,y);
                e.check(e.d.fatal_error&&!e.d.in_ready&&!e.d.out_valid&&!e.d.lookup_hit,"exit undetected two-bit codeword error");
                e.flip(kind,0,x);e.flip(kind,0,y);e.check(!e.d.fatal_error,"exit combinational fault fixture not repaired");++doubles;
            }
        faultChecks+=e.checks;
    }
    for(unsigned kind=0;kind<3;kind++){
        ExitFixture e;e.fill();e.flip(kind,0,0);e.flip(kind,0,1);e.close();
        e.flip(kind,0,0);e.flip(kind,0,1);e.close();++fatals;faultChecks+=e.checks;
    }
    {
        ExitFixture e;e.fill();e.d.external_halt=1;e.settle();
        e.check(!e.d.in_ready&&!e.d.out_valid&&!e.d.lookup_hit,"external halt did not immediately close exit ports");
        e.d.clk=1;e.d.eval();e.close();e.d.external_halt=0;e.close();++fatals;faultChecks+=e.checks;
    }
    {
        ExitFixture e;e.fill();unsigned indexBits=1;
        while((1u<<indexBits)<PACT_EXIT_SLOTS)++indexBits;
        uint64_t invalid=PACT_EXIT_SLOTS==1?1:(uint64_t(PACT_EXIT_SLOTS+1)<<(2*indexBits));
        auto &raw=e.d.rootp->pact_exit_buffer__DOT__control_word;
        raw[0]=uint32_t(invalid);raw[1]=uint32_t(invalid>>32);raw[2]=eccEncode(invalid);
        e.settle();e.close();++fatals;faultChecks+=e.checks;
    }
    std::cout<<"{\"status\":\"passed\",\"slots\":"<<PACT_EXIT_SLOTS<<",\"cycles\":"<<f.cycles
        <<",\"checks\":"<<f.checks<<",\"pushes\":"<<f.pushes<<",\"pops\":"<<f.pops
        <<",\"forwards\":"<<f.forwards<<",\"simultaneous\":"<<f.simultaneous<<",\"blocked\":"<<f.blocked
        <<",\"single_faults\":"<<singles<<",\"double_pairs\":"<<doubles
        <<",\"fatal_scenarios\":"<<fatals<<",\"fault_checks\":"<<faultChecks<<"}\n";
}

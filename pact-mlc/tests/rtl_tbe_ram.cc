#include "Vpact_tbe_probe.h"
#include "Vpact_tbe_probe___024root.h"
#include "verilated.h"
#include "../core/codec.hh"
#include "../core/tbe_ram.hh"
#include <array>
#include <iostream>
#include <random>
#include <stdexcept>
using namespace pact;
#ifndef PACT_TBE_SLOTS
#define PACT_TBE_SLOTS 8
#endif
int main(int argc,char **argv) {
    Verilated::commandArgs(argc,argv);Vpact_tbe_probe d;
    constexpr unsigned slots=PACT_TBE_SLOTS;
    TbeRam cpp(slots);
    unsigned indexBits=1;while((1u<<indexBits)<slots)++indexBits;
    std::array<std::array<Line,slots>,4> truth{};
    std::array<Line,4> held{};
    std::mt19937_64 random(20261014);uint64_t checks=0,single=0,dual=0,cycles=0;
    auto check=[&](bool ok,const char *message){++checks;if(!ok)throw std::runtime_error(message);};
    auto tick=[&]{
        TbeRam::Input input;input.readMask=d.read_enable;input.writeMask=d.write_enable;
        for(unsigned p=0;p<4;p++) {
            input.readIndex[p]=(d.read_index>>(indexBits*p))&((1u<<indexBits)-1);
            input.writeIndex[p]=(d.write_index>>(indexBits*p))&((1u<<indexBits)-1);
            for(unsigned i=0;i<16;i++)put(input.writeData[p].data()+4*i,d.write_data[16*p+i],4);
        }
        const auto &out=cpp.tick(input,d.reset);
        d.clk=0;d.eval();d.clk=1;d.eval();++cycles;
        check(out.valid==d.read_valid,"C++ / RTL response valid edge mismatch");
        for(unsigned p=0;p<4;p++) {
            for(unsigned i=0;i<16;i++)check(word(out.words[p].data.data()+4*i,4)==d.read_word[18*p+i],
                "C++ / RTL raw read pipeline data mismatch");
            for(unsigned i=0;i<8;i++)check(out.words[p].ecc[i]==((d.read_word[18*p+16+i/4]>>(8*(i%4)))&255),
                "C++ / RTL raw ECC bits mismatch");
        }
    };
    auto drive=[&](unsigned plane,const Line &x){for(unsigned i=0;i<16;i++)d.write_data[16*plane+i]=word(x.data()+4*i,4);};
    auto payload=[&](unsigned plane){Line x{};for(unsigned i=0;i<16;i++)put(x.data()+4*i,d.decoded_data[16*plane+i],4);return x;};
    auto wordBit=[](unsigned beat,unsigned bit){return bit<64?beat*64+bit:512+beat*8+bit-64;};
    auto flipStored=[&](unsigned plane,unsigned slot,unsigned bit){
        d.rootp->pact_tbe_probe__DOT__ram__DOT__words[plane*slots+slot][bit/32]^=uint32_t(1u<<(bit%32));
        cpp.inject(plane,slot,bit);
    };
    auto flipPipeline=[&](unsigned plane,unsigned bit){
        unsigned offset=plane*576+bit;
        d.rootp->pact_tbe_probe__DOT__ram__DOT__read_word[offset/32]^=uint32_t(1u<<(offset%32));
        cpp.injectResponse(plane,bit);
        d.clk=0;d.eval();
    };
    d.reset=1;d.read_enable=0;d.write_enable=0;d.read_index=0;d.write_index=0;tick();d.reset=0;
    // All planes are active simultaneously, each with its independent slot.
    for(unsigned n=0;n<4096;n++) {
        d.read_enable=n<slots?0:random()%16;d.write_enable=n<slots?15:random()%16;
        d.read_index=0;d.write_index=0;
        std::array<unsigned,4> ri{},wi{};std::array<Line,4> input{};
        for(unsigned p=0;p<4;p++) {
            ri[p]=random()%slots;wi[p]=n<slots?n:random()%slots;
            if(n%7==0)ri[p]=wi[p]; // Explicit read-before-write collisions.
            d.read_index|=ri[p]<<(indexBits*p);d.write_index|=wi[p]<<(indexBits*p);
            if(d.read_enable&(1u<<p))held[p]=truth[p][ri[p]];
            for(auto &b:input[p])b=random();drive(p,input[p]);
        }
        tick();check(d.read_valid==d.read_enable,"TBE response latency / enable");
        for(unsigned p=0;p<4;p++) {
            check(!(d.decode_error&(1u<<p)),"clean TBE ECC error");
            check(payload(p)==held[p],"independent-plane / old-word / held response mismatch");
            for(unsigned b=0;b<8;b++) {
                uint8_t ecc=(d.read_word[18*p+16+b/4]>>(8*(b%4)))&255;
                check(ecc==eccEncode(word(held[p].data()+8*b,8)),"TBE exact independent ECC bytes");
            }
            if(d.write_enable&(1u<<p))truth[p][wi[p]]=input[p];
        }
    }
    d.write_enable=0;
    // Every stored bit of all 32 protected records is injected and decoded.
    for(unsigned p=0;p<4;p++)for(unsigned slot=0;slot<slots;slot++)for(unsigned beat=0;beat<8;beat++)for(unsigned bit=0;bit<72;bit++) {
        d.read_enable=1u<<p;d.read_index=slot<<(indexBits*p);
        unsigned physical=wordBit(beat,bit);flipStored(p,slot,physical);tick();
        check(!(d.decode_error&(1u<<p))&&((d.decode_corrected>>(4*p))&15)==1,"TBE single stored bit not corrected");
        check(payload(p)==truth[p][slot],"TBE single stored bit damaged data");
        flipStored(p,slot,physical);++single;
    }
    // Exhaustive two-bit pairs for every beat/plane; detected payload is zero.
    for(unsigned p=0;p<4;p++)for(unsigned beat=0;beat<8;beat++)for(unsigned a=0;a<72;a++)for(unsigned b=a+1;b<72;b++) {
        d.read_enable=1u<<p;d.read_index=0;
        unsigned x=wordBit(beat,a),y=wordBit(beat,b);flipStored(p,0,x);flipStored(p,0,y);tick();
        check((d.decode_error&(1u<<p))&&payload(p)==Line{},"TBE double stored bit exposed payload");
        flipStored(p,0,x);flipStored(p,0,y);++dual;
    }
    // Two errors in distinct beats are independently correctable, not a DUE.
    for(unsigned p=0;p<4;p++) {
        d.read_enable=1u<<p;d.read_index=0;flipStored(p,0,0);flipStored(p,0,64);tick();
        check(!(d.decode_error&(1u<<p))&&((d.decode_corrected>>(4*p))&15)==2&&payload(p)==truth[p][0],
            "independent-beat correction count");flipStored(p,0,0);flipStored(p,0,64);
    }
    // Upsets AFTER the SRAM read must not bypass protection in the response FF.
    for(unsigned p=0;p<4;p++)for(unsigned beat=0;beat<8;beat++)for(unsigned bit=0;bit<72;bit++) {
        d.read_enable=1u<<p;d.read_index=0;tick();unsigned physical=wordBit(beat,bit);flipPipeline(p,physical);
        check(!(d.decode_error&(1u<<p))&&((d.decode_corrected>>(4*p))&15)==1&&payload(p)==truth[p][0],
            "TBE encoded response pipeline single-bit bypass");++single;
    }
    for(unsigned p=0;p<4;p++) {
        d.read_enable=1u<<p;d.read_index=0;tick();flipPipeline(p,0);flipPipeline(p,1);
        check((d.decode_error&(1u<<p))&&payload(p)==Line{},"TBE response pipeline double-bit bypass");++dual;
    }
    if(slots==1) {
        // INDEX_BITS=1 still permits the invalid index 1: never cross planes.
        d.read_enable=15;d.write_enable=15;d.read_index=15;d.write_index=15;tick();
        check(d.read_valid==0,"single-slot invalid index accepted");
        d.read_index=0;d.write_enable=0;tick();
        for(unsigned p=0;p<4;p++)check(payload(p)==truth[p][0],"single-slot index crossed plane boundary");
    }
    std::cout<<"{\"status\":\"passed\",\"slots\":"<<slots<<",\"checks\":"<<checks
        <<",\"cycles\":"<<cycles<<",\"single_faults\":"<<single<<",\"double_faults\":"<<dual<<"}\n";
}

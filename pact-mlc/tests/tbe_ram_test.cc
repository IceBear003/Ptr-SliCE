#include "../core/tbe_ram.hh"
#include <iostream>
#include <random>
using namespace pact;
static uint64_t checks=0;
static void check(bool value,const char *message){++checks;if(!value)throw std::runtime_error(message);}
static uint8_t referenceEcc(uint64_t v) {
    unsigned bit=0,overall=0;uint8_t parity=0;
    for(unsigned p=1;p<=71;p++)if(p&(p-1)){if((v>>bit)&1){parity^=p;overall^=1;}++bit;}
    overall^=__builtin_parity(parity);return parity|uint8_t(overall<<7);
}
int main() {
    std::mt19937_64 random(20261014);
    for(unsigned count:{1u,8u,64u}) {
        TbeRam ram(count);check(ram.encodedBytes()==4*count*72,"exact encoded RAM capacity");
        std::vector<Line> truth(4*count);std::array<Line,4> held{};
        for(unsigned cycle=0;cycle<4000;cycle++) {
            TbeRam::Input in;in.readMask=random()%16;in.writeMask=random()%16;
            for(unsigned p=0;p<4;p++) {
                in.readIndex[p]=random()%(count+1);in.writeIndex[p]=random()%(count+1);
                if(cycle%7==0)in.readIndex[p]=in.writeIndex[p];
                for(auto &byte:in.writeData[p])byte=random();
                if((in.readMask&(1u<<p))&&in.readIndex[p]<count)held[p]=truth[p*count+in.readIndex[p]];
            }
            auto out=ram.tick(in);unsigned valid=0;
            for(unsigned p=0;p<4;p++) {
                if((in.readMask&(1u<<p))&&in.readIndex[p]<count)valid|=1u<<p;
                uint64_t corrected=0;check(out.words[p].decode(corrected)==held[p]&&corrected==0,"independent old-word oracle");
                for(unsigned lane=0;lane<8;lane++)check(out.words[p].ecc[lane]==referenceEcc(word(held[p].data()+8*lane,8)),
                    "independent bit-position ECC");
                if((in.writeMask&(1u<<p))&&in.writeIndex[p]<count)truth[p*count+in.writeIndex[p]]=in.writeData[p];
            }
            check(out.valid==valid,"valid / held response for invalid indexes");
        }
        // All stored codeword positions and every double-bit pair per beat.
        for(unsigned p=0;p<4;p++) {
            TbeRam::Input in;in.readMask=1u<<p;
            for(unsigned bit=0;bit<576;bit++) {
                ram.inject(p,0,bit);auto out=ram.tick(in);uint64_t corrected=0;
                check(out.words[p].decode(corrected)==truth[p*count]&&corrected==1,"single stored bit");ram.inject(p,0,bit);
            }
            for(unsigned lane=0;lane<8;lane++)for(unsigned a=0;a<72;a++)for(unsigned b=a+1;b<72;b++) {
                auto physical=[&](unsigned bit){return bit<64?64*lane+bit:512+8*lane+bit-64;};
                ram.inject(p,0,physical(a));ram.inject(p,0,physical(b));auto out=ram.tick(in);
                uint64_t corrected=0;bool rejected=false;
                try{out.words[p].decode(corrected);}catch(const std::runtime_error&){rejected=true;}
                check(rejected,"same-beat double-bit detection");ram.inject(p,0,physical(a));ram.inject(p,0,physical(b));
            }
        }
    }
    for(unsigned count:{0u,3u,65u}){bool rejected=false;try{TbeRam bad(count);}catch(const std::invalid_argument&){rejected=true;}check(rejected,"invalid geometry");}
    std::cout<<"{\"status\":\"passed\",\"checks\":"<<checks<<",\"scope\":\"four-plane edge / ECC / independent oracle\"}\n";
}

#include "manager.hh"
#include "tbe_image.hh"
#include <cassert>
#include <iostream>
using namespace pact;
int main(){
    uint64_t rng=0x275fe041be8c639dULL;auto next=[&](){rng^=rng<<13;rng^=rng>>7;rng^=rng<<17;return rng;};
    uint64_t operations=0,admitted=0,highChecks=0,eccChecks=0;
    for(unsigned n=0;n<500000;n++){
        Line line{};for(unsigned i=0;i<8;i++)put(line.data()+8*i,uint32_t(next()),8);
        if(n%5==1)line.fill(uint8_t(next()));
        if(n%5==2)for(unsigned i=0;i<8;i++)put(line.data()+8*i,0x100000+uint8_t(next()),8);
        if(n%5==3)for(unsigned i=0;i<8;i++)put(line.data()+8*i,next(),8);
        if(n%5==4)for(unsigned i=0;i<8;i++)put(line.data()+8*i,uint32_t(0x80000000u|next()),8);
        const auto legacy=encode(line),enabled=encode(line,true);
        assert(decode(legacy.format,legacy.bytes.data())==line&&decode(enabled.format,enabled.bytes.data())==line);
        assert(enabled.length<=legacy.length&&legacy.format!=5);
        if(enabled.format==5){assert(enabled.length==32);++admitted;}
        else assert(legacy.format==enabled.format&&legacy.length==enabled.length&&legacy.bytes==enabled.bytes);
        ++operations;
    }
    Line pointer{};for(unsigned i=0;i<8;i++)put(pointer.data()+8*i,uint32_t(next()),8);
    assert(encode(pointer,true).format==5&&encode(pointer).format==15);
    for(unsigned lane=0;lane<8;lane++)for(unsigned bit=32;bit<64;bit++){
        auto changed=pointer;changed[lane*8+bit/8]^=uint8_t(1u<<(bit%8));
        auto e=encode(changed,true);assert(e.format!=5&&decode(e.format,e.bytes.data())==changed);++highChecks;
    }
    auto encoded=encode(pointer,true);
    for(unsigned bit=0;bit<288;bit++){
        Domain d;Bytes bytes;std::copy_n(encoded.bytes.begin(),32,bytes.begin());d.write(bytes);
        if(bit<256)d.bytes[bit/8]^=uint8_t(1u<<(bit%8));else d.ecc[(bit-256)/8]^=uint8_t(1u<<(bit%8));
        uint64_t corrected=0;auto physical=d.read(corrected);assert(corrected==1&&decode(5,physical.data())==pointer);++eccChecks;
    }
    Config cfg;cfg.banks=1;cfg.sets=4;cfg.ways=4;cfg.extra=4;cfg.predictor=false;cfg.local=true;cfg.implicit32=true;
    Manager manager(cfg);
    for(unsigned a=0;a<16;a++){
        Line x{};for(unsigned i=0;i<8;i++)put(x.data()+8*i,uint32_t(next()),8);
        auto p=manager.writePlan(uint64_t(a)*256,x,1+a*100,false);manager.run(p);
        assert(manager.load(uint64_t(a)*256)==x);manager.validate();
    }
    auto snapshot=manager.saveState();Manager restored(cfg);restored.restoreState(snapshot);assert(snapshot==restored.saveState());
    Config off=cfg;off.implicit32=false;Manager disabled(off);bool rejected=false;
    try{disabled.restoreState(snapshot);}catch(const std::exception &){rejected=true;}assert(rejected);
    rejected=false;auto offSnapshot=disabled.saveState();try{restored.restoreState(offSnapshot);}catch(const std::exception &){rejected=true;}assert(rejected);
    for(unsigned codec=6;codec<15;codec++){rejected=false;try{decode(codec,pointer.data());}catch(const std::exception &){rejected=true;}assert(rejected);}
    std::cout<<"{\"status\":\"passed\",\"encode_decode_operations\":"<<operations<<",\"new_format_admissions\":"<<admitted
             <<",\"nonzero_high_half_rejections\":"<<highChecks<<",\"single_physical_domain_bit_corrections\":"<<eccChecks
             <<",\"manager_checkpoint_policy_guards\":true,\"SOTA_claim\":false}"<<std::endl;
}

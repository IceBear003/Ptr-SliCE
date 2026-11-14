#include "../core/manager.hh"
#include <iostream>
#include <random>
using namespace pact;
int main(){
    unsigned checks=0;auto check=[&](bool v,const char*m){++checks;if(!v)throw std::runtime_error(m);};
    auto rejects=[&](auto action,const char*message){bool rejected=false;
        try{action();}catch(const std::runtime_error&){rejected=true;}check(rejected,message);};
    Config cfg;cfg.banks=1;cfg.sets=1;cfg.ways=8;cfg.extra=2;
    Manager a(cfg),b(cfg);Line zero{},raw{},repeat{};for(unsigned i=0;i<64;i++)raw[i]=uint8_t(53*i+7);
    for(unsigned i=0;i<8;i++)put(repeat.data()+8*i,0xfedcba9876543210ULL,8);
    auto compressed=[&](unsigned tile,uint64_t address,bool soft,const Line&x){
        auto e=encode(x);Bytes bytes{};std::copy_n(e.bytes.begin(),32,bytes.begin());auto&t=a.tile(0,0,tile);
        (soft?t.soft:t.hard).write(bytes);t.main={true,true,false,address,e.format,2};t.mode=soft?S:H;
    };
    compressed(0,0,false,zero);a.tile(0,0,0).probation=true;
    compressed(1,64,true,repeat);
    auto&t=a.tile(0,0,2);Bytes h{},s{};std::copy_n(raw.begin(),32,h.begin());std::copy_n(raw.begin()+32,32,s.begin());
    t.hard.write(h);t.soft.write(s);t.main={true,true,false,128,15,1};t.mode=P;
    Line sparse{};for(unsigned i=0;i<24;i++)sparse[i]=uint8_t(31*i+11);Bytes delta{};check(patch(zero,sparse,delta),"delta fixture");
    compressed(3,192,false,zero);auto&d=a.tile(0,0,3);d.soft.write(delta);d.mode=P;d.main.delta=true;
    compressed(4,256,false,zero);auto&shared=a.tile(0,0,4);auto e=encode(repeat);Bytes encoded{};std::copy_n(e.bytes.begin(),32,encoded.begin());
    shared.soft.write(encoded);shared.side={true,true,false,320,e.format,3};shared.mode=HS;shared.hheat=3;shared.sheat=2;
    a.validate();auto bytes=a.saveState();b.restoreState(bytes);check(b.saveState()==bytes,"exact state byte roundtrip");
    for(auto address:{0ULL,64ULL,128ULL,192ULL,256ULL,320ULL})check(a.load(address)==b.load(address),"physical reconstruction after restore");
    check(b.load(192)==sparse&&b.load(128)==raw,"RAW and frozen-base content");
    auto unchanged=b.saveState();auto corrupt=bytes;corrupt[60]^=1;
    rejects([&]{b.restoreState(corrupt);},"corruption accepted");
    check(b.saveState()==unchanged,"failed restore mutated destination");
    for(size_t size:{0u,8u,31u,100u}){auto shortState=bytes;shortState.resize(size);
        rejects([&]{b.restoreState(shortState);},"truncation accepted");}
    Config other=cfg;other.ws=9;Manager different(other);
    rejects([&]{different.restoreState(bytes);},"configuration mismatch accepted");
    a.lockTile(0,0,0);rejects([&]{a.saveState();},"locked snapshot accepted");a.unlockTile(0,0,0);
    // Recompute outer integrity after semantic damage: structural rejection
    // must not rely only on a checksum or mutate the live destination.
    // Locate the mode byte using two valid physical snapshots, rather than
    // binding this corruption test to an obsolete serialization offset.
    Manager locate(cfg);auto &probe=locate.tile(0,0,0);Bytes empty{};
    probe.hard.write(empty);probe.soft.write(empty);probe.main={true,false,false,0,0,0};
    probe.mode=H;auto asHard=locate.saveState();probe.mode=S;auto asSoft=locate.saveState();
    size_t modeOffset=0,changed=0;
    for(size_t i=0;i+8<asHard.size();++i)if(asHard[i]!=asSoft[i]){modeOffset=i;++changed;}
    check(changed==1,"valid H/S snapshots must differ in one mode byte");
    auto malformed=bytes;malformed[modeOffset]=9;
    put(malformed.data()+malformed.size()-8,stateHash(malformed.data(),malformed.size()-8),8);
    rejects([&]{b.restoreState(malformed);},"illegal ownership mode accepted");
    check(b.saveState()==unchanged,"semantic failure mutated destination");
    // Preserve damaged PHYSICAL codewords, do not replace them with a hidden
    // logical shadow or silently repair them at serialization boundaries.
    a.tile(0,0,2).hard.bytes[0]^=1;b.restoreState(a.saveState());check(b.saveState()==a.saveState(),"raw ECC codeword not preserved");
    check(a.load(128)==b.load(128)&&b.stats.eccCorrected>0,"post-restore physical ECC correction");
    a.tile(0,0,2).hard.bytes[0]^=2;b.restoreState(a.saveState());
    rejects([&]{b.load(128);},"post-restore double data error hidden");
    // Queued query/training, BOTH bank sweep operations, sample words and
    // absolute completion cycles must survive a clocked port checkpoint.
    Config clockCfg=cfg;clockCfg.banks=2;
    Manager clocked(clockCfg),clone(clockCfg);clocked.predictor.enableClocked();clone.predictor.enableClocked();
    auto&p=clocked.predictor;p.observe(0,0,false,0);check(p.submit(0,0,17),"queue query");p.endCycle(0);
    p.beginCycle(1);p.update(0,0,1);p.endCycle(1);p.injectSampleBit(0,0,0);
    clone.restoreState(clocked.saveState());check(clone.saveState()==clocked.saveState(),"predictor in-flight checkpoint bytes");
    for(unsigned cycle=2;cycle<600;cycle++){
        clocked.predictor.beginCycle(cycle);clone.predictor.beginCycle(cycle);
        auto x=clocked.predictor.take(0,17),y=clone.predictor.take(0,17);
        check(bool(x)==bool(y),"restored predictor completion time");
        if(x)check(x->write==y->write&&x->hazard==y->hazard&&x->fit==y->fit&&x->support==y->support,"restored prediction value");
        if(cycle==32){clocked.predictor.observe(0,64,true,cycle);clone.predictor.observe(0,64,true,cycle);}
        if(cycle==49){clocked.predictor.update(0,64,cycle);clone.predictor.update(0,64,cycle);}
        clocked.predictor.endCycle(cycle);clone.predictor.endCycle(cycle);
        check(clone.saveState()==clocked.saveState(),"restored port/sample state diverged");
    }
    clone.resetMetrics();clocked.resetMetrics();check(clone.predictor.isClocked(),"metrics reset altered policy mode");
    check(clone.saveState()==clocked.saveState(),"metrics reset altered other snapshot state");
    check(stateUnhex(stateHex(bytes))==bytes,"hex transport roundtrip");
    std::cout<<"{\"status\":\"passed\",\"checks\":"<<checks<<",\"snapshot_bytes\":"<<bytes.size()<<",\"clocked_cycles\":598}\n";
}

#include "../core/manager.hh"
#include <iostream>
#include <random>
#include <map>
#include <cstdlib>
using namespace pact;
static uint64_t checks=0;
static void check(bool b,const char *s) {++checks;if(!b){std::cerr<<s<<"\n";std::exit(1);}}
static Line randomLine(std::mt19937_64 &r) {Line x;for(auto &b:x)b=r();return x;}
static uint8_t referenceEcc(uint64_t value) {
    unsigned bit=0;uint8_t parity=0;unsigned overall=0;
    for(unsigned position=1;position<=71;position++)if(position&(position-1)) {
        if((value>>bit)&1){parity^=uint8_t(position);overall^=1;}++bit;
    }
    for(unsigned j=0;j<7;j++)overall^=(parity>>j)&1;
    return parity|uint8_t(overall<<7);
}
int main() {
    std::mt19937_64 r(20261013);
    for(unsigned i=0;i<10000;i++) {
        auto x=randomLine(r);if(i%3==0)for(unsigned j=0;j<8;j++)put(x.data()+j*8,10000+j,8);
        if(i%5==0)x.fill(0);auto e=encode(x);check(decode(e.format,e.bytes.data())==x,"codec");
        auto y=x;unsigned n=i%26;for(unsigned j=0;j<n;j++)y[j]^=1;
        Bytes p;bool ok=patch(x,y,p);check(ok==(n<=24),"patch boundary");
        if(ok)check(unpatch(x,p)==y,"patch roundtrip");
    }
    for(unsigned n=0;n<10000;n++){auto value=r();check(eccEncode(value)==referenceEcc(value),"byte ECC vs bit-position reference");}
    for(unsigned n=0;n<100;n++) {
        uint64_t x=r();auto e=eccEncode(x);uint64_t corrected=0;
        for(unsigned bit=0;bit<72;bit++) {
            uint64_t damaged=x;uint8_t ec=e;
            if(bit<64)damaged^=uint64_t(1)<<bit;else ec^=1<<(bit-64);
            check(eccDecode(damaged,ec,corrected)==x,"single bit correction");
        }
        check(corrected==72,"correction counter");
        for(unsigned a=0;a<72;a++)for(unsigned b=a+1;b<72;b++) {
            uint64_t damaged=x;uint8_t ec=e;
            for(unsigned bit:{a,b})if(bit<64)damaged^=uint64_t(1)<<bit;else ec^=uint8_t(1u<<(bit-64));
            bool threw=false;try{eccDecode(damaged,ec,corrected);}
            catch(const std::runtime_error &){threw=true;}check(threw,"every pair of ECC codeword bits detected");
        }
    }
    Config c;c.banks=2;c.sets=2;c.ways=4;c.extra=2;Manager m(c);Line zero{};
    auto h=m.writePlan(0,zero,0,true,false);check(h.cycles==28,"H latency");m.run(h);
    auto shared=m.writePlan(256,zero,100,true,true,true);check(shared.mode==HS,"share H");
    m.run(shared);check(m.load(0)==zero&&m.load(256)==zero,"shared owners");
    auto z=zero;z[0]=7;
    auto update=m.writePlan(0,z,200,true,false);check(update.victims.size()==1,"strict sibling exit");
    m.run(update);check(!m.lookup(256)&&m.load(0)==z,"strict retains latest");
    // Former H representation is the fixed historical base; make X incompressible sparsely.
    auto x=z;for(unsigned i=0;i<24;i++)x[i]=uint8_t(31*i+11);
    check(encode(x).length==64,"delta test raw");auto dp=m.writePlan(0,x,300);
    check(dp.mode==P&&dp.main.delta&&dp.cycles==30,"delta admission latency");m.run(dp);
    check(m.load(0)==x,"delta reconstructed");
    auto overflow=randomLine(r);auto op=m.writePlan(0,overflow,400);
    check(!op.main.delta&&op.cycles==50,"delta overflow latency");m.run(op);
    check(m.load(0)==overflow,"overflow full image");
    {
        Predictor pr(1);pr.query(0,0,0);pr.observe(0,0,true,0);
        pr.update(0,0,1);check(pr.query(0,0,1).hazard==6,"shared update hazard label");
        pr.endSharing(0,0,2);pr.update(0,0,3);
        check(pr.query(0,0,3).hazard==6,"H-only update must not train shared hazard");
    }
    // Reservations are invisible to lookup, but cannot be reused before commit.
    {
        Config rc;rc.banks=1;rc.sets=2;rc.ways=2;rc.extra=1;Manager reserved(rc);
        auto a=reserved.writePlan(0,zero,0,true,false);reserved.reserve(a);
        auto b=reserved.writePlan(128,z,1,true,false);reserved.reserve(b);
        check(a.tile!=b.tile,"concurrent empty-tile reservation");
        bool blocked=false;try{reserved.writePlan(256,zero,2,true,false);}catch(const Blocked&){blocked=true;}
        check(blocked,"all locked tiles block allocation");
        reserved.run(a);reserved.unlockTile(a.bank,a.set,a.tile);
        reserved.run(b);reserved.unlockTile(b.bank,b.set,b.tile);
        check(reserved.load(0)==zero&&reserved.load(128)==z,"reserved images survive commit");
    }
    {
        Config rc;rc.banks=1;rc.sets=2;rc.ways=4;rc.extra=1;Manager reserved(rc);
        reserved.run(reserved.writePlan(0,zero,0,true,false));
        reserved.run(reserved.writePlan(128,zero,1,true,false));
        auto a=reserved.writePlan(256,zero,2,true,true,true);reserved.reserve(a);
        auto b=reserved.writePlan(384,zero,3,true,true,true);
        check(a.mode==HS&&b.mode==S,"pending sidecar consumes admission credit");
        reserved.reserve(b);reserved.run(b);reserved.unlockTile(b.bank,b.set,b.tile);
        reserved.run(a);reserved.unlockTile(a.bank,a.set,a.tile);
        check(reserved.load(256)==zero&&reserved.load(384)==zero,"pending sidecar data");
    }
    {
        Config rc;rc.banks=1;rc.sets=2;Manager reserved(rc);std::vector<Plan> pending;
        unsigned hard=0;
        for(unsigned i=0;i<9;i++) {
            auto p=reserved.writePlan(i*128,zero,i,true);
            hard+=p.probation;reserved.reserve(p);pending.push_back(p);
        }
        check(hard==2,"pending probation occupies set quota");
        for(auto &p:pending){reserved.run(p);reserved.unlockTile(p.bank,p.set,p.tile);}
        for(unsigned i=0;i<9;i++)check(reserved.load(i*128)==zero,"pending probation data");
    }
    // Dirty-victim images and every read are compared against an independent address oracle.
    std::map<uint64_t,Line> oracle;
    for(bool hybrid:{false,true}) {
        c.hybrid=hybrid;Manager a(c);
        for(unsigned i=0;i<30000;i++) {
            uint64_t address=(r()%64)*64;Line expected=oracle[address];
            if(i%3) {
                Line v=i%4==0?zero:randomLine(r);
                if(i%7==0){v=expected;v[r()%64]^=1;}
                auto p=a.writePlan(address,v,i*100,true,(i%4)==0,false);
                for(auto &vict:p.victims)check(vict.data==oracle[vict.address],"dirty victim image");
                a.run(p);oracle[address]=v;check(a.load(address)==v,"write readback");
            } else {
                if(!a.lookup(address)){auto p=a.writePlan(address,expected,i*100,false,true);
                    for(auto &vict:p.victims)check(vict.data==oracle[vict.address],"fill victim");a.run(p);}
                auto p=a.readPlan(address);a.run(p);check(a.load(address)==expected,"random read oracle");
            }
        }
        oracle.clear();
    }
    std::cout<<"{\"status\":\"passed\",\"checks\":"<<checks<<",\"random_operations\":60000}\n";
}

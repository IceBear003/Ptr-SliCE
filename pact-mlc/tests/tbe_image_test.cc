#include "../core/tbe_image.hh"
#include "../core/tbe_ram.hh"
#include <iostream>
#include <random>
using namespace pact;
static unsigned checks=0;
static void check(bool value,const char *why){++checks;if(!value)throw std::runtime_error(why);}
template<class F> static void rejects(F f){bool bad=false;try{f();}catch(const std::runtime_error&){bad=true;}check(bad,"invalid descriptor /layout accepted");}
int main() {
    Line prefix{};for(unsigned i=0;i<21;i++)prefix[i]=uint8_t(3*i+1);
    PhysicalImage physical;Bytes h{},s{};for(unsigned i=0;i<32;i++){h[i]=uint8_t(17*i+7);s[i]=uint8_t(11*i+9);}
    physical.hard.write(h);physical.soft.write(s);
    for(unsigned format=0;format<=4;format++)for(auto op:{Op::ReadS,Op::ReadH}) {
        ImageDescriptor d;d.op=op;d.codec=format;d.pair=false;d.address=(uint64_t(1)<<47)+64;
        auto stored=storeSense(prefix,d,physical);auto restored=restoreSense(stored);
        check(std::equal(prefix.begin(),prefix.begin()+21,stored.control.begin()),"prefix changed");
        check(stored.control[29]==unsigned(op)&&stored.control[30]==format&&stored.control[31]==0&&
            stored.control[35]==0xb1&&stored.control[36]==1,"golden descriptor byte offsets");
        check(word(stored.control.data()+37,6)==d.address&&stored.control[43]==0,"source PA48 /kind offsets");
        if(op==Op::ReadS) {
            check(restored.soft.bytes==s&&restored.soft.ecc==physical.soft.ecc&&restored.soft.valid,"real S preserved");
            check(restored.hard.bytes==Bytes{}&&restored.hard.ecc==std::array<uint8_t,4>{}&&!restored.hard.valid,"no uncharged H copy");
        }else {
            check(restored.hard.bytes==h&&restored.hard.ecc==physical.hard.ecc&&restored.hard.valid,"real H preserved");
            check(restored.soft.bytes==Bytes{}&&restored.soft.ecc==std::array<uint8_t,4>{}&&!restored.soft.valid,"unused S zero");
        }
        auto decoded=imageDescriptor(stored.control,0xb1);check(decoded.address==d.address&&decoded.codec==format&&decoded.op==op,"descriptor roundtrip");
    }
    ImageDescriptor pair;pair.address=128;
    auto raw=storeSense(prefix,pair,physical);auto restored=restoreSense(raw);
    check(restored.hard.bytes==h&&restored.soft.bytes==s,"pair halves preserved");
    check(std::equal(physical.hard.ecc.begin(),physical.hard.ecc.end(),raw.control.begin()+21)&&
        std::equal(physical.soft.ecc.begin(),physical.soft.ecc.end(),raw.control.begin()+25),"golden original MLC checks");
    // SRAM must protect, not silently repair /recompute the MLC word.
    physical.hard.bytes[0]^=1;auto damaged=storeSense(prefix,pair,physical);
    uint64_t sramCorrections=0;StoredImage fromRam;
    fromRam.bytes=TbeWord::encode(damaged.bytes).decode(sramCorrections);
    fromRam.control=TbeWord::encode(damaged.control).decode(sramCorrections);
    check(sramCorrections==0&&fromRam.bytes[0]==(h[0]^1),"SRAM ECC hides MLC fault");
    restored=restoreSense(fromRam);uint64_t mlcCorrections=0;
    check(restored.hard.read(mlcCorrections)==h&&mlcCorrections==1,"original MLC ECC corrects later");
    physical.hard.bytes[1]^=1;auto doubleBad=restoreSense(storeSense(prefix,pair,physical));
    rejects([&]{uint64_t count=0;doubleBad.hard.read(count);});
    std::mt19937_64 random(20261014);
    for(unsigned n=0;n<1000;n++) {
        ImageDescriptor d;d.pair=false;d.codec=n%5;d.delta=n%2;d.purpose=n%3?ReadPurpose::Target:ReadPurpose::Victim;
        d.victim=n%2;d.address=(random()&((uint64_t(1)<<48)-1))&~uint64_t(63);
        auto control=imageControl(prefix,d,0xb2);auto r=imageDescriptor(control,0xb2);
        check(r.address==d.address&&r.purpose==d.purpose&&r.victim==d.victim&&r.delta==d.delta,"logical image descriptor");
        control[44]=1;rejects([&]{imageDescriptor(control,0xb2);});
    }
    auto control=imageControl(prefix,pair,0xb2);control[21]=1;rejects([&]{imageDescriptor(control,0xb2);});
    control=imageControl(prefix,pair,0xb2);control[34]=1;rejects([&]{imageDescriptor(control,0xb2);});
    for(unsigned code:{5u,14u,16u,255u}){auto d=pair;d.codec=code;rejects([&]{imageControl(prefix,d,0xb2);});}
    auto d=pair;d.delta=true;rejects([&]{imageControl(prefix,d,0xb2);});
    d=pair;d.address=1;rejects([&]{imageControl(prefix,d,0xb2);});
    d=pair;d.address=uint64_t(1)<<48;rejects([&]{imageControl(prefix,d,0xb2);});
    d=pair;d.source=ImageSource::Backing;rejects([&]{storeSense(prefix,d,physical);});
    auto backing=imageControl(prefix,d,0xb2);check(imageDescriptor(backing,0xb2).source==ImageSource::Backing,"backing lineage");
    d.source=ImageSource::Generated;auto target=imageControl(prefix,d,0xb5);target[34]=3;
    check(imageDescriptor(target,0xb5).source==ImageSource::Generated,"generated target lineage");
    target[34]=0;rejects([&]{imageDescriptor(target,0xb5);});
    d=pair;d.source=ImageSource::Owner;d.purpose=ReadPurpose::Victim;d.victim=1;
    auto owner=imageControl(prefix,d,0xb2);auto ownerRead=imageDescriptor(owner,0xb2);
    check(ownerRead.source==ImageSource::Owner&&ownerRead.purpose==ReadPurpose::Victim&&ownerRead.victim==1,
        "exclusive owner image lineage");
    rejects([&]{storeSense(prefix,d,physical);});
    d.purpose=ReadPurpose::Target;rejects([&]{imageControl(prefix,d,0xb2);});
    d=pair;d.source=ImageSource(4);rejects([&]{imageControl(prefix,d,0xb2);});
    std::cout<<"{\"status\":\"passed\",\"checks\":"<<checks<<",\"scope\":\"raw MLC /SRAM ECC separation and image lineage layout\"}\n";
}

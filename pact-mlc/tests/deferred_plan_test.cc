#include "../core/manager.hh"
#include <iostream>
#include <stdexcept>

using namespace pact;
static unsigned checks=0;
static void check(bool value,const char *message) {
    ++checks;if(!value)throw std::runtime_error(message);
}
template<class F> static void rejects(F fn,const char *message) {
    bool threw=false;try{fn();}catch(const std::runtime_error &){threw=true;}
    check(threw,message);
}
static unsigned find(const Plan &plan,Op op) {
    for(unsigned i=0;i<plan.steps.size();++i)if(plan.steps[i].op==op)return i;
    throw std::runtime_error("missing stage");
}
int main() {
    Config config;config.banks=1;config.sets=1;config.ways=1;config.extra=1;
    config.predictor=false;Manager manager(config);Line base{};
    manager.run(manager.writePlan(0,base,0,true,false));
    const auto before=manager.tile(0,0,0).hard;
    auto latest=base;for(unsigned i=0;i<24;++i)latest[i]=uint8_t(31*i+11);
    check(encode(latest).length==64,"fixture must require RAW without temporal delta");
    auto encoded=encode(latest);
    auto plan=manager.writePlan(0,latest,100,true,{},false,{},{},nullptr,false,&encoded,true);
    check(plan.deferredDelta&&plan.deltaAttempt,"deferred patch admission");
    check(plan.cycles==30&&manager.stats.deltaSuccess==0,"fit not known at planning");
    rejects([&]{manager.run(plan);},"unresolved plan must not program placeholder bytes");
    rejects([&]{manager.execute(plan,plan.steps.back());},"unresolved metadata commit rejected");
    check(manager.tile(0,0,0).hard.bytes==before.bytes&&manager.load(0)==base,
          "rejected plan leaves physical image intact");
    const auto &sense=plan.steps[find(plan,Op::ReadH)];
    check(sense.purpose==ReadPurpose::Base&&sense.codec==0&&!sense.delta&&!sense.pair,
          "base read must not use current-X delta reconstruction");
    // Physical sense copies encoded words, without silently performing ECC.
    manager.tile(0,0,0).hard.bytes[0]^=1;
    auto correctedBefore=manager.stats.eccCorrected;
    auto raw=manager.sense(plan,sense);
    check(raw.hard.bytes[0]==1&&manager.stats.eccCorrected==correctedBefore,
          "sense retains actual error until the ECC stage");
    auto hard=raw.hard.read(manager.stats.eccCorrected);
    check(hard==before.bytes&&manager.stats.eccCorrected==correctedBefore+1,
          "ECC stage corrects the snapshot independently");
    check(manager.tile(0,0,0).hard.bytes[0]==1,"snapshot correction is not free array scrub");
    manager.tile(0,0,0).hard.bytes[0]^=1;
    Bytes patchBytes;check(patch(base,latest,patchBytes),"24 changed bytes fit");
    rejects([&]{manager.resolveDelta(plan,latest,patchBytes,true,find(plan,Op::ReadH));},
            "resolution at sense instead of pack must fail");
    manager.resolveDelta(plan,latest,patchBytes,true,find(plan,Op::PatchEncode));
    check(!plan.deferredDelta&&plan.main.delta&&plan.main.codec==0,
          "fit retains frozen base codec");
    check(plan.cycles==30&&manager.stats.deltaSuccess==1,"fit resolves exactly once");
    rejects([&]{manager.resolveDelta(plan,latest,patchBytes,true,find(plan,Op::PatchEncode));},
            "duplicate resolution rejected");
    manager.run(plan);check(manager.load(0)==latest,"resolved fit data is exact");
    auto deltaRead=manager.readPlan(0);
    check(deltaRead.steps[0].delta&&!deltaRead.steps[0].pair&&deltaRead.cycles==17,
          "delta must not enter the RAW-pair join at ECC completion");
    check(manager.tile(0,0,0).hard.bytes==before.bytes&&
          manager.tile(0,0,0).hard.ecc==before.ecc,"fit does not rewrite H");

    // Only one new byte compared with latest; 25 against the frozen B.
    auto overflow=latest;overflow[24]=79;encoded=encode(overflow);
    auto fallback=manager.writePlan(0,overflow,200,true,{},false,{},{},nullptr,false,&encoded,true);
    const auto oldStarts=fallback.steps;const unsigned pack=find(fallback,Op::PatchEncode);
    const unsigned provisionalS=find(fallback,Op::WriteS);
    check(!patch(base,overflow,patchBytes),"fixed-base cumulative 25 bytes overflow");
    manager.resolveDelta(fallback,overflow,patchBytes,false,pack);
    check(fallback.cycles==50&&!fallback.main.delta&&fallback.main.codec==15,
          "overflow adds exactly one H program");
    unsigned wh=find(fallback,Op::WriteH),ws=find(fallback,Op::WriteS),ecc=find(fallback,Op::EccEncode);
    check(ecc<wh&&wh+1==ws,"ECC then H then S fallback order");
    check(fallback.steps[wh].start==oldStarts[provisionalS].start,
          "H begins at provisional S start");
    check(fallback.steps[ws].start==fallback.steps[wh].start+config.wh,
          "S waits for destructive H completion");
    for(unsigned i=1;i<fallback.steps.size();++i)
        check(fallback.steps[i].start>=fallback.steps[i-1].start+fallback.steps[i-1].duration,
              "fallback stage intervals must not overlap");
    check(manager.stats.deltaFail==1,"overflow recorded only after actual result");
    manager.run(fallback);check(manager.load(0)==overflow,"RAW fallback retains all 64 bytes");

    // A deferred dirty victim captures only identity at planning. It must be
    // physically sensed and decoded before a timing adapter can send its WB.
    encoded=encode(base);
    auto replacement=manager.writePlan(64,base,300,true,{},false,{},{},nullptr,false,&encoded,true);
    check(replacement.victims.size()==1&&replacement.victims[0].dirty&&
          replacement.victims[0].address==0,"deferred dirty responsibility descriptor");
    check(replacement.victims[0].data==Line{},"no eager victim shadow snapshot");
    auto victimStage=replacement.steps[find(replacement,Op::ReadH)];
    check(victimStage.purpose==ReadPurpose::Victim&&victimStage.victimIndex==0&&victimStage.pair,
          "victim sense carries RAW pair identity");
    raw=manager.sense(replacement,victimStage);
    auto high=raw.hard.read(manager.stats.eccCorrected),low=raw.soft.read(manager.stats.eccCorrected);
    Line decoded;std::copy(high.begin(),high.end(),decoded.begin());
    std::copy(low.begin(),low.end(),decoded.begin()+32);
    check(decoded==overflow,"victim data comes from current physical H/S");
    auto read=manager.readPlan(0);
    check(read.cycles==14&&read.steps.size()==2&&read.steps[1].op==Op::EccDecode,
          "RAW read has sense plus ECC, not a fictitious compressed decode");
    std::cout<<"{\"status\":\"passed\",\"checks\":"<<checks
             <<",\"scope\":\"core staged-plan interfaces, not native pipeline timing\"}\n";
}

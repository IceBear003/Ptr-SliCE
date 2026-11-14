#pragma once
#include "codec.hh"
#include "predictor.hh"
#include <deque>
#include <optional>
#include <string>

namespace pact {
enum Mode : uint8_t {E=0,P=1,H=2,S=3,HS=4};
struct Owner {
    bool valid=false,dirty=false,delta=false;uint64_t address=0;
    uint8_t codec=15,writes=0,reuse=1;
};
struct Tile {Domain hard,soft;Owner main,side;Mode mode=E;bool probation=false;uint8_t hheat=0,sheat=0;};
struct Config {
    unsigned banks=8,sets=128,ways=16,extra=4;
    bool hybrid=true,delta=true,predictor=true;
    unsigned rs=4,rh=8,wh=20,ws=8;
    bool local=false,reuseTracking=false;
    unsigned externalBankBits=0; // External bank endpoint has consumed these low line bits.
    bool implicit32=false; // Optional exact eight-word zero-extension format.
};
struct Counters {
    uint64_t hits=0,misses=0,wh=0,ws=0,rs=0,rh=0;
    uint64_t sharing=0,exits=0,evictions=0,deltaSuccess=0,deltaFail=0,eccCorrected=0;
};
struct Victim {uint64_t address;Line data;bool dirty;};
enum class Op {ReadS,ReadH,WriteH,WriteS,DropSide,Commit,Evict,EccDecode,Decode,DecodeDelta,PatchEncode,EccEncode,PatchXor,DeltaXor,RestoreEncode,MoveCommit,MoveLookup,PackLookup,ReuseTouch};
enum class ReadPurpose {Target,Victim,Base};
struct Step {
    unsigned start,duration;Op op;Bytes bytes{};unsigned victimIndex=0;
    ReadPurpose purpose=ReadPurpose::Target;uint8_t codec=15;bool pair=false,delta=false;
    unsigned tile=unsigned(-1); // optional same-bank/set physical destination
};
struct PhysicalImage {Domain hard,soft;};
// Transient proof returned only after the native protected TBE round trip.
struct SiblingPermit {uint64_t token=0,main=0,side=0;uint8_t codec=15;bool consumed=false;};
struct Plan {
    unsigned bank=0,set=0,tile=0,cycles=0;uint64_t address=0;
    bool write=false,side=false,newOwner=false,probe=false,probation=false,deltaAttempt=false,deferredDelta=false;
    bool advanceCursor=false,advancePhase=false;
    bool release=false,flush=false;
    uint8_t baseCodec=15;uint64_t stamp=0;Mode mode=E;Owner main,other;
    std::vector<Step> steps;std::vector<Victim> victims;
    bool restoreSibling=false;uint64_t restoreToken=0;
    bool migrateSibling=false,migrationSide=false;unsigned moveTile=unsigned(-1);Owner movedOwner;
    bool pressureShare=false,promoteSingle=false;
};
struct Blocked:std::runtime_error {Blocked():std::runtime_error("tile or sidecar reservation blocked") {}};
class Manager {
    Config cfg;std::vector<Tile> tiles;std::vector<unsigned> cursors,phases;
    std::vector<uint64_t> probeDeadline;
    std::vector<uint16_t> busyTiles,pendingSides,pendingProbation;
    std::vector<int> pendingProbe;
    size_t at(unsigned b,unsigned s,unsigned t) const {return (b*cfg.sets+s)*cfg.ways+t;}
    Line image(const Tile &t,bool side) {
        if(side) {auto b=t.soft.read(stats.eccCorrected);return decode(t.side.codec,b.data());}
        if(t.mode==S) {auto b=t.soft.read(stats.eccCorrected);return decode(t.main.codec,b.data());}
        auto h=t.hard.read(stats.eccCorrected);
        if(t.main.delta) return unpatch(decode(t.main.codec,h.data()),t.soft.read(stats.eccCorrected));
        if(t.mode==P) {Line x;std::copy(h.begin(),h.end(),x.begin());
            auto s=t.soft.read(stats.eccCorrected);std::copy(s.begin(),s.end(),x.begin()+32);return x;}
        return decode(t.main.codec,h.data());
    }
    void victim(Plan &p,const Tile &t,bool side,bool deferred=false) {
        const auto &o=side?t.side:t.main;if(!o.valid) return;
        p.victims.push_back({o.address,deferred?Line{}:image(t,side),o.dirty});
    }
  public:
    Counters stats;Predictor predictor;
    explicit Manager(Config c):cfg(c),tiles(c.banks*c.sets*c.ways),
      cursors(c.banks*c.sets),phases(c.banks*c.sets),probeDeadline(c.banks),
      busyTiles(c.banks*c.sets),pendingSides(c.banks*c.sets),pendingProbation(c.banks*c.sets),
      pendingProbe(c.banks,-1),predictor(c.hybrid&&c.predictor?c.banks:0) {
        auto power=[](unsigned v){return v && !(v&(v-1));};
        if(c.externalBankBits>12||!power(c.banks)||!power(c.sets)||!c.ways||c.ways>16||c.extra>c.ways)
            throw std::invalid_argument("invalid geometry");
        if(c.local&&(!c.hybrid||c.predictor))
            throw std::invalid_argument("local policy requires hybrid layout and no region predictor");
    }
    const Config &config() const {return cfg;}
    unsigned bank(uint64_t a) const {return (a/64)%cfg.banks;}
    unsigned set(uint64_t a) const {return ((a/64/cfg.banks)>>cfg.externalBankBits)%cfg.sets;}
    std::optional<std::pair<unsigned,bool>> lookup(uint64_t a) const {
        a&=~uint64_t(63);unsigned b=bank(a),s=set(a);
        for(unsigned t=0;t<cfg.ways;t++) {auto &x=tiles[at(b,s,t)];
            if(x.main.valid && x.main.address==a) return {{t,false}};
            if(x.side.valid && x.side.address==a) return {{t,true}};
        }
        return {};
    }
    Tile &tile(unsigned b,unsigned s,unsigned t) {return tiles.at(at(b,s,t));}
    bool locked(unsigned b,unsigned s,unsigned t) const {return busyTiles.at(b*cfg.sets+s)&(1u<<t);}
    bool lockTile(unsigned b,unsigned s,unsigned t) {
        if(locked(b,s,t))return false;
        busyTiles.at(b*cfg.sets+s)|=uint16_t(1u<<t);return true;
    }
    void reserve(const Plan &p) {
        if(p.probe&&pendingProbe[p.bank]>=0)throw Blocked();
        if(!lockTile(p.bank,p.set,p.tile))throw Blocked();
        if(p.mode==HS&&!tile(p.bank,p.set,p.tile).side.valid)
            pendingSides[p.bank*cfg.sets+p.set]|=uint16_t(1u<<p.tile);
        if(p.probation)pendingProbation[p.bank*cfg.sets+p.set]|=uint16_t(1u<<p.tile);
        if(p.probe) {
            pendingProbe[p.bank]=p.set*cfg.ways+p.tile;
        }
    }
    void unlockTile(unsigned b,unsigned s,unsigned t) {
        if(!locked(b,s,t))throw std::runtime_error("unlocking unreserved tile");
        busyTiles[b*cfg.sets+s]&=uint16_t(~(1u<<t));
        pendingSides[b*cfg.sets+s]&=uint16_t(~(1u<<t));
        pendingProbation[b*cfg.sets+s]&=uint16_t(~(1u<<t));
        if(pendingProbe[b]==int(s*cfg.ways+t))pendingProbe[b]=-1;
    }
    Line load(uint64_t a) {
        auto l=lookup(a);if(!l) throw std::runtime_error("load miss");
        return image(tile(bank(a),set(a),l->first),l->second);
    }
    // Directory-driven removal after an external coherence transaction has
    // already invalidated/recaptured sharers and transferred latest dirty
    // responsibility. This bool is a caller contract, NOT a predictor result.
    std::optional<Plan> releasePlan(uint64_t a,uint64_t now,bool responsibilityTransferred,
                                    std::optional<unsigned> ownedTile={}) {
        if(!responsibilityTransferred||(a&63)||(a>>48))
            throw std::runtime_error("release requires explicit completed responsibility transfer");
        auto found=lookup(a);if(!found)return {};
        Plan p;p.address=a;p.bank=bank(a);p.set=set(a);p.tile=found->first;p.stamp=now;p.release=true;
        if(locked(p.bank,p.set,p.tile)&&ownedTile!=std::optional<unsigned>(p.tile))throw Blocked();
        const auto &t=tile(p.bank,p.set,p.tile);
        p.main=t.main;p.other=t.side;p.mode=t.mode;p.probation=t.probation;
        // Responsibility is already held outside this store: no second WB.
        p.victims.push_back({a,{},false});
        if(t.mode==HS){
            if(found->second){p.other={};p.mode=H;}
            else{p.main=t.side;p.other={};p.mode=S;p.probation=false;}
        }else{p.main={};p.other={};p.mode=E;p.probation=false;}
        p.steps.push_back({2,2,Op::Commit});p.cycles=4;
        return p;
    }
    Plan flushPlan(unsigned b,unsigned s,unsigned index,uint64_t now) {
        auto &entry=tile(b,s,index);
        if(entry.mode==E||locked(b,s,index))throw Blocked();
        Plan p;p.bank=b;p.set=s;p.tile=index;p.address=entry.main.address;p.stamp=now;
        p.write=true;p.flush=true;p.mode=E;unsigned time=2;
        for(bool side:{false,true}){
            const auto &owner=side?entry.side:entry.main;if(!owner.valid)continue;
            victim(p,entry,side,true);
            if(owner.dirty){
                auto read=readPlan(owner.address);
                for(auto step:read.steps){step.start=time;step.purpose=ReadPurpose::Victim;
                    step.victimIndex=p.victims.size()-1;p.steps.push_back(step);time+=step.duration;}
            }
            Step evict{time,2,Op::Evict};evict.victimIndex=p.victims.size()-1;p.steps.push_back(evict);time+=2;
        }
        if(entry.side.valid){p.steps.push_back({time,1,Op::DropSide});++time;}
        p.steps.push_back({time,2,Op::Commit});p.cycles=time+2;return p;
    }
    Plan readPlan(uint64_t a,bool demandRead=false) {
        auto l=lookup(a);if(!l) throw std::runtime_error("read plan miss");
        Plan p;p.address=a&~uint64_t(63);p.bank=bank(a);p.set=set(a);p.tile=l->first;p.side=l->second;
        auto &t=tile(p.bank,p.set,p.tile);bool soft=p.side||t.mode==S;
        const auto &owner=p.side?t.side:t.main;
        Step sense{3,soft?cfg.rs:cfg.rh,soft?Op::ReadS:Op::ReadH,{}};
        sense.codec=owner.codec;sense.pair=t.mode==P&&!p.side&&!owner.delta;sense.delta=owner.delta;
        p.steps.push_back(sense);unsigned time=3+sense.duration;
        p.steps.push_back({time++,1,Op::EccDecode});
        if(sense.delta){p.steps.push_back({time,2,Op::DecodeDelta});time+=2;
            p.steps.push_back({time++,1,Op::DeltaXor});}
        else if(!sense.pair){p.steps.push_back({time++,1,Op::Decode});}
        if(cfg.reuseTracking&&demandRead){p.steps.push_back({time,2,Op::ReuseTouch});time+=2;}
        p.cycles=time+2;
        return p;
    }
    // prepare/execute/commit are separated: persistent metadata is published only at Commit.
    Plan writePlan(uint64_t a,const Line &x,uint64_t now,bool update=true,
                   std::optional<bool> forceHot={},bool forceShare=false,
                   std::optional<unsigned> ownedTile={},std::optional<Prediction> ownPrediction={},
                   const std::vector<std::pair<uint64_t,Prediction>> *hardPredictions=nullptr,
                   bool inputObserved=false,const Encoded *providedEncoding=nullptr,bool deferredData=false,
                   std::optional<bool> dataDirty={},bool requestRestore=false,std::optional<unsigned> migrationDestination={},bool requestPack=false) {
        if(update&&dataDirty==std::optional<bool>(false))
            throw std::invalid_argument("semantic update cannot be clean");
        a&=~uint64_t(63);Plan p;p.bank=bank(a);p.set=set(a);p.address=a;p.write=true;p.stamp=now;
        const bool usePrediction=cfg.hybrid&&cfg.predictor;
        if(usePrediction)predictor.retire(p.bank,now);
        Prediction pred{};
        if(usePrediction)pred=ownPrediction?*ownPrediction:predictor.query(p.bank,a,now);
        auto found=lookup(a);auto e=providedEncoding?*providedEncoding:encode(x,cfg.implicit32);bool small=e.length<=32;
        if(e.format==5&&!cfg.implicit32)throw std::runtime_error("implicit32 encoding supplied to disabled manager");
        bool hot=forceHot.value_or(!cfg.predictor || pred.write>=5);
        bool shared=false;unsigned idx=p.bank*cfg.sets+p.set;
        if(found) {p.tile=found->first;
            if(locked(p.bank,p.set,p.tile)&&ownedTile!=std::optional<unsigned>(p.tile))throw Blocked();}
        else {
            bool chosen=false;unsigned extra=0;
            for(unsigned i=0;i<cfg.ways;i++)extra+=tile(p.bank,p.set,i).side.valid||
                bool(pendingSides[idx]&(1u<<i));
            if(cfg.hybrid && small && hot && extra<cfg.extra) {
                for(unsigned i=0;i<cfg.ways;i++) {auto &t=tile(p.bank,p.set,i);
                    if(t.mode!=H||locked(p.bank,p.set,i))continue;
                    Prediction hp;
                    if(!usePrediction)hp={};
                    else if(!hardPredictions)hp=predictor.query(p.bank,t.main.address,now);
                    else for(const auto &value:*hardPredictions)if(value.first==t.main.address){hp=value.second;break;}
                    // Predictor-free policy uses the existing protected
                    // per-owner history, under the same tile reservation.
                    // This is admission only: every later H write still
                    // drains the actual sibling before destructive programming.
                    bool confidence=usePrediction?(hp.write<=1&&hp.support>=2):cfg.local&&t.main.writes<=1;
                    bool safeProbe=now>=probeDeadline[p.bank]&&pendingProbe[p.bank]<0;
                    if(t.mode==H && (forceShare || (confidence&&(!usePrediction||hp.hazard<=1||safeProbe)))) {
                        p.tile=i;shared=true;chosen=true;p.probe=usePrediction&&!forceShare&&hp.hazard>1;break;}
                }
            }
            if(!chosen&&requestPack&&cfg.local&&small&&extra<cfg.extra){
                bool full=true;
                for(unsigned i=0;i<cfg.ways;i++)if(tile(p.bank,p.set,i).mode==E)full=false;
                if(full){
                    // Strong packing baseline: ignore H write-history only
                    // when every physical tile is occupied. Prefer an H;
                    // otherwise pay to promote one compact S into H.
                    for(Mode desired:{H,S}){
                        for(unsigned i=0;i<cfg.ways;i++){
                            const auto &entry=tile(p.bank,p.set,i);
                            if(entry.mode!=desired||locked(p.bank,p.set,i)||entry.main.delta||
                               length(entry.main.codec)>32)continue;
                            p.tile=i;shared=true;chosen=true;p.pressureShare=true;
                            p.promoteSingle=desired==S;break;
                        }
                        if(chosen)break;
                    }
                }
            }
            if(!chosen) for(unsigned i=0;i<cfg.ways;i++) if(tile(p.bank,p.set,i).mode==E&&!locked(p.bank,p.set,i)) {
                p.tile=i;chosen=true;break;}
            if(!chosen)for(unsigned i=0;i<cfg.ways;i++) {
                unsigned candidate=(cursors[idx]+i)%cfg.ways;
                if(!locked(p.bank,p.set,candidate)) {p.tile=candidate;chosen=true;p.advanceCursor=true;break;}
            }
            if(!chosen)throw Blocked();
        }
        auto &t=tile(p.bank,p.set,p.tile);p.main=t.main;p.other=t.side;
        p.mode=t.mode;unsigned time=5;
        auto add=[&](Op op,unsigned duration,Bytes bytes={}) {
            p.steps.push_back({time,duration,op,bytes});time+=duration;
        };
        auto read=[&](bool soft,uint8_t codec,bool pair,bool delta,ReadPurpose purpose,unsigned index=0) {
            add(soft?Op::ReadS:Op::ReadH,soft?cfg.rs:cfg.rh);
            auto &sense=p.steps.back();sense.codec=codec;sense.pair=pair;sense.delta=delta;
            sense.purpose=purpose;sense.victimIndex=index;
            add(Op::EccDecode,1);
            if(delta){add(Op::DecodeDelta,2);add(Op::DeltaXor,1);}else if(!pair)add(Op::Decode,1);
        };
        auto drain=[&](bool side) {
            auto &o=side?t.side:t.main;if(!o.valid) return;
            victim(p,t,side,deferredData);
            if(o.dirty)read(side||t.mode==S,o.codec,t.mode==P&&!side&&!o.delta,o.delta,ReadPurpose::Victim,p.victims.size()-1);
            add(Op::Evict,2);p.steps.back().victimIndex=p.victims.size()-1;
        };
        bool existing=bool(found),targetSide=found&&found->second;p.newOwner=!existing;
        if(existing && update) {if(usePrediction&&!inputObserved)predictor.update(p.bank,a,now);
            hot=forceHot.value_or(hot||(targetSide?t.side.writes:t.main.writes)>=2);}
        if(!existing && !shared) {
            drain(false);drain(true);p.main={};p.other={};p.mode=E;
            // Clearing old ownership occurs before a destructive H program.
            if(t.side.valid) add(Op::DropSide,1);
        }
        Owner owner=existing?(targetSide?t.side:t.main):Owner{};
        owner.valid=true;owner.address=a;owner.dirty=dataDirty.value_or(update)||(existing&&owner.dirty);
        if(existing&&update){
            owner.writes=std::min(3u,unsigned(owner.writes)+1);
            // Only a real committed semantic LLC update publishes this
            // evidence, through the existing two-cycle metadata commit.
            if(cfg.reuseTracking)owner.reuse=std::min(3u,unsigned(owner.reuse)+1);
        }
        owner.codec=e.format;owner.delta=false;
        Bytes encoded{};std::copy_n(e.bytes.begin(),std::min<unsigned>(32,e.length),encoded.begin());
        if(p.pressureShare)add(Op::PackLookup,1);
        if(p.promoteSingle){
            if(existing||t.mode!=S||!shared||!t.main.valid||t.side.valid)
                throw std::runtime_error("packing source is not one compact S owner");
            p.main=t.main;p.other=owner;p.mode=HS;p.side=true;p.probation=false;
            victim(p,t,false,deferredData);
            read(true,t.main.codec,false,false,ReadPurpose::Victim,0);
            add(Op::RestoreEncode,2);add(Op::EccEncode,1);
            add(Op::WriteH,cfg.wh,{});add(Op::WriteS,cfg.ws,encoded);
            p.steps.push_back({time,2,Op::Commit,{}});p.cycles=time+2;return p;
        }
        if(migrationDestination&&update&&existing&&!small&&t.mode==HS){
            unsigned destination=*migrationDestination;
            if(destination>=cfg.ways||destination==p.tile||tile(p.bank,p.set,destination).mode!=E||
               locked(p.bank,p.set,destination))throw Blocked();
            p.migrateSibling=true;p.migrationSide=targetSide;p.moveTile=destination;
            p.movedOwner=targetSide?t.main:t.side;p.main=owner;p.main.codec=15;p.main.delta=false;
            p.other={};p.mode=P;
            add(Op::MoveLookup,1); // real shared tag-port validation before data movement
            victim(p,t,!targetSide,deferredData);
            read(!targetSide,p.movedOwner.codec,false,false,ReadPurpose::Victim,0);
            add(Op::RestoreEncode,2);add(Op::EccEncode,1);
            add(Op::WriteS,cfg.ws,{});p.steps.back().tile=destination;
            add(Op::MoveCommit,4); // two serialized metadata entries, each two cycles
            Bytes h,s;std::copy_n(x.begin(),32,h.begin());std::copy_n(x.begin()+32,32,s.begin());
            add(Op::EccEncode,1);add(Op::WriteH,cfg.wh,h);add(Op::WriteS,cfg.ws,s);
            p.steps.push_back({time,2,Op::Commit,{}});p.cycles=time+2;return p;
        }
        if(requestRestore&&update&&existing&&!targetSide&&small&&t.mode==HS) {
            // Retained image, not an eviction: preserve both owner identities.
            p.restoreSibling=true;p.main=owner;p.other=t.side;p.mode=HS;
            if(cfg.reuseTracking&&p.other.reuse)--p.other.reuse;
            victim(p,t,true,deferredData);
            read(true,t.side.codec,false,false,ReadPurpose::Victim,0);
            add(Op::RestoreEncode,2);
            add(Op::EccEncode,1);add(Op::WriteH,cfg.wh,encoded);add(Op::WriteS,cfg.ws,{});
            p.steps.push_back({time,2,Op::Commit,{}});p.cycles=time+2;return p;
        }
        if(shared || (existing&&targetSide&&small)) {
            add(Op::EccEncode,1);add(Op::WriteS,cfg.ws,encoded);p.other=owner;p.mode=HS;p.side=true;
        } else {
            if(existing && t.mode==HS) {drain(targetSide?false:true);
                add(Op::DropSide,1);p.other={};}
            bool deltaCandidate=cfg.delta&&cfg.hybrid&&existing&&!targetSide&&!small&&
                (t.mode==H||t.main.delta);
            if(deltaCandidate) {
                p.deltaAttempt=true;
                p.baseCodec=t.main.codec;
                read(false,t.main.codec,false,false,ReadPurpose::Base);
                add(Op::PatchXor,1);add(Op::PatchEncode,3);add(Op::EccEncode,1);Bytes patchBytes{};
                bool fit=true;
                if(!deferredData) {
                    auto hard=t.hard.read(stats.eccCorrected);Line base=decode(t.main.codec,hard.data());
                    fit=patch(base,x,patchBytes);
                    if(usePrediction&&!predictor.isClocked())predictor.deltaResult(p.bank,a,fit,now);
                }
                p.deferredDelta=deferredData;
                if(fit) {add(Op::WriteS,cfg.ws,patchBytes);owner.codec=t.main.codec;
                    owner.delta=true;p.main=owner;p.other={};p.mode=P;if(!deferredData)++stats.deltaSuccess;}
                else {Bytes h,s;std::copy_n(x.begin(),32,h.begin());std::copy_n(x.begin()+32,32,s.begin());
                    add(Op::WriteH,cfg.wh,h);add(Op::WriteS,cfg.ws,s);p.main=owner;
                    p.main.codec=15;p.other={};p.mode=P;++stats.deltaFail;}
            } else if(small && cfg.hybrid) {
                bool keepHard=existing&&!targetSide&&(t.mode==H||(cfg.local&&t.mode==HS));
                bool stable=pred.write<=1&&pred.hazard<=1&&pred.support>=2;
                unsigned probationCount=0;
                for(unsigned i=0;i<cfg.ways;i++)probationCount+=tile(p.bank,p.set,i).probation||
                    bool(pendingProbation[idx]&(1u<<i));
                p.advancePhase=!existing;
                bool probation=!existing&&((phases[idx]%4)==0)&&probationCount<2;
                // Local policy: one in four new compressed allocations may
                // seed H (at most two probation owners/set); all others use S.
                // No region table, sampling window, confidence or age state.
                bool hard=forceHot.has_value()?!*forceHot:
                    keepHard||(cfg.local?probation:(!hot&&(stable||probation)));
                // A former S owner never installs H while another S owner survives.
                add(Op::EccEncode,1);add(hard?Op::WriteH:Op::WriteS,hard?cfg.wh:cfg.ws,encoded);
                p.main=owner;p.other={};p.mode=hard?H:S;
                p.probation=hard&&!stable&&(probation||t.probation);
            } else {
                Bytes h,s;std::copy_n(x.begin(),32,h.begin());std::copy_n(x.begin()+32,32,s.begin());
                add(Op::EccEncode,1);add(Op::WriteH,cfg.wh,h);add(Op::WriteS,cfg.ws,s);
                p.main=owner;p.main.codec=15;p.other={};p.mode=P;
            }
        }
        p.steps.push_back({time,2,Op::Commit,{}});p.cycles=time+2;return p;
    }
    PhysicalImage sense(const Plan &p,const Step &s) {
        if(s.op!=Op::ReadS&&s.op!=Op::ReadH)throw std::runtime_error("sense on non-read step");
        auto &t=tile(p.bank,p.set,p.tile);
        if((s.op==Op::ReadS&&!t.soft.valid)||(s.op==Op::ReadH&&!t.hard.valid)||
           ((s.pair||s.delta)&&!t.soft.valid))throw std::runtime_error("sense invalid physical domain");
        if(s.op==Op::ReadS)++stats.rs;else ++stats.rh;
        return {t.hard,t.soft}; // Raw encoded words, including original ECC bits.
    }
    void resolveDelta(Plan &p,const Line &x,const Bytes &patchBytes,bool fit,unsigned afterStep) {
        if(!p.deferredDelta||!p.deltaAttempt)throw std::runtime_error("duplicate delta resolution");
        if(afterStep>=p.steps.size()||p.steps[afterStep].op!=Op::PatchEncode)
            throw std::runtime_error("delta resolution must follow patch encoding");
        unsigned index=afterStep+1;
        while(index<p.steps.size()&&p.steps[index].op!=Op::WriteS)++index;
        if(index==p.steps.size())throw std::runtime_error("deferred delta has no S target");
        if(fit) {
            p.steps[index].bytes=patchBytes;p.main.codec=p.baseCodec;p.main.delta=true;++stats.deltaSuccess;
        }else {
            Bytes h,s;std::copy_n(x.begin(),32,h.begin());std::copy_n(x.begin()+32,32,s.begin());
            unsigned start=p.steps[index].start;
            for(unsigned i=index;i<p.steps.size();i++)p.steps[i].start+=cfg.wh;
            p.steps[index].bytes=s;p.steps.insert(p.steps.begin()+index,{start,cfg.wh,Op::WriteH,h});
            p.cycles+=cfg.wh;p.main.codec=15;p.main.delta=false;++stats.deltaFail;
        }
        p.deferredDelta=false;
    }
    void execute(const Plan &p,const Step &s,std::optional<uint64_t> actualCycle={},
                 const std::array<uint8_t,4> *preparedEcc=nullptr,SiblingPermit *permit=nullptr,const Bytes *preparedMove=nullptr) {
        auto &t=tile(p.bank,p.set,s.tile==unsigned(-1)?p.tile:s.tile);
        const bool usePrediction=cfg.hybrid&&cfg.predictor;
        switch(s.op) {
          case Op::PackLookup:
            if(!p.pressureShare||!p.newOwner||!locked(p.bank,p.set,p.tile)||
               t.mode!=(p.promoteSingle?S:H)||!t.main.valid||t.main.address!=p.main.address||
               t.side.valid||lookup(p.address))
                throw std::runtime_error("packing lookup lacks a unique reserved source");
            break;
          case Op::MoveLookup:
            if(!p.migrateSibling||p.moveTile>=cfg.ways||!locked(p.bank,p.set,p.tile)||
               !locked(p.bank,p.set,p.moveTile)||t.mode!=HS||tile(p.bank,p.set,p.moveTile).mode!=E)
                throw std::runtime_error("migration lookup lacks both reservations");
            break;
          case Op::MoveCommit:{
            if(!p.migrateSibling||p.moveTile>=cfg.ways||!permit||permit->consumed||
               !p.restoreToken||permit->token!=p.restoreToken||permit->main!=p.address||
               permit->side!=p.movedOwner.address||permit->codec!=p.movedOwner.codec||
               !preparedMove||!locked(p.bank,p.set,p.tile)||!locked(p.bank,p.set,p.moveTile)||t.mode!=HS)
                throw std::runtime_error("migration transfer lacks protected identity / reservations");
            auto &destination=tile(p.bank,p.set,p.moveTile);
            const auto &target=p.migrationSide?t.side:t.main;
            const auto &moving=p.migrationSide?t.main:t.side;
            if(target.address!=p.address||moving.address!=p.movedOwner.address||moving.codec!=p.movedOwner.codec||
               destination.mode!=E||!destination.soft.valid||destination.soft.read(stats.eccCorrected)!=*preparedMove)
                throw std::runtime_error("migration destination not physically committed");
            Owner targetOld=target;destination.main=p.movedOwner;destination.side={};destination.mode=S;destination.probation=false;
            t.main=targetOld;t.side={};t.mode=p.migrationSide?S:H;t.probation=false;
            permit->consumed=true;++stats.exits;break;
          }
          case Op::ReadS: {t.soft.read(stats.eccCorrected);++stats.rs;break;}
          case Op::ReadH: {t.hard.read(stats.eccCorrected);++stats.rh;break;}
          case Op::DropSide:
            if(t.mode==HS) {
                if(usePrediction&&p.main.valid&&p.main.address==t.main.address)
                    predictor.endSharing(p.bank,t.main.address,
                        actualCycle.value_or(p.stamp+s.start+s.duration));
                else if(usePrediction)predictor.censor(p.bank,t.main.address);
                t.mode=H;++stats.exits;
            }
            t.side={};break;
          case Op::Evict: break; // adapter waits for dirty responsibility transfer
          case Op::WriteH:
            if(p.promoteSingle){
                if(t.mode!=S||!t.main.valid||t.side.valid||!locked(p.bank,p.set,p.tile)||
                   !permit||permit->consumed||!p.restoreToken||permit->token!=p.restoreToken||
                   permit->main!=p.address||permit->side!=t.main.address||permit->codec!=t.main.codec||
                   p.mode!=HS||p.main.address!=t.main.address||p.other.address!=p.address)
                    throw std::runtime_error("promotion H lacks protected old S permit");
                permit->consumed=true;
            }
            if(t.side.valid) {
                if(!p.restoreSibling||!p.restoreToken||!permit||permit->consumed||
                   permit->token!=p.restoreToken||permit->main!=t.main.address||
                   permit->side!=t.side.address||permit->codec!=t.side.codec||
                   p.mode!=HS||!p.other.valid||p.other.address!=t.side.address)
                    throw std::runtime_error("STRICT: live sibling lacks native protected permit");
                permit->consumed=true;
            }
            if(preparedEcc)t.hard={s.bytes,*preparedEcc,true};else t.hard.write(s.bytes);
            t.soft.valid=false;++stats.wh;t.hheat=std::min(3u,unsigned(t.hheat)+1);break;
          case Op::WriteS:
            if(preparedEcc)t.soft={s.bytes,*preparedEcc,true};else t.soft.write(s.bytes);
            ++stats.ws;t.sheat=std::min(3u,unsigned(t.sheat)+1);break;
          case Op::Commit:
            if(p.deferredDelta)throw std::runtime_error("commit before deferred delta resolution");
            {uint64_t committed=actualCycle.value_or(p.stamp+p.cycles);
            // Plans may be rejected / cancelled before destructive execution.
            // Publish policy history in actual commit order, never at SELECT.
            unsigned idx=p.bank*cfg.sets+p.set;
            if(p.advanceCursor)cursors[idx]=p.tile+1;
            if(p.advancePhase)++phases[idx];
            if(usePrediction&&predictor.isClocked()&&p.deltaAttempt)
                predictor.deltaResult(p.bank,p.address,p.main.delta,committed);
            if(usePrediction&&p.release&&t.mode==HS&&p.mode==H&&p.main.address==t.main.address)
                predictor.endSharing(p.bank,t.main.address,committed);
            if(p.promoteSingle&&(!permit||!permit->consumed||permit->token!=p.restoreToken||
               permit->main!=p.address||permit->side!=p.main.address||permit->codec!=p.main.codec||
               t.mode!=S||t.main.address!=p.main.address||!t.hard.valid||!t.soft.valid||
               !locked(p.bank,p.set,p.tile)))
                throw std::runtime_error("promotion committed without protected physical H/S");
            if(p.restoreSibling&&(!t.soft.valid||!t.side.valid||t.side.address!=p.other.address))
                throw std::runtime_error("commit before sibling restoration");
            if(p.migrateSibling){
                const auto &destination=tile(p.bank,p.set,p.moveTile);
                if(!destination.main.valid||destination.main.address!=p.movedOwner.address||
                   destination.mode!=S||!destination.soft.valid||t.side.valid)
                    throw std::runtime_error("migration source committed before responsibility transfer");
            }
            if(!p.restoreSibling&&!p.migrateSibling&&!p.promoteSingle)for(auto &v:p.victims) {if(usePrediction)predictor.censor(p.bank,v.address);++stats.evictions;}
            if(t.mode!=HS&&p.mode==HS) {++stats.sharing;
                if(usePrediction)predictor.observe(p.bank,p.main.address,true,committed);
                if(p.probe)probeDeadline[p.bank]=committed+2048;}
            if(t.mode==HS&&p.mode!=HS)++stats.exits;
            t.main=p.main;t.side=p.other;t.mode=p.mode;t.probation=p.probation;
            if(p.flush){
                if(p.mode!=E||p.main.valid||p.other.valid)throw std::runtime_error("flush retained an owner");
                t.hard.valid=false;t.soft.valid=false;
            }
            if(usePrediction&&p.newOwner)predictor.observe(p.bank,p.address,false,committed);
            break;}
          case Op::ReuseTouch: {
            if(!cfg.reuseTracking||p.write||!locked(p.bank,p.set,p.tile))
                throw std::runtime_error("reuse update without timed reserved demand read");
            auto &owner=p.side?t.side:t.main;
            if(!owner.valid||owner.address!=p.address)throw std::runtime_error("reuse update identity changed");
            owner.reuse=std::min(3u,unsigned(owner.reuse)+1);break;
          }
          case Op::EccDecode:case Op::Decode:case Op::DecodeDelta:case Op::PatchEncode:case Op::EccEncode:
          case Op::PatchXor:case Op::DeltaXor:
            break; // Functional run uses immediate codecs; timing adapter performs these stages.
        }
    }
    void run(const Plan &p) {
        if(p.restoreSibling||p.migrateSibling||p.pressureShare||p.flush)throw std::runtime_error("retained owner or flush requires native protected scheduler");
        // Functional callers must resolve before any destructive program, not
        // discover an unresolved zero-filled target only at the final commit.
        if(p.deferredDelta)throw std::runtime_error("functional run of unresolved delta plan");
        for(auto &s:p.steps) execute(p,s);validate();
    }
    void validate() const {
        for(unsigned b=0;b<cfg.banks;b++)for(unsigned s=0;s<cfg.sets;s++) {
            unsigned extra=0;std::vector<uint64_t> seen;
            for(unsigned i=0;i<cfg.ways;i++) {const auto &t=tiles[at(b,s,i)];
                auto require=[](bool ok){if(!ok)throw std::runtime_error("ownership invariant");};
                require((t.mode==E)==!t.main.valid);require((t.mode==HS)==t.side.valid);
                require(t.mode==E || (t.mode==S?t.soft.valid:t.hard.valid));
                require(t.mode!=P || t.soft.valid);
                for(auto &o:{t.main,t.side})if(o.valid) {require(bank(o.address)==b&&set(o.address)==s);
                    require(o.codec<=4||o.codec==15||(cfg.implicit32&&o.codec==5));
                    require(std::find(seen.begin(),seen.end(),o.address)==seen.end());seen.push_back(o.address);}
                extra+=t.side.valid;
            }
            if(extra>cfg.extra)throw std::runtime_error("sidecar overcommit");
        }
    }
    bool quiescent() const {
        for(auto bits:busyTiles)if(bits)return false;
        for(auto bits:pendingSides)if(bits)return false;
        for(auto bits:pendingProbation)if(bits)return false;
        for(auto probe:pendingProbe)if(probe!=-1)return false;
        return true;
    }
    void resetMetrics(){stats={};predictor.resetMetrics();}
    std::vector<uint8_t> saveState() const {
        if(!quiescent())throw std::runtime_error("checkpoint requires drained tile / admission reservations");
        validate();StateWriter w(cfg.implicit32?2:1);
        for(auto v:{cfg.banks,cfg.sets,cfg.ways,cfg.extra,cfg.rs,cfg.rh,cfg.wh,cfg.ws,cfg.externalBankBits})w.u64(v);
        w.boolean(cfg.hybrid);w.boolean(cfg.delta);w.boolean(cfg.predictor);
        auto owner=[&](const Owner&o){w.boolean(o.valid);w.boolean(o.dirty);w.boolean(o.delta);w.u64(o.address);w.byte(o.codec);w.byte(o.writes);};
        auto domain=[&](const Domain&d){w.raw(d.bytes);w.raw(d.ecc);w.boolean(d.valid);};
        for(const auto&t:tiles){domain(t.hard);domain(t.soft);owner(t.main);owner(t.side);w.byte(t.mode);
            w.boolean(t.probation);w.byte(t.hheat);w.byte(t.sheat);}
        for(auto v:cursors)w.u64(v);for(auto v:phases)w.u64(v);for(auto v:probeDeadline)w.u64(v);
        for(auto m:{&Counters::hits,&Counters::misses,&Counters::wh,&Counters::ws,&Counters::rs,&Counters::rh,
            &Counters::sharing,&Counters::exits,&Counters::evictions,&Counters::deltaSuccess,&Counters::deltaFail,&Counters::eccCorrected})w.u64(stats.*m);
        predictor.writeState(w);
        // Version the two predictor-free policies distinctly, including the
        // disabled-only fallback. Enabled-policy snapshots retain their layout.
        if(cfg.hybrid&&!cfg.predictor)
            w.u64(cfg.local?0x4c4f43414c503031ULL:0x4e4f505245443031ULL); // LOCALP01 / NOPRED01
        if(cfg.reuseTracking){
            w.u64(0x5245555345303032ULL); // REUSE002 includes committed-update evidence.
            for(const auto &t:tiles){w.byte(t.main.reuse);w.byte(t.side.reuse);}
        }
        return w.finish();
    }
    void restoreState(const std::vector<uint8_t>&blob) {
        if(!quiescent())throw std::runtime_error("restore requires drained destination");
        StateReader r(blob,cfg.implicit32?2:1);
        for(auto v:{cfg.banks,cfg.sets,cfg.ways,cfg.extra,cfg.rs,cfg.rh,cfg.wh,cfg.ws,cfg.externalBankBits})
            if(r.u64()!=v)throw std::runtime_error("checkpoint manager geometry / latency mismatch");
        if(r.boolean()!=cfg.hybrid||r.boolean()!=cfg.delta||r.boolean()!=cfg.predictor)
            throw std::runtime_error("checkpoint manager policy mismatch");
        // Parse/validate a fresh object before mutating the destination.
        Manager fresh(cfg);fresh.predictor.enableClocked(predictor.isClocked());
        auto owner=[&](){Owner o;o.valid=r.boolean();o.dirty=r.boolean();o.delta=r.boolean();o.address=r.u64();o.codec=r.byte();o.writes=r.byte();
            if(o.valid&&((o.address&63)||(o.address>>48)||o.writes>3||!(o.codec<=4||o.codec==15||(cfg.implicit32&&o.codec==5))))
                throw std::runtime_error("invalid checkpoint owner");return o;};
        auto domain=[&](Domain&d){r.raw(d.bytes);r.raw(d.ecc);d.valid=r.boolean();};
        for(auto&t:fresh.tiles){domain(t.hard);domain(t.soft);t.main=owner();t.side=owner();
            t.mode=Mode(r.byte());t.probation=r.boolean();t.hheat=r.byte();t.sheat=r.byte();
            if(t.mode>HS||t.hheat>3||t.sheat>3||(t.probation&&t.mode!=H)||t.side.delta||
                (t.mode==HS&&(!t.soft.valid||t.main.codec==15||t.side.codec==15))||
                ((t.mode==H||t.mode==S)&&t.main.codec==15)||
                (t.main.delta&&(t.mode!=P||t.main.codec==15||!cfg.delta))||
                (t.mode==P&&!t.main.delta&&t.main.codec!=15))throw std::runtime_error("invalid checkpoint tile metadata");}
        for(auto&v:fresh.cursors)v=r.integer(cfg.ways);for(auto&v:fresh.phases)v=r.integer();for(auto&v:fresh.probeDeadline)v=r.u64();
        for(auto m:{&Counters::hits,&Counters::misses,&Counters::wh,&Counters::ws,&Counters::rs,&Counters::rh,
            &Counters::sharing,&Counters::exits,&Counters::evictions,&Counters::deltaSuccess,&Counters::deltaFail,&Counters::eccCorrected})fresh.stats.*m=r.u64();
        fresh.predictor.readState(r);
        if(cfg.hybrid&&!cfg.predictor&&r.u64()!=
           (cfg.local?0x4c4f43414c503031ULL:0x4e4f505245443031ULL))
            throw std::runtime_error("checkpoint predictor-free policy version mismatch");
        if(cfg.reuseTracking){
            if(r.u64()!=0x5245555345303032ULL)throw std::runtime_error("checkpoint reuse metadata version mismatch");
            for(auto &t:fresh.tiles){t.main.reuse=r.byte();t.side.reuse=r.byte();
                if(t.main.reuse>3||t.side.reuse>3)throw std::runtime_error("invalid checkpoint reuse counter");}
        }
        r.end();fresh.validate();*this=std::move(fresh);
    }
};
} // namespace pact

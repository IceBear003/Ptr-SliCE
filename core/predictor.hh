#pragma once
#include "codec.hh"
#include "sample_store.hh"
#include <optional>

namespace pact {
struct Prediction {uint8_t write=3,hazard=4,fit=3,support=0;};
// Both the functional oracle and the clocked implementation use the same
// 52 meaningful bits in a protected 64-bit SRAM word. Clocked policy reads
// must use submit/take; query() deliberately rejects zero-cycle bypasses.
class Predictor {
    struct Word {uint64_t data=0;uint8_t check=0;};
    struct Record {uint64_t region=0;bool valid=false;Prediction p;uint8_t epoch=0;};
    enum Kind {Query=0,Train=1,Sweep=2};
    struct Request {uint64_t region=0;unsigned token=0,event=0;uint8_t epoch=0;};
    struct Operation {Kind kind;Request request;unsigned index;Word word;uint64_t start,done;};
    struct Result {unsigned token;Prediction prediction;};
    struct Bank {
        std::array<Word,256> words{};SampleStore samples;
        std::optional<Request> query,training;
        std::optional<Operation> operation,issued,completed;
        std::optional<Result> result;
        unsigned sweepCursor=0;bool sweepPending=false;
    };
    std::vector<Bank> banks;
    bool clocked=false;
    static unsigned index(uint64_t page) {return (page^(page>>8)^(page>>16))&255;}
    static Record unpack(uint64_t v) {
        Record r;r.region=v&((uint64_t(1)<<36)-1);r.valid=(v>>36)&1;
        r.p.write=(v>>37)&7;r.p.hazard=(v>>40)&7;r.p.fit=(v>>43)&7;
        r.p.support=(v>>46)&3;r.epoch=(v>>48)&15;return r;
    }
    static Word pack(const Record &r) {
        uint64_t v=r.region|(uint64_t(r.valid)<<36)|(uint64_t(r.p.write)<<37)|
            (uint64_t(r.p.hazard)<<40)|(uint64_t(r.p.fit)<<43)|
            (uint64_t(r.p.support)<<46)|(uint64_t(r.epoch)<<48);
        return {v,eccEncode(v)};
    }
    Record read(Word w) {
        try {return unpack(eccDecode(w.data,w.check,stats.corrected));}
        catch(const std::runtime_error &) {++stats.uncorrectable;return {};}
    }
    static void age(Record &r,uint64_t cycle) {
        uint8_t current=(cycle/16384)&15;
        if(r.valid&&r.epoch!=current) {
            auto toward=[](uint8_t v,unsigned n){return uint8_t(v<n?v+1:v>n?v-1:v);};
            r.p.write=toward(r.p.write,3);r.p.hazard=toward(r.p.hazard,4);
            r.p.fit=toward(r.p.fit,3);if(r.p.support)--r.p.support;r.epoch=current;
        }
    }
    static void apply(Record &r,unsigned event) {
        auto &p=r.p;
        if(event==0||event==3) {if(p.write)--p.write;
            if(event==3&&p.hazard)--p.hazard;
            p.support=std::min(3u,unsigned(p.support)+1);}
        if(event==1||event==2) {p.write=std::min(7u,unsigned(p.write)+2);
            if(event==2)p.hazard=std::min(7u,unsigned(p.hazard)+2);}
        if(event==4)p.fit=std::min(7u,unsigned(p.fit)+1);
        if(event==5)p.fit=p.fit>1?p.fit-2:0;
    }
    void training(unsigned bank,uint64_t address,unsigned event,uint64_t cycle) {
        auto &b=banks.at(bank);Request request{address>>12,0,event,uint8_t((cycle/16384)&15)};
        if(!clocked) {
            auto &w=b.words[index(request.region)];auto r=read(w);
            if(!r.valid||r.region!=request.region)r={request.region,true,{},uint8_t((cycle/16384)&15)};
            age(r,cycle);apply(r,event);w=pack(r);return;
        }
        if(b.training) {
            // Prefer a new adverse outcome over a queued favorable one.
            bool adverse=event==1||event==2||event==5;
            bool oldPositive=b.training->event==0||b.training->event==3||b.training->event==4;
            ++stats.dropped;
            if(adverse&&oldPositive)b.training=request;
        }else b.training=request;
    }
  public:
    struct Metrics {uint64_t queries=0,trains=0,sweeps=0,dropped=0,aliasDropped=0,
        corrected=0,uncorrectable=0,sampleDropped=0,queryBlocked=0,epochDropped=0;};
    struct Trace {unsigned kind,index,token;uint64_t region,start,done;};
    Metrics stats;
    explicit Predictor(unsigned count):banks(count) {}
    unsigned allocatedBanks() const {return banks.size();}
    void enableClocked(bool value=true) {clocked=value;}
    bool isClocked() const {return clocked;}
    Prediction query(unsigned bank,uint64_t address,uint64_t cycle) {
        if(clocked)throw std::runtime_error("zero-cycle predictor query in clocked mode");
        retire(bank,cycle);
        uint64_t page=address>>12;auto &w=banks.at(bank).words[index(page)];auto r=read(w);
        if(!r.valid||r.region!=page)r={page,true,{},uint8_t((cycle/16384)&15)};
        age(r,cycle);w=pack(r);return r.p;
    }
    bool submit(unsigned bank,uint64_t address,unsigned token) {
        if(!clocked)throw std::runtime_error("asynchronous query in functional mode");
        auto &b=banks.at(bank);if(b.query){++stats.queryBlocked;return false;}
        b.query=Request{address>>12,token,0};return true;
    }
    std::optional<Prediction> take(unsigned bank,unsigned token) {
        auto &b=banks.at(bank);if(!b.result||b.result->token!=token)return {};
        auto value=b.result->prediction;b.result.reset();return value;
    }
    // Completion and sampling run before ordinary controller events. Arbitration
    // runs after them, so queries produced at an edge outrank queued training.
    void beginCycle(uint64_t cycle) {
        for(unsigned id=0;id<banks.size();id++) {
            auto &b=banks[id];b.issued.reset();b.completed.reset();
            if(b.operation&&b.operation->done==cycle) {
                auto op=*b.operation;auto r=read(op.word);age(r,cycle);
                bool matched=r.valid&&r.region==op.request.region;
                if(op.kind==Query) {
                    if(!matched)r={op.request.region,true,{},uint8_t((cycle/16384)&15)};
                    if(b.result)throw std::runtime_error("predictor result overflow");
                    b.result=Result{op.request.token,r.p};++stats.queries;
                }else if(op.kind==Train) {
                    if(op.request.epoch!=((cycle/16384)&15))++stats.epochDropped;
                    else if(matched){apply(r,op.request.event);++stats.trains;}
                    else ++stats.aliasDropped;
                }else ++stats.sweeps;
                b.words[op.index]=pack(r);b.completed=op;b.operation.reset();
            }
            if(b.training&&b.training->epoch!=((cycle/16384)&15)) {
                ++stats.epochDropped;b.training.reset();
            }
            if(cycle%64==0)b.sweepPending=true;
            b.samples.process(cycle,{},[&](uint64_t address,unsigned event){training(id,address,event,cycle);});
        }
    }
    void endCycle(uint64_t cycle) {
        for(auto &b:banks) {
            if(b.operation)continue;
            Kind kind;Request request;unsigned idx;
            if(b.sweepPending) {
                kind=Sweep;idx=b.sweepCursor;b.sweepCursor=(b.sweepCursor+1)%256;
                b.sweepPending=false;
            }else if(b.query&&!b.result) {
                kind=Query;request=*b.query;idx=index(request.region);b.query.reset();
            }else if(b.training) {
                kind=Train;request=*b.training;idx=index(request.region);b.training.reset();
            }else continue;
            b.operation=Operation{kind,request,idx,b.words[idx],cycle,cycle+2};b.issued=b.operation;
        }
    }
    std::optional<Trace> issued(unsigned bank) const {
        const auto &op=banks.at(bank).issued;if(!op)return {};
        return Trace{unsigned(op->kind),op->index,op->request.token,op->request.region,op->start,op->done};
    }
    std::optional<Trace> completed(unsigned bank) const {
        const auto &op=banks.at(bank).completed;if(!op)return {};
        return Trace{unsigned(op->kind),op->index,op->request.token,op->request.region,op->start,op->done};
    }
    void retire(unsigned bank,uint64_t cycle) {
        if(clocked)return;
        banks.at(bank).samples.retireFunctional(cycle,[&](uint64_t address,unsigned event){training(bank,address,event,cycle);});
    }
    void observe(unsigned bank,uint64_t address,bool shared,uint64_t cycle) {
        retire(bank,cycle);
        auto &samples=banks.at(bank).samples;auto before=samples.stats.dropped;
        SampleStore::Events e;if(shared)e.observeShared=address;else e.observe=address;
        samples.process(cycle,e,[&](uint64_t a,unsigned event){training(bank,a,event,cycle);},false);
        stats.sampleDropped+=samples.stats.dropped-before;
    }
    void update(unsigned bank,uint64_t address,uint64_t cycle) {
        retire(bank,cycle);SampleStore::Events e;e.update=address;
        banks.at(bank).samples.process(cycle,e,[&](uint64_t a,unsigned event){training(bank,a,event,cycle);},false);
    }
    void deltaResult(unsigned bank,uint64_t address,bool fit,uint64_t cycle) {training(bank,address,fit?4:5,cycle);}
    // A real dirty private-owner recall is observable even when the LLC
    // residency sample has already been censored by victim selection. Treat
    // dirty responsibility as an adverse hint, not an exact bit-change count
    // or permission proof; use the SAME bounded two-cycle training port.
    void privateDirtyRecall(unsigned bank,uint64_t address,uint64_t cycle) {training(bank,address,1,cycle);}
    void censor(unsigned bank,uint64_t address) {
        banks.at(bank).samples.censor(address);
    }
    void endSharing(unsigned bank,uint64_t address,uint64_t cycle) {
        retire(bank,cycle);
        SampleStore::Events e;e.endShared=address;
        banks.at(bank).samples.process(cycle,e,[&](uint64_t a,unsigned event){training(bank,a,event,cycle);},false);
    }
    SampleStore::Metrics sampleMetrics() const {
        SampleStore::Metrics result;
        for(const auto &b:banks){result.corrected+=b.samples.stats.corrected;result.uncorrectable+=b.samples.stats.uncorrectable;
            result.dropped+=b.samples.stats.dropped;result.gapCensored+=b.samples.stats.gapCensored;}
        return result;
    }
    bool sampleLive(unsigned bank,unsigned slot) const {return banks.at(bank).samples.live(slot);}
    void injectSampleBit(unsigned bank,unsigned slot,unsigned bit) {banks.at(bank).samples.injectBit(slot,bit);}
    void injectBit(unsigned bank,unsigned idx,unsigned bit) {
        if(bit>=72)throw std::invalid_argument("predictor ECC bit");
        auto &w=banks.at(bank).words.at(idx);
        if(bit<64)w.data^=uint64_t(1)<<bit;else w.check^=uint8_t(1u<<(bit-64));
    }
    void resetMetrics(){stats={};for(auto&b:banks)b.samples.stats={};}
    void writeState(StateWriter&w) const {
        w.u64(banks.size());w.boolean(clocked);
        auto request=[&](const Request&q){w.u64(q.region);w.u64(q.token);w.u64(q.event);w.byte(q.epoch);};
        auto operation=[&](const std::optional<Operation>&op){w.boolean(op.has_value());if(!op)return;
            w.u64(op->kind);request(op->request);w.u64(op->index);w.u64(op->word.data);w.byte(op->word.check);w.u64(op->start);w.u64(op->done);};
        for(const auto&b:banks){
            for(const auto&word:b.words){w.u64(word.data);w.byte(word.check);}
            b.samples.writeState(w);
            for(const auto&q:{b.query,b.training}){w.boolean(q.has_value());if(q)request(*q);}
            operation(b.operation);operation(b.issued);operation(b.completed);
            w.boolean(b.result.has_value());if(b.result){w.u64(b.result->token);w.byte(b.result->prediction.write);
                w.byte(b.result->prediction.hazard);w.byte(b.result->prediction.fit);w.byte(b.result->prediction.support);}
            w.u64(b.sweepCursor);w.boolean(b.sweepPending);
        }
        for(auto m:{&Metrics::queries,&Metrics::trains,&Metrics::sweeps,&Metrics::dropped,&Metrics::aliasDropped,
            &Metrics::corrected,&Metrics::uncorrectable,&Metrics::sampleDropped,&Metrics::queryBlocked,&Metrics::epochDropped})w.u64(stats.*m);
    }
    void readState(StateReader&r) {
        if(r.u64()!=banks.size()||r.boolean()!=clocked)throw std::runtime_error("checkpoint predictor configuration mismatch");
        auto request=[&](){Request q;q.region=r.u64();q.token=r.integer();q.event=r.integer(5);q.epoch=r.byte();
            if(q.region>>36||q.epoch>15)throw std::runtime_error("invalid checkpoint predictor request");return q;};
        auto operation=[&]()->std::optional<Operation>{if(!r.boolean())return {};
            auto kind=Kind(r.integer(2));auto q=request();unsigned index=r.integer(255);
            Word word{r.u64(),r.byte()};uint64_t start=r.u64(),done=r.u64();
            if(done<start||done-start!=2||(kind!=Sweep&&index!=Predictor::index(q.region)))
                throw std::runtime_error("invalid checkpoint predictor operation");
            return Operation{kind,q,index,word,start,done};};
        for(auto&b:banks){
            for(auto&word:b.words){word.data=r.u64();word.check=r.byte();}
            b.samples.readState(r);
            if(r.boolean())b.query=request();else b.query.reset();
            if(r.boolean())b.training=request();else b.training.reset();
            b.operation=operation();b.issued=operation();b.completed=operation();
            if(r.boolean()){unsigned token=r.integer();Prediction p{r.byte(),r.byte(),r.byte(),r.byte()};
                if(p.write>7||p.hazard>7||p.fit>7||p.support>3)throw std::runtime_error("invalid checkpoint prediction");b.result=Result{token,p};}
            else b.result.reset();
            b.sweepCursor=r.integer(255);b.sweepPending=r.boolean();
        }
        for(auto m:{&Metrics::queries,&Metrics::trains,&Metrics::sweeps,&Metrics::dropped,&Metrics::aliasDropped,
            &Metrics::corrected,&Metrics::uncorrectable,&Metrics::sampleDropped,&Metrics::queryBlocked,&Metrics::epochDropped})stats.*m=r.u64();
    }
};
}

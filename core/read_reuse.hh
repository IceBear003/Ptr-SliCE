#pragma once
#include "codec.hh"
#include "state.hh"
#include <optional>

namespace pact {
// AOS-derived read sampler, NOT a complete AOS cache. Published: PC matching,
// read-only matches, sampled write placeholders, period 128, 512 x (32+5+2)
// prediction bits. The paper leaves maximum range, endpoints, hash, confidence
// update/threshold and implementation timing unspecified. These choices are
// explicit below; the confidence update follows the separate 2010 IbRDP code.
// No address is ever used as a PC. This component never selects array actions.
class ReadReuse {
  public:
    struct Config {
        unsigned period=128,maximum=4096,entries=512,lanes=8,confidence=2;
        bool operator==(const Config &v) const {
            return period==v.period&&maximum==v.maximum&&entries==v.entries&&
                lanes==v.lanes&&confidence==v.confidence;
        }
    };
    struct Input {bool read=false,pcValid=false;uint64_t pc=0;};
    struct Prediction {bool valid=false;uint8_t bucket=0,confidence=0;};
    struct Event {
        enum Kind {Scan,Invalidate,Insert,Query,TrainRead,TrainWrite,Complete};
        Kind kind;unsigned slot=0;uint32_t pc=0;uint8_t bucket=0,confidence=0;
        bool valid=false,censored=false;
    };
    struct Metrics {
        uint64_t accesses=0,reads=0,writes=0,noPC=0,matches=0,expirations=0,
            placeholders=0,queries=0,trusted=0,aliases=0,updates=0,cycles=0,
            sampleReads=0,sampleWrites=0,tableReads=0,tableWrites=0,corrected=0;
    } stats;
  private:
    struct Word {uint64_t data=0;uint8_t ecc=0;};
    struct Sample {uint32_t pc=0;bool valid=false;};
    struct Entry {uint32_t pc=0;uint8_t bucket=0,confidence=0;bool valid=false;};
    struct Training {uint32_t pc=0;uint8_t bucket=0;bool censored=false;};
    enum class Phase {Idle,Scan,Invalidate,Insert,Query,TrainRead,TrainWrite,Complete};
    Config cfg;std::vector<Word> samples,table;
    // Functional clocks are finite. Diagnostic totals are never consulted.
    unsigned clock=0,tail=0,scan=0,matched=0,trainingCount=0,trainingIndex=0;
    bool sampling=false,found=false;Sample oldest{};
    Input input{};Phase phase=Phase::Idle;Prediction result{};Entry update{};
    std::array<Training,2> training{};
    static bool power(unsigned v){return v&&!(v&(v-1));}
    static Word word(uint64_t data){return {data,eccEncode(data)};}
    uint64_t decodeWord(Word w,unsigned bits) {
        auto data=eccDecode(w.data,w.ecc,stats.corrected);
        if(data>>bits)throw std::runtime_error("read-reuse protected reserved bits");
        return data;
    }
    Sample readSample(unsigned i) {
        ++stats.sampleReads;auto v=decodeWord(samples.at(i),33);
        return {uint32_t(v),bool((v>>32)&1)};
    }
    Entry readEntry(unsigned i) {
        ++stats.tableReads;auto v=decodeWord(table.at(i),40);
        return {uint32_t(v),uint8_t((v>>32)&31),uint8_t((v>>37)&3),bool((v>>39)&1)};
    }
    void writeEntry(unsigned i,Entry e) {
        ++stats.tableWrites;table.at(i)=word(uint64_t(e.pc)|(uint64_t(e.bucket)<<32)|
            (uint64_t(e.confidence)<<37)|(uint64_t(e.valid)<<39));
    }
    void addTraining(uint32_t pc,unsigned bucket,bool censored) {
        if(trainingCount==training.size())throw std::runtime_error("read-reuse training overflow");
        training[trainingCount++]={pc,uint8_t(bucket),censored};
    }
    Phase afterSampler() const {return input.read&&input.pcValid?Phase::Query:
        trainingCount?Phase::TrainRead:Phase::Complete;}
    static unsigned bucket(unsigned distance) {
        // Upper endpoint of a logarithmic bucket; distance 1 has bucket zero.
        unsigned b=0;for(unsigned n=distance-1;n;n>>=1)++b;return b;
    }
  public:
    explicit ReadReuse(Config c):cfg(c) {
        if(!power(c.period)||!power(c.maximum)||c.maximum<c.period||c.maximum>(1u<<24)||
           c.maximum/c.period>1024||!power(c.entries)||c.entries>4096||
           !power(c.lanes)||c.lanes>32||c.confidence>3)
            throw std::invalid_argument("invalid finite read-reuse configuration");
        samples.resize(c.maximum/c.period);table.resize(c.entries);
    }
    const Config &config() const {return cfg;}
    unsigned sampleSlots() const {return samples.size();}
    unsigned accessClock() const {return clock;}
    unsigned nextSampleSlot() const {return tail;}
    bool busy() const {return phase!=Phase::Idle;}
    static unsigned index(uint32_t pc,unsigned entries) {
        return (pc^(pc>>9)^(pc>>18)^(pc>>27))&(entries-1);
    }
    bool accept(Input v) {
        if(busy())return false;
        if((!v.pcValid&&v.pc)||(!v.read&&v.pcValid))
            throw std::invalid_argument("read-reuse write/unavailable PC must be absent");
        input=v;scan=0;found=false;matched=0;oldest={};result={};
        trainingCount=trainingIndex=0;sampling=clock%cfg.period==0;phase=Phase::Scan;
        ++stats.accesses;if(v.read)++stats.reads;else ++stats.writes;
        if(!v.pcValid)++stats.noPC;return true;
    }
    // Each call is ONE service cycle. Each sample bank has one read OR write
    // per cycle; a striped scan reads at most one row in each bank. The table
    // has one shared read OR write port. A query precedes this access's training.
    // There is one transaction and at most TWO training records, no queue/map.
    std::vector<Event> step() {
        if(!busy())throw std::runtime_error("idle read-reuse service");
        ++stats.cycles;std::vector<Event> out;
        const auto pc=uint32_t(input.pc);
        switch(phase) {
          case Phase::Scan: {
            unsigned stop=std::min(scan+cfg.lanes,unsigned(samples.size()));
            for(;scan<stop;scan++) {
                auto s=readSample(scan);out.push_back({Event::Scan,scan,s.pc,0,0,s.valid});
                if(scan==tail)oldest=s;
                if(input.read&&input.pcValid&&s.valid&&s.pc==pc) {
                    if(found)throw std::runtime_error("duplicate live read-reuse PC sample");
                    found=true;matched=scan;
                }
            }
            if(scan==samples.size()) {
                if(found) {
                    unsigned age=(tail+samples.size()-matched-1)%samples.size();
                    addTraining(pc,bucket((age+1)*cfg.period),false);++stats.matches;
                }
                if(sampling&&oldest.valid&&(!found||matched!=tail)) {
                    // Right-censored observation, not a measured exact RRD.
                    addTraining(oldest.pc,bucket(cfg.maximum),true);++stats.expirations;
                }
                phase=found?Phase::Invalidate:sampling?Phase::Insert:afterSampler();
            }
            break;
          }
          case Phase::Invalidate:
            samples.at(matched)=word(0);++stats.sampleWrites;
            out.push_back({Event::Invalidate,matched,pc});
            phase=sampling?Phase::Insert:afterSampler();break;
          case Phase::Insert: {
            bool valid=input.read&&input.pcValid;
            samples.at(tail)=word(valid?uint64_t(pc)|(uint64_t(1)<<32):0);++stats.sampleWrites;
            out.push_back({Event::Insert,tail,valid?pc:0,0,0,valid});
            if(!valid)++stats.placeholders;tail=(tail+1)%samples.size();phase=afterSampler();break;
          }
          case Phase::Query: {
            auto slot=index(pc,cfg.entries);auto e=readEntry(slot);++stats.queries;
            bool match=e.valid&&e.pc==pc;
            result={match&&e.confidence>=cfg.confidence,e.bucket,e.confidence};
            if(!match)result={};if(result.valid)++stats.trusted;
            out.push_back({Event::Query,slot,pc,result.bucket,result.confidence,result.valid});
            phase=trainingCount?Phase::TrainRead:Phase::Complete;break;
          }
          case Phase::TrainRead: {
            const auto &t=training.at(trainingIndex);auto slot=index(t.pc,cfg.entries);
            update=readEntry(slot);
            out.push_back({Event::TrainRead,slot,update.pc,update.bucket,update.confidence,update.valid,t.censored});
            if(!update.valid||update.pc!=t.pc) {
                if(update.valid)++stats.aliases;
                update={t.pc,t.bucket,0,true};
            }else if(update.bucket==t.bucket)update.confidence=std::min(3u,unsigned(update.confidence)+1);
            else if(update.confidence)--update.confidence;
            else update.bucket=t.bucket;
            phase=Phase::TrainWrite;break;
          }
          case Phase::TrainWrite: {
            const auto &t=training.at(trainingIndex);auto slot=index(t.pc,cfg.entries);
            writeEntry(slot,update);++stats.updates;
            out.push_back({Event::TrainWrite,slot,update.pc,update.bucket,update.confidence,true,t.censored});
            phase=++trainingIndex<trainingCount?Phase::TrainRead:Phase::Complete;break;
          }
          case Phase::Complete:
            out.push_back({Event::Complete,0,pc,result.bucket,result.confidence,result.valid});
            clock=(clock+1)%cfg.maximum;phase=Phase::Idle;break;
          default:throw std::runtime_error("invalid read-reuse service phase");
        }
        return out;
    }
    Prediction prediction() const {
        if(busy())throw std::runtime_error("early read-reuse prediction");return result;
    }
    static const char *name(Event::Kind kind) {
        switch(kind){case Event::Scan:return "scan";case Event::Invalidate:return "invalidate";
        case Event::Insert:return "insert";case Event::Query:return "query";
        case Event::TrainRead:return "train-read";case Event::TrainWrite:return "train-write";
        case Event::Complete:return "complete";}throw std::runtime_error("invalid read-reuse event");
    }
    // Explicit raw/protected storage. These counts exclude controller/TBE/NoC
    // and per-line timestamp/EDR association, which are NOT implemented here.
    uint64_t rawArrayBits() const {return uint64_t(samples.size())*33+uint64_t(table.size())*40;}
    uint64_t protectedArrayBits() const {return uint64_t(samples.size()+table.size())*72;}
    void inject(bool sample,unsigned slot,unsigned bit) {
        if(busy()||bit>=72)throw std::runtime_error("invalid read-reuse fault injection");
        auto &w=(sample?samples:table).at(slot);
        if(bit<64)w.data^=uint64_t(1)<<bit;else w.ecc^=uint8_t(1u<<(bit-64));
    }
    void writeState(StateWriter &w) const {
        if(busy())throw std::runtime_error("read-reuse checkpoint must be idle");
        for(unsigned v:{cfg.period,cfg.maximum,cfg.entries,cfg.lanes,cfg.confidence,clock,tail})w.u64(v);
        for(const auto *array:{&samples,&table})for(auto word:*array){w.u64(word.data);w.byte(word.ecc);}
        for(auto m:{&Metrics::accesses,&Metrics::reads,&Metrics::writes,&Metrics::noPC,&Metrics::matches,
            &Metrics::expirations,&Metrics::placeholders,&Metrics::queries,&Metrics::trusted,&Metrics::aliases,
            &Metrics::updates,&Metrics::cycles,&Metrics::sampleReads,&Metrics::sampleWrites,&Metrics::tableReads,
            &Metrics::tableWrites,&Metrics::corrected})w.u64(stats.*m);
    }
    void readState(StateReader &r) {
        if(busy())throw std::runtime_error("restore over live read-reuse access");
        Config saved{r.integer(),r.integer(),r.integer(),r.integer(),r.integer()};
        if(!(cfg==saved))throw std::runtime_error("checkpoint read-reuse configuration differs");
        clock=r.integer(cfg.maximum-1);tail=r.integer(samples.size()-1);
        // There is an insertion at access zero, then every period accesses.
        unsigned expected=((clock+cfg.period-1)/cfg.period)%samples.size();
        if(tail!=expected)throw std::runtime_error("checkpoint read-reuse clock/tail differs");
        for(auto *array:{&samples,&table})for(auto &word:*array){word.data=r.u64();word.ecc=r.byte();}
        for(auto m:{&Metrics::accesses,&Metrics::reads,&Metrics::writes,&Metrics::noPC,&Metrics::matches,
            &Metrics::expirations,&Metrics::placeholders,&Metrics::queries,&Metrics::trusted,&Metrics::aliases,
            &Metrics::updates,&Metrics::cycles,&Metrics::sampleReads,&Metrics::sampleWrites,&Metrics::tableReads,
            &Metrics::tableWrites,&Metrics::corrected})stats.*m=r.u64();
        result={};
    }
};
}

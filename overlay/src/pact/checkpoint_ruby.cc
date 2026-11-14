#include "pact/checkpoint_ruby.hh"
#include "params/RubyCache.hh"
#include "mem/ruby/protocol/PACT_MLC_NATIVE/L1Cache_Entry.hh"
#include "mem/ruby/protocol/PACT_MLC_NATIVE/L2Cache_Entry.hh"
#include "mem/ruby/protocol/PACT_MLC_NATIVE/Directory_Entry.hh"
#include <algorithm>
#include <map>
#include <set>

namespace gem5::ruby {
using namespace PACT_MLC_NATIVE;
namespace {
struct Row {
    Addr address=0;unsigned set=0,way=0,state=0,permission=0;
    Tick access=0,lru=0;bool dirty=false,prefetch=false,dataPresent=false;
    uint8_t sharers=0;unsigned exclusive=0;
    pact::Line data{};
};
struct DirRow {Addr address;bool owned;};
struct Hole : AbstractCacheEntry {void print(std::ostream &out) const override {out<<"checkpoint restore hole";}};
const RubyCacheParams &cacheParams(const CacheMemory *cache){return static_cast<const RubyCacheParams&>(cache->params());}
bool stable(L1Cache_State state){return state==L1Cache_State_I||state==L1Cache_State_S||state==L1Cache_State_E||state==L1Cache_State_M;}
bool stable(L2Cache_State state){return state==L2Cache_State_M||state==L2Cache_State_SS||state==L2Cache_State_MT;}
}
PactCheckpointRubySystem::PactCheckpointRubySystem(const Params &p):RubySystem(p),ranges(p.ranges.begin(),p.ranges.end()){
    fatal("Three-level warm checkpoint adapter is not yet implemented; canonical bring-up uses RubySystem");
    fatal_if(ranges.empty()||p.block_size_bytes!=64,"Warm checkpoint requires explicit 64B memory ranges");
    for(const auto &range:ranges)fatal_if(range.interleaved()||(range.start()&63)||(range.size()&63),"Checkpoint ranges must be noninterleaved full lines");
}
bool PactCheckpointRubySystem::inRange(Addr address) const {
    return !(address&63)&&std::any_of(ranges.begin(),ranges.end(),[&](const AddrRange &r){return r.contains(address);});
}
void PactCheckpointRubySystem::bindCheckpoint(PactSliccGate *value,DirectoryMemory *dir){
    panic_if(gate||!value||!dir,"Bind one actual warm-checkpoint gate/directory");gate=value;directory=dir;
}
void PactCheckpointRubySystem::addCheckpointCache(CacheMemory *cache,bool llc){
    panic_if(!cache||std::any_of(caches.begin(),caches.end(),[&](const CacheBinding &b){return b.cache==cache;}),"Duplicate checkpoint cache");
    panic_if(cacheParams(cache).resourceStalls||!dynamic_cast<PactCheckpointLRU*>(cacheParams(cache).replacement_policy),
        "Warm checkpoint needs exact exposed LRU and inactive generic bank-resource model");
    caches.push_back({cache,llc});
}
std::vector<uint8_t> PactCheckpointRubySystem::capture() const {
    panic_if(!gate||!directory||caches.empty()||params().randomization,"Warm checkpoint binding/determinism incomplete");
    gate->requireFunctionalIdle();
    pact::StateWriter w(41);w.u64(clockPeriod());w.u64(params().block_size_bytes);w.u64(params().memory_size_bits);
    w.u64(ranges.size());for(const auto &range:ranges){w.u64(range.start());w.u64(range.size());}
    w.u64(caches.size());
    for(const auto &b:caches){
        auto cache=b.cache;auto policy=dynamic_cast<PactCheckpointLRU*>(cacheParams(cache).replacement_policy);
        std::vector<Row> rows;
        // Scan only at checkpoint, including Invalid retained tags that the
        // stock getAddressAtIdx hides. No permanent address-history registry.
        for(const auto &range:ranges)for(Addr a=range.start();a<range.end();a+=64){
            auto entry=cache->lookup(a);if(!entry)continue;
            panic_if(entry->m_locked!=-1||entry->getInHtmReadSet()||entry->getInHtmWriteSet(),"Checkpoint does not serialize LL/SC or HTM reservations");
            Row row;row.address=a;row.set=entry->getSet();row.way=entry->getWay();row.permission=entry->m_Permission;
            row.access=entry->getLastAccess();row.lru=policy->savedTick(*entry);
            if(b.llc){
                auto e=dynamic_cast<L2Cache_Entry*>(entry);panic_if(!e||!stable(e->m_CacheState),"Checkpoint has transient/wrong LLC entry");
                row.state=e->m_CacheState;row.dirty=e->m_Dirty;row.dataPresent=e->m_DataPresent;
                panic_if(row.dataPresent!=gate->cache->hasResident(a)||
                    (!row.dataPresent&&(!gate->exclusiveDataDrop||(e->m_CacheState!=L2Cache_State_MT&&!(gate->sharedDataDropEnabled&&e->m_CacheState==L2Cache_State_SS)))),
                    "Checkpoint tag-only custody / native presence mismatch");
                for(unsigned n=0;n<gate->cores;n++)if(e->m_Sharers.isElement(MachineID(MachineType_L1Cache,n)))row.sharers|=1u<<n;
                if(!row.dataPresent){
                    unsigned actual=0,writable=0;std::optional<pact::Line> latest;
                    for(auto peer:gate->functionalPeers)if(peer->getType()==MachineType_L1Cache){
                        auto perm=peer->getAccessPermission(a);
                        if(perm!=AccessPermission_Read_Only&&perm!=AccessPermission_Read_Write)continue;
                        actual|=1u<<peer->getVersion();writable+=perm==AccessPermission_Read_Write;
                        Packet p(std::make_shared<Request>(a,64,0,gate->functionalRequestor()),MemCmd::ReadReq);p.allocate();
                        peer->functionalRead(a,&p);pact::Line bytes;std::copy_n(p.getConstPtr<uint8_t>(),64,bytes.begin());
                        panic_if(latest&&*latest!=bytes,"Tag-only checkpoint private copies disagree");latest=bytes;
                    }
                    panic_if(!actual||actual!=row.sharers,"Tag-only checkpoint lost actual private custody");
                    if(e->m_CacheState==L2Cache_State_MT)panic_if(writable!=1||actual!=(1u<<e->m_Exclusive.getNum()),"Tag-only exclusive checkpoint owner mismatch");
                    else panic_if(writable,"Tag-only shared checkpoint has writable private owner");
                }
                if(e->m_CacheState==L2Cache_State_MT){panic_if(e->m_Exclusive.getType()!=MachineType_L1Cache||unsigned(e->m_Exclusive.getNum())>=gate->cores,"Checkpoint exclusive owner invalid");row.exclusive=e->m_Exclusive.getNum();}
            }else{
                auto e=dynamic_cast<L1Cache_Entry*>(entry);panic_if(!e||!stable(e->m_CacheState),"Checkpoint has transient/wrong L1 entry");
                row.state=e->m_CacheState;row.dirty=e->m_Dirty;row.prefetch=false;
                std::copy_n(e->m_DataBlk.getData(0,64),64,row.data.begin());
            }
            rows.push_back(row);
        }
        w.text(cache->name());w.boolean(b.llc);w.u64(cache->getNumBlocks());w.u64(cache->getCacheAssoc());w.u64(cacheParams(cache).start_index_bit);w.u64(rows.size());
        for(const auto &row:rows){w.u64(row.address);w.u64(row.set);w.u64(row.way);w.u64(row.permission);w.u64(row.state);w.u64(row.access);w.u64(row.lru);w.boolean(row.dirty);w.boolean(row.prefetch);w.byte(row.sharers);w.u64(row.exclusive);if(b.llc)w.boolean(row.dataPresent);else w.raw(row.data);}
    }
    std::vector<DirRow> dirs;
    for(const auto &range:ranges)for(Addr a=range.start();a<range.end();a+=64){
        gate->checkpointValidate(a);
        auto base=directory->lookup(a);if(!base)continue;
        auto e=dynamic_cast<Directory_Entry*>(base);panic_if(!e||(e->m_DirectoryState!=Directory_State_I&&e->m_DirectoryState!=Directory_State_M),"Checkpoint has transient/wrong directory entry");
        bool owned=e->m_DirectoryState==Directory_State_M;
        panic_if(owned&&(e->m_Owner.getType()!=MachineType_L2Cache||e->m_Owner.getNum()!=0),"Checkpoint requires one actual L2 owner");
        dirs.push_back({a,owned});
    }
    w.u64(dirs.size());for(const auto &row:dirs){w.u64(row.address);w.boolean(row.owned);}return w.finish();
}
void PactCheckpointRubySystem::restore(const std::vector<uint8_t> &bytes){
    pact::StateReader r(bytes,41);
    fatal_if(r.u64()!=clockPeriod()||r.u64()!=getBlockSizeBytes()||r.u64()!=getMemorySizeBits()||r.integer()!=ranges.size(),"Checkpoint Ruby geometry differs");
    for(const auto &range:ranges)fatal_if(r.u64()!=range.start()||r.u64()!=range.size(),"Checkpoint memory range differs");
    fatal_if(r.integer()!=caches.size(),"Checkpoint cache count differs");
    std::vector<std::vector<Row>> all;
    for(const auto &b:caches){
        auto cache=b.cache;unsigned assoc=cache->getCacheAssoc(),sets=cache->getNumBlocks()/assoc;
        fatal_if(r.text(1024)!=cache->name()||r.boolean()!=b.llc||r.u64()!=cache->getNumBlocks()||r.u64()!=assoc||r.u64()!=cacheParams(cache).start_index_bit,"Checkpoint cache geometry/name differs");
        unsigned count=r.integer(cache->getNumBlocks());std::vector<Row> rows;std::set<Addr> addresses;std::set<unsigned> positions;
        for(unsigned n=0;n<count;n++){
            Row row;row.address=r.u64();row.set=r.integer(sets-1);row.way=r.integer(assoc-1);row.permission=r.integer();row.state=r.integer();row.access=r.u64();row.lru=r.u64();row.dirty=r.boolean();row.prefetch=r.boolean();row.sharers=r.byte();row.exclusive=r.integer(gate->cores-1);if(b.llc)row.dataPresent=r.boolean();else r.raw(row.data);
            fatal_if(!inRange(row.address)||!addresses.insert(row.address).second||!positions.insert(row.set*assoc+row.way).second||
                ((row.address>>cacheParams(cache).start_index_bit)&(sets-1))!=row.set||row.access>curTick()||row.lru>curTick(),"Invalid checkpoint cache row");
            if(b.llc)fatal_if(!stable(L2Cache_State(row.state))||row.permission!=unsigned(L2Cache_State_to_permission(L2Cache_State(row.state))),"Invalid LLC permission/state");
            else fatal_if(!stable(L1Cache_State(row.state))||row.permission!=unsigned(L1Cache_State_to_permission(L1Cache_State(row.state))),"Invalid L1 permission/state");
            rows.push_back(row);
        }
        all.push_back(rows);
    }
    std::vector<DirRow> dirs;unsigned count=r.integer();std::set<Addr> seen;
    for(unsigned n=0;n<count;n++){DirRow row{r.u64(),r.boolean()};fatal_if(!inRange(row.address)||!seen.insert(row.address).second,"Invalid directory checkpoint row");dirs.push_back(row);}r.end();
    // Entire codec is parsed and checked before publishing restored entries.
    for(unsigned i=0;i<caches.size();i++){
        auto b=caches[i];auto cache=b.cache;unsigned assoc=cache->getCacheAssoc(),sets=cache->getNumBlocks()/assoc;
        auto policy=dynamic_cast<PactCheckpointLRU*>(cacheParams(cache).replacement_policy);
        std::map<unsigned,Row> positions;for(const auto &row:all[i])positions[row.set*assoc+row.way]=row;
        std::vector<Addr> holes;unsigned bits=0;while((1u<<bits)<sets)++bits;
        for(unsigned set=0;set<sets;set++)for(unsigned way=0;way<assoc;way++){
            auto it=positions.find(set*assoc+way);
            if(it==positions.end()){
                Addr address=(uint64_t(1)<<47)|(uint64_t(set)<<cacheParams(cache).start_index_bit)|(uint64_t(way+1)<<(cacheParams(cache).start_index_bit+bits));
                cache->allocate(address,new Hole);holes.push_back(address);continue;
            }
            auto &row=it->second;AbstractCacheEntry *entry;
            if(b.llc){auto e=new L2Cache_Entry;e->m_CacheState=L2Cache_State(row.state);e->m_Dirty=row.dirty;e->m_DataPresent=row.dataPresent;e->m_Exclusive=MachineID(MachineType_L1Cache,row.exclusive);entry=e;}
            else{auto e=new L1Cache_Entry;e->m_CacheState=L1Cache_State(row.state);e->m_Dirty=row.dirty;entry=e;}
            cache->allocate(row.address,entry);entry->m_Permission=AccessPermission(row.permission);entry->setLastAccess(row.access);policy->restoreTick(*entry,row.lru);
            // allocate() calls Entry.setRubySystem and initializes/clears
            // NetDest storage. Restore its actual bits only AFTER that call.
            if(b.llc){auto e=static_cast<L2Cache_Entry*>(entry);for(unsigned n=0;n<gate->cores;n++)if(row.sharers&(1u<<n))e->m_Sharers.add(MachineID(MachineType_L1Cache,n));}
            if(!b.llc)entry->getDataBlk().setData(row.data.data(),0,64);
            fatal_if(entry->getSet()!=row.set||entry->getWay()!=row.way,"Restored cache way mismatch");
        }
        for(Addr hole:holes)cache->deallocate(hole);
    }
    for(const auto &row:dirs){auto e=new Directory_Entry;e->m_DirectoryState=row.owned?Directory_State_M:Directory_State_I;e->m_Owner=MachineID(MachineType_L2Cache,0);directory->allocate(row.address,e);}
}
void PactCheckpointRubySystem::finishCheckpointBinding(){
    panic_if(!gate||!directory||caches.size()!=gate->cores*2+1,"Bind all actual private/LLC checkpoint caches");
    if(restored){restore(pending);pending.clear();}
}
void PactCheckpointRubySystem::memWriteback(){capture();ready=true;}
void PactCheckpointRubySystem::serialize(CheckpointOut &cp) const {
    panic_if(!ready,"Prepare actual drained protocol snapshot before checkpoint");
    ClockedObject::serialize(cp);paramOut(cp,"pact_coherent_state",pact::stateHex(capture()));
}
void PactCheckpointRubySystem::unserialize(CheckpointIn &cp){
    ClockedObject::unserialize(cp);std::string encoded;paramIn(cp,"pact_coherent_state",encoded);pending=pact::stateUnhex(encoded);restored=true;
}
}

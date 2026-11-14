#include "pact/cold_checkpoint_ruby.hh"
#include "pact/slicc_gate.hh"
#include "pact/mlc_cache.hh"
#include "mem/ruby/system/CacheRecorder.hh"
#include "mem/ruby/protocol/PACT_MLC_NATIVE/Directory_Controller.hh"
#include "mem/ruby/protocol/PACT_MLC_NATIVE/Directory_Entry.hh"
#include "sim/serialize.hh"
#include "sim/system.hh"
#include <algorithm>
#include <iostream>
#include <map>

namespace gem5::ruby {
namespace {constexpr uint64_t Contract=0x434f4c44334c3031ULL;}
PactColdRubySystem::PactColdRubySystem(const Params &p):RubySystem(p),ranges(p.ranges.begin(),p.ranges.end()) {
    fatal_if(ranges.empty()||p.block_size_bytes!=64||!p.expected_cores||!p.expected_banks,
             "Cold checkpoint requires explicit whole64B ranges and topology");
    for(const auto &r:ranges)fatal_if(r.interleaved()||(r.start()&63)||(r.size()&63),"Cold checkpoint ranges must be whole noninterleaved lines");
}
void PactColdRubySystem::bindColdController(AbstractController *c) {
    panic_if(bound||!c||c->params().ruby_system!=this||std::find(controls.begin(),controls.end(),c)!=controls.end(),"Invalid cold controller binding");
    controls.push_back(c);
}
void PactColdRubySystem::bindColdQueue(MessageBuffer *q) {
    panic_if(bound||!q||std::find(queues.begin(),queues.end(),q)!=queues.end(),"Invalid cold buffer binding");queues.push_back(q);
}
void PactColdRubySystem::bindColdGate(PactSliccGate *g) {
    panic_if(bound||!g||std::find(gates.begin(),gates.end(),g)!=gates.end(),"Invalid cold gate binding");gates.push_back(g);
}
void PactColdRubySystem::finishColdBinding() {
    panic_if(bound||controls.empty()||queues.empty(),"Bind every actual controller/buffer once");bound=true;
    // Ordinary upstream receivers start fresh. Native sources/receivers also
    // prove native state and all address permissions/TBEs below.
    if(restoredCold)validateEmpty("receiver-fresh");
}
void PactColdRubySystem::validateEmpty(const char *phase) const {
    panic_if(!bound||params().randomization,"Cold checkpoint binding/determinism incomplete");
    Tick before=curTick();std::map<MachineType,unsigned> count;
    for(auto c:controls)++count[c->getType()];
    panic_if(count[MachineType_L0Cache]!=params().expected_cores||count[MachineType_L1Cache]!=params().expected_cores||
             count[MachineType_L2Cache]!=params().expected_banks||count[MachineType_Directory]<params().expected_banks,
             "Cold checkpoint topology omits actual levels/banks");
    for(auto q:queues)panic_if(!q->isEmpty()||!q->isStallMapEmpty(),"Cold checkpoint has queued/stalled message: %s",q->name());
    // Reject native activity before CacheRecorder can ask the tag-only LLC
    // entry for a DataBlock. Native data reside in the physical endpoint.
    for(auto g:gates)g->assertColdCheckpointFresh();
    std::vector<RubyPort*> ports;
    CacheRecorder recorder(nullptr,0,ports,64,64);
    for(unsigned i=0;i<controls.size();++i)controls[i]->recordCacheTrace(i,&recorder);
    auto bytes=new uint8_t[4096];auto size=recorder.aggregateRecords(&bytes,4096);delete [] bytes;
    panic_if(size,"Cold checkpoint has actual cache records (%llu bytes); warm snapshots need their own implementation",size);
    // Producer is native so directory probes have a typed assertion-only
    // path. A receiver with no native gates was freshly constructed from the
    // validated producer marker, not warmed by a CacheRecorder replay.
    if(!restoredCold)panic_if(gates.size()!=params().expected_banks,"Cold source must bind all native banks");
    uint64_t checked=0;
    if(!gates.empty())for(auto c:controls) {
        auto dir=dynamic_cast<PACT_MLC_NATIVE::Directory_Controller*>(c);
        std::shared_ptr<Request> request=std::make_shared<Request>(0,64,0,Request::funcRequestorId);
        Packet probe(request,MemCmd::ReadReq);probe.pushSenderState(new PactColdProbe);
        for(const auto &range:ranges)for(Addr a=range.start();a<range.end();a+=64) {
            if(dir) {
                const auto &dp=static_cast<const PACT_MLC_NATIVE::Directory_Controller::Params&>(dir->params());
                bool here=false;for(const auto &r:dp.addr_ranges)here|=r.contains(a);
                if(!here)continue;
                // Unlike getDirectoryEntry(), lookup does not allocate a row.
                auto entry=dp.directory->lookup(a);
                if(entry) {
                    auto typed=dynamic_cast<PACT_MLC_NATIVE::Directory_Entry*>(entry);
                    panic_if(!typed||typed->m_DirectoryState!=PACT_MLC_NATIVE::Directory_State_I,"Cold checkpoint has directory ownership/transient metadata");
                }
                c->functionalRead(a,&probe); // public virtual, rejects any actual directory TBE
            } else {
                auto p=c->getAccessPermission(a);
                panic_if(p!=AccessPermission_NotPresent&&p!=AccessPermission_Invalid,"Cold checkpoint has resident/transient permission at %#x in %s",a,c->name());
            }
            ++checked;
        }
        delete probe.popSenderState();
    }
    panic_if(curTick()!=before,"Assertion-only cold validation advanced simulated time");
    std::cout<<"PACT_COLD_EMPTY {\"phase\":\""<<phase<<"\",\"tick\":"<<curTick()<<",\"cache_record_bytes\":0,\"controllers\":"<<controls.size()<<",\"queues\":"<<queues.size()<<",\"native_banks\":"<<gates.size()<<",\"address_permissions_checked\":"<<checked<<"}"<<std::endl;
}
void PactColdRubySystem::startup() {
    panic_if(getWarmupEnabled(),"Cold common start must never invoke warm cache replay");
    RubySystem::startup();
    std::cout<<"PACT_COLD_NO_REPLAY {\"tick\":"<<curTick()<<"}"<<std::endl;
}
void PactColdRubySystem::memWriteback() {validateEmpty("source-prepare");ready=true;}
void PactColdRubySystem::serialize(CheckpointOut &cp) const {
    panic_if(!ready,"Cold source not prepared");validateEmpty("source-serialize");
    // No upstream cooldown or warmup: zero resident records were proved.
    ClockedObject::serialize(cp);paramOut(cp,"pact_cold_contract",Contract);
    paramOut(cp,"pact_cold_clock",clockPeriod());paramOut(cp,"pact_cold_block",uint64_t(64));
    paramOut(cp,"pact_cold_ranges",unsigned(ranges.size()));
    for(unsigned i=0;i<ranges.size();++i){paramOut(cp,"pact_cold_start"+std::to_string(i),ranges[i].start());paramOut(cp,"pact_cold_size"+std::to_string(i),ranges[i].size());}
}
void PactColdRubySystem::unserialize(CheckpointIn &cp) {
    ClockedObject::unserialize(cp);uint64_t marker,period,block;unsigned n;
    paramIn(cp,"pact_cold_contract",marker);paramIn(cp,"pact_cold_clock",period);paramIn(cp,"pact_cold_block",block);paramIn(cp,"pact_cold_ranges",n);
    fatal_if(marker!=Contract||period!=clockPeriod()||block!=64||n!=ranges.size(),"Cold checkpoint contract/clock/ranges differ");
    for(unsigned i=0;i<n;++i){Addr start;uint64_t size;paramIn(cp,"pact_cold_start"+std::to_string(i),start);paramIn(cp,"pact_cold_size"+std::to_string(i),size);fatal_if(start!=ranges[i].start()||size!=ranges[i].size(),"Cold checkpoint address range differs");}
    restoredCold=true;
}
}

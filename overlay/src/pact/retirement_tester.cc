#include "pact/retirement_tester.hh"
#include "pact/write_info.hh"
#include "base/logging.hh"
#include "base/output.hh"
#include "sim/sim_exit.hh"
#include <algorithm>
#include <iostream>

namespace gem5 {
PactRetirementTester::PactRetirementTester(const PactRetirementTesterParams &p):ClockedObject(p),
    port(name()+".port",*this),memory(name()+".memory",*this),cache(p.cache),
    requestor(p.system->getRequestorId(this)),pairOnly(p.pair_only),ownerFirst(p.owner_first),holdFirstVictim(p.hold_first_victim),
    faultBit(p.fault_bit),negative(p.negative),issueEvent([this]{issue();},name()+".issue"){
    fatal_if(faultBit < -1||faultBit>=576,"Owner fault bit must be -1 or 0..575");
    events.open(simout.resolve(name()+".retirement-peer.csv"));
    events<<"phase,tick,address,token\n";
}
void PactRetirementTester::check(bool value,const char *message){++checks;panic_if(!value,"Retirement oracle: %s",message);}
void PactRetirementTester::note(const char *phase,Addr a,uint64_t token){
    events<<phase<<','<<curTick()<<','<<a<<','<<token<<'\n';events.flush();
}
pact::Line PactRetirementTester::bytes(unsigned n,bool small){
    pact::Line out{};
    for(unsigned i=0;i<64;i++)out[i]=small?uint8_t(n):uint8_t(37*i+19*n+i*i);
    return out;
}
Port &PactRetirementTester::getPort(const std::string &n,PortID id){
    if(n=="port")return port;if(n=="memory")return memory;
    return ClockedObject::getPort(n,id);
}
void PactRetirementTester::init(){
    ClockedObject::init();fatal_if(!port.isConnected()||!memory.isConnected(),"Connect both retirement tester ports");
    cache->bindRetirementClient(this);
}
void PactRetirementTester::startup(){
    auto write=[&](Addr a,unsigned revision,bool small,bool semantic=false,bool dirty=false,unsigned pause=0){
        program.push_back({a,true,semantic,dirty,bytes(revision,small),pause});
    };
    if(pairOnly){write(0,0,false);write(64,3,false,false,true);}
    else{
        // Two cold samples train region0; repeated updates train region1 hot.
        // The actual native predictor, encoder and allocator create H/S. No
        // force-share, injected directory state or placement override is used.
        // Separate cold deadlines: the real single-slot training queue must
        // not drop the second positive label behind the same aging sweep.
        write(0,0,true,false,false,64);write(64,0,true);write(4096,0,true);write(4160,0,true);
        write(4096,1,true,true,true);write(4096,2,true,true,true);
        write(4160,3,true,true,true,2100);
        write(4224,5,true,false,true);
    }
    write(targetAddress,17,false,true,true);
    program.push_back({0,false,false,false,{}});
    program.push_back({localVictim(),false,false,false,{}});
    // A clean fill must really match its backing image. Later dirty updates
    // stay cache-only until a real WB; do not seed them into backing for free.
    for(const auto &j:program)if(j.write)backing.try_emplace(j.address,j.data);
    schedule(issueEvent,clockEdge(Cycles(1)));
}
void PactRetirementTester::queue(JobKind kind,const Job &j){
    auto req=std::make_shared<Request>(j.address,64,0,requestor);
    if(j.write)req->setExtension(std::make_shared<PactWriteInfo>(j.semantic,j.dirty));
    auto p=new Packet(req,j.write?MemCmd::WriteReq:MemCmd::ReadReq);p->allocate();
    pact::Line desired=j.write?j.data:expected.at(j.address);
    if(j.write){std::copy(desired.begin(),desired.end(),p->getPtr<uint8_t>());expected[j.address]=desired;}
    p->pushSenderState(new State(kind,j.write,j.address,desired));outgoing.push_back(p);
    check(outgoing.size()<=3,"unbounded request-side test queue");send();
}
void PactRetirementTester::send(){
    if(blocked)return;
    while(!outgoing.empty()){
        auto p=outgoing.front();Addr a=p->getAddr();
        if(!port.sendTimingReq(p)){blocked=true;return;}
        outgoing.pop_front();++requests;note("native-issued",a);
    }
}
void PactRetirementTester::issue(){
    check(!pending,"main program polled a live native transaction");
    if(position==program.size()){finish();return;}
    pending=true;queue(JobKind::Main,program[position]);
}
bool PactRetirementTester::received(PacketPtr p){
    auto state=dynamic_cast<State*>(p->popSenderState());check(state!=nullptr,"missing frontend response identity");
    check(!p->isError()&&p->cmd==(state->write?MemCmd::WriteResp:MemCmd::ReadResp)&&p->getAddr()==state->address,
        "native response command/address/error");
    if(!state->write)for(unsigned i=0;i<64;i++)check(p->getConstPtr<uint8_t>()[i]==state->wanted[i],"full native latest-byte result");
    if(state->kind==JobKind::Probe){probeDone=true;note("older-read-complete",state->address);}
    else if(state->kind==JobKind::Progress){
        check(held&&!heldReturned,"unrelated tile failed to progress while WB ACK held");
        progressDone=true;note("unrelated-read-complete",state->address);
    }else{
        check(pending&&position<program.size(),"main response crossed its program slot");
        if(state->address==targetAddress){
            check(probeDone&&progressDone&&heldReturned&&remoteRetired,"target completed before retirement /WB handoff");
            rootFinished=true;
        }
        pending=false;++completed;unsigned pause=program[position++].pause;
        schedule(issueEvent,clockEdge(Cycles(pause+1)));
    }
    delete state;delete p;return true;
}
std::optional<std::vector<pact::VictimDrain::Resident>>
PactRetirementTester::retirementPreflight(unsigned slot,uint64_t token,uint64_t target,
                                         const std::vector<VictimInfo> &victims){
    check(!victims.empty()&&victims.size()<=2&&frozen.count(slot)==0,"invalid finite victim preflight");
    if(target==targetAddress&&!probeDone){
        ++preflightRejects;note("protocol-busy-reject",target,token);
        if(!probeScheduled){
            probeScheduled=true;
            // Independent older permission/data work needs this victim tile.
            // Reject must release the native reservation so it can complete.
            schedule(new EventFunctionWrapper([this]{
                queue(JobKind::Probe,{0,false,false,false,{}});
            },name()+".olderRead",true),clockEdge(Cycles(1)));
        }
        return std::nullopt;
    }
    std::vector<pact::VictimDrain::Resident> grant;
    for(const auto &v:victims){
        pact::VictimDrain::Resident r;r.address=v.address;
        // Intentionally report dirty=false: native must preserve its existing
        // responsibility. Only an actual remote reply may introduce new dirty.
        if(target==targetAddress&&v.address==0){r.owner=1;r.arrayCurrent=false;}
        else if(v.address==localVictim())r.sharers=(1u<<3)|(1u<<5);
        grant.push_back(r);
    }
    if(target==targetAddress){
        check(victims.size()==(pairOnly?1u:2u),"predictor did not create the required physical victim group");
        check(victims[0].address==0,"replacement cursor moved on a rejected plan");
        if(!pairOnly)check(victims[1].address==4224,"second H/S owner was not retired");
    }
    maxVictims=std::max(maxVictims,unsigned(victims.size()));
    check(frozen.size()<6,"protocol fixture exceeded six ordinary native transactions");
    frozen.emplace(slot,Frozen{token,target,grant});return grant;
}
void PactRetirementTester::retirementStart(unsigned slot,uint64_t token){
    const auto f=frozen.at(slot);check(f.token==token,"retirement start generation mismatch");
    for(const auto &r:f.victims){
        for(unsigned source=0;source<8;source++)if(r.sharers&(1u<<source)){
            unsigned delay=ownerFirst?(source==3?8:12):(source==3?2:4);
            schedule(new EventFunctionWrapper([this,slot,token,a=r.address,source]{
                ++invalidationAcks;note("ack-sent",a,token);cache->retirementAck(slot,token,a,source);
            },name()+".invalidationAck",true),clockEdge(Cycles(delay)));
        }
        if(r.owner){
            auto latest=expected.at(r.address);
            for(unsigned i=0;i<64;i++)latest[i]=uint8_t(91+17*i+i*i);
            expected[r.address]=latest;
            unsigned delay=ownerFirst?2:8;
            schedule(new EventFunctionWrapper([this,slot,token,a=r.address,latest]{
                ++ownerReplies;note("owner-sent",a,token);
                uint64_t actualToken=negative=="token"?token+1:token;
                unsigned source=negative=="source"?2:1;
                cache->retirementOwnerData(slot,actualToken,a,source,latest,true);
                if(negative=="duplicate")cache->retirementOwnerData(slot,token,a,1,latest,true);
                if(faultBit>=0||negative=="double"){
                    schedule(new EventFunctionWrapper([this,slot,token,a]{
                        if(negative=="double"){
                            cache->injectRetirementBit(slot,token,a,0);cache->injectRetirementBit(slot,token,a,1);
                        }else cache->injectRetirementBit(slot,token,a,unsigned(faultBit));
                        note("held-owner-fault",a,token);
                    },name()+".ownerFault",true),clockEdge(Cycles(2)));
                }
            },name()+".exclusiveReply",true),clockEdge(Cycles(delay)));
        }
    }
}
void PactRetirementTester::retirementFinish(unsigned slot,uint64_t token){
    const auto f=frozen.at(slot);check(f.token==token,"retirement finish generation mismatch");
    if(f.target==targetAddress){
        check(backing.at(0)==expected.at(0),"stale local victim overwrote latest owner data");
        if(!pairOnly)check(backing.at(4224)==expected.at(4224),"second dirty victim responsibility lost");
        check(heldReturned,"destructive permission preceded the actual held WriteResp");remoteRetired=true;
    }
    ++retirements;note("protocol-victims-removed",f.target,token);frozen.erase(slot);
}
bool PactRetirementTester::memoryRequest(PacketPtr p){
    check(p->getSize()==64&&!(p->getAddr()&63)&&
        (p->cmd==MemCmd::ReadReq||p->cmd==MemCmd::WriteReq),"malformed actual backing request");
    Addr a=p->getAddr();bool write=p->isWrite();
    if(write){
        for(unsigned i=0;i<64;i++)check(p->getConstPtr<uint8_t>()[i]==expected.at(a)[i],"backing WB used stale /wrong latest source");
        std::copy_n(p->getConstPtr<uint8_t>(),64,backing[a].begin());++memoryWrites;note("wb-accepted",a);
    }else{
        std::copy(backing[a].begin(),backing[a].end(),p->getPtr<uint8_t>());++memoryReads;note("backing-read",a);
    }
    bool hold=write&&!held&&!remoteRetired&&a==((pairOnly||holdFirstVictim)?Addr(0):Addr(4224));
    if(hold){
        held=true;note("wb-ack-held",a);
        schedule(new EventFunctionWrapper([this]{
            queue(JobKind::Progress,{64,false,false,false,{}});
        },name()+".progressRead",true),clockEdge(Cycles(1)));
    }
    p->makeResponse();
    schedule(new EventFunctionWrapper([this,p,a,hold]{
        if(hold){
            check(progressDone,"all native work blocked behind a held dirty ACK");heldReturned=true;
            if(negative=="command")p->cmd=MemCmd::ReadResp;
            if(negative=="address")p->setAddr(a+64);
            if(negative=="error")p->setBadCommand();
        }
        note("backing-response",a);check(memory.sendTimingResp(p),"native backing response unexpectedly rejected");
        // p and its senderState now belong to the native peer; do not use them.
    },name()+".backingReturn",true),clockEdge(Cycles(hold?80:16)));
    return true;
}
void PactRetirementTester::MemoryPort::recvRespRetry(){panic("Retirement oracle has no blocked memory response");}
Tick PactRetirementTester::MemoryPort::recvAtomic(PacketPtr){panic("Retirement oracle requires timing mode");}
void PactRetirementTester::functionalMemory(PacketPtr p){
    auto &word=backing[p->getAddr()&~Addr(63)];unsigned offset=p->getAddr()&63;
    check(offset+p->getSize()<=64,"functional test seed crosses a line");
    if(p->isRead())std::copy_n(word.begin()+offset,p->getSize(),p->getPtr<uint8_t>());
    else std::copy_n(p->getConstPtr<uint8_t>(),p->getSize(),word.begin()+offset);
    p->makeResponse();
}
void PactRetirementTester::finish(){
    check(negative.empty(),"negative retirement fixture unexpectedly succeeded");
    check(completed==program.size()&&outgoing.empty()&&frozen.empty()&&rootFinished&&preflightRejects>0,
        "incomplete native retirement program");
    check(ownerReplies==1&&memoryWrites>=2&&invalidationAcks>=2,"latest source /dirty /sharer coverage");
    std::cout<<"PACT_RETIREMENT_RESULT {\"status\":\"passed\",\"checks\":"<<checks
        <<",\"native_requests\":"<<requests<<",\"main_completed\":"<<completed
        <<",\"preflight_rejects\":"<<preflightRejects<<",\"max_victims\":"<<maxVictims
        <<",\"owner_replies\":"<<ownerReplies<<",\"invalidation_acks\":"<<invalidationAcks
        <<",\"memory_reads\":"<<memoryReads<<",\"memory_writes\":"<<memoryWrites
        <<",\"retirements\":"<<retirements<<",\"older_victim_read_progress\":true"
        <<",\"unrelated_read_while_wb_ack_held\":true,\"fault_bit\":"<<faultBit
        <<",\"scope\":\"actual native retirement gate; simulated permission peer, NOT Ruby /SLICC coherence\"}\n";
    exitSimLoop("PACT native retirement oracle passed");
}
}

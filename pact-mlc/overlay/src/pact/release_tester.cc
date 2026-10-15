#include "pact/release_tester.hh"
#include "pact/release_info.hh"
#include "pact/write_info.hh"
#include "base/logging.hh"
#include "base/output.hh"
#include "sim/sim_exit.hh"
#include <algorithm>
#include <iostream>

namespace gem5 {
PactReleaseTester::PactReleaseTester(const PactReleaseTesterParams &p):ClockedObject(p),
    port(name()+".port",*this),handoff(name()+".handoff",*this),memory(name()+".memory",*this),
    cache(p.cache),requestor(p.system->getRequestorId(this)),pairOnly(p.pair_only),
    releaseSide(p.release_side),negative(p.negative),issueEvent([this]{issue();},name()+".issue"){
    fatal_if(pairOnly&&releaseSide,"Pair fixture has no independent S owner");
    events.open(simout.resolve(name()+".release-peer.csv"));
    events<<"phase,tick,address,ticket\n";
}
void PactReleaseTester::check(bool value,const char *message){++checks;panic_if(!value,"Release oracle: %s",message);}
void PactReleaseTester::note(const char *phase,Addr a,uint64_t ticket){
    events<<phase<<','<<curTick()<<','<<a<<','<<ticket<<'\n';events.flush();
}
pact::Line PactReleaseTester::bytes(unsigned n,bool small){
    pact::Line x{};for(unsigned i=0;i<64;i++)x[i]=small?uint8_t(n):uint8_t(37*i+19*n+i*i);return x;
}
Port &PactReleaseTester::getPort(const std::string &n,PortID id){
    if(n=="port")return port;
    if(n=="handoff")return handoff;
    if(n=="memory")return memory;
    return ClockedObject::getPort(n,id);
}
void PactReleaseTester::init(){
    ClockedObject::init();fatal_if(!port.isConnected()||!handoff.isConnected()||!memory.isConnected(),
        "Connect all three release tester ports");
    cache->bindRetirementClient(this);
    memory.sendRangeChange(); // Populate the real crossbar's downstream map.
}
void PactReleaseTester::startup(){
    auto write=[&](Addr a,unsigned n,bool small,bool semantic=false,bool dirty=false,unsigned pause=0){
        program.push_back({Kind::Write,a,bytes(n,small),semantic,dirty,pause});
    };
    if(pairOnly){write(0,1,false,false,true);write(64,3,false,false,true);}
    else{
        // The real predictor and allocator create H(A)/S(B), not forced state.
        write(0,0,true,false,false,64);write(64,0,true);write(4096,0,true);write(4160,0,true);
        write(4096,1,true,true,true);write(4096,2,true,true,true);
        write(4160,3,true,true,true,2100);write(4224,5,true,false,true);
    }
    program.push_back({Kind::Read,target()});program.push_back({Kind::Read,survivor()});
    program.push_back({Kind::Transfer,target(),bytes(91,false)});
    program.push_back({Kind::Release,target()});
    program.push_back({Kind::Read,survivor()});
    program.push_back({Kind::Release,target()}); // Idempotent miss, fresh ticket.
    write(8192,17,false,true,true);write(8256,21,false,true,true);
    program.push_back({Kind::Read,target()});
    for(const auto &j:program)if(j.kind==Kind::Write)backing.try_emplace(j.address,j.data);
    schedule(issueEvent,clockEdge(Cycles(1)));
}
void PactReleaseTester::NativePort::recvReqRetry(){
    ++owner.requestRetries;owner.blocked=false;owner.send();
}
void PactReleaseTester::queueNative(const Job &j,Kind kind){
    Addr address=j.address;uint64_t ticket=kind==Kind::Release?liveTicket:0;
    MemCmd cmd=kind==Kind::Write?MemCmd::WriteReq:kind==Kind::Release?MemCmd::InvalidateReq:MemCmd::ReadReq;
    if(kind==Kind::Release&&negative=="stale")++ticket;
    if(kind==Kind::Release&&negative=="address")address+=64;
    if(kind==Kind::Release&&negative=="zero")ticket=0;
    if(kind==Kind::Release&&negative=="command")cmd=MemCmd::ReadReq;
    auto req=std::make_shared<Request>(address,64,0,requestor);
    if(kind==Kind::Write)req->setExtension(std::make_shared<PactWriteInfo>(j.semantic,j.dirty));
    if(kind==Kind::Release&&negative!="untagged")req->setExtension(std::make_shared<PactReleaseInfo>(ticket));
    if(kind==Kind::Release&&negative=="write-info")req->setExtension(std::make_shared<PactWriteInfo>(false,false));
    auto p=new Packet(req,cmd);p->allocate();
    pact::Line desired=kind==Kind::Write?j.data:kind==Kind::Release?pact::Line{}:expected.at(j.address);
    if(kind==Kind::Write){expected[j.address]=desired;std::copy(desired.begin(),desired.end(),p->getPtr<uint8_t>());}
    p->pushSenderState(new State(kind,address,desired,ticket));outgoing.push_back(p);
    check(outgoing.size()<=2,"unbounded native fixture queue");send();
}
void PactReleaseTester::send(){
    if(blocked)return;
    while(!outgoing.empty()){
        // After the port's retry notification, arbitrate the deferred probe
        // behind survivor /idempotent-release /pressure checks. A read miss
        // reinstalls a line and must not erase the state we intend to test.
        auto chosen=outgoing.begin();
        if((*chosen)->findNextSenderState<State>()->kind==Kind::Probe&&!probeAllowed){
            chosen=std::find_if(outgoing.begin(),outgoing.end(),[](PacketPtr p){
                return p->findNextSenderState<State>()->kind!=Kind::Probe;
            });
            if(chosen==outgoing.end())return;
        }
        auto p=*chosen;auto state=p->findNextSenderState<State>();
        const Addr address=p->getAddr();const uint64_t ticket=state->ticket;
        const bool release=state->kind==Kind::Release,probe=state->kind==Kind::Probe;
        if(!port.sendTimingReq(p)){
            blocked=true;if(probe)note("same-address-request-rejected",address);return;
        }
        outgoing.erase(chosen);++nativeRequests;note(release?"release-issued":probe?"probe-issued":"native-issued",address,ticket);
    }
}
void PactReleaseTester::sendHandoff(){
    if(!handoffPacket||handoffBlocked)return;
    if(!handoff.sendTimingReq(handoffPacket)){handoffBlocked=true;return;}
    handoffPacket=nullptr;note("protocol-wb-issued",target(),liveTicket);
}
void PactReleaseTester::issue(){
    check(!pending,"program issued over a pending transfer");
    if(position==program.size()){finish();return;}
    const auto &j=program[position];pending=true;
    if(j.kind==Kind::Transfer){
        check(!frozen&&!wbDone&&!handoffPacket,"duplicate external transfer");
        frozen=true;liveTicket=++nextTicket;expected[j.address]=j.data;
        note("external-owner-frozen",j.address,liveTicket);
        auto req=std::make_shared<Request>(j.address,64,0,requestor);
        auto p=new Packet(req,MemCmd::WriteReq);p->allocate();
        std::copy(j.data.begin(),j.data.end(),p->getPtr<uint8_t>());
        p->pushSenderState(new State(Kind::Transfer,j.address,j.data,liveTicket));handoffPacket=p;sendHandoff();
    }else{
        if(j.kind==Kind::Release){
            if(!frozen){check(wbDone,"miss release without completed responsibility");frozen=true;liveTicket=++nextTicket;}
            ackAccepted=false;note("release-ticket-published",j.address,liveTicket);
        }
        queueNative(j,j.kind);
    }
}
bool PactReleaseTester::received(PacketPtr p){
    auto state=p->findNextSenderState<State>();check(state!=nullptr,"native response identity");
    const bool releasing=state->kind==Kind::Release;
    check(!p->isError()&&p->getAddr()==state->address&&p->cmd==
        (releasing?MemCmd::InvalidateResp:state->kind==Kind::Write?MemCmd::WriteResp:MemCmd::ReadResp),
        "native response command/address/error");
    if(releasing&&!ackHeld){
        check(frozen&&wbDone&&!ackAccepted&&releaseCompletions==0,"release ACK without live freeze");
        ackHeld=true;heldTick=curTick();++responseRejects;note("release-ack-rejected",state->address,state->ticket);
        schedule(new EventFunctionWrapper([this]{
            probeAllowed=true; // Attempt once before ACK; expect address busy.
            queueNative({Kind::Read,target()},Kind::Probe);
            probeAllowed=false; // Retry later, after state-preservation checks.
        },name()+".sameAddressProbe",true),clockEdge(Cycles(1)));
        schedule(new EventFunctionWrapper([this]{
            check(frozen&&!ackAccepted&&releaseCompletions==0&&blocked,
                "freeze /native slot escaped held InvalidateResp");
            note("release-ack-retry",target(),liveTicket);port.sendRetryResp();
        },name()+".releaseAckRetry",true),clockEdge(Cycles(80)));
        return false; // Neither packet nor sender state is consumed.
    }
    check(p->popSenderState()==state,"sender state changed during response");
    ++nativeCompleted;
    if(releasing){
        check(frozen&&wbDone&&state->ticket==liveTicket,"ACK ticket mismatched live authority");
        ackAccepted=true;note("release-ack-accepted",state->address,state->ticket);
        // Native invokes releaseFinished only AFTER this callback returns true.
    }else{
        if(state->kind!=Kind::Write)for(unsigned i=0;i<64;i++)
            check(p->getConstPtr<uint8_t>()[i]==state->wanted[i],"latest native response bytes");
        if(state->kind==Kind::Probe){
            check(!frozen&&releaseCompletions==2&&curTick()>heldTick,"probe completed before release finish");
            probeDone=true;note("probe-complete",state->address);
            schedule(issueEvent,clockEdge(Cycles(1)));
        }else{
            check(pending&&position<program.size(),"main native response ordering");pending=false;
            unsigned pause=program[position++].pause;
            if(state->kind==Kind::Write&&state->address==8256){probeAllowed=true;send();}
            else schedule(issueEvent,clockEdge(Cycles(pause+1)));
        }
    }
    delete state;delete p;return true;
}
bool PactReleaseTester::handoffReceived(PacketPtr p){
    auto state=dynamic_cast<State*>(p->popSenderState());
    check(state&&state->kind==Kind::Transfer&&p->cmd==MemCmd::WriteResp&&!p->isError()&&
        p->getAddr()==target()&&state->ticket==liveTicket,"actual protocol WB response identity");
    check(frozen&&!wbDone&&pending&&backing.at(target())==expected.at(target()),"WB response before backing responsibility");
    wbDone=true;wbResponseTick=curTick();note("protocol-wb-response",target(),liveTicket);
    pending=false;++position;schedule(issueEvent,clockEdge(Cycles(1)));delete state;delete p;return true;
}
bool PactReleaseTester::releaseAuthorized(uint64_t address,uint64_t ticket){
    bool allowed=negative!="deny"&&frozen&&wbDone&&address==target()&&ticket==liveTicket;
    note(allowed?"authorization-granted":"authorization-denied",address,ticket);
    return allowed;
}
void PactReleaseTester::releaseFinished(uint64_t address,uint64_t ticket){
    check(frozen&&wbDone&&ackAccepted&&address==target()&&ticket==liveTicket&&pending,
        "release completion before accepted InvalidateResp /wrong ticket");
    check(curTick()>=wbResponseTick,"release finished before real protocol WB response");
    frozen=false;ackAccepted=false;++releaseCompletions;pending=false;++position;
    note("release-finished",address,ticket);
    schedule(issueEvent,clockEdge(Cycles(1)));
}
std::optional<std::vector<pact::VictimDrain::Resident>> PactReleaseTester::retirementPreflight(
    unsigned slot,uint64_t token,uint64_t,const std::vector<VictimInfo> &victims){
    check(!retiring.count(slot)&&!victims.empty()&&victims.size()<=2,"pressure victim preflight");
    std::vector<pact::VictimDrain::Resident> grant;
    for(const auto &v:victims){
        check(v.address!=target(),"released ghost tag chosen as pressure victim");
        pact::VictimDrain::Resident r;r.address=v.address;grant.push_back(r);
    }
    retiring.emplace(slot,FrozenVictims{token,grant});return grant;
}
void PactReleaseTester::retirementStart(unsigned slot,uint64_t token){
    check(retiring.at(slot).token==token,"pressure retirement start token");
}
void PactReleaseTester::retirementFinish(unsigned slot,uint64_t token){
    check(retiring.at(slot).token==token,"pressure retirement finish token");retiring.erase(slot);
}
bool PactReleaseTester::memoryRequest(PacketPtr p){
    check(p->getSize()==64&&!(p->getAddr()&63)&&(p->cmd==MemCmd::ReadReq||p->cmd==MemCmd::WriteReq),
        "shared backing request malformed");
    auto protocol=p->findNextSenderState<State>();bool external=protocol&&protocol->kind==Kind::Transfer;
    Addr a=p->getAddr();bool write=p->isWrite();
    if(write){
        for(unsigned i=0;i<64;i++)check(p->getConstPtr<uint8_t>()[i]==expected.at(a)[i],"stale latest-data WB");
        if(external){++protocolWrites;check(frozen&&!wbDone,"external WB authority ordering");note("protocol-wb-accepted",a,liveTicket);}
        else{++nativeWrites;check(a!=target(),"duplicate native WB after external release responsibility");note("native-wb-accepted",a);}
        std::copy_n(p->getConstPtr<uint8_t>(),64,backing[a].begin());
    }else{
        ++backingReads;if(a==target()){++refetches;check(!frozen&&releaseCompletions>0,"refetch before release ACK acceptance");}
        check(backing.count(a),"read of unseeded backing line");
        std::copy(backing.at(a).begin(),backing.at(a).end(),p->getPtr<uint8_t>());note("backing-read",a);
    }
    if(external&&negative=="early"){
        schedule(new EventFunctionWrapper([this]{
            note("early-release-issued",target(),liveTicket);queueNative({Kind::Release,target()},Kind::Release);
        },name()+".earlyRelease",true),clockEdge(Cycles(1)));
    }
    p->makeResponse();Tick delay=clockPeriod()*(external?40:16)+p->headerDelay+p->payloadDelay;
    p->headerDelay=0;p->payloadDelay=0;
    schedule(new EventFunctionWrapper([this,p,a,external]{
        note(external?"protocol-wb-memory-response":"native-memory-response",a,external?liveTicket:0);
        check(memory.sendTimingResp(p),"shared crossbar rejected backing response");
    },name()+".memoryResponse",true),curTick()+delay);return true;
}
void PactReleaseTester::MemoryPort::recvRespRetry(){panic("Release oracle has no blocked backing response");}
Tick PactReleaseTester::MemoryPort::recvAtomic(PacketPtr){panic("Release oracle requires timing mode");}
void PactReleaseTester::MemoryPort::recvFunctional(PacketPtr){panic("Release oracle does not allow functional data injection");}
void PactReleaseTester::finish(){
    check(negative.empty(),"negative release fixture unexpectedly succeeded");
    check(!pending&&!frozen&&outgoing.empty()&&!handoffPacket&&retiring.empty(),"release fixture not drained");
    check(protocolWrites==1&&nativeWrites>=1&&refetches==1,"real WB /no ghost /latest refetch coverage");
    check(releaseCompletions==2&&responseRejects==1&&requestRetries>=1&&probeDone,"release ACK /retry coverage");
    check(nativeRequests==nativeCompleted&&nativeCompleted==program.size(),"finite native completion count");
    std::cout<<"PACT_RELEASE_RESULT {\"status\":\"passed\",\"checks\":"<<checks
        <<",\"native_requests\":"<<nativeRequests<<",\"protocol_writes\":"<<protocolWrites
        <<",\"native_writes\":"<<nativeWrites<<",\"backing_reads\":"<<backingReads
        <<",\"latest_refetches\":"<<refetches<<",\"release_completions\":"<<releaseCompletions
        <<",\"request_retries\":"<<requestRetries<<",\"response_rejections\":"<<responseRejects
        <<",\"release_side\":"<<(releaseSide?"true":"false")
        <<",\"scope\":\"actual native release packets and real external WriteResp; simulated protocol peer, NOT Ruby /SLICC\"}\n";
    exitSimLoop("PACT native release oracle passed");
}
}

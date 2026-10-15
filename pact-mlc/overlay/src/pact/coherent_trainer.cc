#include "pact/coherent_trainer.hh"
#include "pact/slicc_gate.hh"
#include "base/output.hh"
#include "sim/sim_exit.hh"
#include <algorithm>
#include <iostream>

namespace gem5 {
PactCoherentTrainer::PactCoherentTrainer(const PactCoherentTrainerParams &p):ClockedObject(p),
    twoVictims(p.two_victims),functionalProbeMode(p.functional_probe),checkpointProbeMode(p.checkpoint_probe),
    requestor(p.system->getRequestorId(this)),issueEvent([this]{issue();},name()+".issue"){
    fatal_if(p.port_ports_connection_count!=2,"Coherent trainer needs exactly two actual sequencers");
    for(unsigned i=0;i<2;i++)ports.emplace_back(new CpuPort(name()+".ports"+std::to_string(i),*this));
    trace.open(simout.resolve(name()+".cpu-training.csv"));trace<<"phase,tick,job,core,address,write,value\n";
}
Port &PactCoherentTrainer::getPort(const std::string &n,PortID id){
    if(n=="ports")return *ports.at(id);return ClockedObject::getPort(n,id);
}
void PactCoherentTrainer::check(bool x,const char *message){++checks;panic_if(!x,"Coherent CPU oracle: %s",message);}
void PactCoherentTrainer::startup(){
    if(checkpointRestored)return; // Jobs/expected data came from the actual snapshot.
    auto read=[&](unsigned c,Addr a,unsigned pause=0){jobs.push_back({c,a,false,0,pause});};
    auto write=[&](unsigned c,Addr a,uint8_t v,unsigned pause=0,bool raw=false,unsigned prefix=64){jobs.push_back({c,a,true,v,pause,raw,prefix});};
    // Cold region0 and hot region1 are created ONLY by ordinary CPU/Ruby
    // traffic. L1 eviction makes dirty semantic updates reach the actual LLC.
    // Give region0 two complete quiet sample windows BEFORE training region1.
    // Waiting after the hot writes would age that region back toward cold.
    read(0,0,64);read(0,64,5000);read(0,4096);read(0,4160);
    for(unsigned round=1;round<=2;round++){
        write(1,4096,round);write(1,4160,round+5);
        read(1,8192);read(1,8256);read(1,12288);read(1,12352,64);
        read(0,0);read(0,64);
    }
    // B=4352 maps to native set0 (like A=0), not set2 (as 4224 did).
    // It must reach the ordinary allocator while region1 remains write-hot.
    read(0,4352,128);write(0,4352,55);
    if(checkpointProbeMode){
        write(1,0,9,128,true);
        write(1,64,42,0,true,20); // RAW update relative to compressible frozen H base.
        read(1,8256);read(1,12352,128); // Actual dirty C eviction creates Delta.
    }else if(functionalProbeMode){
        write(1,0,9,128,true);
        // Evict C from the private L1 without removing its actual encoded H.
        // A and B remain dirty at different private owners in shared tile0.
        read(0,8256);read(0,12352,128);
    }else if(twoVictims){
        // Keep both latest images in different private write owners. A does
        // NOT write back before replacement. Extra metadata headroom avoids
        // a prior logical-tag eviction dismantling H/S before native planning.
        write(1,0,9,128,true);
        read(0,16384,256); // All physical set0 tiles full; RR first tile is H/S.
        read(0,0);read(1,4352);read(0,16384);read(1,0);read(0,4352);
        read(1,4096);read(1,4160);
    }else{
        write(1,0,9,0,true);
        read(1,8192);read(1,12288,3000); // Dirty A reaches LLC, draining S sibling B.
        read(0,4352);read(0,0);read(1,4096);read(1,4160);
    }
    schedule(issueEvent,clockEdge(Cycles(1)));
}
void PactCoherentTrainer::issue(){
    check(!pending,"issued over an unaccepted CPU packet");
    if(position==jobs.size()){
        if(checkpointProbeMode&&!checkpointContinued){exitSimLoop("PACT coherent checkpoint prepared");return;}
        if(functionalProbeMode&&!functionalTestDone){
            exitSimLoop("PACT functional fixture prepared");return;
        }
        std::cout<<"PACT_COHERENT_TRAINER_RESULT {\"status\":\"passed\",\"checks\":"<<checks
            <<",\"completed\":"<<completed<<",\"scope\":\"actual CPU/Ruby bytes; placement coverage must be checked separately\"}\n";
        exitSimLoop("PACT coherent training oracle passed");return;
    }
    const auto &j=jobs[position];Line wanted=expected[j.address];
    if(j.write){
        wanted.fill(j.value);
        // A deterministic, high-entropy replacement image exercises a real
        // H program / Pair fallback, rather than a hot compressed S-only update.
        // This is CPU input data, not a placement or predictor override.
        if(j.raw){uint64_t random=j.value;
            for(unsigned i=0;i<j.rawPrefix;i++){random^=random<<13;random^=random>>7;random^=random<<17;wanted[i]=uint8_t(random);}}
        expected[j.address]=wanted;
    }
    auto req=std::make_shared<Request>(j.address,64,0,requestor);req->setContext(j.core);
    pending=new Packet(req,j.write?MemCmd::WriteReq:MemCmd::ReadReq);pending->allocate();
    if(j.write)std::copy(wanted.begin(),wanted.end(),pending->getPtr<uint8_t>());
    pending->pushSenderState(new State(position,wanted));send();
}
void PactCoherentTrainer::functionalSeed(){
    check((functionalProbeMode||checkpointProbeMode)&&functionalGate&&position==0,"functional seed before timing");
    Line seed{};seed.fill(42);expected[64]=seed;
    auto req=std::make_shared<Request>(64,64,0,functionalGate->functionalRequestor());
    Packet packet(req,MemCmd::WriteReq);packet.dataStatic(seed.data());ports[0]->sendFunctional(&packet);
    check(!packet.isError(),"actual initial backing functional seed");
}
void PactCoherentTrainer::functionalProbe(){
    check(functionalProbeMode&&!functionalTestDone&&position==jobs.size()&&functionalGate&&!pending,
          "functional probe at actual stopped/drained boundary");
    unsigned before=checks,reads=0,writes=0;
    auto read=[&](Addr address){
        auto req=std::make_shared<Request>(address,64,0,functionalGate->functionalRequestor());
        Packet packet(req,MemCmd::ReadReq);packet.allocate();ports[0]->sendFunctional(&packet);
        check(!packet.isError(),"actual Ruby functional read response");
        for(unsigned i=0;i<64;i++){
            if(packet.getConstPtr<uint8_t>()[i]!=expected[address][i])
                std::cerr<<"PACT_FUNCTIONAL_MISMATCH address="<<address<<" byte="<<i<<" actual="
                    <<unsigned(packet.getConstPtr<uint8_t>()[i])<<" expected="<<unsigned(expected[address][i])<<'\n';
            check(packet.getConstPtr<uint8_t>()[i]==expected[address][i],"functional latest/masked bytes");
        }
        ++reads;
    };
    auto write=[&](Addr address,unsigned size,Line data,const std::vector<bool> &mask){
        auto req=std::make_shared<Request>(address,size,0,functionalGate->functionalRequestor());
        if(mask.empty())const_cast<std::vector<bool>&>(req->getByteEnable()).clear(); // Legacy-empty diagnostic, not public setter.
        else req->setByteEnable(mask);
        Packet packet(req,MemCmd::WriteReq);packet.dataStatic(data.data());
        ports[0]->sendFunctional(&packet);check(!packet.isError(),"actual Ruby functional write response");
        auto &wanted=expected[address&~Addr(63)];
        for(unsigned i=0;i<size;i++)if(mask.empty()||mask[i])wanted[(address&63)+i]=data[i];
        ++writes;
    };
    read(0);read(4352);read(64);
    Line poisoned{};poisoned.fill(0xdd);write(64,64,poisoned,std::vector<bool>(64,false));read(64);
    std::vector<bool> mask(16,false);for(unsigned i=0;i<16;i++)if(i%3==0){mask[i]=true;poisoned[i]=0xa7;}
    write(5,16,poisoned,mask);read(0);read(4352); // Partial A must not touch sibling B.
    poisoned.fill(0xc3);write(4352+11,4,poisoned,{});read(4352); // Empty enables mean all bytes enabled.
    Line raw{};uint64_t random=77;
    for(auto &byte:raw){random^=random<<13;random^=random>>7;random^=random<<17;byte=uint8_t(random);}
    write(64,64,raw,std::vector<bool>(64,true));read(64);
    std::cout<<"PACT_COHERENT_FUNCTIONAL_RESULT {\"status\":\"passed\",\"reads\":"<<reads
        <<",\"writes\":"<<writes<<",\"byte_comparisons\":"<<64*reads<<",\"checks\":"<<checks-before
        <<",\"scope\":\"actual drained Ruby functional ports; subsequent timing reads still required\"}\n";
    functionalTestDone=true;
    for(auto [core,address]:std::vector<std::pair<unsigned,Addr>>{{0,0},{1,0},{1,4352},{0,4352},{0,64},{1,64},
        {0,4096},{0,4160},{0,8192},{0,12288},{1,0},{0,4352},{1,64}})
        jobs.push_back({core,address,false,0,0});
    schedule(issueEvent,clockEdge(Cycles(1)));
}
unsigned PactCoherentTrainer::verifyCheckpoint(){
    check(checkpointProbeMode&&!checkpointContinued&&functionalGate&&!pending,"verify actual warm checkpoint boundary");
    unsigned lines=0;
    for(const auto &[address,wanted]:expected){
        auto req=std::make_shared<Request>(address,64,0,functionalGate->functionalRequestor());
        Packet packet(req,MemCmd::ReadReq);packet.allocate();ports[0]->sendFunctional(&packet);
        check(!packet.isError(),"checkpoint actual functional read");
        for(unsigned i=0;i<64;i++)check(packet.getConstPtr<uint8_t>()[i]==wanted[i],"warm checkpoint latest bytes");++lines;
    }
    return lines;
}
void PactCoherentTrainer::resumeCheckpoint(){
    check(checkpointProbeMode&&!checkpointContinued&&!pending&&position==jobs.size(),"resume exact saved workload");
    checkpointContinued=true;
    for(auto [core,address]:std::vector<std::pair<unsigned,Addr>>{{0,0},{1,4352},{0,64},{1,0},{0,4352},{1,64},
        {0,4096},{1,4160},{0,8192},{0,12288},{1,0},{0,4352},{1,64}})jobs.push_back({core,address,false});
    schedule(issueEvent,clockEdge(Cycles(1)));
}
void PactCoherentTrainer::serialize(CheckpointOut &cp) const {
    panic_if(!checkpointProbeMode||checkpointContinued||pending||issueEvent.scheduled()||position!=jobs.size(),"Trainer checkpoint requires stopped ordinary workload");
    ClockedObject::serialize(cp);pact::StateWriter w(41);w.u64(position);w.u64(checks);w.u64(completed);w.u64(jobs.size());
    for(const auto &j:jobs){w.u64(j.core);w.u64(j.address);w.boolean(j.write);w.byte(j.value);w.u64(j.pause);w.boolean(j.raw);w.u64(j.rawPrefix);}
    w.u64(expected.size());for(const auto &[address,line]:expected){w.u64(address);w.raw(line);}paramOut(cp,"pact_trainer_state",pact::stateHex(w.finish()));
}
void PactCoherentTrainer::unserialize(CheckpointIn &cp){
    fatal_if(!checkpointProbeMode,"Restore needs same checkpoint workload");ClockedObject::unserialize(cp);std::string encoded;paramIn(cp,"pact_trainer_state",encoded);
    auto bytes=pact::stateUnhex(encoded);pact::StateReader r(bytes,41);position=r.integer();checks=r.integer();completed=r.integer();unsigned count=r.integer(128);
    for(unsigned n=0;n<count;n++){Job j;j.core=r.integer(1);j.address=r.u64();j.write=r.boolean();j.value=r.byte();j.pause=r.integer();j.raw=r.boolean();j.rawPrefix=r.integer(64);jobs.push_back(j);}
    count=r.integer(128);for(unsigned n=0;n<count;n++){Addr address=r.u64();Line line;r.raw(line);expected.emplace(address,line);}r.end();
    fatal_if(position!=jobs.size()||completed!=position,"Invalid checkpoint workload position");checkpointRestored=true;
}
void PactCoherentTrainer::send(){
    check(pending!=nullptr,"unsolicited CPU request retry");
    const auto j=jobs[position];auto packet=pending;
    if(!ports[j.core]->sendTimingReq(packet))return;
    pending=nullptr;trace<<"issue,"<<curTick()<<','<<position<<','<<j.core<<','<<j.address<<','<<j.write<<','<<unsigned(j.value)<<'\n';trace.flush();
}
bool PactCoherentTrainer::received(PacketPtr p){
    auto state=dynamic_cast<State*>(p->popSenderState());check(state&&state->position==position,"CPU response identity");
    const auto j=jobs[position];check(!p->isError()&&p->getAddr()==j.address&&
        p->cmd==(j.write?MemCmd::WriteResp:MemCmd::ReadResp),"CPU response command/address/error");
    if(!j.write)for(unsigned i=0;i<64;i++)check(p->getConstPtr<uint8_t>()[i]==state->wanted[i],"latest full-line bytes");
    trace<<"response,"<<curTick()<<','<<position<<','<<j.core<<','<<j.address<<','<<j.write<<','<<unsigned(j.value)<<'\n';trace.flush();
    ++position;++completed;schedule(issueEvent,clockEdge(Cycles(j.pause+1)));delete state;delete p;return true;
}
}

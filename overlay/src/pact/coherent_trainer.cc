#include "pact/coherent_trainer.hh"
#include "pact/slicc_gate.hh"
#include "base/output.hh"
#include "sim/sim_exit.hh"
#include <algorithm>
#include <iostream>

namespace gem5 {
PactCoherentTrainer::PactCoherentTrainer(const PactCoherentTrainerParams &p):ClockedObject(p),
    hierarchyCalibration(p.hierarchy_calibration),pairExpansionProbe(p.pair_expansion_probe),twoVictims(p.two_victims),softOnlyProbe(p.soft_only_probe),restoreProbe(p.restore_probe),pairImplicit32Values(p.pair_implicit32_values),functionalProbeMode(p.functional_probe),checkpointProbeMode(p.checkpoint_probe),
    pcProvenanceProbe(p.pc_provenance_probe),
    privateReturnProbe(p.private_return_probe),privateReturnStride(p.private_return_stride),tagOnlyScenario(p.tag_only_scenario),sharedTagOnlyScenario(p.shared_tag_only_scenario),
    requestor(p.system->getRequestorId(this)),issueEvent([this]{issue();},name()+".issue"){
    fatal_if(p.port_ports_connection_count<2||p.port_ports_connection_count>8,"Coherent trainer needs 2..8 actual sequencers");
    fatal_if(pairImplicit32Values&&!pairExpansionProbe,"Implicit32 values require the separate actual pair probe");
    for(unsigned i=0;i<p.port_ports_connection_count;i++)ports.emplace_back(new CpuPort(name()+".ports"+std::to_string(i),*this,i));
    if(pairExpansionProbe||sharedTagOnlyScenario==11||sharedTagOnlyScenario==13||sharedTagOnlyScenario==14){raceTrace.open(simout.resolve(name()+(pairExpansionProbe?".pair-expansion-race.csv":".shared-race.csv")));
        raceTrace<<"phase,tick,job,core,packet_address,line_address,size,value,write\n";}
    trace.open(simout.resolve(name()+".cpu-training.csv"));trace<<"phase,tick,job,core,address,write,value\n";
    if(pcProvenanceProbe){packetOriginTrace.open(simout.resolve(name()+".packet-origin.csv"));
        packetOriginTrace<<"phase,tick,job,core,address,write,pc_valid,pc";
        if(sharedTagOnlyScenario==12)packetOriginTrace<<",instruction";packetOriginTrace<<'\n';}
}
Port &PactCoherentTrainer::getPort(const std::string &n,PortID id){
    if(n=="ports")return *ports.at(id);return ClockedObject::getPort(n,id);
}
void PactCoherentTrainer::check(bool x,const char *message){++checks;panic_if(!x,"Coherent CPU oracle: %s",message);}
void PactCoherentTrainer::startup(){
    if(checkpointRestored)return; // Jobs/expected data came from the actual snapshot.
    auto read=[&](unsigned c,Addr a,unsigned pause=0){jobs.push_back({c,a,false,0,pause});};
    auto write=[&](unsigned c,Addr a,uint8_t v,unsigned pause=0,bool raw=false,unsigned prefix=64){jobs.push_back({c,a,true,v,pause,raw,prefix});};
    if(pairExpansionProbe){
        check(ports.size()==4&&!hierarchyCalibration&&!restoreProbe&&!privateReturnProbe&&!sharedTagOnlyScenario&&
            !tagOnlyScenario&&!checkpointProbeMode&&!functionalProbeMode&&!softOnlyProbe&&!twoVictims,
            "paired expansion uses four real cores and an independent input");
        // The first two zero fills must be audited to share an actual H/S
        // tile. Stores remain private; two other cores then read together.
        read(0,0x1840);read(1,0x1840+privateReturnStride);
        write(0,0x1840,77,0,true);write(1,0x1840+privateReturnStride,199,16,true);
        schedule(issueEvent,clockEdge(Cycles(1)));return;
    }
    if(hierarchyCalibration){
        check(!restoreProbe&&!privateReturnProbe&&!sharedTagOnlyScenario&&!tagOnlyScenario&&!checkpointProbeMode&&!functionalProbeMode,
            "Hierarchy calibration uses its own actual value-bearing input");
        std::vector<std::string> labels;
        auto label=[&](const char *name){labels.emplace_back(name);};
        write(0,0,77,0,true);label("seed-RAW77");
        read(0,0);label("private-L1-hit");
        for(unsigned i=1;i<=4;i++){read(0,8192*i);label("evict-private-L1");}
        read(0,0);label("private-L2-hit");
        for(unsigned i=2;i<=10;i++){read(0,32768*i);label("evict-private-L2");}
        jobs.back().pause=1024;
        read(0,0);label("LLC-hit");
        read(0,0);label("private-L1-hit-repeat");
        read(1,0);label("peer-read");
        write(1,0,91);label("peer-write");
        read(0,0);label("peer-latest-read");
        read(1,0);label("peer-shared-read");
        check(labels.size()==jobs.size(),"Calibration stage count");
        std::ofstream spec(simout.resolve(name()+".hierarchy-spec.csv"));
        spec<<"job,stage,core,address,write,seed,raw\n";
        for(unsigned i=0;i<jobs.size();i++){auto &j=jobs[i];spec<<i<<','<<labels[i]<<','<<j.core<<','<<j.address<<','<<j.write<<','<<unsigned(j.value)<<','<<j.raw<<'\n';}
        schedule(issueEvent,clockEdge(Cycles(1)));return;
    }
    if(sharedTagOnlyScenario){
        check(ports.size()==3&&sharedTagOnlyScenario<=14&&!tagOnlyScenario&&!privateReturnProbe&&!restoreProbe,
            "shared tag-only uses three actual cores and one ordinary fixture");
        Addr b=privateReturnStride;
        read(2,0);read(0,b);
        bool held=sharedTagOnlyScenario==13||sharedTagOnlyScenario==14;
        bool raw=sharedTagOnlyScenario==9||sharedTagOnlyScenario==10||sharedTagOnlyScenario==13;
        bool clean=sharedTagOnlyScenario==6||sharedTagOnlyScenario==8;
        if(raw){write(0,b,77,0,true);}
        else {
            if(!clean){write(0,b,37);read(0,b+128);read(0,b+384);read(0,b);}
            if(!held)read(1,b);
        }
        if(held)read(0,b+128);
        write(2,0,7);read(2,128);read(2,384,128);
        if(raw&&!held)read(1,b); // Real M->S supply; no canonical reinstallation.
        if(sharedTagOnlyScenario==1||sharedTagOnlyScenario==9||sharedTagOnlyScenario==12)read(2,b);
        if(sharedTagOnlyScenario==2){write(2,b,91);read(0,b);}
        if(sharedTagOnlyScenario==3){write(0,b,93);read(1,b);}
        if(sharedTagOnlyScenario==4||sharedTagOnlyScenario==10){
            // Non-last notification must not write; the clean last copy must
            // return actual bytes before ACK and inherit memory-dirty duty.
            read(0,b+640);read(0,b+896,128);
            read(1,b+1152);read(1,b+1408,128);read(2,b);
        }
        if(sharedTagOnlyScenario==5||sharedTagOnlyScenario==6){
            for(unsigned i=0;i<12;i++)read(2,0x10000+uint64_t(privateReturnStride)*i);
            read(2,b);read(0,b);read(1,b);
        }
        schedule(issueEvent,clockEdge(Cycles(1)));return;
    }
    if(tagOnlyScenario){
        check(tagOnlyScenario<=6&&!restoreProbe&&!privateReturnProbe&&!functionalProbeMode&&!softOnlyProbe&&!twoVictims,
            "exclusive tag-only fixture selection");
        Addr b=privateReturnStride;
        read(0,0);read(1,b);
        if(tagOnlyScenario==1||tagOnlyScenario==4){
            // Make RAM stale by a REAL dirty WB, then obtain clean E bytes.
            write(1,b,37);read(1,b+128);read(1,b+384);read(1,b);
        }else write(1,b,77,0,true);
        // A's actual dirty private eviction reaches the H array. B stays
        // exclusive in the other real private cache throughout that overwrite.
        write(0,0,7);read(0,128);read(0,384,128);
        if(tagOnlyScenario==1||tagOnlyScenario==2)read(0,b);
        if(tagOnlyScenario==3){
            write(0,b,91);read(0,640);read(0,896,128);read(1,b);
        }
        if(tagOnlyScenario==4){read(1,b+128);read(1,b+384,128);read(0,b);}
        if(tagOnlyScenario==5){
            for(unsigned i=0;i<12;i++)read(0,0x10000+uint64_t(privateReturnStride)*i);
            read(0,b);read(1,b);
        }
        schedule(issueEvent,clockEdge(Cycles(1)));return;
    }
    if(privateReturnProbe){
        check(!restoreProbe&&!twoVictims&&!softOnlyProbe&&!functionalProbeMode,
            "private-return fixture uses independent ordinary CPU traffic");
        check(privateReturnStride>=256&&!(privateReturnStride&(privateReturnStride-1)),"private-return same-set stride");
        for(Addr a:{0,64}){
            // Real dirty WB first makes memory stale while canonical LLC data
            // contain a nonzero compact / high-entropy RAW line. Subsequent
            // reads create actual S copies at BOTH ordinary private cores.
            write(0,a,a?199:37,0,a!=0);
            read(0,a+128);read(0,a+384);
            read(0,a);read(1,a);
            // Evict the two real S copies separately, without native-set
            // conflicts. PUTS must remove first and LAST membership; a clean
            // private bit must not erase inherited memory-dirty responsibility.
            read(0,a+640);read(0,a+896);
            read(1,a+1152);read(1,a+1408);
            // Normal same-set logical/physical pressure AFTER both private
            // evictions. This is NOT a data-only-overwrite implementation.
            for(unsigned i=0;i<10;i++)read(0,a+0x10000+uint64_t(privateReturnStride)*i);
            read(1,a);read(0,a);
        }
        schedule(issueEvent,clockEdge(Cycles(1)));return;
    }
    if(restoreProbe){
        check(!twoVictims&&!softOnlyProbe&&!functionalProbeMode,"restore fixture uses ordinary timing requests");
        // A/B share native set 0. Eviction traffic conflicts in the 2-set L1
        // but uses native set 2, so capacity replacement cannot fake R/E.
        read(0,0);read(0,256);write(1,256,42);write(0,0,7);
        read(0,128);read(0,384);read(0,256);read(1,256);
        // Latest private B no longer compresses. The subsequent compact A
        // write must pay for recalling/encoding B and safe dirty exit.
        write(1,256,77,0,true);write(0,0,8);
        read(0,640);read(0,896);read(0,256);read(1,256);read(0,0);
        // Native set 1: clean exclusive owner, then shared clean copies.
        // L1 conflicts use native set 3 and cannot evict this physical tile.
        read(0,64);read(1,320);write(0,64,9);
        read(0,192);read(0,448);read(0,320);read(1,320);
        write(0,64,10);read(0,704);read(0,960);
        read(0,320);read(1,320);read(0,64);read(1,64);
        read(0,256);read(1,256);read(1,0);read(0,0);
        schedule(issueEvent,clockEdge(Cycles(1)));return;
    }
    if(softOnlyProbe){
        check(!twoVictims&&!functionalProbeMode,"soft-only fixture uses ordinary timing requests");
        // All addresses map to set zero. Each issuing core has two L1 ways;
        // two conflicts send a real dirty writeback to the encoded LLC.
        for(Addr a:{0,256,512,768})read(0,a);
        write(1,0,77,0,true);read(1,1024);read(1,1280);read(0,0);
        write(0,0,33);read(0,1536);read(0,1792);read(1,0);
        // Four fresh insertions replace the whole physical set. Update its
        // oldest line at core 1, then replace from core 0 while core 1 still
        // owns the latest dirty bytes. There is no direct metadata override.
        std::vector<Addr> live;
        for(unsigned i=0;i<4;i++){live.push_back(0x10000+256*i);read(0,live.back());}
        for(unsigned i=0;i<8;i++){
            write(1,live.front(),uint8_t(80+i));
            Addr incoming=0x10400+256*i;read(0,incoming);
            live.erase(live.begin());live.push_back(incoming);
        }
        for(unsigned i=0;i<12;i++){read(0,0x10000+256*i);read(1,0x10000+256*i);}
        read(0,0);read(1,0);
        schedule(issueEvent,clockEdge(Cycles(1)));return;
    }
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
        if((pairExpansionProbe||sharedTagOnlyScenario==11||sharedTagOnlyScenario==13||sharedTagOnlyScenario==14)&&!raceStarted){startRace();return;}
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
            if(pairImplicit32Values){
                for(unsigned i=0;i<8;i++){random^=random<<13;random^=random>>7;random^=random<<17;
                    pact::put(wanted.data()+8*i,uint32_t(random),8);}
            }else for(unsigned i=0;i<j.rawPrefix;i++){random^=random<<13;random^=random>>7;random^=random<<17;wanted[i]=uint8_t(random);}}
        expected[j.address]=wanted;
    }
    bool instruction=sharedTagOnlyScenario==12&&j.core==2&&j.address==privateReturnStride&&!j.write;
    auto req=std::make_shared<Request>(j.address,64,instruction?Request::INST_FETCH:0,requestor);req->setContext(j.core);
    if(pcProvenanceProbe){
        // Deliberately authored packet PCs, never inferred from data address.
        // These are transport fixtures, not real executed instruction PCs.
        if(position%3==0)req->setPC(0);
        if(position%3==2)req->setPC(0x123456789abcdef0ULL);
        packetOriginTrace<<"create,"<<curTick()<<','<<position<<','<<j.core<<','<<j.address<<','<<j.write<<','
            <<req->hasPC()<<','<<(req->hasPC()?req->getPC():0);
        if(sharedTagOnlyScenario==12)packetOriginTrace<<','<<instruction;packetOriginTrace<<'\n';packetOriginTrace.flush();
    }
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
void PactCoherentTrainer::prepareFlushOwners(){
    check(functionalGate&&!checkpointProbeMode&&!pending&&!issueEvent.scheduled()&&position==jobs.size(),
        "Prepare latest flush owners only after stopped ordinary traffic");
    // The flush configuration provides a fresh native set for 512/1536.
    // First obtain distinct clean-exclusive L1 copies, then dirty them by
    // real local CPU writes. No read-sharing return can destroy this pair.
    jobs.push_back({0,512,false});jobs.push_back({1,1536,false});
    jobs.push_back({0,512,true,51});jobs.push_back({1,1536,true,67,0,true});
    schedule(issueEvent,clockEdge(Cycles(1)));
}
unsigned PactCoherentTrainer::verifyFlushedMemory(){
    check(functionalGate&&!pending&&!issueEvent.scheduled()&&position==jobs.size(),"Memory oracle after stopped ordinary workload");
    unsigned lines=0;
    for(const auto &[address,wanted]:expected){
        auto actual=functionalGate->readFlushedMemory(address);
        for(unsigned i=0;i<64;i++)check(actual[i]==wanted[i],"actual flushed memory differs from independent expected bytes");
        if(address==1536)check(pact::encode(actual).length>32,"latest private S must really be RAW");
        ++lines;
    }
    return lines;
}
void PactCoherentTrainer::resumeCheckpoint(){
    check(checkpointProbeMode&&!checkpointContinued&&!pending&&position==jobs.size(),"resume exact saved workload");
    checkpointContinued=true;
    if(sharedTagOnlyScenario){
        // Exercise real post-restore forwarding, including eviction of core
        // 2's saved shared copy in the RAW fixture, rather than only L1 hits.
        for(Addr address:{privateReturnStride+640,privateReturnStride+896,privateReturnStride})
            jobs.push_back({2,address,false});
        jobs.push_back({0,privateReturnStride,false});jobs.push_back({1,privateReturnStride,false});
        schedule(issueEvent,clockEdge(Cycles(1)));return;
    }
    if(tagOnlyScenario){
        jobs.push_back({0,privateReturnStride,false});jobs.push_back({1,privateReturnStride,false});
        schedule(issueEvent,clockEdge(Cycles(1)));return;
    }
    for(auto [core,address]:std::vector<std::pair<unsigned,Addr>>{{0,0},{1,4352},{0,64},{1,0},{0,4352},{1,64},
        {0,4096},{1,4160},{0,8192},{0,12288},{1,0},{0,4352},{1,64}})jobs.push_back({core,address,false});
    schedule(issueEvent,clockEdge(Cycles(1)));
}
void PactCoherentTrainer::serialize(CheckpointOut &cp) const {
    panic_if(!checkpointProbeMode||checkpointContinued||pending||issueEvent.scheduled()||position!=jobs.size(),"Trainer checkpoint requires stopped ordinary workload");
    ClockedObject::serialize(cp);paramOut(cp,"pc_provenance_probe",pcProvenanceProbe);
    paramOut(cp,"tag_only_scenario",tagOnlyScenario);paramOut(cp,"shared_tag_only_scenario",sharedTagOnlyScenario);
    paramOut(cp,"private_return_probe",privateReturnProbe);paramOut(cp,"private_return_stride",privateReturnStride);
    pact::StateWriter w(41);w.u64(position);w.u64(checks);w.u64(completed);w.u64(jobs.size());
    for(const auto &j:jobs){w.u64(j.core);w.u64(j.address);w.boolean(j.write);w.byte(j.value);w.u64(j.pause);w.boolean(j.raw);w.u64(j.rawPrefix);}
    w.u64(expected.size());for(const auto &[address,line]:expected){w.u64(address);w.raw(line);}paramOut(cp,"pact_trainer_state",pact::stateHex(w.finish()));
}
void PactCoherentTrainer::unserialize(CheckpointIn &cp){
    fatal_if(!checkpointProbeMode,"Restore needs same checkpoint workload");ClockedObject::unserialize(cp);std::string encoded;paramIn(cp,"pact_trainer_state",encoded);
    bool savedPC=false;optParamIn(cp,"pc_provenance_probe",savedPC,false);
    fatal_if(savedPC!=pcProvenanceProbe,"Checkpoint packet-PC fixture policy differs");
    unsigned savedShared=0;optParamIn(cp,"shared_tag_only_scenario",savedShared,unsigned(0));
    fatal_if(savedShared!=sharedTagOnlyScenario,"Checkpoint shared tag-only fixture differs");
    unsigned savedTagOnly=0;optParamIn(cp,"tag_only_scenario",savedTagOnly,unsigned(0));
    fatal_if(savedTagOnly!=tagOnlyScenario,"Checkpoint tag-only fixture differs");
    bool savedPrivate=false;unsigned savedStride=256;
    optParamIn(cp,"private_return_probe",savedPrivate,false);optParamIn(cp,"private_return_stride",savedStride,unsigned(256));
    fatal_if(savedPrivate!=privateReturnProbe||(privateReturnProbe&&savedStride!=privateReturnStride),"Checkpoint private-return fixture policy differs");
    auto bytes=pact::stateUnhex(encoded);pact::StateReader r(bytes,41);position=r.integer();checks=r.integer();completed=r.integer();unsigned count=r.integer(128);
    for(unsigned n=0;n<count;n++){Job j;j.core=r.integer(ports.size()-1);j.address=r.u64();j.write=r.boolean();j.value=r.byte();j.pause=r.integer();j.raw=r.boolean();j.rawPrefix=r.integer(64);jobs.push_back(j);}
    count=r.integer(128);for(unsigned n=0;n<count;n++){Addr address=r.u64();Line line;r.raw(line);expected.emplace(address,line);}r.end();
    fatal_if(position!=jobs.size()||completed!=position,"Invalid checkpoint workload position");checkpointRestored=true;
}
void PactCoherentTrainer::seedSharedProbe(){
    check((sharedTagOnlyScenario==6||sharedTagOnlyScenario==8)&&functionalGate&&position==0&&!pending,
        "Seed actual clean RAM only before ordinary shared fixture");
    Addr b=privateReturnStride;Line bytes;bytes.fill(37);expected[b]=bytes;
    Packet p(std::make_shared<Request>(b,64,0,functionalGate->functionalRequestor()),MemCmd::WriteReq);p.dataStatic(bytes.data());
    ports[0]->sendFunctional(&p);check(!p.isError(),"actual initial shared RAM seed");
}
void PactCoherentTrainer::retry(unsigned core){
    if(raceStarted&&!raceFinished){sendRace(core);return;}
    check(position<jobs.size()&&jobs[position].core==core,"ordinary retry core");send();
}
void PactCoherentTrainer::startRace(){
    check((pairExpansionProbe||sharedTagOnlyScenario==11||sharedTagOnlyScenario==13||sharedTagOnlyScenario==14)&&!raceStarted&&!pending&&position==jobs.size(),"start real two-core race at stopped prefix");
    raceStarted=true;raceOutstanding=2;Addr b=privateReturnStride;bool stores=sharedTagOnlyScenario==11;
    for(unsigned which=0;which<2;which++){
        unsigned core=which?(stores?2:1):0,job=jobs.size();uint8_t value=core?91:73;unsigned offset=stores?(core?1:0):0;
        Addr address=stores?b:(core?b:b+384);unsigned size=stores?1:64;
        if(pairExpansionProbe){core=2+which;address=0x1840+which*privateReturnStride;}
        jobs.push_back({core,address,stores,value});Line wanted=expected[address];
        auto req=std::make_shared<Request>(address+offset,size,0,requestor);req->setContext(core);
        if(pcProvenanceProbe){
            if(job%3==0)req->setPC(0);if(job%3==2)req->setPC(0x123456789abcdef0ULL);
            packetOriginTrace<<"create,"<<curTick()<<','<<job<<','<<core<<','<<address<<','<<stores<<','<<req->hasPC()<<','<<(req->hasPC()?req->getPC():0)<<'\n';packetOriginTrace.flush();
        }
        auto packet=new Packet(req,stores?MemCmd::WriteReq:MemCmd::ReadReq);packet->allocate();
        if(stores)packet->getPtr<uint8_t>()[0]=value;
        packet->pushSenderState(new RaceState(job,wanted));racePending[core]=packet;sendRace(core);
    }
}
void PactCoherentTrainer::sendRace(unsigned core){
    auto packet=racePending.at(core);check(packet!=nullptr,"actual pending race retry");
    auto state=dynamic_cast<RaceState*>(packet->senderState);check(state!=nullptr,"race packet identity");
    // The accepted RubyPort owns the packet and pushes its own sender state.
    // Retain diagnostics before transfer; never inspect its new stack here.
    unsigned job=state->job;const auto j=jobs[job];Addr actual=packet->getAddr();unsigned size=packet->getSize();
    if(!ports[core]->sendTimingReq(packet))return;
    raceTrace<<"issue,"<<curTick()<<','<<job<<','<<core<<','<<actual<<','<<j.address<<','<<size<<','<<unsigned(j.value)<<','<<j.write<<'\n';raceTrace.flush();racePending[core]=nullptr;
}
bool PactCoherentTrainer::receivedRace(PacketPtr p,RaceState *state){
    check(raceStarted&&!raceFinished&&raceOutstanding&&state->job<jobs.size(),"race response identity");
    auto j=jobs[state->job];unsigned offset=j.write?(j.core?1:0):0,size=j.write?1:64;
    check(!p->isError()&&p->cmd==(j.write?MemCmd::WriteResp:MemCmd::ReadResp)&&p->getAddr()==j.address+offset&&p->getSize()==size,"race response command/address/size");
    if(j.write)expected[j.address][offset]=j.value;
    else for(unsigned i=0;i<64;i++)check(p->getConstPtr<uint8_t>()[i]==state->wanted[i],"actual concurrent read full-line bytes");
    raceTrace<<"response,"<<curTick()<<','<<state->job<<','<<j.core<<','<<p->getAddr()<<','<<j.address<<','<<size<<','<<unsigned(j.value)<<','<<j.write<<'\n';raceTrace.flush();
    ++completed;--raceOutstanding;delete state;delete p;
    if(!raceOutstanding){
        raceFinished=true;position=jobs.size();
        if(pairExpansionProbe){
            for(unsigned core:{0,1,2,3})for(Addr address:{Addr(0x1840),Addr(0x1840+privateReturnStride)})
                jobs.push_back({core,address,false});
        }else for(unsigned core:{0,1,2})jobs.push_back({core,privateReturnStride,false});
        schedule(issueEvent,clockEdge(Cycles(1)));
    }
    return true;
}
void PactCoherentTrainer::send(){
    check(pending!=nullptr,"unsolicited CPU request retry");
    const auto j=jobs[position];auto packet=pending;
    if(!ports[j.core]->sendTimingReq(packet))return;
    pending=nullptr;trace<<"issue,"<<curTick()<<','<<position<<','<<j.core<<','<<j.address<<','<<j.write<<','<<unsigned(j.value)<<'\n';trace.flush();
}
bool PactCoherentTrainer::received(PacketPtr p){
    auto sender=p->popSenderState();
    if(auto race=dynamic_cast<RaceState*>(sender))return receivedRace(p,race);
    auto state=dynamic_cast<State*>(sender);check(state&&state->position==position,"CPU response identity");
    const auto j=jobs[position];check(!p->isError()&&p->getAddr()==j.address&&
        p->cmd==(j.write?MemCmd::WriteResp:MemCmd::ReadResp),"CPU response command/address/error");
    if(!j.write)for(unsigned i=0;i<64;i++)check(p->getConstPtr<uint8_t>()[i]==state->wanted[i],"latest full-line bytes");
    trace<<"response,"<<curTick()<<','<<position<<','<<j.core<<','<<j.address<<','<<j.write<<','<<unsigned(j.value)<<'\n';trace.flush();
    ++position;++completed;schedule(issueEvent,clockEdge(Cycles(j.pause+1)));delete state;delete p;return true;
}
}

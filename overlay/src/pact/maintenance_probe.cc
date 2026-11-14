#include "pact/maintenance_probe.hh"
#include "base/output.hh"
#include "sim/sim_exit.hh"
#include <algorithm>
#include <iostream>
#include <sstream>
namespace gem5 {
PactMaintenanceProbe::Line PactMaintenanceProbe::raw(unsigned seed){
    Line value;uint64_t x=seed;for(auto &b:value){x^=x<<13;x^=x>>7;x^=x<<17;b=uint8_t(x);}return value;
}
PactMaintenanceProbe::PactMaintenanceProbe(const PactMaintenanceProbeParams &p):ClockedObject(p),dma(name()+".dma",*this,true,0),
    target(p.target),operation(p.operation),flushCore(p.flush_core),flushOffset(p.flush_offset),repetitions(p.repetitions),requestor(p.system->getRequestorId(this)),
    issueEvent([this]{issueRead();},name()+".read"){
    fatal_if(p.port_ports_connection_count!=3||p.port_dma_connection_count!=1||operation<1||operation>4||flushCore>=3||flushOffset>63||!repetitions||(repetitions>1&&operation!=4)||target%64,
        "Maintenance fixture requires three real CPU sequencers and one DMA sequencer");
    for(unsigned c=0;c<3;c++)ports.emplace_back(new ProbePort(name()+".ports"+std::to_string(c),*this,false,c));
    if(p.raw_initial)wanted=raw(77);else wanted.fill(37);
    trace.open(simout.resolve(name()+".maintenance-packets.csv"));
    trace<<"phase,tick,job,device,core,packet_address,line_address,size,command,data_hex\n";
}
Port &PactMaintenanceProbe::getPort(const std::string &n,PortID id){
    if(n=="ports")return *ports.at(id);if(n=="dma")return dma;return ClockedObject::getPort(n,id);
}
void PactMaintenanceProbe::check(bool ok,const char *message){++checks;panic_if(!ok,"Maintenance oracle: %s",message);}
std::string PactMaintenanceProbe::packetRow(PacketPtr packet,bool device,unsigned core) const {
    std::ostringstream row;
    row<<curTick()<<','<<(phase==1?round:repetitions+readIndex)<<','<<device<<','<<core<<','<<packet->getAddr()<<','<<target<<','
        <<packet->getSize()<<','<<packet->cmdString()<<',';
    if(packet->hasData()&&(packet->isWrite()||packet->isResponse())){
        static const char digits[]="0123456789abcdef";
        for(unsigned i=0;i<packet->getSize();i++){auto b=packet->getConstPtr<uint8_t>()[i];row<<digits[b>>4]<<digits[b&15];}
    }
    return row.str();
}
void PactMaintenanceProbe::note(const char *p,PacketPtr packet,bool device,unsigned core){
    trace<<p<<','<<packetRow(packet,device,core)<<'\n';trace.flush();
}
void PactMaintenanceProbe::begin(){
    check(gate&&phase==0&&!pending&&!outstanding,"begin at stopped/drained ordinary CPU prefix");phase=1;
    unsigned offset=operation==3?11:operation==4?flushOffset:0,size=operation==3?17:operation==4?1:64;
    bool write=operation==2||operation==3;
    auto req=std::make_shared<Request>(target+offset,size,0,requestor);req->setContext(operation==4?flushCore:0);
    pending=new Packet(req,operation==4?MemCmd::CleanInvalidReq:write?MemCmd::WriteReq:MemCmd::ReadReq);
    if(operation!=4)pending->allocate();
    if(write){auto value=raw(199);std::copy_n(value.begin(),size,pending->getPtr<uint8_t>());std::copy_n(value.begin(),size,wanted.begin()+offset);}
    pendingDevice=operation!=4;pendingCore=operation==4?flushCore:0;send();
}
void PactMaintenanceProbe::send(){
    check(pending&&!outstanding,"send one actual request");
    auto packet=pending;auto &port=pendingDevice?dma:*ports.at(pendingCore);
    // Packet ownership transfers on acceptance; record the request beforehand.
    auto row=packetRow(packet,pendingDevice,pendingCore);
    if(!port.sendTimingReq(packet)){trace<<"retry,"<<row<<'\n';trace.flush();return;}
    trace<<"issue,"<<row<<'\n';trace.flush();
    pending=nullptr;outstanding=true;
}
void PactMaintenanceProbe::retry(bool device,unsigned core){check(pendingDevice==device&&pendingCore==core,"retry actual port identity");send();}
bool PactMaintenanceProbe::received(PacketPtr packet,bool device,unsigned core){
    check(outstanding&&!pending&&device==pendingDevice&&core==pendingCore&&!packet->isError(),"actual response/port identity");
    check(packet->getAddr()==target+(phase==1?(operation==3?11:operation==4?flushOffset:0):0),"response physical address");
    if(phase==1){
        check(packet->cmd==(operation==4?MemCmd::CleanInvalidResp:operation==1?MemCmd::ReadResp:MemCmd::WriteResp),"device/flush response command");
        if(operation==1)for(unsigned i=0;i<64;i++)check(packet->getConstPtr<uint8_t>()[i]==wanted[i],"actual DMA read latest full-line bytes");
    }else{
        check(phase==3&&packet->cmd==MemCmd::ReadResp&&packet->getSize()==64,"ordinary post-maintenance read response");
        for(unsigned i=0;i<64;i++)check(packet->getConstPtr<uint8_t>()[i]==wanted[i],"post-maintenance actual CPU full-line bytes");
    }
    note("response",packet,device,core);outstanding=false;delete packet;
    if(phase==1){phase=2;exitSimLoop("PACT maintenance request completed");}
    else if(++readIndex==3){phase=4;std::cout<<"PACT_MAINTENANCE_RESULT {\"status\":\"passed\",\"checks\":"<<checks<<",\"operation\":"<<operation<<"}\n";exitSimLoop("PACT maintenance CPU oracle passed");}
    else schedule(issueEvent,clockEdge(Cycles(1)));
    return true;
}
unsigned PactMaintenanceProbe::verifyMemory(){
    check(phase==2&&gate&&!outstanding&&!pending,"verify after real response and complete system drain");
    auto actual=gate->readFlushedMemory(target);for(unsigned i=0;i<64;i++)check(actual[i]==wanted[i],"actual RAM and complete L1/L2/native absence after maintenance");return 64;
}
void PactMaintenanceProbe::repeatFlush(){check(operation==4&&phase==2&&round+1<repetitions&&!pending&&!outstanding,"repeat after actual retirement");++round;phase=0;begin();}
void PactMaintenanceProbe::resumeReads(){check(phase==2&&round+1==repetitions&&!pending&&!outstanding,"resume real CPU reads");phase=3;schedule(issueEvent,clockEdge(Cycles(1)));}
void PactMaintenanceProbe::issueRead(){
    check(phase==3&&!pending&&!outstanding&&readIndex<3,"ordinary post-maintenance request");
    static const unsigned order[]={2,0,1};pendingCore=order[readIndex];pendingDevice=false;
    auto req=std::make_shared<Request>(target,64,0,requestor);req->setContext(pendingCore);
    pending=new Packet(req,MemCmd::ReadReq);pending->allocate();send();
}
}

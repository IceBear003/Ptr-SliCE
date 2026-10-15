#include "pact/ruby_data_tester.hh"
#include "base/logging.hh"
#include "base/output.hh"
#include "sim/sim_exit.hh"
#include <algorithm>
#include <iostream>
namespace gem5 {
PactRubyDataTester::PactRubyDataTester(const PactRubyDataTesterParams &p):ClockedObject(p),
    ruby::Consumer(this),
    endpoint(p.endpoint),negative(p.negative),event([this]{step();},name()+".step"){}
void PactRubyDataTester::check(bool ok,const char *m){++checks;panic_if(!ok,"Ruby data oracle: %s",m);}
PactRubyDataTester::Image PactRubyDataTester::seed(unsigned line,unsigned revision){
    Image x{};for(unsigned i=0;i<64;i++){
        if(line%4==0)x[i]=revision?uint8_t(19+i+revision):0;
        else if(line%4==1)x[i]=uint8_t(7*(i%8)+line+revision);
        else if(line%4==2)x[i]=uint8_t(11+line+(i/8)+revision);
        else x[i]=uint8_t(37*i+29*line+13*revision+(i*i));
    }return x;
}
ruby::DataBlock PactRubyDataTester::block(const Image &x){ruby::DataBlock b(64);b.setData(x.data(),0,64);return b;}
void PactRubyDataTester::startup(){
    wakeTrace.open(simout.resolve(name()+".wake.csv"));
    wakeTrace<<"tick,phase,address,token,ready_count\n";
    if(negative.empty())endpoint->bindConsumer(this);
    for(unsigned n=0;n<96;n++){
        Addr address=128*n;auto x=seed(n);expected[address]=x;endpoint->functionalWrite(address,block(x));
    }
    for(unsigned n=0;n<64;n++)program.push_back({128*n,true,false,false,seed(n)});
    for(unsigned n=0;n<64;n++)program.push_back({128*n,false,false,false,{}});
    for(unsigned n=56;n<64;n++)program.push_back({128*n,true,false,true,seed(n,1)});
    for(unsigned n=4;n<8;n++)program.push_back({128*n,true,true,true,seed(n,2)});
    for(unsigned n=0;n<32;n++)program.push_back({128*n,true,false,false,{},true});
    for(unsigned n=0;n<64;n++)program.push_back({128*n,false,false,false,{}});
    schedule(event,clockEdge(Cycles(1)));
}
void PactRubyDataTester::wakeup(){
    if(finished)return;
    ++notifications;
    if(burst){
        unsigned count=0;
        for(unsigned n=0;n<8;n++)count+=endpoint->ready(burstAddresses[n],burstTokens[n]);
        check(burstSubmitted&&count>0,"Ruby Consumer woke without an actual ready burst frame");
        wakeTrace<<curTick()<<",burst,0,0,"<<count<<'\n';
    }else{
        check(pending&&position<program.size()&&endpoint->ready(program[position].address,token),
            "Ruby Consumer woke before the actual sequential read completion");
        wakeTrace<<curTick()<<",sequential,"<<program[position].address<<','<<token<<",1\n";
    }
    wakeTrace.flush();step();
}
void PactRubyDataTester::step(){
    if(finished)return;
    if(!negative.empty()){
        if(!negativeSubmitted){
            if(negative=="address"){endpoint->submitRead(1,1);panic("Malformed address accepted");}
            if(negative=="dirty"){endpoint->submitWrite(0,1,block(seed(0)),true,false);panic("Clean update accepted");}
            bool commandFault=negative=="read-command"||negative=="write-command";
            if(commandFault)endpoint->injectNextReplyCommand();
            if(negative=="write-command")
                check(endpoint->submitWrite(0,1,block(seed(0,1)),true,true),"negative fixture write acceptance");
            else check(endpoint->submitRead(0,1),"negative fixture read acceptance");
            negativeSubmitted=true;
            if(negative=="early")endpoint->getData(0,1);
        }else if(endpoint->ready(0,1)){
            if(negative=="token")endpoint->getData(0,2);
            else if(negative=="double"){
                endpoint->injectReadyBit(0,1,0);endpoint->injectReadyBit(0,1,1);endpoint->getData(0,1);
            }else panic("Unknown / unexpectedly successful negative fixture");
            panic("Invalid data interface operation returned success");
        }
        schedule(event,clockEdge(Cycles(1)));return;
    }
    if(!burst&&position<program.size()){
        const auto &op=program[position];
        if(!pending){
            bool accepted;
            if(op.write){auto desired=op.useCurrent?expected.at(op.address):op.data;
                auto input=block(desired);accepted=endpoint->submitWrite(op.address,token,input,op.semantic,op.dirty);
                if(accepted){expected[op.address]=desired;for(unsigned i=0;i<64;i++)input.setByte(i,0xcc);}}
            else accepted=endpoint->submitRead(op.address,token);
            check(accepted,"sequential interface rejected quiescent caller");pending=true;
            check(!endpoint->ready(op.address,token),"submission answered before actual MLC access");
        }else if(endpoint->ready(op.address,token)){
            auto data=endpoint->getData(op.address,token);
            for(unsigned i=0;i<64;i++)check(data.getByte(i)==expected.at(op.address)[i],"actual latest-byte read / write readback");
            check(!endpoint->submitRead(op.address,token+1000),"same address reused before caller retire");
            endpoint->retire(op.address,token);check(!endpoint->ready(op.address,token),"retired generation remained ready");
            ++done;++position;++token;pending=false;
            schedule(event,clockEdge(Cycles(1)));
        }else{
            panic("Positive Ruby interface test polled instead of waiting for Consumer completion");
        }
        // No polling while a request is active: only the actual endpoint
        // completion can schedule Consumer::wakeup and advance this job.
        return;
    }
    burst=true;
    if(!burstSubmitted){
        for(unsigned n=0;n<8;n++){
            burstAddresses[n]=128*(64+n);burstTokens[n]=token++;auto x=seed(64+n,3);auto data=block(x);
            check(endpoint->submitWrite(burstAddresses[n],burstTokens[n],data,true,true),"eight finite frames not accepted");
            expected[burstAddresses[n]]=x;for(unsigned i=0;i<64;i++)data.setByte(i,0xa5);
        }
        check(endpoint->inFlight()==8&&!endpoint->submitRead(128*72,token),"ninth request escaped finite credit");
        burstSubmitted=true;
    }
    bool all=true;for(unsigned n=0;n<8;n++)all=all&&endpoint->ready(burstAddresses[n],burstTokens[n]);
    if(!all)return;
    // Hold the final completed frame for at least one more cycle, including
    // when its Ready event shares an edge with an earlier frame's callback.
    if(!burstRelease){burstRelease=clockEdge(Cycles(1));schedule(event,burstRelease);return;}
    if(curTick()<burstRelease)return;
    // Every actual 576-bit response-word single upset while held by caller.
    for(unsigned bit=0;bit<576;bit++){
        endpoint->injectReadyBit(burstAddresses[0],burstTokens[0],bit);
        auto data=endpoint->getData(burstAddresses[0],burstTokens[0]);
        for(unsigned i=0;i<64;i++)check(data.getByte(i)==expected.at(burstAddresses[0])[i],"ready word single-bit correction");
    }
    for(unsigned n=0;n<8;n++){
        auto data=endpoint->getData(burstAddresses[n],burstTokens[n]);
        auto again=endpoint->getData(burstAddresses[n],burstTokens[n]);
        for(unsigned i=0;i<64;i++)check(data.getByte(i)==expected.at(burstAddresses[n])[i]&&again.getByte(i)==data.getByte(i),
            "held actual data changed / original poisoned input answered");
        endpoint->retire(burstAddresses[n],burstTokens[n]);++done;
    }
    check(endpoint->eccCorrections()==576,"exact single-error correction / scrub count");
    check(endpoint->peakInFlight()==8&&endpoint->inFlight()==0&&endpoint->requestRetries()>0,"finite frames / actual port retry coverage");
    check(endpoint->retiredTransactions()==done,"caller lifetime / retirement count");finish();
}
void PactRubyDataTester::finish(){
    finished=true;
    check(notifications>=237&&notifications<=244,"actual Consumer notification coverage");
    std::cout<<"PACT_RUBY_DATA_RESULT {\"status\":\"passed\",\"operations\":"<<done<<",\"checks\":"<<checks
        <<",\"peak_frames\":"<<endpoint->peakInFlight()<<",\"port_retries\":"<<endpoint->requestRetries()
        <<",\"denied\":"<<endpoint->deniedSubmissions()<<",\"corrected\":"<<endpoint->eccCorrections()
        <<",\"consumer_wakeups\":"<<notifications<<"}\n";
    exitSimLoop("PACT Ruby data interface oracle passed");
}
}

#include "Vpact_cache_data.h"
#include "Vpact_cache_data___024root.h"
#include "verilated.h"
#include "../core/codec.hh"
#include <map>
#include <random>
#include <iostream>
#include <optional>
#include <stdexcept>
using namespace pact;
#ifndef PACT_TEST_BANK_BITS
#define PACT_TEST_BANK_BITS 0
#define PACT_TEST_BANK_ID 0
#endif
template<class Signal>static void drive(Signal &signal,const Line &line) {
    for(unsigned i=0;i<16;i++)signal[i]=word(line.data()+4*i,4);
}
template<class Signal>static Line read(const Signal &signal) {
    Line line{};for(unsigned i=0;i<16;i++)put(line.data()+4*i,signal[i],4);return line;
}
struct Response {bool hit=false,miss=false,error=false,corrected=false,delta=false;unsigned mode=0,tile=0;Line data{};};
struct HeldWb {uint64_t address;bool dirty;Line data;};
#include "rtl_cache_tbe_fault.hh"
int main(int argc,char **argv) {
    Verilated::commandArgs(argc,argv);Vpact_cache_data d;std::mt19937_64 random(20261014);
    // Independent newest-value and backing-memory maps. Neither supplies hit data.
    std::map<uint64_t,Line> expected,backing;
    std::optional<HeldWb> stalledWb;
    std::optional<Response> stalledResponse;
    uint64_t ticks=0,checks=0,requests=0,responses=0,writebacks=0,dirtyWritebacks=0,memReads=0;
    uint64_t wh=0,ws=0,rs=0,rh=0,arrayStart=0;unsigned arrayOp=0;
    bool arrayActive=false,memPending=false;uint64_t memoryAddress=0;unsigned memoryCountdown=0;
    Response last;
    auto physicalAddress=[](uint64_t logical){return ((logical>>6)<<(6+PACT_TEST_BANK_BITS))|
        (uint64_t(PACT_TEST_BANK_ID)<<6);};
    auto check=[&](bool value,const std::string &message){++checks;if(!value)throw std::runtime_error(message+" at cycle "+std::to_string(ticks));};
    auto capture=[&]{return Response{bool(d.resp_hit),bool(d.resp_miss),bool(d.resp_error),bool(d.resp_corrected),
        bool(d.resp_delta),unsigned(d.resp_mode),unsigned(d.resp_tile),read(d.resp_data)};};
    auto sameResponse=[](const Response &a,const Response &b){return a.hit==b.hit&&a.miss==b.miss&&a.error==b.error&&
        a.corrected==b.corrected&&a.delta==b.delta&&a.mode==b.mode&&a.tile==b.tile&&a.data==b.data;};
    auto tick=[&] {
        d.clk=0;d.resp_ready=random()%4!=0;d.wb_ready=random()%4!=0;d.mem_read_ready=random()%4!=0;
        d.mem_resp_valid=memPending&&memoryCountdown==0;
        if(d.mem_resp_valid)drive(d.mem_resp_data,backing[memoryAddress]);
        d.eval();
        if(!d.reset) {
            if(d.req_valid&&d.req_ready)++requests;
            if(stalledWb)check(d.wb_valid&&d.wb_addr==stalledWb->address&&bool(d.wb_dirty)==stalledWb->dirty&&
                read(d.wb_data)==stalledWb->data,"victim changed while backpressured");
            if(d.wb_valid) {
                Line image=read(d.wb_data);
                if(d.wb_dirty)check(image==expected[d.wb_addr],"dirty victim not the newest logical line");
                if(d.wb_ready){++writebacks;if(d.wb_dirty){backing[d.wb_addr]=image;++dirtyWritebacks;}stalledWb.reset();}
                else stalledWb=HeldWb{d.wb_addr,bool(d.wb_dirty),image};
            }
            if(stalledResponse)check(d.resp_valid&&sameResponse(capture(),*stalledResponse),"response changed while backpressured");
            if(d.resp_valid) {
                if(d.resp_ready){last=capture();++responses;stalledResponse.reset();}
                else stalledResponse=capture();
            }
            if(d.mem_read_valid&&d.mem_read_ready) {
                check(!memPending,"multiple memory reads without an identity / credit");
                memoryAddress=d.mem_read_addr;memPending=true;memoryCountdown=7+random()%9;++memReads;
            }else if(d.mem_resp_valid&&d.mem_resp_ready)memPending=false;
            else if(memPending&&memoryCountdown)--memoryCountdown;
            auto *root=d.rootp;
            if(root->pact_cache_data__DOT__physical__DOT__cmd_valid&&root->pact_cache_data__DOT__physical__DOT__cmd_ready) {
                check(!arrayActive,"array commands overlap");arrayActive=true;arrayStart=ticks;
                arrayOp=root->pact_cache_data__DOT__operation;
                if(arrayOp==0)++rs;if(arrayOp==1)++rh;if(arrayOp==2)++wh;if(arrayOp==3)++ws;
            }
            if(root->pact_cache_data__DOT__array_done) {
                check(arrayActive,"array completion without a command");
                // done is observed on the edge after the primitive completed.
                check(ticks-arrayStart==(arrayOp==0?4:arrayOp==1?8:arrayOp==2?20:8)+1,
                      "physical primitive latency differs from declared cycles");arrayActive=false;
            }
        }
        d.clk=1;d.eval();++ticks;
    };
    d.reset=1;d.req_valid=0;d.train_valid=0;d.train_region=0;d.train_event=0;
    for(unsigned i=0;i<3;i++)tick();d.reset=0;d.clk=0;d.eval();
    auto transact=[&](uint64_t address,bool write,const Line &input,uint64_t mask=UINT64_MAX,bool error=false,bool semantic=true) {
        address=physicalAddress(address);
        Line want=expected[address];if(write&&!error)for(unsigned i=0;i<64;i++)if(mask&(uint64_t(1)<<i))want[i]=input[i];
        if(write&&!error)expected[address]=want;
        d.req_addr=address;d.req_write=write;d.req_update=write&&semantic;d.req_dirty=write;d.req_delta_enable=1;
        d.req_byte_mask=mask;drive(d.req_data,input);d.req_valid=1;d.clk=0;d.eval();
        unsigned timeout=0;while(!d.req_ready){tick();check(++timeout<3000,"admission timeout");}
        auto before=requests;auto responseBefore=responses;tick();d.req_valid=0;
        while(responses==responseBefore){tick();check(++timeout<3000,"response timeout");}
        check(requests==before+1,"request replay / loss");check(last.error==error,"unexpected data error response");
        if(error)check(last.data==Line{},"bad ECC data exposed as a successful payload");
        else if(!write)check(last.data==want,"cache read / fill differs from independent data oracle");
        return last;
    };
    auto noise=[&]{Line x;for(auto &b:x)b=random();return x;};
    auto repeated=[](uint64_t value){Line x;for(unsigned i=0;i<8;i++)put(x.data()+8*i,value,8);return x;};
    auto flip=[&](unsigned row,bool soft,unsigned bit) {
        check(bit<288,"bad physical fault index");
        if(soft)d.rootp->pact_cache_data__DOT__physical__DOT__soft_words[row][bit/32]^=uint32_t(1u<<(bit%32));
        else d.rootp->pact_cache_data__DOT__physical__DOT__hard_words[row][bit/32]^=uint32_t(1u<<(bit%32));
        d.clk=0;d.eval();
    };
    Line zero{};auto h=transact(0,true,zero);check(h.mode==2,"cold compressed H fixture");
    for(unsigned i=0;i<180;i++)tick();
    auto softImage=repeated(0xfedcba9876543210ULL);
    transact(4160,true,repeated(17));transact(4160,true,repeated(18));
    auto shared=transact(4096,true,softImage);check(shared.mode==4,"automatic full-data sharing fixture");
    transact(0,false,noise());transact(4096,false,noise());
    unsigned sharedRow=shared.tile;flip(sharedRow,true,0);flip(sharedRow,true,1);
    auto beforeWh=wh,beforeWb=writebacks;
    transact(0,true,zero,UINT64_MAX,true);
    check(wh==beforeWh&&writebacks==beforeWb,"uncorrectable dirty sibling was overwritten / handed off");
    flip(sharedRow,true,0);flip(sharedRow,true,1);transact(4096,false,noise());
    transact(0,true,zero);check(writebacks>beforeWb,"strict exit did not transfer dirty S");
    auto refetch=transact(4096,false,noise());check(refetch.miss,"evicted independent S did not refetch");
    transact(4096,false,noise());
    // Under the native cold policy the HS main update may become S. Rebuild
    // a genuine stable H owner without fabricating a semantic application write.
    d.train_region=0;d.train_event=3;
    for(unsigned n=0;n<6;n++){
        d.train_valid=1;d.clk=0;d.eval();while(!d.train_ready)tick();tick();d.train_valid=0;
        for(unsigned k=0;k<5;k++)tick();
    }
    auto stableHard=transact(0,true,zero,UINT64_MAX,false,false);
    check(stableHard.mode==2,"stable evidence did not restore H fixture");
    // Grow the independent S into a raw Pair: the H owner must be handed
    // off first, and the S owner's new full image must survive H erosion.
    for(unsigned i=0;i<256;i++)tick();
    transact(8256,true,repeated(31));transact(8256,true,repeated(32));
    auto secondShared=transact(8192,true,repeated(33));check(secondShared.mode==4,"S-growth sharing fixture");
    beforeWb=writebacks;auto growth=transact(8192,true,noise());
    check(growth.mode==1&&!growth.delta&&writebacks>beforeWb,"raw S growth did not safely evict independent H");
    transact(8192,false,noise());auto hRefetch=transact(0,false,noise());check(hRefetch.miss,"evicted H owner was not refetched");
    Line sparse{};for(unsigned i=0;i<24;i++)sparse[i]=uint8_t(31*i+11);
    check(encode(sparse).length==64,"sparse delta fixture must not ordinary-compress");
    beforeWh=wh;auto delta=transact(0,true,sparse);check(delta.delta&&delta.mode==1&&wh==beforeWh,"frozen-H delta admission");
    transact(0,false,noise());Line partial=noise();partial[24]=91;
    auto overflow=transact(0,true,partial,uint64_t(1)<<24);check(!overflow.delta&&overflow.mode==1&&wh==beforeWh+1,"25-byte frozen-base overflow");
    transact(0,false,noise());
    for(unsigned format=1;format<=4;format++) {
        Line x{};
        if(format==1)x=repeated(UINT64_MAX-1234);
        if(format==2)for(unsigned i=0;i<8;i++)put(x.data()+8*i,UINT64_MAX-128+i,8);
        if(format==3)for(unsigned i=0;i<8;i++)put(x.data()+8*i,100000+1024*i,8);
        if(format==4)for(unsigned i=0;i<16;i++)put(x.data()+4*i,1000000000+i,4);
        check(encode(x).format==format,"format-specific full data fixture");
        uint64_t address=(format+3)*4096+(format%2)*64;
        transact(address,true,x);transact(address,false,noise());
    }
    auto raw=noise();check(encode(raw).format==15,"raw fixture");transact(32768,true,raw);transact(32768,false,noise());
    // A previously unseen partial write must fetch the old full image, not
    // initialize unmasked bytes from the poisoned request payload.
    auto memoryBefore=memReads;transact(65536,true,noise(),uint64_t(255)<<17);
    check(memReads==memoryBefore+1,"partial miss did not obtain backing image");transact(65536,false,noise());
    auto healthy=transact(122880,true,repeated(0x0102030405060708ULL));unsigned row=healthy.tile;
    check(healthy.mode==2||healthy.mode==3,"fault fixture must be one actual compressed domain");bool faultSoft=healthy.mode==3;
    flip(row,faultSoft,0);auto corrected=transact(122880,false,noise());check(corrected.corrected,"data single-bit correction not reported");
    flip(row,faultSoft,0);flip(row,faultSoft,0);flip(row,faultSoft,1);transact(122880,false,noise(),UINT64_MAX,true);
    beforeWh=wh;transact(122880,true,noise(),1,true);check(wh==beforeWh,"partial merge proceeded after uncorrectable old data");
    flip(row,faultSoft,0);flip(row,faultSoft,1);transact(122880,false,noise());
    uint64_t highAddress=uint64_t(1)<<(47-PACT_TEST_BANK_BITS);
    transact(highAddress,true,repeated(0x8877665544332211ULL));transact(highAddress,false,noise());
    beforeWh=wh;auto beforeWs=ws;transact(0,true,noise(),0,true);
    check(wh==beforeWh&&ws==beforeWs,"invalid zero-mask write altered physical data");
    for(unsigned n=0;n<5000;n++) {
        uint64_t address=(random()%64)*64+(random()%4)*4096;bool write=n%3!=2;Line image=noise();
        if(n%7==0)image=zero;
        else if(n%5==0)image=repeated(random());
        else if(n%11==0){image=expected[physicalAddress(address)];image[random()%64]^=uint8_t(random()|1);}
        uint64_t mask=UINT64_MAX;
        if(write&&n%4==0){unsigned size=1+random()%16,offset=random()%(65-size);mask=((uint64_t(1)<<size)-1)<<offset;}
        transact(address,write,image,mask);
    }
    check(dirtyWritebacks>100&&memReads>100&&wh>0&&ws>0&&rs>0&&rh>0,"missing physical / eviction coverage");
    auto protectedTbe=checkTbeProtection();
    std::cout<<"{\"status\":\"passed\",\"bank_bits\":"<<PACT_TEST_BANK_BITS<<",\"bank_id\":"<<PACT_TEST_BANK_ID
        <<",\"requests\":"<<requests<<",\"checks\":"<<checks<<",\"rtl_cycles\":"<<ticks
        <<",\"dirty_writebacks\":"<<dirtyWritebacks<<",\"memory_reads\":"<<memReads
        <<",\"R_S\":"<<rs<<",\"R_H\":"<<rh<<",\"W_H\":"<<wh<<",\"W_S\":"<<ws
        <<",\"tbe_fault_checks\":"<<protectedTbe.checks<<",\"tbe_single_faults\":"<<protectedTbe.singleFaults
        <<",\"tbe_fatal_episodes\":"<<protectedTbe.fatalEpisodes<<"}\n";
}

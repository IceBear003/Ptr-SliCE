#pragma once
// Additional independent episodes for the integrated protected transaction.
// Fatal episodes are discarded, NOT recovered by clearing valid/cache state.
struct TbeFaultEvidence {uint64_t checks=0,singleFaults=0,fatalEpisodes=0;};
struct TbeFaultFixture {
    Vpact_cache_data d;
    std::map<uint64_t,Line> expected,backing;
    TbeFaultEvidence &e;
    uint64_t cycles=0,wh=0,ws=0,commits=0,writebacks=0,responses=0,reads=0;
    bool pending=false;uint64_t memoryAddress=0;unsigned delay=0;
    static uint64_t pa(uint64_t logical) {return ((logical>>6)<<(6+PACT_TEST_BANK_BITS))|
        (uint64_t(PACT_TEST_BANK_ID)<<6);}
    void check(bool ok,const char *message) {++e.checks;if(!ok)throw std::runtime_error(
        std::string("protected TBE: ")+message+" at cycle "+std::to_string(cycles));}
    void settle() {d.clk=0;d.eval();}
    explicit TbeFaultFixture(TbeFaultEvidence &evidence):e(evidence) {
        d.reset=1;d.req_valid=0;d.req_addr=0;d.req_write=0;d.req_update=0;
        d.req_dirty=0;d.req_delta_enable=0;d.req_byte_mask=UINT64_MAX;
        d.train_valid=0;d.train_region=0;d.train_event=0;
        d.resp_ready=0;d.wb_ready=1;d.mem_read_ready=1;d.mem_resp_valid=0;
        for(unsigned n=0;n<3;n++)tick();d.reset=0;settle();
    }
    void tick() {
        d.mem_resp_valid=pending&&delay==0;
        if(d.mem_resp_valid)drive(d.mem_resp_data,backing[memoryAddress]);
        settle();
        if(!d.reset) {
            auto *r=d.rootp;
            if(r->pact_cache_data__DOT__physical__DOT__cmd_valid&&r->pact_cache_data__DOT__physical__DOT__cmd_ready) {
                if(r->pact_cache_data__DOT__operation==2)++wh;
                if(r->pact_cache_data__DOT__operation==3)++ws;
            }
            if(r->pact_cache_data__DOT__physical__DOT__finalize_valid)++commits;
            if(d.wb_valid&&d.wb_ready) {
                if(d.wb_dirty) {check(read(d.wb_data)==expected[d.wb_addr],"dirty exit payload");backing[d.wb_addr]=read(d.wb_data);}
                ++writebacks;
            }
            if(d.resp_valid&&d.resp_ready)++responses;
            if(d.mem_read_valid&&d.mem_read_ready) {
                check(!pending,"backing read credit reused");memoryAddress=d.mem_read_addr;
                pending=true;delay=5;++reads;
            }else if(d.mem_resp_valid&&d.mem_resp_ready)pending=false;
            else if(pending&&delay)--delay;
        }
        d.clk=1;d.eval();++cycles;
    }
    template<class Predicate>void wait(Predicate predicate,const char *message) {
        unsigned n=0;settle();while(!predicate()) {tick();settle();check(++n<1500,message);}
    }
    void submit(uint64_t address,bool write,const Line &x,uint64_t mask=UINT64_MAX) {
        address=pa(address);wait([&]{return d.req_ready;} ,"admission timeout");
        if(write)for(unsigned i=0;i<64;i++)if(mask&(uint64_t(1)<<i))expected[address][i]=x[i];
        d.req_addr=address;d.req_write=write;d.req_update=write;d.req_dirty=write;
        d.req_delta_enable=0;d.req_byte_mask=mask;drive(d.req_data,x);d.req_valid=1;tick();
        d.req_valid=0;settle();
    }
    Response finish() {
        wait([&]{return d.resp_valid;},"completion timeout");
        check(!d.fatal_error&&!d.resp_error,"unexpected fatal / data error");
        return Response{bool(d.resp_hit),bool(d.resp_miss),bool(d.resp_error),bool(d.resp_corrected),
            bool(d.resp_delta),unsigned(d.resp_mode),unsigned(d.resp_tile),read(d.resp_data)};
    }
    void ack() {d.resp_ready=1;tick();d.resp_ready=0;settle();}
    void transact(uint64_t address,bool write,const Line &x,uint64_t mask=UINT64_MAX) {
        submit(address,write,x,mask);auto result=finish();
        if(!write)check(result.data==expected[pa(address)],"newest-value oracle mismatch");ack();
    }
    void flip(unsigned plane,unsigned bit) {
        if(plane<4) {check(bit<576,"bad TBE bit index");
            d.rootp->pact_cache_data__DOT__tbe_words[plane][bit/32]^=uint32_t(1u<<(bit%32));
        }else {check(plane==4&&bit<288,"bad write-stage bit index");
            d.rootp->pact_cache_data__DOT__write_stage_word[bit/32]^=uint32_t(1u<<(bit%32));}
        settle();
    }
    void single(unsigned plane,unsigned bit) {
        flip(plane,bit);check(d.tbe_corrected&&!d.fatal_error,"single upset not corrected before use");++e.singleFaults;
    }
    void fatal(unsigned plane,unsigned first=0,unsigned second=1) {
        flip(plane,first);flip(plane,second);check(d.fatal_error,"double error not detected immediately");
        const auto oldWh=wh,oldWs=ws,oldCommit=commits,oldWb=writebacks,oldResp=responses,oldReads=reads;
        auto closed=[&]{check(d.fatal_error&&!d.req_ready&&!d.resp_valid&&!d.mem_read_valid&&
            !d.mem_resp_ready&&!d.wb_valid&&!d.rootp->pact_cache_data__DOT__physical__DOT__cmd_valid&&
            !d.rootp->pact_cache_data__DOT__physical__DOT__finalize_valid,"fatal bank exposed a normal handshake");};
        closed();tick();closed();
        // Even if an external debugger repairs the bits, the sticky bank error
        // must not resume a partly programmed transaction or acknowledge it.
        flip(plane,first);flip(plane,second);
        d.resp_ready=1;d.wb_ready=1;
        for(unsigned n=0;n<80;n++) {closed();tick();}
        check(wh==oldWh&&ws==oldWs&&commits==oldCommit&&writebacks==oldWb&&responses==oldResp&&reads==oldReads,
            "fatal bank released data responsibility / issued work");++e.fatalEpisodes;
    }
};
static TbeFaultEvidence checkTbeProtection() {
    TbeFaultEvidence e;Line raw{};for(unsigned i=0;i<64;i++)raw[i]=uint8_t(i*53+7);
    if(encode(raw).format!=15)throw std::runtime_error("protected TBE raw fixture compressed");
    // Representative incoming/control/encoded upsets before actual consumers.
    for(unsigned plane:{0u,2u,3u,4u})for(unsigned bit:{0u,64u,256u}) {
        TbeFaultFixture f(e);f.submit(0,true,raw);
        if(plane==2)f.wait([&]{return f.d.rootp->pact_cache_data__DOT__outer==4;},"encoded consumer not reached");
        if(plane==4)f.wait([&]{return f.d.rootp->pact_cache_data__DOT__data_state==2;},"write-stage consumer not reached");
        f.single(plane,bit);auto written=f.finish();f.check(written.corrected,"transaction correction not reported");f.ack();
        f.transact(0,false,Line{});
    }
    // Correct a masked merge and its control, not just an idle unused register.
    for(unsigned plane:{0u,1u,3u}) {
        TbeFaultFixture f(e);Line old=raw,newImage{};newImage.fill(0xbd);
        f.expected[TbeFaultFixture::pa(0)]=old;f.backing[TbeFaultFixture::pa(0)]=old;
        f.submit(0,true,newImage,0xff00);f.wait([&]{return f.d.rootp->pact_cache_data__DOT__outer==7;},"merge consumer not reached");
        f.single(plane,plane==3?80:64);f.finish();f.ack();f.transact(0,false,Line{});
    }
    // All 2,592 protected storage bits (four 576-bit planes + write stage),
    // including ECC bits, while a read response is backpressured.
    {
        TbeFaultFixture f(e);f.transact(0,true,raw);f.submit(0,false,Line{});auto held=f.finish();
        for(unsigned plane=0;plane<5;plane++)for(unsigned bit=0;bit<(plane<4?576:288);bit++) {
            f.single(plane,bit);
            f.check(f.d.resp_valid&&read(f.d.resp_data)==raw&&bool(f.d.resp_hit)==held.hit&&
                bool(f.d.resp_miss)==held.miss&&bool(f.d.resp_corrected)==held.corrected&&
                !f.d.resp_error&&bool(f.d.resp_delta)==held.delta&&
                unsigned(f.d.resp_mode)==held.mode&&unsigned(f.d.resp_tile)==held.tile,"single error changed held response");
            f.tick();f.settle();f.check(!f.d.tbe_corrected&&!f.d.fatal_error,"single fault not scrubbed");
        }
        f.ack();f.transact(0,false,Line{});
    }
    // Double errors before programming, spanning data-data/data-ECC/ECC-ECC.
    for(unsigned plane=0;plane<5;plane++)for(unsigned kind=0;kind<3;kind++) {
        TbeFaultFixture f(e);f.submit(0,true,raw);
        if(plane==2)f.wait([&]{return f.d.rootp->pact_cache_data__DOT__outer==4;},"encoded double fixture");
        if(plane==4)f.wait([&]{return f.d.rootp->pact_cache_data__DOT__data_state==2;},"stage double fixture");
        f.check(f.wh==0&&f.ws==0&&f.commits==0,"pre-programming fault fixture too late");
        unsigned ecc=plane<4?512:256;
        f.fatal(plane,kind==2?ecc:0,kind==0?1:kind==1?ecc:ecc+1);
        f.check(f.wh==0&&f.ws==0&&f.commits==0,"double fault destroyed old physical representation");
    }
    // Mid-Pair failure: H is already installed and has invalidated S. There
    // must be NO successful response, S command, metadata commit or TBE reuse.
    for(unsigned plane=0;plane<5;plane++) {
        TbeFaultFixture f(e);f.submit(0,true,raw);
        f.wait([&]{return f.d.rootp->pact_cache_data__DOT__physical__DOT__hard_valid!=0;},"post-H fault fixture");
        f.check(f.wh==1&&f.ws==0&&f.commits==0,"post-H boundary skipped");f.fatal(plane);
        f.check(f.d.rootp->pact_cache_data__DOT__physical__DOT__soft_valid==0,"fatal Pair published / wrote S");
    }
    // A command accepted before the error may finish; cancelling it is not
    // assumed. The controller must still prevent S/commit/ACK afterwards.
    {
        TbeFaultFixture f(e);f.submit(0,true,raw);
        f.wait([&]{return f.wh==1;},"in-flight H fault fixture");
        f.check(f.d.rootp->pact_cache_data__DOT__physical__DOT__active&&
            f.d.rootp->pact_cache_data__DOT__physical__DOT__hard_valid==0,"H command already retired");
        f.fatal(0);
        f.check(f.d.rootp->pact_cache_data__DOT__physical__DOT__hard_valid!=0&&f.ws==0&&f.commits==0,
            "in-flight H did not retire safely into fatal bank");
    }
    // A pending dirty victim must not be handed off as zero/corrupt data.
    {
        TbeFaultFixture f(e);
        for(unsigned i=0;i<4;i++)f.transact(128*i,true,raw);
        f.d.wb_ready=0;f.submit(512,true,raw);f.wait([&]{return f.d.wb_valid;},"dirty WB fixture");
        f.check(f.d.wb_dirty&&read(f.d.wb_data)==f.expected[f.d.wb_addr],"dirty WB fixture data");f.fatal(1);
        f.check(f.commits==4&&f.writebacks==0,"dirty WB responsibility lost on fatal");
    }
    // Error while a memory response is outstanding: do not accept or release
    // its credit; and error in an already offered response cannot become ACK.
    {
        TbeFaultFixture f(e);f.submit(0,false,Line{});
        f.wait([&]{return f.pending;},"backing response fixture");f.fatal(3);
        f.check(f.pending&&f.reads==1&&f.responses==0,"backing response credit lost on fatal");
    }
    for(unsigned plane:{1u,3u}) {
        TbeFaultFixture f(e);f.transact(0,true,raw);f.submit(0,false,Line{});f.finish();f.fatal(plane);
    }
    return e;
}

#pragma once
struct MultiFaultEvidence {uint64_t checks=0,singles=0,fatals=0;};
static MultiFaultEvidence multiFaults() {
    MultiFaultEvidence evidence;
    auto storageFlip=[](MultiFixture &f,unsigned plane,unsigned bit){
        f.d.rootp->pact_cache_multi__DOT__storage__DOT__words[plane*8][bit/32]^=uint32_t(1u<<(bit%32));f.settle();
    };
    auto phase=[](MultiFixture &f){return (f.d.rootp->pact_cache_multi__DOT__descriptors[0][1]>>26)&7;};
    auto close=[&](MultiFixture &f){
        f.check(f.d.fatal_error,"multi double error not detected");
        f.d.req_valid=0;f.d.resp_ready=1;f.d.wb_ready=1;f.d.mem_read_ready=1;
        for(unsigned n=0;n<80;n++) {
            f.settle();auto *r=f.d.rootp;
            f.check(f.d.fatal_error&&!f.d.req_ready&&!f.d.resp_valid&&!f.d.mem_read_valid&&
                !f.d.mem_resp_ready&&!f.d.wb_valid&&!r->pact_cache_multi__DOT__engine__DOT__physical__DOT__cmd_valid&&
                !r->pact_cache_multi__DOT__engine__DOT__physical__DOT__finalize_valid,"parent fatal did not halt nested cache / ports");
            f.d.clk=1;f.d.eval();
        }
        ++evidence.fatals;
    };
    // Every data source is corrupted in the ACTUAL backing TBE RAM, not in a
    // test-only mirror. Sources are used after correction through fetch/fill.
    for(unsigned plane=0;plane<4;plane++) {
        MultiFixture f;f.holdMemory=true;auto input=f.noise();f.offer(0,true,input,0xff00);
        f.wait([&]{return f.memory.size()==1;},"single fault miss did not detach");
        if(plane==1||plane==2){f.holdMemory=false;f.wait([&]{return phase(f)==(plane==1?4u:5u);},"single fault data-source phase");}
        unsigned bit=plane==0?64:plane==3?120:0;storageFlip(f,plane,bit);++evidence.singles;
        f.drain();f.check(f.finished.at(0).corrected,"RAM correction lost from final transaction");
        f.transact(0,false,f.noise());evidence.checks+=f.checks;
    }
    // All 72-bit positions of the fast address/ID directory and scheduler.
    // A duplicate address MUST remain blocked despite a single address upset.
    {
        MultiFixture f;f.holdMemory=true;f.offer(0,true,f.noise(),0xff00);
        f.wait([&]{return f.memory.size()==1;},"directory fault miss");
        f.d.req_valid=1;f.d.req_id=65000;f.d.req_addr=MultiFixture::address(0);
        for(unsigned kind=0;kind<2;kind++)for(unsigned bit=0;bit<72;bit++) {
            auto &word=kind==0?f.d.rootp->pact_cache_multi__DOT__descriptors[0]:f.d.rootp->pact_cache_multi__DOT__scheduler_word;
            word[bit/32]^=uint32_t(1u<<(bit%32));f.settle();
            f.check(f.d.tbe_corrected&&!f.d.fatal_error&&!f.d.req_ready,"protected admission / scheduler single bit");
            f.tick();++evidence.singles;
        }
        f.d.req_valid=0;f.drain();f.check(f.finished.at(0).corrected,"directory correction was not accumulated");evidence.checks+=f.checks;
    }
    // The bounded 81 B egress snapshot allows other RAM operations to run;
    // it must remain protected and packet-stable under backpressure.
    {
        MultiFixture f;f.holdResponses=true;f.offer(0,false,f.noise());
        f.wait([&]{return f.d.resp_valid;},"egress fault packet");auto held=f.capture();
        for(unsigned kind=0;kind<2;kind++)for(unsigned bit=0;bit<(kind==0?576:72);bit++) {
            if(kind==0)f.d.rootp->pact_cache_multi__DOT__output_data_word[bit/32]^=uint32_t(1u<<(bit%32));
            else f.d.rootp->pact_cache_multi__DOT__output_meta_word[bit/32]^=uint32_t(1u<<(bit%32));
            f.settle();f.check(f.d.tbe_corrected&&!f.d.fatal_error&&MultiFixture::same(f.capture(),held),"protected held egress single bit");
            f.tick();++evidence.singles;
        }
        f.drain();evidence.checks+=f.checks;
    }
    for(unsigned plane=0;plane<4;plane++) {
        MultiFixture f;f.holdMemory=true;f.offer(0,true,f.noise(),0xff00);
        f.wait([&]{return f.memory.size()==1;},"RAM double fault miss");
        storageFlip(f,plane,0);storageFlip(f,plane,1);f.holdMemory=false;
        f.wait([&]{return f.d.fatal_error;},"RAM double fault was not checked before use");close(f);
        storageFlip(f,plane,0);storageFlip(f,plane,1);close(f);
        evidence.checks+=f.checks;
    }
    // Corrupt one waiting TBE while ANOTHER cache operation has accepted W_H.
    // When that RAM word is fetched, external halt must prevent W_S/commit/ACK;
    // the already accepted H pulse may finish (no magical cancellation).
    {
        MultiFixture f;f.holdMemory=true;f.offer(0,true,f.noise(),0xff00);
        f.wait([&]{return f.memory.size()==1;},"cross-TBE fault miss");
        f.offer(128,true,f.noise());f.wait([&]{return f.wh==1;},"cross-TBE W_H never started");
        storageFlip(f,0,64);storageFlip(f,0,65);f.holdMemory=false;
        f.wait([&]{return f.d.fatal_error;},"cross-TBE fault not detected");close(f);
        f.check(f.d.rootp->pact_cache_multi__DOT__engine__DOT__physical__DOT__hard_valid!=0&&
            f.d.rootp->pact_cache_multi__DOT__engine__DOT__physical__DOT__soft_valid==0,
            "parent fatal let nested W_S complete / cancelled an accepted H");evidence.checks+=f.checks;
    }
    for(unsigned kind=0;kind<4;kind++) {
        MultiFixture f;f.holdResponses=true;f.offer(0,false,f.noise());
        f.wait([&]{return f.d.resp_valid;},"double egress / directory fixture");
        if(kind==0){f.d.rootp->pact_cache_multi__DOT__descriptors[0][0]^=3;}
        if(kind==1){f.d.rootp->pact_cache_multi__DOT__scheduler_word[0]^=3;}
        if(kind==2){f.d.rootp->pact_cache_multi__DOT__output_data_word[0]^=3;}
        if(kind==3){f.d.rootp->pact_cache_multi__DOT__output_meta_word[0]^=3;}
        f.settle();close(f);evidence.checks+=f.checks;
    }
    auto queuedVictim=[](MultiFixture &f){
        f.holdWritebacks=true;
        for(unsigned n=0;n<5;n++)f.transact(128*n,true,f.noise());
        f.check(f.exits.size()==1&&f.d.wb_valid,"exit fault fixture did not retain a real dirty victim");
    };
    auto exitFlip=[](MultiFixture &f,unsigned kind,unsigned bit){
        if(kind==0)f.d.rootp->pact_cache_multi__DOT__exits__DOT__data_words[0][bit/32]^=uint32_t(1u<<(bit%32));
        else if(kind==1)f.d.rootp->pact_cache_multi__DOT__exits__DOT__metadata_words[0][bit/32]^=uint32_t(1u<<(bit%32));
        else f.d.rootp->pact_cache_multi__DOT__exits__DOT__control_word[bit/32]^=uint32_t(1u<<(bit%32));
        f.settle();
    };
    {
        MultiFixture f;queuedVictim(f);
        for(unsigned kind=0;kind<3;kind++)for(unsigned bit=0;bit<(kind==0?576:72);bit++){
            exitFlip(f,kind,bit);f.check(f.d.tbe_corrected&&!f.d.fatal_error,"integrated exit single-bit protection");
            f.tick();++evidence.singles;
        }
        f.drain();evidence.checks+=f.checks;
    }
    for(unsigned kind=0;kind<3;kind++){
        MultiFixture f;queuedVictim(f);exitFlip(f,kind,0);exitFlip(f,kind,1);close(f);
        exitFlip(f,kind,0);exitFlip(f,kind,1);close(f);evidence.checks+=f.checks;
    }
    // An older queued WB fault must halt a DIFFERENT active tile's Pair write
    // before its W_S and directory commit. The accepted W_H may still finish.
    {
        MultiFixture f;queuedVictim(f);auto writes=f.wh;f.offer(64,true,f.noise());
        f.wait([&]{return f.wh>writes;},"exit cross-transaction H did not begin");
        unsigned row=f.d.rootp->pact_cache_multi__DOT__engine__DOT__row;
        exitFlip(f,0,0);exitFlip(f,0,1);close(f);
        auto *r=f.d.rootp;
        f.check((r->pact_cache_multi__DOT__engine__DOT__physical__DOT__hard_valid&(1u<<row))!=0&&
            (r->pact_cache_multi__DOT__engine__DOT__physical__DOT__soft_valid&(1u<<row))==0,
            "exit fatal incorrectly completed S / cancelled accepted H");
        auto &word=r->pact_cache_multi__DOT__engine__DOT__control__DOT__manager__DOT__main_words[row];
        uint64_t payload=uint64_t(word[0])|(uint64_t(word[1])<<32);
        f.check(((payload>>(48-6-PACT_MULTI_BANK_BITS-1+1))&7)==0,"exit fatal published another tile's directory owner");
        evidence.checks+=f.checks;
    }
    return evidence;
}

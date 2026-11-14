`timescale 1ns/1ps
module tb_bank_local;
    reg clk=0;always #5 clk=~clk;
    reg reset=1,qv=0,update=0,vr=1,rr=0,done=0;
    reg [47:0] address=0;
    wire ready,rv,cv,vv,error,tr,pe,pd;
    wire [2:0] mode;wire [1:0] op;
    wire [47:0] victim;
    wire [3:0] fd;wire [1:0] sd;wire [5:0] sc,se;
    integer timer=0,checks=0,programs=0,victims=0;
    reg sibling_live=0;
    pact_bank #(.SETS(2),.WAYS(4),.EXTRA(1),.LOCAL_POLICY(1)) dut(
        .clk(clk),.reset(reset),.req_valid(qv),.req_ready(ready),.req_addr(address),
        .req_write(1'b1),.req_update(update),.req_compressed(1'b1),.req_codec(4'd0),
        .req_delta_enable(1'b0),.req_dirty(1'b1),.delta_result_valid(1'b0),.delta_result_fit(1'b0),
        .resp_valid(rv),.resp_ready(rr),.resp_mode(mode),.resp_error(error),
        .cmd_valid(cv),.cmd_ready(1'b1),.cmd_op(op),.cmd_done(done),.cmd_error(1'b0),.cmd_corrected(1'b0),
        .victim_valid(vv),.victim_ready(vr),.victim_error(1'b0),.victim_addr(victim),
        .train_valid(1'b1),.train_region(36'd0),.train_event(3'd1),.train_ready(tr),
        .predictor_ecc_error(pe),.predictor_training_dropped(pd),.feedback_drop_count(fd),
        .sample_drop_count(sd),.sampler_ecc_corrected_count(sc),.sampler_ecc_error_count(se),
        .app_update_valid(1'b1),.app_update_addr(48'd0),.reserve_ready(1'b1));
    always @(posedge clk)begin
        done<=0;
        if(reset)begin timer<=0;sibling_live=0;end
        else begin
            if(tr||pe||pd||fd||sd||sc||se||dut.sampled_valid||dut.candidate_valid)
                $fatal(1,"local configuration used prediction / sampling");
            if(dut.commit_valid&&dut.commit_share)sibling_live=1;
            if(vv&&vr)begin
                if(victim!=128)$fatal(1,"wrong local sibling");
                sibling_live=0;victims=victims+1;
            end
            if(cv)begin
                if(timer||(op==2&&sibling_live))$fatal(1,"destruction before sibling handoff");
                timer<=op==2?20:op==0?4:8;programs=programs+1;
            end else if(timer)begin timer<=timer-1;if(timer==1)done<=1;end
        end
    end
    task transact(input [47:0] a,input u,input [2:0] expected);
        integer waits;
        begin
            @(negedge clk);while(!ready)@(negedge clk);address=a;update=u;qv=1;
            @(negedge clk);qv=0;waits=0;
            while(!rv)begin @(negedge clk);waits=waits+1;if(waits>300)$fatal(1,"local timeout");end
            if(error||mode!=expected)$fatal(1,"local placement address=%h mode=%d expected=%d",a,mode,expected);
            repeat(7)begin @(negedge clk);if(!rv||mode!=expected||ready)$fatal(1,"unstable held response");end
            rr=1;@(negedge clk);rr=0;checks=checks+1;
        end
    endtask
    initial begin
        repeat(3)@(negedge clk);reset=0;
        transact(0,0,2);transact(128,1,4);
        vr=0;
        fork
            transact(0,1,2);
            begin wait(vv);repeat(25)begin @(negedge clk);if(cv)$fatal(1,"H program with stalled sibling");end vr=1;end
        join
        transact(0,1,2); // writes=2 excludes this H from future sharing.
        transact(256,1,3);
        if(victims!=1||programs!=5)$fatal(1,"local command / victim coverage");
        $display("BANK_LOCAL_PASS checks=%0d programs=%0d victims=%0d",checks,programs,victims);$finish;
    end
    initial begin #100000;$fatal(1,"local global timeout");end
endmodule

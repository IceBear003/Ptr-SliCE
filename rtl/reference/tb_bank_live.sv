`timescale 1ns/1ps
// Diagnostic labels establish exact table states; tests check live bounded
// candidate reads, not the correctness of the diagnostic training source.
module tb_bank_live;
    reg clk=0;always #5 clk=~clk;
    reg reset=1,qv=0,tv=0,done=0;
    reg [47:0] address=0;reg [35:0] region=0;reg [2:0] event_code=0;
    wire ready,rv,cv,tr,error;wire [2:0] mode,tile,cmd_tile;wire [1:0] op;
    integer timer=0,checks=0,queries=0,previous_queries;
    reg [35:0] query_regions[0:127];
    pact_bank #(.SETS(2),.WAYS(8),.EXTRA(1)) dut(
      .clk(clk),.reset(reset),.req_valid(qv),.req_ready(ready),.req_addr(address),
      .req_write(1'b1),.req_update(1'b0),.req_compressed(1'b1),.req_codec(4'd0),
      .req_delta_enable(1'b1),.req_dirty(1'b0),
      .delta_result_valid(1'b0),.delta_result_fit(1'b1),.delta_result_ready(),
      .resp_valid(rv),.resp_ready(1'b1),.resp_mode(mode),.resp_tile(tile),.resp_error(error),
      .cmd_valid(cv),.cmd_ready(1'b1),.cmd_op(op),.cmd_tile(cmd_tile),.cmd_done(done),
      .victim_ready(1'b1),.train_valid(tv),.train_ready(tr),.train_region(region),.train_event(event_code));
    always @(posedge clk)begin
        done<=0;
        if(reset)begin timer<=0;queries=0;end
        else begin
            if(dut.region_policy.predictor.query_valid&&dut.region_policy.predictor.query_ready)begin
                query_regions[queries]=dut.region_policy.predictor.query_region;queries=queries+1;
            end
            if(cv)begin if(timer)$fatal(1,"live-candidate command overlap");timer<=op==2?20:8;end
            else if(timer)begin timer<=timer-1;if(timer==1)done<=1;end
        end
    end
    task train(input [35:0] r,input [2:0] e);
        begin @(negedge clk);region=r;event_code=e;tv=1;
            while(!tr)@(negedge clk);@(negedge clk);tv=0;repeat(3)@(negedge clk);end
    endtask
    task transact(input [47:0] a,input [2:0] expected);
        integer wait_cycles;
        begin @(negedge clk);while(!ready)@(negedge clk);address=a;qv=1;
            @(negedge clk);qv=0;wait_cycles=0;
            while(!rv)begin @(negedge clk);wait_cycles=wait_cycles+1;
                if(wait_cycles>500)$fatal(1,"live-candidate timeout");end
            if(error||mode!=expected)$fatal(1,"live-candidate address=%h mode=%d expected=%d",a,mode,expected);
            checks=checks+1;@(negedge clk);end
    endtask
    initial begin
        repeat(3)@(negedge clk);reset=0;
        // Unknown cold owners are not all H any more. Establish actual H
        // owners through positive evidence, then preserve H while making the
        // cached eligibility stale-negative and the hazard explicitly uncertain.
        for(integer j=0;j<5;j=j+1)begin
            transact(48'(j)*4096,(j%4==0)?2:3);
            repeat(3)train(36'(j),3);transact(48'(j)*4096,2);
            repeat(2)train(36'(j),2);repeat(4)train(36'(j),0);
            transact(48'(j)*4096,2);
        end
        transact(32832,2); // Region 8, other set, establishes a table entry.
        for(integer j=0;j<4;j=j+1)train(36'(j),1);
        train(4,0);train(4,0);train(8,1);
        previous_queries=queries;transact(32768,3);
        if(queries!=previous_queries+5||dut.manager.candidate_count!=4)
            $fatal(1,"candidate probe was not bounded at four");
        for(integer j=0;j<4;j=j+1)if(query_regions[previous_queries+1+j]!=36'(j))
            $fatal(1,"wrong candidate query ordering");checks=checks+1;
        // Fifth candidate really is eligible but must not escape the bound.
        if(dut.region_policy.predictor.table_words[4][39:37]>1||dut.region_policy.predictor.table_words[4][47:46]<2)
            $fatal(1,"fifth candidate fixture not eligible");checks=checks+1;
        repeat(4)train(0,0);
        if(dut.manager.main_words[0][dut.manager.M_STABLE])$fatal(1,"fixture silently refreshed cached eligibility");
        previous_queries=queries;transact(32896,4);
        if(queries!=previous_queries+2||!dut.manager.chosen_probe||dut.manager.probe_cooldown==0)
            $fatal(1,"live prediction did not enable controlled cold-start sharing");checks=checks+1;
        transact(0,3); // Native cold policy exits the sibling, keeps owner in S.
        // Re-establish H using proven-safe evidence, then make its live hazard
        // uncertain again WITHOUT resetting the bank's probe cooldown.
        repeat(4)train(0,3);transact(0,2);
        train(0,2);repeat(2)train(0,0);transact(0,2);
        repeat(4)train(1,0);
        // Candidate 0 is still statistically stable but hazard=4. A second
        // uncertain probe is prohibited until the per-bank cooldown ends.
        previous_queries=queries;transact(33024,3);
        if(queries!=previous_queries+5||dut.manager.probe_cooldown==0)
            $fatal(1,"uncertain probe bypassed cooldown");checks=checks+1;
        repeat(4)train(1,3); // Hazard5 needs four labels to reach proven-safe1.
        previous_queries=queries;transact(33152,4);
        if(queries!=previous_queries+3||dut.manager.chosen_probe)
            $fatal(1,"proven-safe H candidate incorrectly blocked by probe cooldown");checks=checks+1;
        @(negedge clk);reset=1;repeat(3)@(negedge clk);reset=0;
        transact(0,2);repeat(3)train(0,3);transact(0,2);
        if(!dut.manager.main_words[0][dut.manager.M_STABLE])$fatal(1,"stale-positive fixture missing");
        repeat(3)train(0,1);transact(4160,2);train(1,1);
        previous_queries=queries;transact(4096,3);
        if(queries!=previous_queries+2)$fatal(1,"stale positive used without rereading H region");checks=checks+1;
        $display("BANK_LIVE_PASS checks=%0d",checks);$finish;
    end
    initial begin #1000000;$fatal(1,"live-candidate global timeout");end
endmodule

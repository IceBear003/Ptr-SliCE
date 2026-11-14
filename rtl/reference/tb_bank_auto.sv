`timescale 1ns/1ps
// No external training: actual ingress, commit and safe exit drive learning.
module tb_bank_auto #(parameter integer WINDOW_CYCLES=64);
    reg clk=0;always #5 clk=~clk;
    reg reset=1,qv=0,wr=1,update=0,compressed=1,dirty=0,rr=1,cr=1,vr=1;
    reg [47:0] address=0;reg [3:0] codec=0;
    reg fit=1,delta_valid=0,done=0;
    wire ready,rv,hit,miss,delta,error,cv,vv,vd,dr;
    wire [2:0] mode;wire [2:0] tile,command_tile,victim_tile;wire [1:0] op;
    wire [47:0] victim;wire victim_soft,victim_pair;
    integer timer=0,patch_timer=0,checks=0,queries=0,commits=0,delta_commits=0;
    integer labels[0:5];integer last_index=0,last_op=0,n,found,previous_queries,previous_labels;
    reg hard_valid[0:15],soft_valid[0:15],sibling_live[0:15];
    pact_bank #(.SETS(2),.WAYS(8),.EXTRA(1),.WINDOW_CYCLES(WINDOW_CYCLES)) dut(
      .clk(clk),.reset(reset),.req_valid(qv),.req_ready(ready),.req_addr(address),
      .req_write(wr),.req_update(update),.req_compressed(compressed),.req_codec(codec),
      .req_delta_enable(1'b1),.req_dirty(dirty),
      .delta_result_valid(delta_valid),.delta_result_fit(fit),.delta_result_ready(dr),
      .resp_valid(rv),.resp_ready(rr),.resp_hit(hit),.resp_miss(miss),.resp_delta(delta),
      .resp_mode(mode),.resp_tile(tile),.resp_error(error),
      .cmd_valid(cv),.cmd_ready(cr),.cmd_op(op),.cmd_tile(command_tile),.cmd_done(done),
      .victim_valid(vv),.victim_ready(vr),.victim_addr(victim),.victim_dirty(vd),
      .victim_tile(victim_tile),.victim_soft(victim_soft),.victim_pair(victim_pair),
      .train_valid(1'b0),.train_region(36'd0),.train_event(3'd0),.train_ready());
    always @(posedge clk)begin
        done<=0;
        if(reset)begin
            timer<=0;patch_timer<=0;delta_valid<=0;
            for(integer j=0;j<16;j=j+1)begin hard_valid[j]=0;soft_valid[j]=0;sibling_live[j]=0;end
            for(integer j=0;j<6;j=j+1)labels[j]=0;
        end else begin
            if(dut.region_policy.predictor.query_valid&&dut.region_policy.predictor.query_ready)queries=queries+1;
            if(dut.sampled_valid&&dut.predictor_train_ready)begin
                labels[dut.sampled_event]=labels[dut.sampled_event]+1;
                if((dut.sampled_event==4||dut.sampled_event==5)&&delta_commits==0)
                    $fatal(1,"delta feedback before physical commit");
            end
            if(dut.commit_valid)begin
                commits=commits+1;
                if(dut.commit_delta_attempt)delta_commits=delta_commits+1;
                if(dut.commit_share)sibling_live[((dut.commit_addr>>6)&1)*8+tile]=1;
            end
            if(vv&&vr&&victim_soft&&!victim_pair)sibling_live[((victim>>6)&1)*8+victim_tile]=0;
            if(cv&&cr)begin
                if(timer)$fatal(1,"physical bank overlap");
                last_index=((dut.address>>6)&1)*8+command_tile;last_op=op;
                if(op==0&&!soft_valid[last_index])$fatal(1,"read invalid S");
                if(op==1&&!hard_valid[last_index])$fatal(1,"read invalid H");
                if(op==2&&sibling_live[last_index])$fatal(1,"H program before independent S handoff");
                timer<=op==2?20:op==0?4:8;
            end else if(timer)begin
                timer<=timer-1;
                if(timer==1)begin
                    done<=1;
                    if(last_op==2)begin hard_valid[last_index]=1;soft_valid[last_index]=0;end
                    if(last_op==3)soft_valid[last_index]=1;
                end
            end
            if(dr&&!delta_valid&&patch_timer==0)patch_timer<=6;
            if(patch_timer)begin patch_timer<=patch_timer-1;if(patch_timer==1)delta_valid<=1;end
            if(dr&&delta_valid)delta_valid<=0;
            if(dr&&cv)$fatal(1,"program before late delta result");
        end
    end
    task transact(input [47:0] a,input write,input semantic_update,input comp,input fit_value,input integer expected);
        integer wait_cycles;
        begin
            @(negedge clk);while(!ready)@(negedge clk);
            address=a;wr=write;update=semantic_update;compressed=comp;dirty=semantic_update;
            codec=comp?0:15;fit=fit_value;qv=1;
            @(negedge clk);qv=0;wait_cycles=0;
            while(!rv)begin @(negedge clk);wait_cycles=wait_cycles+1;
                if(wait_cycles>1000)$fatal(1,"automatic bank timeout");end
            if(error||(expected>=0&&mode!=3'(expected)))
                $fatal(1,"automatic mode address=%h got=%d expected=%d error=%b",a,mode,expected,error);
            checks=checks+1;@(negedge clk);
        end
    endtask
    initial begin
        repeat(3)@(negedge clk);reset=0;
        transact(0,1,0,1,1,2);repeat(2*WINDOW_CYCLES+52)@(negedge clk);
        if(dut.region_policy.predictor.table_words[0][39:37]>1||dut.region_policy.predictor.table_words[0][47:46]<2)
            $fatal(1,"resident stability was not learned automatically word=%h sample=%h labels0=%0d commits=%0d cycles=%0d q=%b tr=%b",
                dut.region_policy.predictor.table_words[0],dut.region_policy.sampler.sample_words[0],labels[0],commits,dut.sampled_cycles,
                dut.sampled_valid,dut.predictor_train_ready);checks=checks+1;
        if(dut.manager.main_words[0][dut.manager.M_STABLE])$fatal(1,"test did not retain stale directory eligibility");
        previous_queries=queries;transact(0,0,0,1,1,2);
        if(queries!=previous_queries)$fatal(1,"ordinary read queried predictor");checks=checks+1;
        transact(4160,1,0,1,1,2);transact(4160,1,1,1,1,2);
        previous_queries=queries;transact(4096,1,1,1,1,4);
        if(queries!=previous_queries+2||dut.manager.probe_cooldown==0)
            $fatal(1,"fresh H lookup / cold-start probe missing");checks=checks+1;
        previous_labels=labels[2];vr=0;
        fork
            transact(0,1,1,1,1,3);
            begin wait(vv);repeat(20)@(negedge clk);if(cv)$fatal(1,"destructive program while exit blocked");vr=1;end
        join
        if(labels[2]!=previous_labels+1)$fatal(1,"shared update did not train hazard");checks=checks+1;
        found=0;for(n=0;n<32;n=n+1)if(dut.region_policy.sampler.sample_words[n][58]&&dut.region_policy.sampler.sample_words[n][41:0]==0)begin
            found=1;if(dut.region_policy.sampler.sample_words[n][59])$fatal(1,"shared sample survives split exit");end
        if(!found)$fatal(1,"retained owner resident sample lost");checks=checks+1;
        previous_labels=labels[2];transact(0,1,1,1,1,-1);
        if(labels[2]!=previous_labels||dut.region_policy.predictor.table_words[0][42:40]!=6)
            $fatal(1,"resident update after exit was trained as hazard");checks=checks+1;
        // The shared H update legitimately became S under the native policy.
        // Advance the set's modulo-four NEW-compressed phase with clean S
        // fills, then create a real H probation for the Delta fixture.
        transact(32768,1,0,1,1,3);transact(36864,1,0,1,1,3);transact(40960,1,0,1,1,3);
        transact(8192,1,0,1,1,2);
        transact(8192,1,1,0,1,1);if(!delta)$fatal(1,"delta not committed");
        repeat(4)@(negedge clk);if(labels[4]!=1)$fatal(1,"automatic successful delta feedback");checks=checks+1;
        transact(8192,1,1,0,0,1);if(delta)$fatal(1,"overflow retained delta");
        repeat(4)@(negedge clk);if(labels[5]!=1||dut.region_policy.predictor.table_words[2][45:43]!=2)
            $fatal(1,"automatic delta-overflow feedback");checks=checks+1;
        previous_labels=labels[1];transact(8192,1,0,0,0,1);repeat(4)@(negedge clk);
        if(labels[1]!=previous_labels)$fatal(1,"clean physical install counted as semantic update");checks=checks+1;
        $display("BANK_AUTO_PASS window=%0d checks=%0d queries=%0d commits=%0d shared_updates=%0d delta_success=%0d delta_overflow=%0d",
            WINDOW_CYCLES,checks,queries,commits,labels[2],labels[4],labels[5]);$finish;
    end
    initial begin #1000000;$fatal(1,"automatic bank global timeout");end
endmodule

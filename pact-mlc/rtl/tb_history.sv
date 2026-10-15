`timescale 1ns/1ps
module tb_history;
    reg clk=0;always #5 clk=~clk;
    reg reset=1,valid=0,wr=1,upd=1,compressed=1,hot=0,stable=1,dirty=1;
    reg [47:0] addr=0;reg [3:0] codec=0;
    wire ready,response,error,corrected,command,command_ready;
    assign command_ready=1'b1;
    wire [2:0] mode;wire [1:0] op,tile;
    wire candidate,candidate_result_ready;wire [47:0] candidate_addr;
    reg candidate_result=0,command_done=0;integer countdown=0,checks=0,commands=0;
    reg [65:0] main_checked,side_checked;
    pact_manager #(.SETS(2),.WAYS(4),.EXTRA(1),.LIVE_PREDICTION(1)) dut(
        .clk(clk),.reset(reset),.req_valid(valid),.req_ready(ready),.req_addr(addr),
        .req_write(wr),.req_update(upd),.req_compressed(compressed),.req_hot(hot),
        .req_stable(stable),.req_dirty(dirty),.req_codec(codec),.req_delta_enable(1'b0),
        .delta_result_valid(1'b0),.delta_result_fit(1'b0),.delta_result_ready(),
        .resp_valid(response),.resp_ready(1'b1),.resp_hit(),.resp_miss(),.resp_delta(),
        .resp_mode(mode),.resp_tile(tile),.resp_error(error),.resp_corrected(corrected),.resp_codec(),.resp_soft(),
        .cmd_valid(command),.cmd_ready(command_ready),.cmd_op(op),.cmd_tile(),.cmd_codec(),.cmd_pair(),.cmd_delta(),
        .cmd_done(command_done),.cmd_error(1'b0),.cmd_corrected(1'b0),
        .victim_valid(),.victim_ready(1'b1),.victim_error(1'b0),.victim_addr(),.victim_dirty(),
        .victim_tile(),.victim_codec(),.victim_soft(),.victim_pair(),.victim_delta(),.busy(),
        .candidate_valid(candidate),.candidate_ready(1'b1),.candidate_addr(candidate_addr),
        .candidate_result_valid(candidate_result),.candidate_result_ready(candidate_result_ready),
        .candidate_known(1'b1),.candidate_write_risk(3'd0),.candidate_hazard_risk(3'd0),.candidate_support(2'd3),
        .commit_valid(),.commit_new_owner(),.commit_share(),.commit_delta_attempt(),.commit_delta_fit(),
        .commit_addr(),.commit_shared_addr(),.end_shared_valid(),.end_shared_addr());
    always @(posedge clk)begin
        if(reset)begin countdown<=0;command_done<=0;candidate_result<=0;end
        else begin
            command_done<=0;
            if(command&&command_ready)begin
                if(countdown!=0)$fatal(1,"history unit overlapping commands");
                countdown<=op==0?4:op==2?20:8;commands<=commands+1;
            end else if(countdown>0)begin countdown<=countdown-1;if(countdown==1)command_done<=1;end
            if(candidate)begin
                if(candidate_addr!=0)$fatal(1,"unexpected history sharing candidate");
                candidate_result<=1;
            end else if(candidate_result_ready)candidate_result<=0;
        end
    end
    task automatic transact(input [47:0] address,input bit write_op,semantic,comp,pred_hot,pred_stable,
        input integer expected_mode,main_history,side_history,input bit expect_error,expect_corrected);
        integer timeout;begin
            @(negedge clk);while(!ready)@(negedge clk);
            addr=address;wr=write_op;upd=semantic;compressed=comp;hot=pred_hot;stable=pred_stable;
            dirty=semantic;codec=comp?0:15;valid=1;
            @(negedge clk);valid=0;timeout=0;
            while(!response)begin @(negedge clk);timeout=timeout+1;if(timeout>300)$fatal(1,"history response timeout");end
            if(mode!=3'(expected_mode)||error!=expect_error||corrected!=expect_corrected)
                $fatal(1,"history response mode=%d error=%b corrected=%b",mode,error,corrected);
            main_checked=dut.decode_ecc(dut.main_words[0]);side_checked=dut.decode_ecc(dut.side_words[0]);
            if(main_checked[dut.M_WRITES+:2]!=2'(main_history)||side_checked[dut.S_WRITES+:2]!=2'(side_history))
                $fatal(1,"history primary / side mismatch");
            if(!expect_error&&write_op&&!main_checked[dut.M_DIRTY])$fatal(1,"clean rewrite cleared old dirty owner");
            checks=checks+3;@(negedge clk);
        end endtask
    initial begin
        repeat(3)@(negedge clk);reset=0;
        transact(0,1,1,1,0,1,2,0,0,0,0); // first install is history0
        transact(0,1,1,1,1,0,2,1,0,0,0); // preserve H-only, count real update
        transact(0,1,0,1,1,0,2,1,0,0,0); // clean physical rewrite is not update
        transact(0,1,1,1,1,0,2,2,0,0,0);
        transact(0,1,1,0,0,1,1,3,0,0,0); // raw Pair keeps saturated history
        transact(0,1,0,1,0,1,2,3,0,0,0); // no semantic update: no history-hot override
        transact(0,1,1,0,0,1,1,3,0,0,0);
        transact(0,1,1,1,0,1,3,3,0,0,0); // Pair + history-hot becomes S
        transact(0,1,0,1,0,1,2,3,0,0,0); // prepare H for shared side owner
        transact(128,1,1,1,1,0,4,3,0,0,0); // new side has independent history0
        transact(128,1,1,1,0,1,4,3,1,0,0);
        transact(128,1,0,1,0,1,4,3,1,0,0);
        transact(128,1,1,1,0,1,4,3,2,0,0);
        @(negedge clk);dut.side_words[0][dut.S_WRITES]=~dut.side_words[0][dut.S_WRITES];
        transact(128,1,1,1,0,1,4,3,3,0,1); // actual encoded single fault, scrub on commit
        @(negedge clk);dut.main_words[0][dut.M_WRITES+:2]=dut.main_words[0][dut.M_WRITES+:2]^2'b11;
        begin integer before_commands;before_commands=commands;
            transact(0,0,0,1,0,1,0,0,3,1,0); // double error aborts before any command
            if(commands!=before_commands)$fatal(1,"history double fault issued array command");checks=checks+1;
        end
        $display("{\"status\":\"passed\",\"checks\":%0d,\"commands\":%0d}",checks,commands);$finish;
    end
endmodule

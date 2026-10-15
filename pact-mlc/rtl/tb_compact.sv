`timescale 1ns/1ps
module tb_compact;
    reg clk=0;always #5 clk=~clk;
    reg reset=1,valid=0,wr=1,hot=0;
    reg [47:0] addr=320;
    reg [3:0] codec=1;reg input_dirty=1;
    wire ready,rv,hit,miss,delta,error,corrected,cv,vv,dirty,busy;
    wire [2:0] mode;wire [1:0] tile,op,command_tile;wire [47:0] victim;
    wire [3:0] response_codec,victim_codec;wire is_soft,victim_soft;
    reg done=0;integer timer=0,commands=0,checks=0,victims=0;
    pact_manager #(.SETS(2),.WAYS(4),.EXTRA(1),.BANK_BITS(3),.BANK_ID(5)) dut(
      .clk(clk),.reset(reset),.req_valid(valid),.req_ready(ready),.req_addr(addr),
      .req_write(wr),.req_update(wr),.req_compressed(1'b1),.req_hot(hot),.req_stable(1'b1),
      .req_dirty(input_dirty),
      .req_delta_enable(1'b1),.delta_result_valid(1'b0),.delta_result_fit(1'b1),
      .delta_result_ready(),.resp_valid(rv),.resp_ready(1'b1),
      .req_codec(codec),
      .resp_hit(hit),.resp_miss(miss),.resp_delta(delta),.resp_mode(mode),.resp_tile(tile),
      .resp_error(error),.resp_corrected(corrected),.cmd_valid(cv),.cmd_ready(1'b1),
      .resp_codec(response_codec),.resp_soft(is_soft),
      .cmd_op(op),.cmd_tile(command_tile),.cmd_done(done),.victim_valid(vv),
      .victim_ready(1'b1),.victim_addr(victim),.victim_dirty(dirty),.busy(busy),
      .victim_codec(victim_codec),.victim_soft(victim_soft));
    always @(posedge clk)begin
      done<=0;
      if(reset)timer<=0;
      else begin
        if(cv)begin if(timer)$fatal(1,"command overlap");timer<=op==2?20:op==0?4:8;commands<=commands+1;end
        else if(timer)begin timer<=timer-1;if(timer==1)done<=1;end
        if(vv)begin
          if(victim!==48'd1344||!dirty||victim_codec!=2||!victim_soft)
            $fatal(1,"wrong reconstructed victim or decode information %h",victim);
          victims<=victims+1;
        end
      end
    end
    task transact(input [47:0] a,input write,input heat,input expect_error,input expect_corrected);
      integer wait_cycles,before_commands;
      begin
        @(negedge clk);while(!ready)@(negedge clk);
        addr=a;wr=write;hot=heat;valid=1;before_commands=commands;
        @(negedge clk);valid=0;wait_cycles=0;
        while(!rv)begin @(negedge clk);wait_cycles=wait_cycles+1;
          if(wait_cycles>300)$fatal(1,"metadata timeout");end
        if(error!==expect_error||corrected!==expect_corrected)$fatal(1,"ECC response flags");
        if(expect_error&&commands!=before_commands)$fatal(1,"array action on bad metadata");
        checks=checks+1;@(negedge clk);
      end
    endtask
    initial begin
      repeat(3)@(negedge clk);reset=0;
      if($bits(dut.main_words[0])*$size(dut.main_words)!=576||
         $bits(dut.side_words[0])*$size(dut.side_words)!=144)$fatal(1,"unexpected directory allocation");
      checks=checks+1;
      transact(320,1,0,0,0);codec=2;transact(1344,1,1,0,0);
      if(mode!=4)$fatal(1,"failed compact sharing");
      codec=0;transact(1344,0,1,0,0);
      if(!hit||response_codec!=2||!is_soft)$fatal(1,"sidecar lookup/decode information failed");
      transact(320,0,0,0,0);if(response_codec!=1||is_soft)$fatal(1,"main decode information failed");
      codec=3;transact(320,1,0,0,0);if(victims!=1)$fatal(1,"missing compact sibling eviction");
      dut.main_words[0][0]=~dut.main_words[0][0];
      transact(320,0,0,0,1);if(!hit)$fatal(1,"corrected main tag missed");
      if(response_codec!=3||is_soft)$fatal(1,"corrected codec/domain metadata");
      dut.main_words[0][0]=~dut.main_words[0][0];
      dut.main_words[0][1]=~dut.main_words[0][1];dut.main_words[0][2]=~dut.main_words[0][2];
      transact(320,0,0,1,0);
      dut.main_words[0][1]=~dut.main_words[0][1];dut.main_words[0][2]=~dut.main_words[0][2];
      codec=4;transact(1344,1,1,0,0);
      dut.side_words[0][1]=~dut.side_words[0][1];transact(1344,0,1,0,1);
      dut.side_words[0][1]=~dut.side_words[0][1];
      dut.side_words[0][64]=~dut.side_words[0][64];dut.side_words[0][65]=~dut.side_words[0][65];
      transact(1344,0,1,1,0);
      transact(256,0,0,1,0); // Wrong bank is rejected before lookup.
      codec=15;transact(320,1,0,1,0); // Invalid compressed-format request.
      codec=0;input_dirty=0;transact(832,1,0,0,0); // Clean memory fill in set 1.
      if(dut.main_words[4][dut.M_DIRTY])$fatal(1,"clean fill marked dirty");
      $display("COMPACT_PASS checks=%0d main_bits=%0d side_bits=%0d",checks,
        $bits(dut.main_words[0])*$size(dut.main_words),$bits(dut.side_words[0])*$size(dut.side_words));
      $finish;
    end
    initial begin #100000;$fatal(1,"compact global timeout");end
endmodule

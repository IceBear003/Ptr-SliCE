`timescale 1ns/1ps
module tb_bank;
    reg clk=0;always #5 clk=~clk;
    reg reset=1,qv=0,wr=1,comp=1,de=1,df=1,tv=0;
    reg [47:0] addr=0;reg [35:0] region=0;reg [2:0] event_code=0;
    wire qr,rv,rhit,rmiss,rd,cv,vv,vd,tr,err;wire [2:0] rm;wire [1:0] tile,op,cmd_tile;
    wire [47:0] va;reg done=0;integer timer=0,checks=0;
    pact_bank #(.SETS(2),.WAYS(4),.EXTRA(1)) dut(
      .clk(clk),.reset(reset),.req_valid(qv),.req_ready(qr),.req_addr(addr),
      .req_write(wr),.req_update(1'b1),.req_compressed(comp),.req_delta_enable(de),
      .req_dirty(1'b1),
      .delta_result_valid(1'b0),.delta_result_fit(df),.delta_result_ready(),
      .req_codec(comp?4'd0:4'd15),
      .resp_valid(rv),.resp_ready(1'b1),.resp_hit(rhit),.resp_miss(rmiss),
      .resp_delta(rd),.resp_mode(rm),.resp_tile(tile),.cmd_valid(cv),.cmd_ready(1'b1),
      .cmd_op(op),.cmd_tile(cmd_tile),.cmd_done(done),.victim_valid(vv),.victim_ready(1'b1),
      .victim_addr(va),.victim_dirty(vd),.train_valid(tv),.train_ready(tr),
      .train_region(region),.train_event(event_code),.predictor_ecc_error(err));
    always @(posedge clk)begin
      done<=0;
      if(reset)timer<=0;
      else if(cv)begin if(timer!=0)$fatal(1,"overlap");timer<=op==2?20:op==0?4:8;end
      else if(timer!=0)begin timer<=timer-1;if(timer==1)done<=1;end
    end
    task train(input [35:0] r,input [2:0] ev);
      begin @(negedge clk);region=r;event_code=ev;tv=1;
        while(!tr)@(negedge clk);@(negedge clk);tv=0;repeat(3)@(negedge clk);end
    endtask
    task write(input [47:0] a,input [2:0] expected);
      integer count;
      begin @(negedge clk);while(!qr)@(negedge clk);addr=a;qv=1;
        @(negedge clk);qv=0;count=0;
        while(!rv)begin @(negedge clk);count=count+1;if(count>500)$fatal(1,"bank timeout");end
        if(rm!==expected)$fatal(1,"bank mode %d expected %d",rm,expected);
        checks=checks+1;@(negedge clk);end
    endtask
    initial begin
      repeat(3)@(negedge clk);reset=0;
      write(0,2); // Neutral predictor installs probationary H.
      train(0,3);train(0,3);train(0,3);
      wr=0;write(0,2);wr=1; // Reads bypass the predictor; no metadata-refresh write needed.
      write(4160,2); // Establish region 1 before feedback; unknown-region labels are dropped.
      train(1,1);train(1,1);
      write(4096,4); // Hot region shares S with stable H.
      if(err)$fatal(1,"ECC error");
      $display("BANK_PASS checks=%0d",checks);$finish;
    end
    initial begin #100000;$fatal(1,"bank global timeout");end
endmodule

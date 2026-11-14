`timescale 1ns/1ps
module tb_predictor;
    reg clk=0;always #5 clk=~clk;
    reg reset=1,qv=0,tv=0,rr=1;
    reg [35:0] qr=0,tr=0;reg [2:0] event_code=0;reg old_epoch=0;
    wire qready,tready,rv,known,err,dropped;wire [2:0] w,h,d;wire [1:0] support;
    pact_predictor #(.ENFORCE_TRAIN_EPOCH(1)) dut(.clk(clk),.reset(reset),.query_valid(qv),.query_ready(qready),
      .query_region(qr),.result_valid(rv),.result_ready(rr),.result_known(known),
      .write_risk(w),.hazard_risk(h),.delta_fit(d),.support(support),
      .train_valid(tv),.train_ready(tready),.train_region(tr),.train_event(event_code),.ecc_error(err),
      .train_epoch(old_epoch?4'd0:dut.cycles[17:14]),
      .external_cycle_count(18'd0),
      .training_dropped(dropped));
    integer checks=0,drops=0,before_drops=0;
    always @(posedge clk)if(dropped)drops<=drops+1;
    task query(input [35:0] r,input [2:0] ew,input [2:0] eh,input [2:0] ed,input [1:0] es);
      begin
        @(negedge clk);qr=r;qv=1;while(!qready)@(negedge clk);
        @(negedge clk);qv=0;while(!rv)@(negedge clk);
        if(w!==ew||h!==eh||d!==ed||support!==es)$fatal(1,"predictor mismatch w=%d h=%d d=%d s=%d",w,h,d,support);
        checks=checks+1;@(negedge clk);
      end
    endtask
    task train(input [35:0] r,input [2:0] ev);
      begin @(negedge clk);tr=r;event_code=ev;tv=1;while(!tready)@(negedge clk);
        @(negedge clk);tv=0;repeat(2)@(negedge clk);end
    endtask
    initial begin
      repeat(3)@(negedge clk);reset=0;
      query(1,3,4,3,0);
      train(1,0);train(1,0);query(1,1,4,3,2);
      train(1,3);train(1,3);train(1,3);query(1,0,1,3,3);
      train(1,2);query(1,2,3,3,3);
      train(1,4);train(1,5);query(1,2,3,2,3);
      // Full tag comparison must distinguish two physical regions at the same hash index.
      query(36'h0000100,3,4,3,0);
      train(1,2);query(36'h0000100,3,4,3,0);
      if(!known||drops!=1)$fatal(1,"old-label training replaced current region");
      checks=checks+1;query(1,3,4,3,0);
      // Single SRAM data bit is corrected on lookup.
      while(dut.pending||rv||dut.cycles[5:0]<4||dut.cycles[5:0]>60)@(negedge clk);
      dut.table_words[1][37]=~dut.table_words[1][37];query(1,3,4,3,0);
      if(err)$fatal(1,"single ECC treated as uncorrectable");
      while(dut.pending||rv||dut.cycles[5:0]<4||dut.cycles[5:0]>60)@(negedge clk);
      dut.table_words[1][37]=~dut.table_words[1][37];dut.table_words[1][38]=~dut.table_words[1][38];
      query(1,3,4,3,0);if(!err)$fatal(1,"double ECC not detected");
      repeat(16400)@(negedge clk);query(1,3,4,3,0);
      reset=1;repeat(3)@(negedge clk);reset=0;
      // Query at cycle 63 collides with the mandatory cycle-64 sweep.
      // The sweep must be remembered, not silently lost in the pending branch.
      repeat(1100)begin @(negedge clk);qv=dut.cycles[5:0]==63;qr=1;end
      qv=0;repeat(4)@(negedge clk);
      if(dut.sweep_index<16)$fatal(1,"background aging starved by odd-phase queries");
      checks=checks+1;
      reset=1;repeat(3)@(negedge clk);reset=0;query(7,3,4,3,0);
      while(dut.cycles<16383)@(negedge clk);
      before_drops=drops;old_epoch=1;tr=7;event_code=4;tv=1;
      while(!tready)@(negedge clk);@(negedge clk);tv=0;repeat(3)@(negedge clk);old_epoch=0;
      query(7,3,4,3,0);
      if(drops!=before_drops+1)$fatal(1,"in-flight feedback crossed epoch boundary");checks=checks+1;
      $display("PREDICTOR_PASS checks=%0d",checks);$finish;
    end
    initial begin #1000000;$fatal(1,"predictor timeout");end
endmodule

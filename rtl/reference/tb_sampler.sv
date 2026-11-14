`timescale 1ns/1ps
module tb_sampler;
    reg clk=0;always #5 clk=~clk;
    reg reset=1,uv=0,cv=0,ev=0,ov=0,sv=0,dv=0,fit=1,ready=1;
    reg [47:0] ua=0,ca=0,ea=0,oa=0,sa=0,da=0;
    wire tv;wire [35:0] tr;wire [2:0] te;wire [3:0] epoch,drops;
    wire [1:0] sample_drops;wire [17:0] cycles;wire [5:0] corrections,errors;
    integer checks=0,labels=0,drop_total=0,sample_drop_total=0,corrected_total=0,error_total=0;
    integer counts[0:5];reg [2:0] last_event;reg [35:0] last_region;
    pact_sampler #(.WINDOW_CYCLES(64)) dut(.clk(clk),.reset(reset),
      .update_valid(uv),.update_addr(ua),.censor_valid(cv),.censor_addr(ca),
      .end_shared_valid(ev),.end_shared_addr(ea),.observe_valid(ov),.observe_addr(oa),
      .observe_shared_valid(sv),.observe_shared_addr(sa),.delta_valid(dv),.delta_fit(fit),.delta_addr(da),
      .train_valid(tv),.train_ready(ready),.train_region(tr),.train_event(te),.train_epoch(epoch),
      .cycle_count(cycles),.feedback_drop_count(drops),.sample_drop_count(sample_drops),
      .ecc_corrected_count(corrections),.ecc_error_count(errors));
    always @(posedge clk)if(!reset)begin
        if(tv&&ready)begin labels=labels+1;counts[te]=counts[te]+1;last_event=te;last_region=tr;end
    end
    always @(negedge clk)if(!reset)begin
        drop_total=drop_total+drops;sample_drop_total=sample_drop_total+sample_drops;
        corrected_total=corrected_total+corrections;error_total=error_total+errors;
    end
    task clean;
        begin uv=0;cv=0;ev=0;ov=0;sv=0;dv=0;end
    endtask
    task restart;
        begin @(negedge clk);reset=1;clean();ready=1;repeat(3)@(negedge clk);reset=0;
            labels=0;drop_total=0;sample_drop_total=0;corrected_total=0;error_total=0;
            for(integer n=0;n<6;n=n+1)counts[n]=0;end
    endtask
    task observe(input [47:0] a,input shared);
        begin @(negedge clk);if(shared)begin sv=1;sa=a;end else begin ov=1;oa=a;end
            @(negedge clk);clean();end
    endtask
    task update(input [47:0] a);
        begin @(negedge clk);uv=1;ua=a;@(negedge clk);clean();end
    endtask
    initial begin
        restart();observe(0,0);repeat(100)@(negedge clk);
        if(counts[0]!=1||last_region!=0)$fatal(1,"completed resident observation");checks=checks+1;
        restart();observe(0,0);update(0);update(0);repeat(8)@(negedge clk);
        if(counts[1]!=1)$fatal(1,"repeated updates train more than once per window");checks=checks+1;
        restart();observe(0,1);update(0);repeat(4)@(negedge clk);
        if(counts[2]!=1)$fatal(1,"shared update label");checks=checks+1;
        @(negedge clk);ev=1;ea=0;@(negedge clk);clean();update(0);repeat(4)@(negedge clk);
        if(counts[1]!=1||counts[2]!=1)$fatal(1,"hazard label after sharing ended");checks=checks+1;
        restart();observe(0,1);repeat(100)@(negedge clk);
        if(counts[3]!=1)$fatal(1,"complete shared window label");checks=checks+1;
        restart();observe(0,0);@(negedge clk);cv=1;ca=0;@(negedge clk);clean();
        repeat(100)@(negedge clk);if(labels!=0)$fatal(1,"censored line was trained stable");checks=checks+1;
        restart();observe(0,0);ready=0;
        @(negedge clk);dv=1;fit=1;da=4096;@(negedge clk);clean();
        update(0);repeat(4)@(negedge clk);
        if(!tv||te!=1||tr!=0||drop_total!=1)$fatal(1,"adverse event did not replace favorable event");
        @(negedge clk);dv=1;fit=1;@(negedge clk);clean();repeat(2)@(negedge clk);
        if(te!=1||drop_total!=2)$fatal(1,"positive event replaced queued adverse outcome");
        ready=1;repeat(3)@(negedge clk);if(counts[1]!=1||labels!=1)$fatal(1,"lost held event");checks=checks+1;
        restart();for(integer n=0;n<33;n=n+1)observe(48'(n)*64,0);
        if(sample_drop_total!=1||$size(dut.sample_words)*$bits(dut.sample_words[0])!=2304)
            $fatal(1,"sampling table exceeds fixed 32 protected records");checks=checks+1;
        restart();observe(0,0);@(negedge clk);dut.sample_words[0][0]=~dut.sample_words[0][0];
        update(0);repeat(4)@(negedge clk);
        if(corrected_total!=1||counts[1]!=1||error_total!=0)$fatal(1,"single-bit tag correction/match");checks=checks+1;
        restart();observe(0,0);@(negedge clk);dut.sample_words[0][0]=~dut.sample_words[0][0];
        dut.sample_words[0][1]=~dut.sample_words[0][1];update(0);repeat(100)@(negedge clk);
        if(error_total!=1||labels!=0)$fatal(1,"double-bit sample error caused training");checks=checks+1;
        restart();observe(0,0);ready=0;
        while(cycles<70)@(negedge clk);update(0);repeat(3)@(negedge clk);
        if(!tv||te!=1||drop_total!=1)$fatal(1,"late update relabeled expired window");checks=checks+1;
        restart();ready=0;while(cycles<16382)@(negedge clk);
        dv=1;fit=1;da=0;@(negedge clk);clean();
        while(cycles<16385)@(negedge clk);
        if(tv||drop_total!=1)$fatal(1,"queued event survived epoch boundary");checks=checks+1;
        $display("SAMPLER_PASS checks=%0d",checks);$finish;
    end
    initial begin #1000000;$fatal(1,"sampler timeout");end
endmodule

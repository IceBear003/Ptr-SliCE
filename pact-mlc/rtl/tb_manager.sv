`timescale 1ns/1ps
module tb_manager;
    reg clk=0;always #5 clk=~clk;
    reg reset=1,valid=0,wr=1,compressed=1,hot=0,stable=1,de=1,df=1;
    reg [47:0] addr=0;
    wire ready,rv,rhit,rmiss,rd,busy,cv,vv,vd;
    wire [2:0] rm;wire [1:0] ct,co,command_tile;wire [47:0] va;
    reg rr=1,cr=1,vr=1,done=0;
    reg delta_valid=0;wire delta_ready;integer delta_timer=0;
    pact_manager #(.SETS(2),.WAYS(4),.EXTRA(1)) dut(
        .clk(clk),.reset(reset),.req_valid(valid),.req_ready(ready),.req_addr(addr),
        .req_write(wr),.req_update(wr),.req_compressed(compressed),.req_hot(hot),.req_stable(stable),
        .req_dirty(1'b1),
        .req_delta_enable(de),.delta_result_valid(delta_valid),.delta_result_fit(df),
        .delta_result_ready(delta_ready),.resp_valid(rv),.resp_ready(rr),
        .req_codec(compressed?4'd0:4'd15),
        .resp_hit(rhit),.resp_miss(rmiss),.resp_delta(rd),.resp_mode(rm),.resp_tile(ct),
        .cmd_valid(cv),.cmd_ready(cr),.cmd_op(co),.cmd_tile(command_tile),.cmd_done(done),
        .victim_valid(vv),.victim_ready(vr),.victim_addr(va),.victim_dirty(vd),.busy(busy));
    integer timer=0,commands=0,victims=0,checks=0;
    reg waiting=0;reg [1:0] last_op;
    reg hard_valid[0:7],soft_valid[0:7];integer physical_index,init_index;
    always @(posedge clk)begin
        done<=0;
        if(reset)begin timer<=0;waiting<=0;delta_valid<=0;delta_timer<=0;
            for(init_index=0;init_index<8;init_index=init_index+1)begin
                hard_valid[init_index]<=0;soft_valid[init_index]<=0;
            end
        end
        else begin
            if(delta_ready&&!delta_valid&&delta_timer==0)delta_timer<=6;
            if(delta_timer>0)begin delta_timer<=delta_timer-1;if(delta_timer==1)delta_valid<=1;end
            if(delta_valid&&delta_ready)delta_valid<=0;
            if(delta_ready&&cv)$fatal(1,"program issued before patch result");
            if(cv&&cr)begin
                if(waiting)$fatal(1,"overlapping array command");
                waiting<=1;last_op<=co;commands<=commands+1;
                physical_index=((addr>>6)%2)*4+command_tile;
                if(co==0&&!soft_valid[physical_index])$fatal(1,"read invalid S");
                if(co==1&&!hard_valid[physical_index])$fatal(1,"read invalid H");
                case(co)0:timer<=4;1:timer<=8;2:timer<=20;3:timer<=8;endcase
            end
            if(waiting)begin
                if(timer==1)begin done<=1;waiting<=0;timer<=0;
                    if(last_op==2)begin hard_valid[physical_index]<=1;soft_valid[physical_index]<=0;end
                    if(last_op==3)soft_valid[physical_index]<=1;
                end else timer<=timer-1;
            end
            if(vv&&vr)victims<=victims+1;
            if(busy&&ready)$fatal(1,"accept while busy");
        end
    end
    task transact(input [47:0] a,input w,input c,input h,input dfit,
                  input [2:0] expected,input edelta,input ehit);
        integer n;
        begin
            @(negedge clk);while(!ready)@(negedge clk);
            addr=a;wr=w;compressed=c;hot=h;df=dfit;valid=1;
            @(negedge clk);valid=0;n=0;
            while(!rv)begin @(negedge clk);n=n+1;if(n>500)$fatal(1,"timeout");end
            if(rm!==expected||rd!==edelta||rhit!==ehit)
                $fatal(1,"response addr=%h mode=%d delta=%b hit=%b expected=%d/%b/%b",a,rm,rd,rhit,expected,edelta,ehit);
            if(rm==1||rm==4)begin
                if(!hard_valid[((a>>6)%2)*4+ct]||!soft_valid[((a>>6)%2)*4+ct])
                    $fatal(1,"published Pair/HS after incomplete programming");
            end
            checks=checks+1;@(negedge clk);
        end
    endtask
    initial begin
        repeat(3)@(negedge clk);reset=0;
        transact(0,1,1,0,1,2,0,0); // E -> H
        transact(128,1,1,1,1,4,0,0); // H -> HS
        transact(128,0,1,1,1,4,0,1); // Read S owner
        vr=0;
        fork
            begin transact(0,1,1,0,1,2,0,1);end
            begin wait(vv);repeat(7)@(negedge clk);
                if(cv)$fatal(1,"H issued before victim handoff");vr=1;end
        join
        if(victims!=1)$fatal(1,"lost sibling victim");
        transact(0,1,0,0,1,1,1,1); // H -> delta
        transact(0,0,0,0,1,1,1,1); // delta read
        transact(0,1,0,0,0,1,0,1); // overflow -> raw Pair
        transact(256,1,1,1,1,3,0,0); // S-only
        transact(384,1,1,0,1,2,0,0); // H-only
        transact(512,1,1,1,1,4,0,0); // only one sidecar
        transact(640,1,1,1,1,3,0,0); // must not overcommit
        rr=0;
        fork
            begin transact(256,0,1,1,1,3,0,1);end
            begin wait(rv);repeat(8)@(negedge clk);
                if(ready)$fatal(1,"response backpressure lost");rr=1;end
        join
        $display("RTL_PASS checks=%0d commands=%0d victims=%0d",checks,commands,victims);$finish;
    end
    initial begin #100000;$fatal(1,"global timeout");end
endmodule

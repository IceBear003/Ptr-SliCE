`timescale 1ns/1ps
// Fixed-size associative FF samples, not an unbounded training history.
// Events are physical-clock events: ingress update, safe exit, final commit.
// One queued label; adverse feedback replaces favorable feedback on overflow.
module pact_sampler #(
    parameter integer SAMPLES=32,WINDOW_CYCLES=2048,
    parameter integer SCAN_BITS=(SAMPLES>1?$clog2(SAMPLES):1)
)(
    input wire clk,reset,
    input wire update_valid,input wire [47:0] update_addr,
    input wire censor_valid,input wire [47:0] censor_addr,
    input wire end_shared_valid,input wire [47:0] end_shared_addr,
    input wire observe_valid,input wire [47:0] observe_addr,
    input wire observe_shared_valid,input wire [47:0] observe_shared_addr,
    input wire delta_valid,delta_fit,input wire [47:0] delta_addr,
    output wire train_valid,input wire train_ready,
    output wire [35:0] train_region,output wire [2:0] train_event,
    output wire [3:0] train_epoch,output wire [17:0] cycle_count,
    output reg [3:0] feedback_drop_count,
    output reg [1:0] sample_drop_count,
    output reg [5:0] ecc_corrected_count,ecc_error_count
);
    localparam ADDR=0,DEADLINE=42,VALID=58,SHARED=59,UPDATED=60;
    reg [71:0] sample_words[0:SAMPLES-1],next_words[0:SAMPLES-1];
    reg [17:0] cycles;
    reg [SCAN_BITS-1:0] scan;
    reg queued,next_queued;
    reg [35:0] queued_region,next_region;
    reg [2:0] queued_event,next_event;
    reg [3:0] queued_epoch,next_epoch;
    reg [3:0] drops;
    reg [1:0] sample_drops;
    reg [5:0] corrections,errors;
    reg [65:0] decoded;
    reg [63:0] data;
    integer i,slot,found,free_slot;
    assign train_valid=queued&&!reset&&queued_epoch==cycles[17:14];
    assign train_region=queued_region;
    assign train_event=queued_event;
    assign train_epoch=queued_epoch;
    assign cycle_count=cycles;

    function automatic [7:0] encode_ecc(input [63:0] value);
        reg [6:0] parity_bits;integer pos,bitn;
        begin
            parity_bits=0;bitn=0;
            for(pos=1;pos<=71;pos=pos+1)if((pos&(pos-1))!=0)begin
                if(value[bitn])parity_bits=parity_bits^7'(pos);bitn=bitn+1;
            end
            encode_ecc={^value^ ^parity_bits,parity_bits};
        end
    endfunction
    function automatic [65:0] decode_ecc(input [71:0] raw);
        reg [63:0] value;reg [7:0] expected;
        reg [6:0] syndrome;reg overall,bad;integer pos,bitn;
        begin
            value=raw[63:0];expected=encode_ecc(value);
            syndrome=expected[6:0]^raw[70:64];overall=^raw;
            bad=(syndrome!=0&&!overall)||(syndrome>71);
            if(!bad&&overall&&syndrome!=0&&((syndrome&(syndrome-1))!=0))begin
                bitn=0;
                for(pos=1;pos<=71;pos=pos+1)if((pos&(pos-1))!=0)begin
                    if(pos==int'(syndrome))value[bitn]=~value[bitn];bitn=bitn+1;
                end
            end
            decode_ecc={bad,overall&&!bad,value};
        end
    endfunction
    function automatic due(input [15:0] now,input [15:0] deadline);
        reg [15:0] difference;
        begin difference=now-deadline;due=!difference[15];end
    endfunction
    function automatic adverse(input [2:0] event_value);
        begin adverse=event_value==1||event_value==2||event_value==5;end
    endfunction
    task automatic offer(input [41:0] line,input [2:0] event_value);
        begin
            if(!next_queued)begin
                next_queued=1;next_region=line[41:6];next_event=event_value;next_epoch=cycles[17:14];
            end else begin
                drops=drops+1'b1;
                if(adverse(event_value)&&!adverse(next_event))begin
                    next_region=line[41:6];next_event=event_value;next_epoch=cycles[17:14];
                end
            end
        end
    endtask
    task automatic observe(input [41:0] line,input shared);
        begin
            found=-1;free_slot=-1;
            for(slot=SAMPLES-1;slot>=0;slot=slot-1)begin
                if(next_words[slot][VALID]&&next_words[slot][ADDR+:42]==line)found=slot;
                if(!next_words[slot][VALID])free_slot=slot;
            end
            if(found<0)found=free_slot;
            if(found<0)sample_drops=sample_drops+1'b1;
            else begin
                data=0;data[ADDR+:42]=line;data[DEADLINE+:16]=cycles[15:0]+16'(WINDOW_CYCLES);
                data[VALID]=1;data[SHARED]=shared;
                next_words[found]={encode_ecc(data),data};
            end
        end
    endtask
    initial begin
        if(SAMPLES<1||SAMPLES>32||WINDOW_CYCLES<32||WINDOW_CYCLES>=32768)
            $fatal(1,"invalid sampler geometry / modular-time window");
    end
    always @* begin
        next_queued=queued;next_region=queued_region;next_event=queued_event;next_epoch=queued_epoch;
        found=-1;free_slot=-1;slot=0;
        drops=0;sample_drops=0;corrections=0;errors=0;
        // Epoch expiration wins over a coincident label handoff. The predictor
        // also checks the carried epoch, so no expired label can be applied.
        if(queued&&queued_epoch!=cycles[17:14])begin next_queued=0;drops=drops+1'b1;end
        else if(queued&&train_ready)next_queued=0;
        for(i=0;i<SAMPLES;i=i+1)begin
            decoded=decode_ecc(sample_words[i]);data=decoded[63:0];
            if(decoded[65])begin data=0;errors=errors+1'b1;end
            if(decoded[64])corrections=corrections+1'b1;
            if(data[VALID])begin
                // A planned exit censors the observation, even if the drainer
                // is stalled; it is never relabeled as a successful stable window.
                if(censor_valid&&data[ADDR+:42]==censor_addr[47:6])data[VALID]=0;
                else begin
                    if(due(cycles[15:0],data[DEADLINE+:16])&&
                       (i==int'(scan)||(update_valid&&data[ADDR+:42]==update_addr[47:6])))begin
                        if(!data[UPDATED])offer(data[ADDR+:42],data[SHARED]?3'd3:3'd0);
                        data[DEADLINE+:16]=cycles[15:0]+16'(WINDOW_CYCLES);data[UPDATED]=0;
                    end
                    if(update_valid&&data[ADDR+:42]==update_addr[47:6]&&!data[UPDATED])begin
                        offer(data[ADDR+:42],data[SHARED]?3'd2:3'd1);data[UPDATED]=1;
                    end
                    if(end_shared_valid&&data[ADDR+:42]==end_shared_addr[47:6]&&data[SHARED])begin
                        data[SHARED]=0;data[UPDATED]=0;
                        data[DEADLINE+:16]=cycles[15:0]+16'(WINDOW_CYCLES);
                    end
                end
            end
            next_words[i]={encode_ecc(data),data};
        end
        if(observe_shared_valid)observe(observe_shared_addr[47:6],1'b1);
        if(observe_valid)observe(observe_addr[47:6],1'b0);
        if(delta_valid)offer(delta_addr[47:6],delta_fit?3'd4:3'd5);
    end
    always @(posedge clk)begin
        if(reset)begin
            cycles<=0;scan<=0;queued<=0;queued_region<=0;queued_event<=0;queued_epoch<=0;
            feedback_drop_count<=0;sample_drop_count<=0;ecc_corrected_count<=0;ecc_error_count<=0;
            for(integer j=0;j<SAMPLES;j=j+1)sample_words[j]<=0;
        end else begin
            cycles<=cycles+1'b1;scan<=int'(scan)+1>=SAMPLES?0:scan+1'b1;
            queued<=next_queued;queued_region<=next_region;queued_event<=next_event;queued_epoch<=next_epoch;
            feedback_drop_count<=drops;sample_drop_count<=sample_drops;
            ecc_corrected_count<=corrections;ecc_error_count<=errors;
            for(integer j=0;j<SAMPLES;j=j+1)sample_words[j]<=next_words[j];
        end
    end
endmodule

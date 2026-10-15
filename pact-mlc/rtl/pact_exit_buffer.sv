`timescale 1ns/1ps
// A finite responsibility-owning writeback FIFO. The cache may overwrite a
// victim only after its complete newest image has crossed input ready/valid.
// Lookup uses the NEWEST matching pending dirty version, not backing memory.
// The external output is registered storage (no empty fall-through).
module pact_exit_buffer #(
    parameter integer SLOTS=4, INDEX_BITS=(SLOTS>1?$clog2(SLOTS):1),
    parameter integer COUNT_BITS=$clog2(SLOTS+1),RESERVATIONS=0
)(
    input wire clk,reset,
    input wire in_valid,output wire in_ready,input wire [47:0] in_addr,
    input wire in_dirty,input wire [511:0] in_data,
    output wire out_valid,input wire out_ready,output wire [47:0] out_addr,
    output wire out_dirty,output wire [511:0] out_data,
    input wire [47:0] lookup_addr,output reg lookup_hit,
    output reg [511:0] lookup_data,output reg lookup_corrected,
    input wire external_halt,output wire fatal_error,corrected,
    input wire reserve_valid,input wire [1:0] reserve_need,output wire reserve_ready,
    input wire release_valid,output wire [COUNT_BITS-1:0] free_credits
);
    import pact_data_pkg::*;
    localparam BASE_CONTROL_BITS=2*INDEX_BITS+COUNT_BITS;
    localparam CONTROL_BITS=BASE_CONTROL_BITS+COUNT_BITS;
    reg [575:0] data_words[0:SLOTS-1];
    reg [71:0] metadata_words[0:SLOTS-1];
    reg [71:0] control_word;
    // Separate vectors avoid Icarus's dynamic packed-struct-array limitation.
    buffer_t decoded_data;
    reg [511:0] data_bytes[0:SLOTS-1];
    reg [SLOTS-1:0] data_errors,data_corrections;
    reg [65:0] meta_view[0:SLOTS-1],control_view;
    reg [INDEX_BITS-1:0] head,tail,next_head,next_tail;
    reg [COUNT_BITS-1:0] count,next_count;
    reg [COUNT_BITS-1:0] reserved,next_reserved;
    reg [63:0] control_payload,input_metadata;
    reg bad,correction,fatal_latched;
    integer index;
    wire halted=fatal_error||external_halt;
    wire take=out_valid&&out_ready;
    wire put=in_valid&&in_ready;
    assign fatal_error=fatal_latched||bad;
    assign corrected=correction&&!halted;
    assign out_valid=count!=0&&!reset&&!halted;
    assign in_ready=!reset&&!halted&&(RESERVATIONS==0||reserved!=0)&&
        (count<COUNT_BITS'(SLOTS)||take);
    // One cache engine owns ALL reserved entries until its completion. The
    // counter and FIFO scheduling are encoded in the same SECDED word.
    assign free_credits=reset||halted?COUNT_BITS'(0):
        COUNT_BITS'(SLOTS-int'(count)-int'(reserved)+int'(take));
    assign reserve_ready=!reset&&!halted&&RESERVATIONS!=0&&reserved==0&&
        int'(reserve_need)<=int'(free_credits);
    assign out_addr={meta_view[head][41:0],6'b0};
    assign out_dirty=meta_view[head][42];
    assign out_data=out_dirty?data_bytes[head]:512'b0;
    initial begin
        if(SLOTS<1||SLOTS>16||(SLOTS&(SLOTS-1))!=0||
            INDEX_BITS!=(SLOTS>1?$clog2(SLOTS):1)||COUNT_BITS!=$clog2(SLOTS+1)||CONTROL_BITS>64)
            $fatal(1,"invalid finite exit-buffer geometry");
    end
    always @* begin
        bad=0;correction=0;
        control_view=correct_word(control_word);
        head=control_view[0+:INDEX_BITS];tail=control_view[INDEX_BITS+:INDEX_BITS];
        count=control_view[2*INDEX_BITS+:COUNT_BITS];
        reserved=control_view[BASE_CONTROL_BITS+:COUNT_BITS];
        bad=control_view[65];correction=control_view[64];
        for(integer n=0;n<SLOTS;n=n+1)begin
            decoded_data=decode_buffer(data_words[n]);data_bytes[n]=decoded_data.bytes;
            data_errors[n]=decoded_data.error;data_corrections[n]=(decoded_data.corrected!=0);
            meta_view[n]=correct_word(metadata_words[n]);
            bad=bad||data_errors[n]||meta_view[n][65];
            correction=correction||data_corrections[n]||meta_view[n][64];
        end
        // Also reject validly encoded but impossible scheduling state.
        bad=bad||int'(head)>=SLOTS||int'(tail)>=SLOTS||int'(count)>SLOTS||
            ((int'(head)+int'(count))%SLOTS)!=int'(tail)||
            int'(reserved)+int'(count)>SLOTS||(RESERVATIONS==0&&reserved!=0);
    end
    always @* begin
        lookup_hit=0;lookup_data=0;lookup_corrected=0;index=0;
        for(integer n=0;n<SLOTS;n=n+1)begin
            index=(int'(head)+n)%SLOTS;
            if(n<int'(count)&&meta_view[index][42]&&meta_view[index][41:0]==lookup_addr[47:6])begin
                lookup_hit=1;lookup_data=data_bytes[index];
                lookup_corrected=data_corrections[index]||meta_view[index][64]||control_view[64];
            end
        end
        // An accepted newest victim wins over older copies still in the FIFO.
        if(put&&in_dirty&&in_addr[47:6]==lookup_addr[47:6])begin
            lookup_hit=1;lookup_data=in_data;lookup_corrected=0;
        end
        if(reset||halted)begin lookup_hit=0;lookup_data=0;lookup_corrected=0;end
        next_head=head;next_tail=tail;next_count=count;next_reserved=reserved;
        if(take)begin next_head=(SLOTS==1)?0:head+1'b1;next_count=next_count-1'b1;end
        if(put)begin next_tail=(SLOTS==1)?0:tail+1'b1;next_count=next_count+1'b1;end
        if(RESERVATIONS!=0)begin
            if(put)next_reserved=next_reserved-1'b1;
            if(release_valid)next_reserved=0;
            if(reserve_valid&&reserve_ready)next_reserved=COUNT_BITS'(reserve_need);
        end else next_reserved=0;
        control_payload=0;control_payload[0+:INDEX_BITS]=next_head;
        control_payload[INDEX_BITS+:INDEX_BITS]=next_tail;
        control_payload[2*INDEX_BITS+:COUNT_BITS]=next_count;
        control_payload[BASE_CONTROL_BITS+:COUNT_BITS]=next_reserved;
        input_metadata=0;input_metadata[41:0]=in_addr[47:6];input_metadata[42]=in_dirty;
    end
    always @(posedge clk)begin
        if(reset)begin
            control_word<=0;fatal_latched<=0;
            for(integer n=0;n<SLOTS;n=n+1)begin data_words[n]<=0;metadata_words[n]<=0;end
        end else if(halted)fatal_latched<=1;
        else begin
            control_word<={data_ecc(control_payload),control_payload};
            for(integer n=0;n<SLOTS;n=n+1)begin
                if(put&&INDEX_BITS'(n)==tail)begin
                    data_words[n]<=encode_buffer(in_dirty?in_data:512'b0);
                    metadata_words[n]<={data_ecc(input_metadata),input_metadata};
                end else begin
                    data_words[n]<=encode_buffer(data_bytes[n]);
                    metadata_words[n]<={data_ecc(meta_view[n][63:0]),meta_view[n][63:0]};
                end
            end
        end
    end
endmodule

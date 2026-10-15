`timescale 1ns/1ps
// Four independent planes, each 1R/1W. Eight slots * 4 * 576 bits = 2.25 KiB/bank
// (18 KiB across eight banks).
// Read latency is one cycle. Same-address read/write returns the old codeword.
// The response pipeline remains encoded, so a later consumer can recheck ECC.
module pact_tbe_ram #(
    parameter integer SLOTS=8,INDEX_BITS=(SLOTS>1?$clog2(SLOTS):1)
)(
    input wire clk,reset,input wire [3:0] read_enable,write_enable,
    input wire [4*INDEX_BITS-1:0] read_index,write_index,
    input wire [2047:0] write_data,
    output reg [3:0] read_valid,output reg [2303:0] read_word
);
    import pact_data_pkg::*;
    reg [575:0] words[0:4*SLOTS-1];
    integer p;
    initial begin
        if(SLOTS<1||SLOTS>64||(SLOTS&(SLOTS-1))!=0||
            INDEX_BITS!=(SLOTS>1?$clog2(SLOTS):1))$fatal(1,"invalid finite TBE RAM geometry");
    end
    always @(posedge clk)begin
        if(reset)begin
            read_valid<=0;read_word<=0;
            for(integer i=0;i<4*SLOTS;i=i+1)words[i]<=0;
        end else begin
            for(p=0;p<4;p=p+1)begin
                read_valid[p]<=read_enable[p]&&(int'(read_index[INDEX_BITS*p+:INDEX_BITS])<SLOTS);
                if(read_enable[p]&&(int'(read_index[INDEX_BITS*p+:INDEX_BITS])<SLOTS))
                    read_word[576*p+:576]<=words[p*SLOTS+int'(read_index[INDEX_BITS*p+:INDEX_BITS])];
                if(write_enable[p]&&(int'(write_index[INDEX_BITS*p+:INDEX_BITS])<SLOTS))
                    words[p*SLOTS+int'(write_index[INDEX_BITS*p+:INDEX_BITS])]<=
                    encode_buffer(write_data[512*p+:512]);
            end
        end
    end
endmodule

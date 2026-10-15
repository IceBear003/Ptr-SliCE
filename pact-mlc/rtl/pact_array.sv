`timescale 1ns/1ps
// Finite physical H/S codeword storage. No complete logical-line shadow.
// R_H includes serial S/H sensing; pair=1 retains both encoded payloads.
module pact_array #(
    parameter integer ROWS=64,ROW_BITS=$clog2(ROWS),RS=4,RH=8,WH=20,WS=8
)(
    input wire clk,reset,
    input wire cmd_valid,output wire cmd_ready,input wire [1:0] cmd_op,
    input wire [ROW_BITS-1:0] cmd_row,input wire cmd_pair,
    input wire [255:0] cmd_data,
    output reg done,error,output reg [3:0] corrected,
    output reg [511:0] read_data,
    input wire finalize_valid,input wire [ROW_BITS-1:0] finalize_row,input wire [2:0] finalize_mode
);
    import pact_data_pkg::*;
    reg [287:0] hard_words[0:ROWS-1],soft_words[0:ROWS-1];
    reg [ROWS-1:0] hard_valid,soft_valid;
    reg active;reg [ROW_BITS-1:0] row;reg [1:0] op;reg pair;
    reg [287:0] write_word;
    integer remaining;
    domain_t h,s;
    assign cmd_ready=!reset&&!active;
    initial begin
        if(ROWS<2||(ROWS&(ROWS-1))!=0||RS<1||RH<1||WH<1||WS<1)$fatal(1,"invalid physical array configuration");
    end
    always @(posedge clk)begin
        if(reset)begin active<=0;remaining<=0;done<=0;error<=0;corrected<=0;read_data<=0;
            hard_valid<=0;soft_valid<=0;row<=0;op<=0;pair<=0;write_word<=0;end
        else begin
            done<=0;
            if(finalize_valid)begin
                if(finalize_mode==0||finalize_mode==3)hard_valid[finalize_row]<=0;
                if(finalize_mode==0||finalize_mode==2)soft_valid[finalize_row]<=0;
            end
            if(cmd_valid&&cmd_ready)begin
                active<=1;row<=cmd_row;op<=cmd_op;pair<=cmd_pair;
                write_word<=encode_domain(cmd_data);
                remaining<=cmd_op==0?RS:cmd_op==1?RH:cmd_op==2?WH:WS;
            end else if(active)begin
                remaining<=remaining-1;
                if(remaining==1)begin
                    active<=0;done<=1;error<=0;corrected<=0;read_data<=0;
                    if(op==2)begin hard_words[row]<=write_word;hard_valid[row]<=1;soft_valid[row]<=0;end
                    else if(op==3)begin soft_words[row]<=write_word;soft_valid[row]<=1;end
                    else if(op==0)begin
                        if(!soft_valid[row])error<=1;
                        else begin s=decode_domain(soft_words[row]);read_data<={256'b0,s.bytes};error<=s.error;corrected<=s.corrected;end
                    end else begin
                        h='0;s='0;
                        if(hard_valid[row])h=decode_domain(hard_words[row]);else h.error=1;
                        if(pair)begin if(soft_valid[row])s=decode_domain(soft_words[row]);else s.error=1;end
                        error<=h.error|s.error;corrected<=h.corrected+s.corrected;
                        read_data<=h.error||s.error?512'b0:{s.bytes,h.bytes};
                    end
                end
            end
        end
    end
endmodule

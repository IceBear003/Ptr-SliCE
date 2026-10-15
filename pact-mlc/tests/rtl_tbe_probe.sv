`timescale 1ns/1ps
// Test-only consumer: keep the real RAM response codeword protected until use.
module pact_tbe_probe #(
    parameter integer SLOTS=8,INDEX_BITS=(SLOTS>1?$clog2(SLOTS):1)
)(
    input wire clk,reset,input wire [3:0] read_enable,write_enable,
    input wire [4*INDEX_BITS-1:0] read_index,write_index,
    input wire [2047:0] write_data,
    output wire [3:0] read_valid,decode_error,
    output wire [15:0] decode_corrected,
    output wire [2047:0] decoded_data,
    output wire [2303:0] read_word
);
    import pact_data_pkg::*;
    pact_tbe_ram #(.SLOTS(SLOTS),.INDEX_BITS(INDEX_BITS)) ram(
        .clk(clk),.reset(reset),.read_enable(read_enable),.write_enable(write_enable),
        .read_index(read_index),.write_index(write_index),.write_data(write_data),
        .read_valid(read_valid),.read_word(read_word));
    for(genvar p=0;p<4;p=p+1)begin: consumer
        buffer_t decoded;
        always @* decoded=decode_buffer(read_word[576*p+:576]);
        assign decode_error[p]=decoded.error;
        assign decode_corrected[4*p+:4]=decoded.corrected;
        assign decoded_data[512*p+:512]=decoded.bytes;
    end
endmodule

`timescale 1ns/1ps
// Test-only combinational inspection. No probe port is added to production RTL.
module pact_sampler_probe(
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
    output wire [3:0] feedback_drop_count,output wire [1:0] sample_drop_count,
    output wire [5:0] ecc_corrected_count,ecc_error_count,
    input wire [4:0] debug_slot,output wire [71:0] debug_word
);
    pact_sampler sampler(.*);
    assign debug_word=sampler.sample_words[debug_slot];
endmodule

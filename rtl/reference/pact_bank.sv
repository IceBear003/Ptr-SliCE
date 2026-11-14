`timescale 1ns/1ps
// Connects region prediction to one-bank directory/control. Data compression
// and late delta eligibility are supplied by the external encoded-data datapath.
// Sampling/feedback are automatic; train_* is optional diagnostic injection.
module pact_bank #(
    parameter integer SETS=4,WAYS=16,EXTRA=4,BANK_BITS=0,BANK_ID=0,TILE_BITS=$clog2(WAYS),
    parameter integer WINDOW_CYCLES=2048,DATA_ERRORS=0,EXTERNAL_UPDATES=0,EXTERNAL_CREDITS=0,
    parameter integer LOCAL_POLICY=0
)(
    input wire clk,reset,
    input wire req_valid,output wire req_ready,input wire [47:0] req_addr,
    input wire req_write,req_update,req_compressed,req_delta_enable,req_dirty,
    input wire delta_result_valid,delta_result_fit,output wire delta_result_ready,
    input wire [3:0] req_codec,
    output wire resp_valid,input wire resp_ready,
    output wire resp_hit,resp_miss,resp_delta,output wire [2:0] resp_mode,
    output wire resp_error,resp_corrected,
    output wire [3:0] resp_codec,output wire resp_soft,
    output wire resp_retry,output wire [1:0] resp_retry_need,
    output wire reserve_valid,output wire [1:0] reserve_need,input wire reserve_ready,
    output wire [TILE_BITS-1:0] resp_tile,
    output wire cmd_valid,input wire cmd_ready,output wire [1:0] cmd_op,
    output wire [3:0] cmd_codec,output wire cmd_pair,cmd_delta,
    output wire [TILE_BITS-1:0] cmd_tile,input wire cmd_done,
    input wire cmd_error,cmd_corrected,
    output wire victim_valid,input wire victim_ready,
    input wire victim_error,
    output wire [47:0] victim_addr,output wire victim_dirty,
    output wire [TILE_BITS-1:0] victim_tile,
    output wire [3:0] victim_codec,output wire victim_soft,victim_pair,victim_delta,
    input wire train_valid,output wire train_ready,input wire [35:0] train_region,
    input wire [2:0] train_event,output wire predictor_ecc_error,
    output wire predictor_training_dropped,
    output wire [3:0] feedback_drop_count,output wire [1:0] sample_drop_count,
    output wire [5:0] sampler_ecc_corrected_count,sampler_ecc_error_count,
    input wire app_update_valid,input wire [47:0] app_update_addr
);
    reg [2:0] state;
    reg [47:0] address;
    reg wr,update,compressed,de,hot,stable,dirty;
    reg [3:0] codec;
    wire qready,pvalid,pknown;
    wire [2:0] write_risk,hazard_risk,fit;
    wire [1:0] support;
    wire manager_ready,manager_busy;
    wire candidate_valid,candidate_result_ready;
    wire [47:0] candidate_addr;
    wire commit_valid,commit_new_owner,commit_share,commit_delta_attempt,commit_delta_fit,end_shared_valid;
    wire [47:0] commit_addr,commit_shared_addr,end_shared_addr;
    wire sampled_valid,predictor_train_ready;
    wire [35:0] sampled_region;wire [2:0] sampled_event;wire [3:0] sampled_epoch;
    wire [17:0] sampled_cycles;
    wire legal_request=(((req_addr>>6)&((48'd1<<BANK_BITS)-1))==48'(BANK_ID))&&
        (!req_write||(req_compressed?req_codec<=4:req_codec==15));
    assign req_ready=state==0&&!reset;
    assign train_ready=predictor_train_ready&&!sampled_valid&&!reset;
    generate if(LOCAL_POLICY==0)begin : region_policy
    pact_sampler #(.WINDOW_CYCLES(WINDOW_CYCLES)) sampler(
        .clk(clk),.reset(reset),
        .update_valid(EXTERNAL_UPDATES!=0?app_update_valid:
            req_valid&&req_ready&&req_write&&req_update&&legal_request),
        .update_addr(EXTERNAL_UPDATES!=0?app_update_addr:req_addr),
        .censor_valid(victim_valid),.censor_addr(victim_addr),
        .end_shared_valid(end_shared_valid),.end_shared_addr(end_shared_addr),
        .observe_valid(commit_valid&&commit_new_owner),.observe_addr(commit_addr),
        .observe_shared_valid(commit_valid&&commit_share),.observe_shared_addr(commit_shared_addr),
        .delta_valid(commit_valid&&commit_delta_attempt),.delta_fit(commit_delta_fit),.delta_addr(commit_addr),
        .train_valid(sampled_valid),.train_ready(predictor_train_ready),
        .train_region(sampled_region),.train_event(sampled_event),.train_epoch(sampled_epoch),
        .cycle_count(sampled_cycles),.feedback_drop_count(feedback_drop_count),.sample_drop_count(sample_drop_count),
        .ecc_corrected_count(sampler_ecc_corrected_count),.ecc_error_count(sampler_ecc_error_count));
    pact_predictor #(.ENFORCE_TRAIN_EPOCH(1),.EXTERNAL_CLOCK(1)) predictor(
        .clk(clk),.reset(reset),.query_valid(state==1||(state==4&&candidate_valid)),
        .query_ready(qready),.query_region(state==1?address[47:12]:candidate_addr[47:12]),
        .result_valid(pvalid),.result_ready(state==2||(state==4&&candidate_result_ready)),.result_known(pknown),
        .write_risk(write_risk),.hazard_risk(hazard_risk),.delta_fit(fit),.support(support),
        .train_valid(sampled_valid||train_valid),.train_ready(predictor_train_ready),
        .train_region(sampled_valid?sampled_region:train_region),
        .train_event(sampled_valid?sampled_event:train_event),
        .train_epoch(sampled_valid?sampled_epoch:sampled_cycles[17:14]),
        .external_cycle_count(sampled_cycles),
        .ecc_error(predictor_ecc_error),.training_dropped(predictor_training_dropped));
    end else begin : local_policy
        // No predictor/sample memories or their feedback/aging queues exist
        // in this elaborated configuration. History resides in directory ECC.
        assign qready=0;assign pvalid=0;assign pknown=0;
        assign write_risk=0;assign hazard_risk=0;assign fit=0;assign support=0;
        assign sampled_valid=0;assign predictor_train_ready=0;
        assign sampled_region=0;assign sampled_event=0;assign sampled_epoch=0;assign sampled_cycles=0;
        assign predictor_ecc_error=0;assign predictor_training_dropped=0;
        assign feedback_drop_count=0;assign sample_drop_count=0;
        assign sampler_ecc_corrected_count=0;assign sampler_ecc_error_count=0;
    end endgenerate
    pact_manager #(.SETS(SETS),.WAYS(WAYS),.EXTRA(EXTRA),.BANK_BITS(BANK_BITS),.BANK_ID(BANK_ID),
        .LIVE_PREDICTION(1),.LOCAL_POLICY(LOCAL_POLICY),.PROBE_WINDOW(WINDOW_CYCLES),.DATA_ERRORS(DATA_ERRORS),.EXTERNAL_CREDITS(EXTERNAL_CREDITS)) manager(
        .clk(clk),.reset(reset),.req_valid(state==3),.req_ready(manager_ready),
        .req_addr(address),.req_write(wr),.req_update(update),.req_compressed(compressed),.req_hot(hot),
        .req_dirty(dirty),
        .req_stable(stable),.req_delta_enable(de),.delta_result_valid(delta_result_valid),
        .delta_result_fit(delta_result_fit),.delta_result_ready(delta_result_ready),
        .req_codec(codec),
        .resp_valid(resp_valid),.resp_ready(resp_ready),.resp_hit(resp_hit),
        .resp_miss(resp_miss),.resp_delta(resp_delta),.resp_mode(resp_mode),.resp_tile(resp_tile),
        .resp_error(resp_error),.resp_corrected(resp_corrected),
        .resp_codec(resp_codec),.resp_soft(resp_soft),
        .resp_retry(resp_retry),.resp_retry_need(resp_retry_need),
        .reserve_valid(reserve_valid),.reserve_need(reserve_need),.reserve_ready(reserve_ready),
        .cmd_valid(cmd_valid),.cmd_ready(cmd_ready),.cmd_op(cmd_op),.cmd_tile(cmd_tile),
        .cmd_codec(cmd_codec),.cmd_pair(cmd_pair),.cmd_delta(cmd_delta),
        .cmd_done(cmd_done),.cmd_error(cmd_error),.cmd_corrected(cmd_corrected),
        .victim_valid(victim_valid),.victim_ready(victim_ready),.victim_error(victim_error),
        .victim_addr(victim_addr),.victim_dirty(victim_dirty),.victim_tile(victim_tile),
        .victim_codec(victim_codec),.victim_soft(victim_soft),.victim_pair(victim_pair),
        .victim_delta(victim_delta),.busy(manager_busy),
        .candidate_valid(candidate_valid),.candidate_ready(state==4&&qready),.candidate_addr(candidate_addr),
        .candidate_result_valid(state==4&&pvalid),.candidate_result_ready(candidate_result_ready),
        .candidate_known(pknown),.candidate_write_risk(write_risk),.candidate_hazard_risk(hazard_risk),
        .candidate_support(support),
        .commit_valid(commit_valid),.commit_new_owner(commit_new_owner),.commit_share(commit_share),
        .commit_delta_attempt(commit_delta_attempt),.commit_delta_fit(commit_delta_fit),
        .commit_addr(commit_addr),.commit_shared_addr(commit_shared_addr),
        .end_shared_valid(end_shared_valid),.end_shared_addr(end_shared_addr));
    // Eviction decode information is latched with victim_valid by the manager.
    always @(posedge clk)begin
        if(reset)begin state<=0;address<=0;wr<=0;update<=0;compressed<=0;de<=0;hot<=0;stable<=0;codec<=15;dirty<=0;end
        else case(state)
          0:if(req_valid)begin address<=req_addr;wr<=req_write;update<=req_update;compressed<=req_compressed;
              de<=req_delta_enable;
              codec<=req_codec;
              dirty<=req_dirty;
              if(req_write&&LOCAL_POLICY==0)state<=1;
              else begin state<=3;hot<=LOCAL_POLICY!=0;stable<=0;end end
          1:if(qready)state<=2;
          2:if(pvalid)begin hot<=write_risk>=5;
              stable<=pknown&&write_risk<=1&&hazard_risk<=1&&support>=2;state<=3;end
          3:if(manager_ready)state<=4;
          4:if(resp_valid&&resp_ready)state<=0;
          default:state<=0;
        endcase
    end
endmodule

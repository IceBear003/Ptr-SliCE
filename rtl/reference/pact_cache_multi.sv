`timescale 1ns/1ps
// Finite multi-request bank. Cache operations use ONE shared physical engine;
// misses detach into RAM-backed TBE records and may wait/return out of order.
// This is not eight replicated caches or an input queue for a blocking miss.
module pact_cache_multi #(
    parameter integer SETS=4,WAYS=16,EXTRA=4,BANK_BITS=0,BANK_ID=0,
    parameter integer TBES=8,RESERVED=2,INDEX_BITS=$clog2(TBES),TILE_BITS=$clog2(WAYS),
    parameter integer WINDOW_CYCLES=2048,EXIT_SLOTS=4,LOCAL_POLICY=0
)(
    input wire clk,reset,
    input wire req_valid,output wire req_ready,input wire [15:0] req_id,
    input wire [47:0] req_addr,input wire req_write,req_update,req_dirty,req_delta_enable,
    input wire [511:0] req_data,input wire [63:0] req_byte_mask,
    output wire resp_valid,input wire resp_ready,output wire [15:0] resp_id,
    output wire [511:0] resp_data,output wire resp_hit,resp_miss,resp_error,resp_corrected,resp_delta,
    output wire [2:0] resp_mode,output wire [TILE_BITS-1:0] resp_tile,
    output wire mem_read_valid,input wire mem_read_ready,output wire [47:0] mem_read_addr,
    output wire [INDEX_BITS-1:0] mem_read_id,
    input wire mem_resp_valid,output wire mem_resp_ready,
    input wire [INDEX_BITS-1:0] mem_resp_id,input wire [511:0] mem_resp_data,
    output wire wb_valid,input wire wb_ready,output wire [47:0] wb_addr,
    output wire wb_dirty,output wire [511:0] wb_data,
    output wire fatal_error,tbe_corrected,
    input wire train_valid,output wire train_ready,input wire [35:0] train_region,input wire [2:0] train_event
);
    import pact_data_pkg::*;
    localparam FREE=0,INITIAL=1,MEM_SEND=2,MEM_WAIT=3,PREPARE=4,INSTALL=5,READY=6,CREDIT_WAIT=7;
    localparam EXIT_COUNT_BITS=$clog2(EXIT_SLOTS+1);
    localparam IDLE=0,FETCH=1,CONSUME=2,ISSUE_CACHE=3,SEND_MEMORY=4,RECEIVE_MEMORY=5,FINISH_CACHE=6;
    localparam JOB_CACHE=0,JOB_PREPARE=1,JOB_EGRESS=2,JOB_MEMORY_SEND=3,JOB_MEMORY_RECEIVE=4,JOB_FINISH=5;
    // Fast admission directory: line42 + requester ID16 + phase3 + corrected1
    // + reserved2. All eight entries are protected, no naked address shadow.
    reg [71:0] descriptors[0:TBES-1];
    reg [63:0] desc[0:TBES-1],desc_next[0:TBES-1];
    reg desc_error,desc_correction;
    reg [TBES-1:0] desc_correction_bits;
    reg [65:0] checked;
    typedef struct packed {
        logic [2:0] state,job;
        logic [INDEX_BITS-1:0] slot,worker_slot,cursor;
        logic worker_busy;
        logic output_valid;
    } scheduler_t;
    localparam SCHED_BITS=$bits(scheduler_t);
    reg [71:0] scheduler_word;
    reg [65:0] scheduler_decoded;
    scheduler_t sched,next_sched;
    reg [63:0] scheduler_payload;
    typedef struct packed {
        logic [47:0] address;
        logic [15:0] request_id;
        logic logical_write,semantic_update,dirty,delta_enable;
        logic [63:0] mask;
        logic lookup_known,lookup_hit;
        logic retry_install;
        logic error,corrected,delta;
        logic [2:0] mode;
        logic [TILE_BITS-1:0] tile;
    } metadata_t;
    localparam META_BITS=$bits(metadata_t);
    metadata_t meta,new_meta,admission_meta;
    buffer_t loaded_input,loaded_scratch,loaded_target,loaded_control;
    reg [3:0] ram_read_enable,ram_write_enable;
    reg [4*INDEX_BITS-1:0] ram_read_index,ram_write_index;
    reg [2047:0] ram_write_data;
    wire [3:0] ram_read_valid;
    wire [2303:0] ram_read_word;
    reg [511:0] control_payload,merged;
    reg [575:0] output_data_word;
    reg [71:0] output_meta_word;
    buffer_t output_data;
    reg [65:0] output_meta;
    // Egress metadata: slot, ID, hit/miss/error/corrected/delta, mode, tile.
    localparam OUT_SLOT=0,OUT_ID=INDEX_BITS,OUT_FLAGS=INDEX_BITS+16,
        OUT_MODE=OUT_FLAGS+5,OUT_TILE=OUT_MODE+3;
    reg [63:0] new_output_meta;
    reg output_write;
    reg [511:0] new_output_data;
    reg fatal_latched;
    wire worker_ready,worker_resp_valid,worker_hit,worker_miss,worker_error,worker_corrected,worker_delta;
    wire [2:0] worker_mode;wire [TILE_BITS-1:0] worker_tile;
    wire [511:0] worker_data;wire worker_fatal,worker_tbe_corrected,unexpected_worker_miss;
    wire worker_wb_valid,worker_wb_ready,worker_wb_dirty;
    wire worker_retry,worker_reserve_valid,worker_reserve_ready;
    wire [1:0] worker_retry_need,worker_reserve_need;
    wire [EXIT_COUNT_BITS-1:0] exit_free_credits;
    wire [47:0] worker_wb_addr;wire [511:0] worker_wb_data;
    wire exit_fatal,exit_corrected,exit_hit,exit_lookup_corrected;
    wire [511:0] exit_data;
    wire exit_forward=sched.state==CONSUME&&sched.job==JOB_MEMORY_SEND&&exit_hit&&!reset&&!fatal_error;
    reg worker_request,worker_response;
    wire actor_install=desc[sched.slot][60:58]==INSTALL||
        (desc[sched.slot][60:58]==CREDIT_WAIT&&meta.retry_install);
    wire actor_full=meta.logical_write&&meta.mask==64'hffffffffffffffff;
    wire load_error=loaded_input.error|loaded_scratch.error|loaded_target.error|loaded_control.error;
    wire load_corrected=(loaded_input.corrected!=0)||(loaded_scratch.corrected!=0)||
        (loaded_target.corrected!=0)||(loaded_control.corrected!=0);
    wire invalid_memory_reply=mem_resp_valid&&desc[mem_resp_id][60:58]!=MEM_WAIT;
    wire loaded_identity_bad=sched.state==CONSUME&&(ram_read_valid!=15||
        meta.address[47:6]!=desc[sched.slot][41:0]||meta.request_id!=desc[sched.slot][57:42]);
    wire [63:0] active_mask=meta.mask;
    wire [511:0] input_bytes=loaded_input.bytes;
    wire [15:0] active_request_id=meta.request_id;
    assign fatal_error=fatal_latched|desc_error|scheduler_decoded[65]|load_error|
        output_data.error|output_meta[65]|worker_fatal|loaded_identity_bad|exit_fatal;
    assign tbe_corrected=!fatal_error&&(desc_correction||scheduler_decoded[64]||worker_tbe_corrected||
        (sched.state==CONSUME&&load_corrected)||output_data.corrected!=0||output_meta[64]||exit_corrected);
    reg free_found,conflict,candidate_found;
    reg [INDEX_BITS-1:0] free_slot,candidate_slot;
    reg [2:0] candidate_job;
    integer i,j,index;
    wire legal_update=req_addr[5:0]==0&&
        (((req_addr>>6)&((48'd1<<BANK_BITS)-1))==48'(BANK_ID))&&(!req_write||req_byte_mask!=0);
    assign req_ready=!reset&&!fatal_error&&sched.state==IDLE&&!candidate_found&&free_found&&!conflict;
    assign resp_valid=sched.output_valid&&!reset&&!fatal_error;
    assign resp_id=output_meta[OUT_ID+:16];
    assign resp_hit=output_meta[OUT_FLAGS];assign resp_miss=output_meta[OUT_FLAGS+1];
    assign resp_error=output_meta[OUT_FLAGS+2];assign resp_corrected=output_meta[OUT_FLAGS+3];
    assign resp_delta=output_meta[OUT_FLAGS+4];assign resp_mode=output_meta[OUT_MODE+:3];
    assign resp_tile=output_meta[OUT_TILE+:TILE_BITS];
    assign resp_data=resp_error?512'b0:output_data.bytes;
    assign mem_read_valid=sched.state==SEND_MEMORY&&!reset&&!fatal_error;
    assign mem_read_addr=meta.address;assign mem_read_id=sched.slot;
    assign mem_resp_ready=sched.state==RECEIVE_MEMORY&&mem_resp_id==sched.slot&&!reset&&!fatal_error;
    pact_tbe_ram #(.SLOTS(TBES),.INDEX_BITS(INDEX_BITS)) storage(
        .clk(clk),.reset(reset),.read_enable(ram_read_enable),.write_enable(ram_write_enable),
        .read_index(ram_read_index),.write_index(ram_write_index),.write_data(ram_write_data),
        .read_valid(ram_read_valid),.read_word(ram_read_word));
    pact_exit_buffer #(.SLOTS(EXIT_SLOTS),.RESERVATIONS(1)) exits(
        .clk(clk),.reset(reset),.in_valid(worker_wb_valid),.in_ready(worker_wb_ready),
        .in_addr(worker_wb_addr),.in_dirty(worker_wb_dirty),.in_data(worker_wb_data),
        .out_valid(wb_valid),.out_ready(wb_ready),.out_addr(wb_addr),.out_dirty(wb_dirty),.out_data(wb_data),
        .lookup_addr(meta.address),.lookup_hit(exit_hit),.lookup_data(exit_data),
        .lookup_corrected(exit_lookup_corrected),.external_halt(fatal_error),
        .fatal_error(exit_fatal),.corrected(exit_corrected),
        .reserve_valid(worker_reserve_valid),.reserve_need(worker_reserve_need),.reserve_ready(worker_reserve_ready),
        .release_valid(worker_response&&worker_resp_valid),.free_credits(exit_free_credits));
    pact_cache_data #(.SETS(SETS),.WAYS(WAYS),.EXTRA(EXTRA),.BANK_BITS(BANK_BITS),.BANK_ID(BANK_ID),.LOCAL_POLICY(LOCAL_POLICY),
        .WINDOW_CYCLES(WINDOW_CYCLES),.DEFER_MISSES(1),.EXTERNAL_APP_EVENTS(1),.EXTERNAL_CREDITS(1)) engine(
        .clk(clk),.reset(reset),.req_valid(worker_request&&!fatal_error),.req_ready(worker_ready),
        .req_addr(meta.address),.req_write(actor_install||meta.logical_write),.req_update(meta.semantic_update),
        .req_dirty(meta.logical_write&&meta.dirty),.req_delta_enable(meta.delta_enable),
        .req_data(actor_install?loaded_target.bytes:loaded_input.bytes),
        .req_byte_mask(actor_install?64'hffffffffffffffff:meta.mask),
        .resp_valid(worker_resp_valid),.resp_ready(worker_response&&!fatal_error),.resp_data(worker_data),
        .resp_hit(worker_hit),.resp_miss(worker_miss),.resp_error(worker_error),.resp_corrected(worker_corrected),
        .resp_delta(worker_delta),.resp_mode(worker_mode),.resp_tile(worker_tile),
        .resp_retry(worker_retry),.resp_retry_need(worker_retry_need),
        .reserve_valid(worker_reserve_valid),.reserve_need(worker_reserve_need),.reserve_ready(worker_reserve_ready),
        .mem_read_valid(unexpected_worker_miss),.mem_read_ready(1'b0),.mem_read_addr(),
        .mem_resp_valid(1'b0),.mem_resp_ready(),.mem_resp_data(512'b0),
        .wb_valid(worker_wb_valid),.wb_ready(worker_wb_ready&&!fatal_error),
        .wb_addr(worker_wb_addr),.wb_dirty(worker_wb_dirty),.wb_data(worker_wb_data),
        .fatal_error(worker_fatal),.tbe_corrected(worker_tbe_corrected),
        .external_update_valid(req_valid&&req_ready&&legal_update&&req_write&&req_update),
        .external_update_addr(req_addr),.external_halt(fatal_error),
        .train_valid(train_valid),.train_ready(train_ready),.train_region(train_region),.train_event(train_event));
    initial begin
        if(TBES<2||TBES>64||(TBES&(TBES-1))!=0||INDEX_BITS!=$clog2(TBES)||RESERVED<0||RESERVED>=TBES||
            SCHED_BITS>64||META_BITS>512||OUT_TILE+TILE_BITS>64||EXIT_SLOTS<2)
            $fatal(1,"invalid finite multi-TBE geometry");
    end
    always @* begin
        desc_error=0;desc_correction=0;desc_correction_bits=0;checked=0;
        for(integer n=0;n<TBES;n=n+1)begin
            checked=correct_word(descriptors[n]);desc[n]=checked[63:0];
            desc_error=desc_error|checked[65];desc_correction=desc_correction|checked[64];
            desc_correction_bits[n]=checked[64];
        end
        scheduler_decoded=correct_word(scheduler_word);sched=scheduler_decoded[SCHED_BITS-1:0];
        loaded_input=decode_buffer(ram_read_word[0+:576]);loaded_scratch=decode_buffer(ram_read_word[576+:576]);
        loaded_target=decode_buffer(ram_read_word[1152+:576]);loaded_control=decode_buffer(ram_read_word[1728+:576]);
        meta=loaded_control.bytes[META_BITS-1:0];
        output_data=decode_buffer(output_data_word);output_meta=correct_word(output_meta_word);
    end
    // No full-cache address search: eight protected descriptors for admission.
    // Cache-engine requests are serialized, but MEMORY_WAIT and READY detach.
    always @* begin
        free_found=0;free_slot=0;conflict=0;candidate_found=0;candidate_slot=0;candidate_job=0;index=0;
        for(integer n=0;n<TBES;n=n+1)begin
            if(n<TBES-RESERVED&&desc[n][60:58]==FREE&&!free_found)begin free_found=1;free_slot=INDEX_BITS'(n);end
            if(desc[n][60:58]!=FREE&&(desc[n][41:0]==req_addr[47:6]||desc[n][57:42]==req_id))conflict=1;
        end
        // A returned cache operation and a held memory response take priority.
        if(sched.worker_busy&&worker_resp_valid)begin candidate_found=1;candidate_slot=sched.worker_slot;candidate_job=JOB_FINISH;end
        else if(mem_resp_valid&&!invalid_memory_reply)begin candidate_found=1;candidate_slot=mem_resp_id;candidate_job=JOB_MEMORY_RECEIVE;end
        else for(integer n=0;n<TBES;n=n+1)begin
            index=(int'(sched.cursor)+n)%TBES;
            if(!candidate_found&&!(sched.worker_busy&&INDEX_BITS'(index)==sched.worker_slot)&&
                !(sched.output_valid&&INDEX_BITS'(index)==output_meta[OUT_SLOT+:INDEX_BITS]))begin
                if((desc[index][60:58]==INITIAL||desc[index][60:58]==INSTALL||
                    (desc[index][60:58]==CREDIT_WAIT&&int'(exit_free_credits)>=int'(desc[index][63:62])))&&
                    !sched.worker_busy)begin
                    candidate_found=1;candidate_slot=INDEX_BITS'(index);candidate_job=JOB_CACHE;end
                else if(desc[index][60:58]==PREPARE)begin candidate_found=1;candidate_slot=INDEX_BITS'(index);candidate_job=JOB_PREPARE;end
                else if(desc[index][60:58]==MEM_SEND)begin candidate_found=1;candidate_slot=INDEX_BITS'(index);candidate_job=JOB_MEMORY_SEND;end
                else if(desc[index][60:58]==READY&&!sched.output_valid)begin candidate_found=1;candidate_slot=INDEX_BITS'(index);candidate_job=JOB_EGRESS;end
            end
        end
    end
    always @* begin
        next_sched=sched;
        for(integer n=0;n<TBES;n=n+1)begin
            desc_next[n]=desc[n];
            if(desc_correction_bits[n])desc_next[n][61]=1;
        end
        ram_read_enable=0;ram_write_enable=0;ram_read_index={4{sched.slot}};ram_write_index={4{sched.slot}};
        ram_write_data={loaded_control.bytes,loaded_target.bytes,loaded_scratch.bytes,loaded_input.bytes};
        worker_request=0;worker_response=0;new_meta=meta;admission_meta='0;
        control_payload=0;merged=loaded_scratch.bytes;new_output_meta=0;new_output_data=0;output_write=0;
        if(resp_valid&&resp_ready)begin
            desc_next[output_meta[OUT_SLOT+:INDEX_BITS]][60:58]=FREE;next_sched.output_valid=0;
        end
        case(sched.state)
          IDLE:begin
              if(candidate_found)begin next_sched.slot=candidate_slot;next_sched.job=candidate_job;next_sched.state=FETCH;end
              else if(req_valid&&req_ready)begin
                  admission_meta.address=req_addr;admission_meta.request_id=req_id;
                  admission_meta.logical_write=req_write;admission_meta.semantic_update=req_write&&req_update;
                  admission_meta.dirty=req_dirty;admission_meta.delta_enable=req_delta_enable;
                  admission_meta.mask=req_byte_mask;control_payload[META_BITS-1:0]=admission_meta;
                  ram_write_enable=15;ram_write_index={4{free_slot}};ram_write_data={control_payload,512'b0,512'b0,req_data};
                  desc_next[free_slot]=0;desc_next[free_slot][41:0]=req_addr[47:6];desc_next[free_slot][57:42]=req_id;
                  desc_next[free_slot][60:58]=INITIAL;
              end
          end
          FETCH:begin ram_read_enable=15;next_sched.state=CONSUME;end
          CONSUME:begin
              // Compare the fetched protected owner with the fast directory.
              // A mismatch is latched as fatal by the sequential checks below.
              if(sched.job==JOB_CACHE)next_sched.state=ISSUE_CACHE;
              else if(sched.job==JOB_MEMORY_SEND)begin
                  // The newest pending dirty exit is authoritative until the
                  // downstream endpoint accepts it. Never read stale memory.
                  if(exit_forward)begin
                      new_meta.corrected=meta.corrected|load_corrected|desc[sched.slot][61]|exit_lookup_corrected;
                      control_payload[META_BITS-1:0]=new_meta;ram_write_enable=15;
                      ram_write_data={control_payload,loaded_target.bytes,exit_data,loaded_input.bytes};
                      desc_next[sched.slot][60:58]=PREPARE;
                      next_sched.cursor=sched.slot+1'b1;next_sched.state=IDLE;
                  end else next_sched.state=SEND_MEMORY;
              end
              else if(sched.job==JOB_MEMORY_RECEIVE)next_sched.state=RECEIVE_MEMORY;
              else if(sched.job==JOB_FINISH)next_sched.state=FINISH_CACHE;
              else if(sched.job==JOB_PREPARE)begin
                  if(meta.logical_write)for(integer b=0;b<64;b=b+1)
                      if(active_mask[b])merged[8*b+:8]=input_bytes[8*b+:8];
                  new_meta.corrected=meta.corrected|load_corrected|desc[sched.slot][61];
                  control_payload[META_BITS-1:0]=new_meta;ram_write_enable=15;
                  ram_write_data={control_payload,merged,loaded_scratch.bytes,loaded_input.bytes};
                  desc_next[sched.slot][60:58]=INSTALL;next_sched.cursor=sched.slot+1'b1;next_sched.state=IDLE;
              end else begin
                  new_output_meta[OUT_SLOT+:INDEX_BITS]=sched.slot;new_output_meta[OUT_ID+:16]=meta.request_id;
                  new_output_meta[OUT_FLAGS+:5]={meta.delta,meta.corrected|load_corrected|desc[sched.slot][61],
                      meta.error,!meta.lookup_hit,meta.lookup_hit};
                  new_output_meta[OUT_MODE+:3]=meta.mode;new_output_meta[OUT_TILE+:TILE_BITS]=meta.tile;
                  new_output_data=meta.logical_write||meta.error?512'b0:loaded_scratch.bytes;
                  output_write=1;next_sched.output_valid=1;next_sched.cursor=sched.slot+1'b1;next_sched.state=IDLE;
              end
          end
          ISSUE_CACHE:begin
              worker_request=1;
              if(worker_ready)begin
                  desc_next[sched.slot][61]=desc[sched.slot][61]|load_corrected;
                  next_sched.worker_busy=1;next_sched.worker_slot=sched.slot;
                  next_sched.cursor=sched.slot+1'b1;next_sched.state=IDLE;
              end
          end
          SEND_MEMORY:if(mem_read_ready)begin desc_next[sched.slot][60:58]=MEM_WAIT;next_sched.cursor=sched.slot+1'b1;next_sched.state=IDLE;end
          RECEIVE_MEMORY:if(mem_resp_valid&&mem_resp_id==sched.slot)begin
              new_meta.corrected=meta.corrected|load_corrected|desc[sched.slot][61];
              control_payload[META_BITS-1:0]=new_meta;ram_write_enable=15;
              ram_write_data={control_payload,loaded_target.bytes,mem_resp_data,loaded_input.bytes};
              desc_next[sched.slot][60:58]=PREPARE;next_sched.cursor=sched.slot+1'b1;next_sched.state=IDLE;
          end
          FINISH_CACHE:if(worker_resp_valid)begin
              worker_response=1;next_sched.worker_busy=0;
              new_meta.corrected=meta.corrected|worker_corrected|load_corrected|desc[sched.slot][61];
              if(!meta.lookup_known)begin new_meta.lookup_known=1;new_meta.lookup_hit=worker_hit;end
              if(worker_retry)begin
                  new_meta.retry_install=actor_install;
                  desc_next[sched.slot][60:58]=CREDIT_WAIT;
                  desc_next[sched.slot][63:62]=worker_retry_need;
              end else if(!actor_install&&!actor_full&&worker_miss&&!worker_error)begin
                  desc_next[sched.slot][60:58]=MEM_SEND;
              end else begin
                  desc_next[sched.slot][63:62]=0;
                  new_meta.error=worker_error;new_meta.delta=worker_delta;new_meta.mode=worker_mode;new_meta.tile=worker_tile;
                  if(!actor_install&&!meta.logical_write)merged=worker_data;
                  desc_next[sched.slot][60:58]=READY;
              end
              control_payload[META_BITS-1:0]=new_meta;ram_write_enable=15;
              ram_write_data={control_payload,loaded_target.bytes,merged,loaded_input.bytes};
              next_sched.cursor=sched.slot+1'b1;next_sched.state=IDLE;
          end
          default:next_sched.state=IDLE;
        endcase
        scheduler_payload=0;scheduler_payload[SCHED_BITS-1:0]=next_sched;
        if(fatal_error||reset)begin ram_read_enable=0;ram_write_enable=0;worker_request=0;worker_response=0;end
    end
    always @(posedge clk)begin
        if(reset)begin
            scheduler_word<=0;output_data_word<=0;output_meta_word<=0;fatal_latched<=0;
            for(integer n=0;n<TBES;n=n+1)descriptors[n]<=0;
        end else if(fatal_error)fatal_latched<=1;
        else if(unexpected_worker_miss||(sched.state==IDLE&&invalid_memory_reply))fatal_latched<=1;
        else begin
            scheduler_word<={data_ecc(scheduler_payload),scheduler_payload};
            for(integer n=0;n<TBES;n=n+1)descriptors[n]<={data_ecc(desc_next[n]),desc_next[n]};
            if(output_write)begin output_data_word<=encode_buffer(new_output_data);
                output_meta_word<={data_ecc(new_output_meta),new_output_meta};end
            else begin output_data_word<=encode_buffer(output_data.bytes);
                output_meta_word<={data_ecc(output_meta[63:0]),output_meta[63:0]};end
        end
    end
endmodule

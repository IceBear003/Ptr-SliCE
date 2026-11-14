`timescale 1ns/1ps
// Complete single-transaction bank prototype: logical data, encoded physical
// domains, real victim reads, miss fill, partial merge and late frozen-base patch.
// Ordinary hits never consult the backing-memory oracle or a per-line shadow.
module pact_cache_data #(
    parameter integer SETS=4,WAYS=16,EXTRA=4,BANK_BITS=0,BANK_ID=0,
    parameter integer SET_BITS=$clog2(SETS),TILE_BITS=$clog2(WAYS),ROW_BITS=SET_BITS+TILE_BITS,
    parameter integer WINDOW_CYCLES=2048,RS=4,RH=8,WH=20,WS=8,
    parameter integer DEFER_MISSES=0,EXTERNAL_APP_EVENTS=0,EXTERNAL_CREDITS=0,LOCAL_POLICY=0
)(
    input wire clk,reset,
    input wire req_valid,output wire req_ready,input wire [47:0] req_addr,
    input wire req_write,req_update,req_dirty,req_delta_enable,
    input wire [511:0] req_data,input wire [63:0] req_byte_mask,
    output wire resp_valid,input wire resp_ready,output wire [511:0] resp_data,
    output wire resp_hit,resp_miss,resp_error,resp_corrected,resp_delta,
    output wire [2:0] resp_mode,output wire [TILE_BITS-1:0] resp_tile,
    output wire resp_retry,output wire [1:0] resp_retry_need,
    output wire reserve_valid,output wire [1:0] reserve_need,input wire reserve_ready,
    output wire mem_read_valid,input wire mem_read_ready,output wire [47:0] mem_read_addr,
    input wire mem_resp_valid,output wire mem_resp_ready,input wire [511:0] mem_resp_data,
    output wire wb_valid,input wire wb_ready,output wire [47:0] wb_addr,
    output wire wb_dirty,output wire [511:0] wb_data,
    output wire fatal_error,tbe_corrected,
    input wire external_update_valid,external_halt,input wire [47:0] external_update_addr,
    input wire train_valid,output wire train_ready,input wire [35:0] train_region,input wire [2:0] train_event
);
    import pact_data_pkg::*;
    localparam O_IDLE=0,O_READ_SEND=1,O_CTRL_WAIT=2,O_ENCODE=3,O_WRITE_SEND=4,
        O_MEM_SEND=5,O_MEM_WAIT=6,O_MERGE=7,O_RESPONSE=8;
    localparam D_IDLE=0,D_ECC_ENCODE=1,D_ISSUE=2,D_WAIT=3,D_READ_POST=4,
        D_NOTIFY=5,D_WB=6,D_FAILED=7,D_PATCH=8;
    typedef struct packed {
        logic [3:0] outer;
        logic [3:0] data_state;
        logic [47:0] address;
        logic logical_write;
        logic logical_update;
        logic dirty;
        logic delta_enable;
        logic lookup_done;
        logic lookup_hit;
        logic ctrl_write;
        logic fill_read;
        logic [63:0] byte_mask;
        logic [3:0] encoded_codec;
        logic [6:0] encoded_length;
        logic [1:0] encode_count;
        logic [2:0] post_count;
        logic [2:0] patch_count;
        logic transaction_corrected;
        logic [1:0] operation;
        logic [ROW_BITS-1:0] row;
        logic [3:0] read_codec;
        logic read_pair;
        logic read_delta;
        logic source_victim;
        logic data_error;
        logic data_corrected;
        logic ctrl_done;
        logic ctrl_error;
        logic ctrl_corrected;
        logic delta_valid;
        logic delta_fit;
        logic victim_error;
        logic resp_hit;
        logic resp_miss;
        logic resp_error;
        logic resp_corrected;
        logic resp_delta;
        logic resp_retry;
        logic [1:0] resp_retry_need;
        logic [2:0] resp_mode;
        logic [TILE_BITS-1:0] resp_tile;
    } control_t;
    localparam CONTROL_BITS=$bits(control_t);
    // The only authoritative TBE storage: four protected 64 B planes.
    // Plane 3 includes address, mask, format, both FSMs and completion state.
    reg [575:0] tbe_words[0:3];
    reg [287:0] write_stage_word;
    // Named records avoid Icarus's unpacked-array-of-packed-struct elaboration
    // bug. This does not change the four encoded authoritative storage planes.
    buffer_t incoming_decoded,scratch_decoded,encoded_decoded,control_decoded;
    domain_t write_stage_decoded;
    control_t current_c,next_c,initial_c;
    reg [511:0] incoming_next,scratch_next,encoded_next;
    reg [287:0] write_stage_next;
    reg [511:0] next_control_payload;
    reg fatal_latched;
    wire fatal_now=incoming_decoded.error|scratch_decoded.error|encoded_decoded.error|
        control_decoded.error|write_stage_decoded.error;
    wire correction_now=(incoming_decoded.corrected!=0)||(scratch_decoded.corrected!=0)||
        (encoded_decoded.corrected!=0)||(control_decoded.corrected!=0)||(write_stage_decoded.corrected!=0);
    assign fatal_error=fatal_latched|fatal_now;
    // External halt gates work immediately; it is latched on the next edge.
    // Do not feed it combinationally into local fatal_error (parent feedback).
    wire halted=fatal_error||((EXTERNAL_APP_EVENTS!=0)&&external_halt);
    assign tbe_corrected=correction_now&&!halted;
    wire [3:0] outer=current_c.outer;
    wire [3:0] data_state=current_c.data_state;
    wire [47:0] address=current_c.address;
    wire logical_write=current_c.logical_write;
    wire dirty=current_c.dirty;
    wire delta_enable=current_c.delta_enable;
    wire lookup_done=current_c.lookup_done;
    wire lookup_hit=current_c.lookup_hit;
    wire ctrl_write=current_c.ctrl_write;
    wire fill_read=current_c.fill_read;
    wire [63:0] byte_mask=current_c.byte_mask;
    wire [1:0] encode_count=current_c.encode_count;
    wire [2:0] post_count=current_c.post_count;
    wire [2:0] patch_count=current_c.patch_count;
    wire transaction_corrected=current_c.transaction_corrected;
    wire [1:0] operation=current_c.operation;
    wire [ROW_BITS-1:0] row=current_c.row;
    wire [3:0] read_codec=current_c.read_codec;
    wire read_pair=current_c.read_pair;
    wire read_delta=current_c.read_delta;
    wire source_victim=current_c.source_victim;
    wire data_error=current_c.data_error;
    wire data_corrected=current_c.data_corrected;
    wire ctrl_done=current_c.ctrl_done;
    wire ctrl_error=current_c.ctrl_error;
    wire ctrl_corrected=current_c.ctrl_corrected;
    wire delta_valid=current_c.delta_valid;
    wire delta_fit=current_c.delta_fit;
    wire victim_error=current_c.victim_error;
    assign resp_hit=current_c.resp_hit;
    assign resp_miss=current_c.resp_miss;
    assign resp_error=fatal_error|current_c.resp_error;
    assign resp_corrected=current_c.resp_corrected;
    assign resp_delta=current_c.resp_delta;
    assign resp_retry=current_c.resp_retry;
    assign resp_retry_need=current_c.resp_retry_need;
    assign resp_mode=current_c.resp_mode;
    assign resp_tile=current_c.resp_tile;
    wire [511:0] incoming=incoming_decoded.bytes,scratch=scratch_decoded.bytes;
    encoded_t encoded,candidate_encoded;
    wire [255:0] write_data=write_stage_decoded.bytes;
    wire core_ready,core_resp_valid,core_resp_hit,core_resp_miss,core_resp_error,core_resp_corrected;
    wire core_resp_delta,core_resp_soft;wire [2:0] core_resp_mode;
    wire core_resp_retry;wire [1:0] core_resp_retry_need;
    wire core_reserve_valid;wire [1:0] core_reserve_need;
    wire [3:0] core_resp_codec;wire [TILE_BITS-1:0] core_resp_tile;
    wire core_cmd_valid,core_cmd_ready;wire [1:0] core_cmd_op;
    wire [3:0] core_cmd_codec;wire core_cmd_pair,core_cmd_delta;
    wire [TILE_BITS-1:0] core_cmd_tile;
    wire core_victim_valid,core_victim_dirty,core_victim_soft,core_victim_pair,core_victim_delta;
    wire [47:0] core_victim_addr;wire [3:0] core_victim_codec;
    wire [TILE_BITS-1:0] core_victim_tile;wire delta_ready;
    wire array_ready,array_done,array_error;wire [3:0] array_corrected;
    wire [511:0] array_read_data;
    wire core_response_ready=outer==O_CTRL_WAIT&&!halted;
    wire aligned_legal=req_addr[5:0]==0&&
        (((req_addr>>6)&((48'd1<<BANK_BITS)-1))==48'(BANK_ID))&&(!req_write||req_byte_mask!=0);
    decoded_t reconstructed,base_decoded,fill_decoded;
    patch_t patch_result;
    reg [511:0] payload;
    integer i;
    assign req_ready=outer==O_IDLE&&!reset&&!halted;
    assign resp_valid=outer==O_RESPONSE&&!reset&&!halted;
    assign resp_data=resp_error?512'b0:scratch;
    assign mem_read_valid=outer==O_MEM_SEND&&!reset&&!halted;
    assign mem_read_addr=address;
    assign mem_resp_ready=outer==O_MEM_WAIT&&!reset&&!halted;
    assign wb_valid=data_state==D_WB&&!reset&&!halted;
    assign wb_addr=core_victim_addr;
    assign wb_dirty=core_victim_dirty;
    // Clean eviction is a no-data responsibility transfer, not a free array read.
    assign wb_data=wb_dirty?scratch:512'b0;
    assign core_cmd_ready=data_state==D_IDLE&&!core_victim_valid&&!delta_ready&&!reset&&!halted;
    assign reserve_valid=core_reserve_valid&&!halted;
    assign reserve_need=core_reserve_need;

    pact_bank #(.SETS(SETS),.WAYS(WAYS),.EXTRA(EXTRA),.BANK_BITS(BANK_BITS),.BANK_ID(BANK_ID),.LOCAL_POLICY(LOCAL_POLICY),
        .WINDOW_CYCLES(WINDOW_CYCLES),.DATA_ERRORS(1),.EXTERNAL_UPDATES(1),.EXTERNAL_CREDITS(EXTERNAL_CREDITS)) control(
        .clk(clk),.reset(reset),.req_valid(!halted&&(outer==O_READ_SEND||outer==O_WRITE_SEND)),.req_ready(core_ready),
        .req_addr(address),.req_write(outer==O_WRITE_SEND),.req_update(current_c.logical_update),
        .req_dirty(outer==O_WRITE_SEND&&logical_write&&dirty),.req_delta_enable(delta_enable),
        .req_compressed(encoded.length<=32),.req_codec(encoded.codec),
        .delta_result_valid(delta_valid),.delta_result_fit(delta_fit),.delta_result_ready(delta_ready),
        .resp_valid(core_resp_valid),.resp_ready(core_response_ready),.resp_hit(core_resp_hit),
        .resp_miss(core_resp_miss),.resp_error(core_resp_error),.resp_corrected(core_resp_corrected),
        .resp_delta(core_resp_delta),.resp_mode(core_resp_mode),.resp_tile(core_resp_tile),
        .resp_codec(core_resp_codec),.resp_soft(core_resp_soft),
        .resp_retry(core_resp_retry),.resp_retry_need(core_resp_retry_need),
        .reserve_valid(core_reserve_valid),.reserve_need(core_reserve_need),.reserve_ready(reserve_ready&&!halted),
        .cmd_valid(core_cmd_valid),.cmd_ready(core_cmd_ready),.cmd_op(core_cmd_op),.cmd_tile(core_cmd_tile),
        .cmd_codec(core_cmd_codec),.cmd_pair(core_cmd_pair),.cmd_delta(core_cmd_delta),
        .cmd_done(ctrl_done&&!halted),.cmd_error(ctrl_error),.cmd_corrected(ctrl_corrected),
        .victim_valid(core_victim_valid),.victim_ready(wb_valid&&wb_ready),.victim_error(victim_error),
        .victim_addr(core_victim_addr),.victim_dirty(core_victim_dirty),.victim_tile(core_victim_tile),
        .victim_codec(core_victim_codec),.victim_soft(core_victim_soft),.victim_pair(core_victim_pair),
        .victim_delta(core_victim_delta),.train_valid(train_valid),.train_ready(train_ready),
        .train_region(train_region),.train_event(train_event),
        .predictor_ecc_error(),.predictor_training_dropped(),.feedback_drop_count(),.sample_drop_count(),
        .sampler_ecc_corrected_count(),.sampler_ecc_error_count(),
        .app_update_valid((EXTERNAL_APP_EVENTS!=0)?external_update_valid:
            req_valid&&req_ready&&aligned_legal&&req_write&&req_update),
        .app_update_addr((EXTERNAL_APP_EVENTS!=0)?external_update_addr:req_addr));
    pact_array #(.ROWS(SETS*WAYS),.ROW_BITS(ROW_BITS),.RS(RS),.RH(RH),.WH(WH),.WS(WS)) physical(
        .clk(clk),.reset(reset),.cmd_valid(data_state==D_ISSUE&&!halted),.cmd_ready(array_ready),
        .cmd_op(operation),.cmd_row(row),.cmd_pair(read_pair),.cmd_data(write_data),
        .done(array_done),.error(array_error),.corrected(array_corrected),.read_data(array_read_data),
        .finalize_valid(core_resp_valid&&core_response_ready&&ctrl_write&&!core_resp_error&&!core_resp_retry&&!halted),
        .finalize_row({address[6+BANK_BITS+:SET_BITS],core_resp_tile}),.finalize_mode(core_resp_mode));

    initial begin
        if(CONTROL_BITS>512)$fatal(1,"TBE control exceeds its explicit 64 B plane");
    end
    always @* begin
        incoming_decoded=decode_buffer(tbe_words[0]);
        scratch_decoded=decode_buffer(tbe_words[1]);
        encoded_decoded=decode_buffer(tbe_words[2]);
        control_decoded=decode_buffer(tbe_words[3]);
        write_stage_decoded=decode_domain(write_stage_word);
        current_c=control_decoded.bytes[CONTROL_BITS-1:0];
        encoded.codec=current_c.encoded_codec;encoded.length=current_c.encoded_length;
        encoded.bytes=encoded_decoded.bytes;
        initial_c='0;initial_c.encoded_codec=15;initial_c.encoded_length=64;
    end
    always @* begin
        payload=array_read_data;reconstructed='0;base_decoded='0;
        if(operation==0)payload={256'b0,array_read_data[255:0]};
        if(read_pair&&!read_delta)reconstructed=decode_line(15,payload);
        else begin
            base_decoded=decode_line(read_codec,{256'b0,payload[255:0]});
            if(read_delta)begin reconstructed=apply_patch(base_decoded.image,payload[511:256]);
                reconstructed.error=reconstructed.error|base_decoded.error;end
            else reconstructed=base_decoded;
        end
        patch_result=make_patch(scratch,incoming);
        fill_decoded=decode_line(encoded.codec,encoded.bytes);
    end
    always @* begin
        next_c=current_c;incoming_next=incoming;scratch_next=scratch;encoded_next=encoded.bytes;
        write_stage_next=encode_domain(write_data);candidate_encoded='0;
        if(correction_now)next_c.transaction_corrected=1;
            next_c.ctrl_done=0;
            if(delta_valid&&delta_ready)next_c.delta_valid=0;
            case(outer)
              O_IDLE:if(req_valid)begin
                  next_c.address=req_addr;next_c.logical_write=req_write;next_c.logical_update=req_write&&req_update;
                  next_c.dirty=req_dirty;next_c.delta_enable=req_delta_enable;
                  next_c.byte_mask=req_byte_mask;incoming_next=req_data;scratch_next=0;
                  next_c.lookup_done=0;next_c.lookup_hit=0;next_c.ctrl_write=0;next_c.fill_read=0;next_c.transaction_corrected=0;next_c.victim_error=0;
                  next_c.resp_error=0;next_c.resp_corrected=0;next_c.resp_retry=0;next_c.resp_retry_need=0;
                  if(!aligned_legal)begin next_c.resp_error=1;next_c.resp_hit=0;next_c.resp_miss=1;next_c.resp_mode=0;next_c.resp_delta=0;
                      next_c.resp_tile=0;next_c.outer=O_RESPONSE;end
                  else if(req_write&&req_byte_mask==64'hffffffffffffffff)begin next_c.encode_count=2;next_c.outer=O_ENCODE;end
                  else next_c.outer=O_READ_SEND;
              end
              O_READ_SEND:if(core_ready)begin next_c.ctrl_write=0;next_c.outer=O_CTRL_WAIT;end
              O_WRITE_SEND:if(core_ready)begin next_c.ctrl_write=1;next_c.outer=O_CTRL_WAIT;end
              O_CTRL_WAIT:if(core_resp_valid)begin
                  if(!ctrl_write)begin next_c.lookup_done=1;next_c.lookup_hit=core_resp_hit;end
                  next_c.resp_hit=lookup_done?lookup_hit:core_resp_hit;next_c.resp_miss=lookup_done?!lookup_hit:core_resp_miss;
                  next_c.resp_error=core_resp_error;next_c.resp_corrected=transaction_corrected|core_resp_corrected|correction_now;
                  next_c.resp_mode=core_resp_mode;next_c.resp_delta=core_resp_delta;next_c.resp_tile=core_resp_tile;
                  next_c.resp_retry=core_resp_retry;next_c.resp_retry_need=core_resp_retry_need;
                  if(core_resp_retry)begin scratch_next=0;next_c.outer=O_RESPONSE;end
                  else if(core_resp_error)begin scratch_next=0;next_c.outer=O_RESPONSE;next_c.data_state=D_IDLE;next_c.victim_error=0;end
                  else if(ctrl_write)begin
                      if(fill_read)scratch_next=fill_decoded.image;
                      else scratch_next=0;
                      next_c.outer=O_RESPONSE;
                  end else if(core_resp_miss)begin
                      // Cache-operation mode: the outer multi-TBE controller
                      // owns miss fetch/fill. Nothing has been installed here.
                      if(DEFER_MISSES!=0)begin scratch_next=0;next_c.outer=O_RESPONSE;end
                      else next_c.outer=O_MEM_SEND;
                  end
                  else if(logical_write)next_c.outer=O_MERGE;
                  else next_c.outer=O_RESPONSE;
              end
              O_MEM_SEND:if(mem_read_ready)next_c.outer=O_MEM_WAIT;
              O_MEM_WAIT:if(mem_resp_valid)begin
                  if(logical_write)begin scratch_next=mem_resp_data;next_c.outer=O_MERGE;end
                  else begin incoming_next=mem_resp_data;next_c.fill_read=1;next_c.encode_count=2;next_c.outer=O_ENCODE;end
              end
              O_MERGE:begin
                  for(i=0;i<64;i=i+1)if(!byte_mask[i])incoming_next[8*i+:8]=scratch[8*i+:8];
                  next_c.encode_count=2;next_c.outer=O_ENCODE;
              end
              O_ENCODE:begin next_c.encode_count=encode_count-1;
                  if(encode_count==1)begin candidate_encoded=encode_line(incoming);next_c.encoded_codec=candidate_encoded.codec;
                      next_c.encoded_length=candidate_encoded.length;encoded_next=candidate_encoded.bytes;next_c.outer=O_WRITE_SEND;end
              end
              O_RESPONSE:if(resp_ready)next_c.outer=O_IDLE;
              default:next_c.outer=O_IDLE;
            endcase
            case(data_state)
              D_IDLE:begin
                  if(core_victim_valid)begin
                      next_c.source_victim=1;next_c.operation=core_victim_soft?0:1;
                      next_c.row={core_victim_addr[6+BANK_BITS+:SET_BITS],core_victim_tile};
                      next_c.read_codec=core_victim_codec;next_c.read_pair=core_victim_pair;next_c.read_delta=core_victim_delta;
                      if(core_victim_dirty)next_c.data_state=D_ISSUE;else begin scratch_next=0;next_c.data_state=D_WB;end
                  end else if(delta_ready&&!delta_valid)begin next_c.patch_count=4;next_c.data_state=D_PATCH;end
                  else if(core_cmd_valid&&core_cmd_ready)begin
                      next_c.source_victim=0;next_c.operation=core_cmd_op;next_c.row={address[6+BANK_BITS+:SET_BITS],core_cmd_tile};
                      next_c.read_codec=core_cmd_codec;next_c.read_pair=core_cmd_pair;next_c.read_delta=core_cmd_delta;
                      if(core_cmd_op>=2)begin
                          if(core_cmd_pair&&!core_cmd_delta)write_stage_next=encode_domain(core_cmd_op==2?incoming[255:0]:incoming[511:256]);
                          else write_stage_next=encode_domain(encoded.bytes[255:0]);
                          next_c.data_state=D_ECC_ENCODE;
                      end else next_c.data_state=D_ISSUE;
                  end
              end
              D_ECC_ENCODE:next_c.data_state=D_ISSUE;
              D_ISSUE:if(array_ready)next_c.data_state=D_WAIT;
              D_WAIT:if(array_done)begin
                  next_c.data_error=array_error;next_c.data_corrected=array_corrected!=0;
                  if(array_corrected!=0)next_c.transaction_corrected=1;
                  if(operation>=2)next_c.data_state=D_NOTIFY;
                  else begin next_c.post_count=read_pair?(read_delta?4:1):2;next_c.data_state=D_READ_POST;end
              end
              D_READ_POST:begin next_c.post_count=post_count-1;
                  if(post_count==1)begin
                      scratch_next=data_error||reconstructed.error?512'b0:reconstructed.image;
                      next_c.data_error=data_error|reconstructed.error;
                      if(source_victim)begin
                          if(data_error||reconstructed.error)begin next_c.victim_error=1;next_c.data_state=D_FAILED;end
                          else next_c.data_state=D_WB;
                      end else next_c.data_state=D_NOTIFY;
                  end
              end
              D_NOTIFY:begin next_c.ctrl_done=1;next_c.ctrl_error=data_error;next_c.ctrl_corrected=data_corrected;next_c.data_state=D_IDLE;end
              D_WB:if(wb_ready)next_c.data_state=D_IDLE;
              D_FAILED:if(core_resp_valid)begin next_c.data_state=D_IDLE;next_c.victim_error=0;end
              D_PATCH:begin next_c.patch_count=patch_count-1;
                  if(patch_count==1)begin encoded_next={encoded.bytes[511:256],patch_result.bytes};next_c.delta_fit=patch_result.fit;
                      next_c.delta_valid=1;next_c.data_state=D_IDLE;end
              end
              default:next_c.data_state=D_IDLE;
            endcase
        next_control_payload=0;next_control_payload[CONTROL_BITS-1:0]=next_c;
    end
    always @(posedge clk)begin
        if(reset)begin
            tbe_words[0]<=0;tbe_words[1]<=0;tbe_words[2]<=0;
            tbe_words[3]<=encode_buffer({{(512-CONTROL_BITS){1'b0}},initial_c});
            write_stage_word<=0;fatal_latched<=0;
        end else if(halted)begin
            // Do not scrub a double error, drop responsibility or reuse the TBE.
            // Already issued physical commands may finish, but no new command
            // or metadata commit is authorized until explicit system recovery.
            fatal_latched<=1;
        end else begin
            tbe_words[0]<=encode_buffer(incoming_next);tbe_words[1]<=encode_buffer(scratch_next);
            tbe_words[2]<=encode_buffer(encoded_next);tbe_words[3]<=encode_buffer(next_control_payload);
            write_stage_word<=write_stage_next;
        end
    end
endmodule

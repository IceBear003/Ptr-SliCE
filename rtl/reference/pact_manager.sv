`timescale 1ns/1ps
// One-bank control engine. Directory: WAYS primary words and exactly EXTRA
// shared-S words per set, all 64+8-bit SECDED. The datapath owns encoded data.
// victim_ready transfers coherence/writeback responsibility, not just space.
module pact_manager #(
    parameter integer SETS=4, WAYS=16, EXTRA=4, BANK_BITS=0, BANK_ID=0,
    parameter integer SET_BITS=$clog2(SETS), TILE_BITS=$clog2(WAYS),
    parameter integer TAG_BITS=48-6-BANK_BITS-SET_BITS,
    parameter integer SIDE_ROWS=(EXTRA>0?SETS*EXTRA:1),
    parameter integer LIVE_PREDICTION=0,PROBE_WINDOW=2048,DATA_ERRORS=0,EXTERNAL_CREDITS=0,
    parameter integer LOCAL_POLICY=0
)(
    input wire clk, reset,
    input wire req_valid, output wire req_ready,
    input wire [47:0] req_addr,
    input wire req_write, req_update,req_compressed, req_hot, req_stable,req_dirty,
    input wire req_delta_enable,
    input wire delta_result_valid,delta_result_fit,output wire delta_result_ready,
    input wire [3:0] req_codec,
    output reg resp_valid, input wire resp_ready,
    output reg resp_hit, resp_miss, resp_delta,
    output reg [2:0] resp_mode,
    output reg [TILE_BITS-1:0] resp_tile,
    output reg resp_error, resp_corrected,
    output reg [3:0] resp_codec,output reg resp_soft,
    output reg resp_retry,output reg [1:0] resp_retry_need,
    output wire reserve_valid,output wire [1:0] reserve_need,input wire reserve_ready,
    output reg cmd_valid, input wire cmd_ready,
    output reg [1:0] cmd_op,
    output reg [3:0] cmd_codec,output reg cmd_pair,cmd_delta,
    output reg [TILE_BITS-1:0] cmd_tile,
    input wire cmd_done,
    input wire cmd_error,cmd_corrected,
    output reg victim_valid, input wire victim_ready,
    input wire victim_error,
    output reg [47:0] victim_addr, output reg victim_dirty,
    output reg [TILE_BITS-1:0] victim_tile,
    output reg [3:0] victim_codec,output reg victim_soft,victim_pair,victim_delta,
    output wire busy,
    output wire candidate_valid,input wire candidate_ready,
    output wire [47:0] candidate_addr,
    input wire candidate_result_valid,output wire candidate_result_ready,
    input wire candidate_known,input wire [2:0] candidate_write_risk,candidate_hazard_risk,
    input wire [1:0] candidate_support,
    output wire commit_valid,commit_new_owner,commit_share,commit_delta_attempt,commit_delta_fit,
    output wire [47:0] commit_addr,commit_shared_addr,
    output wire end_shared_valid,output wire [47:0] end_shared_addr
);
    localparam E=3'd0,P=3'd1,H=3'd2,S=3'd3,HS=3'd4;
    localparam IDLE=0,LOOKUP=1,SELECT=2,DRAIN_MAIN=3,DRAIN_SIDE=4,
      ISSUE=5,WAIT_DONE=6,COMMIT=7,RESPONSE=8,DELTA_RESULT=9,CAND_QUERY=10,CAND_RESULT=11,CREDIT_CHECK=12;
    // Main data: tag, dirty, mode, delta, stable, zero padding.
    localparam M_DIRTY=TAG_BITS,M_MODE=TAG_BITS+1,M_DELTA=TAG_BITS+4,M_STABLE=TAG_BITS+5;
    localparam M_CODEC=TAG_BITS+6;
    localparam M_WRITES=M_CODEC+4;
    localparam M_PROBATION=M_WRITES+2;
    // Side data: tag, dirty, valid, tile pointer, zero padding.
    localparam S_DIRTY=TAG_BITS,S_VALID=TAG_BITS+1,S_TILE=TAG_BITS+2;
    localparam S_CODEC=TAG_BITS+2+TILE_BITS;
    localparam S_WRITES=S_CODEC+4;
    reg [71:0] main_words[0:SETS*WAYS-1];
    reg [71:0] side_words[0:SIDE_ROWS-1];
    // One protected control word per set: replacement cursor + modulo-four
    // cold-allocation phase. No naked authoritative phase/cursor shadow.
    reg [71:0] set_words[0:SETS-1];
    reg [65:0] set_checked;
    reg [TILE_BITS-1:0] set_cursor;
    reg [1:0] set_phase;
    reg [3:0] state;
    reg [47:0] address;
    reg [TAG_BITS-1:0] tag;
    reg wr,update,compressed,hot,pred_stable,delta_enable,await_delta,dirty,new_dirty;
    reg [1:0] new_writes;
    reg effective_hot;
    reg new_probation,choose_hard,allow_probation;
    integer probation_count;
    reg [3:0] codec,new_codec;
    integer set_id,tile_id,flat_id,side_id;
    reg hit,side_hit,share,new_delta,drain_m,drain_s,delta_attempt,chosen_probe;
    reg advance_cursor;
    reg [15:0] probe_cooldown;
    reg [2:0] candidate_count;
    reg [2:0] new_mode;
    reg [63:0] selected_main,selected_side;
    reg [1:0] command_ops[0:3];
    integer sequence_len,sequence_index;
    integer i,j,candidate,free_side,selected_side_id,live_candidate;
    reg [65:0] decoded;
    reg [63:0] temporary,write_word;
    reg bad,corrected;
    assign req_ready=state==IDLE&&!reset;
    assign busy=state!=IDLE;
    assign delta_result_ready=state==DELTA_RESULT;
    assign candidate_valid=state==CAND_QUERY&&!reset;
    assign candidate_result_ready=state==CAND_RESULT&&!reset;
    assign candidate_addr=full_address(selected_main[TAG_BITS-1:0],set_id);
    assign commit_valid=state==COMMIT&&wr&&!reset;
    assign commit_new_owner=!hit;
    assign commit_share=share;
    assign commit_delta_attempt=delta_attempt;
    assign commit_delta_fit=new_delta;
    assign commit_addr=address;
    assign commit_shared_addr=full_address(selected_main[TAG_BITS-1:0],set_id);
    assign end_shared_valid=state==DRAIN_SIDE&&victim_valid&&victim_ready&&selected_main[M_MODE+:3]==HS;
    assign end_shared_addr=full_address(selected_main[TAG_BITS-1:0],set_id);
    assign reserve_valid=EXTERNAL_CREDITS!=0&&state==CREDIT_CHECK&&!reset;
    // Clean victims also consume responsibility FIFO entries in this design.
    assign reserve_need={1'b0,drain_m}+{1'b0,drain_s};

    function automatic [7:0] encode_ecc(input [63:0] value);
        reg [6:0] parity_bits;integer pos,bitn;
        begin
            parity_bits=0;bitn=0;
            for(pos=1;pos<=71;pos=pos+1)if((pos&(pos-1))!=0)begin
                if(value[bitn])parity_bits=parity_bits^7'(pos);
                bitn=bitn+1;
            end
            encode_ecc={^value^ ^parity_bits,parity_bits};
        end
    endfunction
    function automatic [65:0] decode_ecc(input [71:0] raw);
        reg [63:0] value;reg [7:0] expected;
        reg [6:0] syndrome;reg overall,error;integer pos,bitn;
        begin
            value=raw[63:0];expected=encode_ecc(value);
            syndrome=expected[6:0]^raw[70:64];overall=^raw;
            error=(syndrome!=0&&!overall)||(syndrome>71);
            if(!error&&overall&&syndrome!=0&&((syndrome&(syndrome-1))!=0))begin
                bitn=0;
                for(pos=1;pos<=71;pos=pos+1)if((pos&(pos-1))!=0)begin
                    if(pos==int'(syndrome))value[bitn]=~value[bitn];
                    bitn=bitn+1;
                end
            end
            decode_ecc={error,overall&&!error,value};
        end
    endfunction
    function automatic [47:0] full_address(input [TAG_BITS-1:0] value,input integer set_value);
        begin full_address=(48'(value)<<(6+BANK_BITS+SET_BITS))|
            (48'(set_value)<<(6+BANK_BITS))|(48'(BANK_ID)<<6);end
    endfunction
    initial begin
        if(SETS<2||(SETS&(SETS-1))!=0||WAYS<2||(WAYS&(WAYS-1))!=0||
           WAYS>16||EXTRA<0||EXTRA>WAYS||M_PROBATION+1>64||S_WRITES+2>64||
           BANK_ID<0||48'(BANK_ID)>=(48'd1<<BANK_BITS)||PROBE_WINDOW<32||PROBE_WINDOW>=32768)
            $fatal(1,"invalid directory geometry");
    end
    always @* begin
        // Only one active set read/ECC view; do not synthesize SETS parallel
        // ECC readers or a whole-bank scan disguised as a 1R/1W table.
        set_checked=state==IDLE?66'b0:decode_ecc(set_words[set_id]);
        set_cursor=set_checked[0+:TILE_BITS];
        set_phase=set_checked[TILE_BITS+:2];
    end
    always @(posedge clk)begin
        if(reset)probe_cooldown<=0;
        else if(commit_valid&&share&&chosen_probe)probe_cooldown<=16'(PROBE_WINDOW);
        else if(probe_cooldown!=0)probe_cooldown<=probe_cooldown-1'b1;
    end
    always @(posedge clk)begin
        if(reset)begin
            state<=IDLE;resp_valid<=0;cmd_valid<=0;victim_valid<=0;
            resp_hit<=0;resp_miss<=0;resp_delta<=0;resp_mode<=E;resp_tile<=0;
            resp_error<=0;resp_corrected<=0;
            resp_codec<=15;resp_soft<=0;resp_retry<=0;resp_retry_need<=0;advance_cursor<=0;
            cmd_op<=0;cmd_tile<=0;victim_addr<=0;victim_dirty<=0;
            cmd_codec<=15;cmd_pair<=0;cmd_delta<=0;await_delta<=0;
            delta_attempt<=0;chosen_probe<=0;candidate_count<=0;update<=0;new_writes<=0;new_probation<=0;
            victim_tile<=0;victim_codec<=15;victim_soft<=0;victim_pair<=0;victim_delta<=0;
            for(i=0;i<SETS*WAYS;i=i+1)main_words[i]<=0;
            for(i=0;i<SIDE_ROWS;i=i+1)side_words[i]<=0;
            for(i=0;i<SETS;i=i+1)set_words[i]<=0;
        end else begin
          if(state!=IDLE&&set_checked[64]&&!set_checked[65])
              set_words[set_id]<={encode_ecc(set_checked[63:0]),set_checked[63:0]};
          case(state)
          IDLE:if(req_valid)begin
            address<={req_addr[47:6],6'b0};
            tag<=req_addr[47:6+BANK_BITS+SET_BITS];
            set_id<=int'(req_addr[6+BANK_BITS+:SET_BITS]);
            wr<=req_write;update<=req_update;compressed<=req_compressed;hot<=req_hot;
            dirty<=req_dirty;
            pred_stable<=req_stable;delta_enable<=req_delta_enable;
            codec<=req_codec;
            chosen_probe<=0;delta_attempt<=0;advance_cursor<=0;resp_retry<=0;resp_retry_need<=0;
            resp_error<=0;resp_corrected<=0;
            if((BANK_BITS>0&&((req_addr>>6)&((48'd1<<BANK_BITS)-1))!=48'(BANK_ID))||
               (req_write&&((req_compressed&&req_codec>4)||(!req_compressed&&req_codec!=15))))begin
                resp_error<=1;resp_valid<=1;resp_hit<=0;resp_miss<=1;
                resp_mode<=E;resp_delta<=0;resp_codec<=15;resp_soft<=0;state<=RESPONSE;
            end else state<=LOOKUP;
          end
          LOOKUP:begin
            candidate=-1;selected_side_id=-1;free_side=-1;live_candidate=-1;
            bad=set_checked[65];corrected=set_checked[64];hit<=0;side_hit<=0;share<=0;
            for(j=0;j<WAYS;j=j+1)begin
                decoded=decode_ecc(main_words[set_id*WAYS+j]);
                bad=bad|decoded[65];corrected=corrected|decoded[64];
                temporary=decoded[63:0];
                if(temporary[M_MODE+:3]!=E&&temporary[TAG_BITS-1:0]==tag)begin
                    candidate=j;hit<=1;selected_main<=temporary;
                end
            end
            for(j=EXTRA-1;j>=0;j=j-1)begin
                decoded=decode_ecc(side_words[set_id*EXTRA+j]);
                bad=bad|decoded[65];corrected=corrected|decoded[64];
                temporary=decoded[63:0];
                if(!temporary[S_VALID])free_side=j;
                else if(temporary[TAG_BITS-1:0]==tag)begin
                    candidate=int'(temporary[S_TILE+:TILE_BITS]);hit<=1;side_hit<=1;
                    selected_side_id=j;
                end
            end
            if(candidate<0&&wr&&compressed&&hot&&free_side>=0)begin
                for(j=WAYS-1;j>=0;j=j-1)begin
                    decoded=decode_ecc(main_words[set_id*WAYS+j]);
                    temporary=decoded[63:0];
                    if(temporary[M_MODE+:3]==H&&(LOCAL_POLICY!=0?
                        temporary[M_WRITES+:2]<=1:(LIVE_PREDICTION!=0||temporary[M_STABLE])))begin
                        candidate=j;selected_side_id=free_side;
                        if(LIVE_PREDICTION!=0&&LOCAL_POLICY==0)live_candidate=j;else share<=1;
                    end
                end
            end
            if(candidate<0&&wr)for(j=WAYS-1;j>=0;j=j-1)begin
                decoded=decode_ecc(main_words[set_id*WAYS+j]);
                if(decoded[M_MODE+:3]==E)candidate=j;
            end
            if(candidate<0)begin
                if(wr)begin candidate=int'(set_cursor);
                    advance_cursor<=1;
                    if(!bad&&EXTERNAL_CREDITS==0)begin
                        write_word=set_checked[63:0];write_word[0+:TILE_BITS]=set_cursor+1'b1;
                        set_words[set_id]<={encode_ecc(write_word),write_word};
                    end
                end
                else candidate=0;
            end
            decoded=decode_ecc(main_words[set_id*WAYS+candidate]);
            selected_main<=decoded[63:0];
            // Find a selected tile's existing sibling, independently of address hit.
            for(j=0;j<EXTRA;j=j+1)begin
                decoded=decode_ecc(side_words[set_id*EXTRA+j]);temporary=decoded[63:0];
                if(temporary[S_VALID]&&temporary[S_TILE+:TILE_BITS]==TILE_BITS'(candidate))
                    selected_side_id=j;
            end
            side_id<=selected_side_id;
            if(selected_side_id>=0)begin
                decoded=decode_ecc(side_words[set_id*EXTRA+selected_side_id]);
                selected_side<=decoded[63:0];
            end else selected_side<=0;
            tile_id<=candidate;flat_id<=set_id*WAYS+candidate;
            resp_corrected<=corrected;
            if(bad)begin resp_error<=1;resp_valid<=1;resp_hit<=0;resp_miss<=1;
                resp_mode<=E;resp_delta<=0;resp_codec<=15;resp_soft<=0;state<=RESPONSE;end
            else if(live_candidate>=0)begin candidate_count<=1;state<=CAND_QUERY;end
            else state<=SELECT;
          end
          CAND_QUERY:if(candidate_ready)state<=CAND_RESULT;
          CAND_RESULT:if(candidate_result_valid)begin
            if(candidate_known&&candidate_write_risk<=1&&candidate_support>=2&&
               (candidate_hazard_risk<=1||probe_cooldown==0))begin
                share<=1;chosen_probe<=candidate_hazard_risk>1;state<=SELECT;
            end else begin
                candidate=-1;bad=set_checked[65];
                for(j=WAYS-1;j>=0;j=j-1)begin
                    decoded=decode_ecc(main_words[set_id*WAYS+j]);bad=bad|decoded[65];
                    if(j>tile_id&&decoded[M_MODE+:3]==H)candidate=j;
                end
                if(candidate>=0&&candidate_count<4)begin
                    decoded=decode_ecc(main_words[set_id*WAYS+candidate]);selected_main<=decoded[63:0];
                    tile_id<=candidate;flat_id<=set_id*WAYS+candidate;
                    candidate_count<=candidate_count+1'b1;state<=CAND_QUERY;
                end else begin
                    candidate=-1;
                    for(j=WAYS-1;j>=0;j=j-1)begin
                        decoded=decode_ecc(main_words[set_id*WAYS+j]);
                        if(decoded[M_MODE+:3]==E)candidate=j;
                    end
                    if(candidate<0)begin candidate=int'(set_cursor);
                        advance_cursor<=1;
                        if(!bad&&EXTERNAL_CREDITS==0)begin
                            write_word=set_checked[63:0];write_word[0+:TILE_BITS]=set_cursor+1'b1;
                            set_words[set_id]<={encode_ecc(write_word),write_word};
                        end
                    end
                    decoded=decode_ecc(main_words[set_id*WAYS+candidate]);selected_main<=decoded[63:0];
                    tile_id<=candidate;flat_id<=set_id*WAYS+candidate;
                    selected_side_id=-1;
                    for(j=0;j<EXTRA;j=j+1)begin
                        decoded=decode_ecc(side_words[set_id*EXTRA+j]);bad=bad|decoded[65];
                        if(decoded[S_VALID]&&decoded[S_TILE+:TILE_BITS]==TILE_BITS'(candidate))selected_side_id=j;
                    end
                    side_id<=selected_side_id;
                    if(selected_side_id>=0)begin decoded=decode_ecc(side_words[set_id*EXTRA+selected_side_id]);
                        selected_side<=decoded[63:0];end
                    else selected_side<=0;
                    state<=SELECT;
                end
                if(bad)begin resp_error<=1;resp_valid<=1;resp_hit<=0;resp_miss<=1;
                    resp_mode<=E;resp_delta<=0;resp_codec<=15;resp_soft<=0;state<=RESPONSE;end
            end
          end
          SELECT:begin
            bad=set_checked[65];corrected=set_checked[64];probation_count=0;
            for(j=0;j<WAYS;j=j+1)begin
                decoded=decode_ecc(main_words[set_id*WAYS+j]);bad=bad|decoded[65];corrected=corrected|decoded[64];
                if(decoded[M_PROBATION])probation_count=probation_count+1;
            end
            if(bad)begin
                resp_error<=1;resp_valid<=1;resp_hit<=0;resp_miss<=1;
                resp_mode<=E;resp_delta<=0;resp_codec<=15;resp_soft<=0;state<=RESPONSE;
            end else begin
            resp_corrected<=resp_corrected|corrected;
            sequence_index<=0;drain_m<=0;drain_s<=0;new_delta<=0;
            new_probation<=0;
            await_delta<=0;
            new_codec<=codec;
            new_dirty<=dirty||(hit&&(side_hit?selected_side[S_DIRTY]:selected_main[M_DIRTY]));
            new_writes<=hit?(side_hit?selected_side[S_WRITES+:2]:selected_main[M_WRITES+:2]):0;
            if(hit&&update)new_writes<=
                (side_hit?selected_side[S_WRITES+:2]:selected_main[M_WRITES+:2])==3?2'd3:
                (side_hit?selected_side[S_WRITES+:2]:selected_main[M_WRITES+:2])+2'd1;
            // Legacy hint-controlled tests intentionally override policy.
            // Live bank history is applied to semantic updates only, not fills.
            effective_hot=hot||(LIVE_PREDICTION!=0&&hit&&update&&
                (side_hit?selected_side[S_WRITES+:2]:selected_main[M_WRITES+:2])>=2);
            // Match the native keepHard rule: an existing H-only owner stays
            // H even when its predicted or historical write risk increases.
            if(LIVE_PREDICTION!=0&&hit&&!side_hit&&selected_main[M_MODE+:3]==H)effective_hot=0;
            resp_hit<=hit;resp_miss<=!hit;resp_tile<=TILE_BITS'(tile_id);
            if(!wr)begin
                new_mode<=hit?selected_main[M_MODE+:3]:E;
                new_delta<=hit&&selected_main[M_DELTA];
                new_codec<=!hit?15:side_hit?selected_side[S_CODEC+:4]:selected_main[M_CODEC+:4];
                if(!hit)begin sequence_len<=0;state<=COMMIT;end
                else begin command_ops[0]<=side_hit||selected_main[M_MODE+:3]==S?0:1;
                    sequence_len<=1;state<=ISSUE;end
            end else begin
                if(!hit&&!share)begin
                    drain_m<=selected_main[M_MODE+:3]!=E;
                    drain_s<=selected_main[M_MODE+:3]==HS;
                end
                if(hit&&selected_main[M_MODE+:3]==HS&&(!side_hit||!compressed))begin
                    drain_m<=side_hit;drain_s<=!side_hit;
                end
                if(share||(hit&&side_hit&&compressed))begin
                    new_mode<=HS;command_ops[0]<=3;sequence_len<=1;
                end else if(delta_enable&&hit&&!side_hit&&!compressed&&
                    (selected_main[M_MODE+:3]==H||selected_main[M_DELTA]))begin
                    new_mode<=P;command_ops[0]<=1;sequence_len<=1;await_delta<=1;delta_attempt<=1;
                end else if(compressed)begin
                    allow_probation=!hit&&set_phase==0&&probation_count<2;
                    choose_hard=LOCAL_POLICY!=0?
                        ((hit&&!side_hit&&(selected_main[M_MODE+:3]==H||selected_main[M_MODE+:3]==HS))||allow_probation):
                        (LIVE_PREDICTION==0)?!effective_hot:
                        (hit&&!side_hit&&selected_main[M_MODE+:3]==H)||
                        (!effective_hot&&(pred_stable||allow_probation));
                    if(LIVE_PREDICTION!=0&&!hit&&EXTERNAL_CREDITS==0)begin
                        write_word=set_checked[63:0];write_word[TILE_BITS+:2]=set_phase+2'd1;
                        set_words[set_id]<={encode_ecc(write_word),write_word};
                    end
                    new_probation<=LIVE_PREDICTION!=0&&choose_hard&&!pred_stable&&
                        (allow_probation||selected_main[M_PROBATION]);
                    new_mode<=choose_hard?H:S;command_ops[0]<=choose_hard?2:3;sequence_len<=1;
                end else begin new_mode<=P;new_codec<=15;command_ops[0]<=2;command_ops[1]<=3;sequence_len<=2;end
                state<=EXTERNAL_CREDITS!=0?CREDIT_CHECK:DRAIN_MAIN;
            end
            end
          end
          CREDIT_CHECK:begin
            if(reserve_ready)state<=DRAIN_MAIN;
            else begin
                // No victims, array writes or metadata publication occurred.
                // Replanning later uses the CURRENT directory and predictor.
                resp_retry<=1;resp_retry_need<=reserve_need;resp_valid<=1;
                resp_error<=0;resp_delta<=0;resp_mode<=E;resp_codec<=15;resp_soft<=0;state<=RESPONSE;
            end
          end
          DRAIN_MAIN:begin
            if(DATA_ERRORS!=0&&victim_valid&&victim_error)begin
                resp_error<=1;resp_valid<=1;victim_valid<=0;resp_mode<=E;resp_delta<=0;
                resp_codec<=15;resp_soft<=0;state<=RESPONSE;
            end else if(drain_m)begin
                if(!victim_valid)begin victim_valid<=1;
                    victim_addr<=full_address(selected_main[TAG_BITS-1:0],set_id);
                    victim_dirty<=selected_main[M_DIRTY];victim_tile<=TILE_BITS'(tile_id);
                    victim_codec<=selected_main[M_CODEC+:4];victim_soft<=selected_main[M_MODE+:3]==S;
                    victim_pair<=selected_main[M_MODE+:3]==P;victim_delta<=selected_main[M_DELTA];end
                else if(victim_ready)begin victim_valid<=0;drain_m<=0;state<=DRAIN_SIDE;end
            end else state<=DRAIN_SIDE;
          end
          DRAIN_SIDE:begin
            if(DATA_ERRORS!=0&&victim_valid&&victim_error)begin
                resp_error<=1;resp_valid<=1;victim_valid<=0;resp_mode<=E;resp_delta<=0;
                resp_codec<=15;resp_soft<=0;state<=RESPONSE;
            end else if(drain_s)begin
                if(!victim_valid)begin victim_valid<=1;
                    victim_addr<=full_address(selected_side[TAG_BITS-1:0],set_id);
                    victim_dirty<=selected_side[S_DIRTY];victim_tile<=TILE_BITS'(tile_id);
                    victim_codec<=selected_side[S_CODEC+:4];victim_soft<=1;victim_pair<=0;victim_delta<=0;end
                else if(victim_ready)begin victim_valid<=0;drain_s<=0;state<=ISSUE;end
            end else state<=ISSUE;
          end
          ISSUE:begin
            if(!cmd_valid)begin cmd_valid<=1;cmd_op<=command_ops[sequence_index];cmd_tile<=TILE_BITS'(tile_id);
                if(wr&&await_delta)begin
                    cmd_codec<=selected_main[M_CODEC+:4];cmd_pair<=0;cmd_delta<=0;
                end else if(wr)begin cmd_codec<=new_codec;cmd_pair<=new_mode==P;cmd_delta<=new_delta;end
                else begin cmd_codec<=new_codec;cmd_pair<=selected_main[M_MODE+:3]==P;cmd_delta<=new_delta;end
            end
            else if(cmd_ready)begin cmd_valid<=0;state<=WAIT_DONE;end
          end
          WAIT_DONE:if(cmd_done)begin
            if(DATA_ERRORS!=0&&cmd_error)begin
                resp_error<=1;resp_valid<=1;resp_mode<=E;resp_delta<=0;resp_codec<=15;
                resp_soft<=0;state<=RESPONSE;
            end else if(await_delta)begin await_delta<=0;state<=DELTA_RESULT;end
            else if(sequence_index+1<sequence_len)begin sequence_index<=sequence_index+1;state<=ISSUE;end
            else state<=COMMIT;
            if(DATA_ERRORS!=0&&cmd_corrected)resp_corrected<=1;
          end
          DELTA_RESULT:if(delta_result_valid)begin
            sequence_index<=0;
            if(delta_result_fit)begin new_delta<=1;new_codec<=selected_main[M_CODEC+:4];
                command_ops[0]<=3;sequence_len<=1;end
            else begin new_delta<=0;new_codec<=15;command_ops[0]<=2;command_ops[1]<=3;sequence_len<=2;end
            state<=ISSUE;
          end
          COMMIT:begin
            resp_mode<=new_mode;resp_delta<=new_delta;
            resp_codec<=new_codec;resp_soft<=new_mode==S||(new_mode==HS&&(share||side_hit));
            if(wr)begin
                if(EXTERNAL_CREDITS!=0&&(advance_cursor||
                    (LIVE_PREDICTION!=0&&!hit&&!share&&compressed)))begin
                    write_word=set_checked[63:0];
                    if(advance_cursor)write_word[0+:TILE_BITS]=set_cursor+1'b1;
                    if(LIVE_PREDICTION!=0&&!hit&&!share&&compressed)
                        write_word[TILE_BITS+:2]=set_phase+2'd1;
                    set_words[set_id]<={encode_ecc(write_word),write_word};
                end
                if(share||(hit&&side_hit&&compressed))begin
                    write_word=0;write_word[TAG_BITS-1:0]=tag;
                    write_word[S_DIRTY]=new_dirty;write_word[S_VALID]=1;
                    write_word[S_TILE+:TILE_BITS]=TILE_BITS'(tile_id);
                    write_word[S_CODEC+:4]=new_codec;
                    write_word[S_WRITES+:2]=new_writes;
                    side_words[set_id*EXTRA+side_id]<={encode_ecc(write_word),write_word};
                    write_word=selected_main;write_word[M_MODE+:3]=HS;write_word[M_PROBATION]=0;
                    main_words[flat_id]<={encode_ecc(write_word),write_word};
                end else begin
                    write_word=0;write_word[TAG_BITS-1:0]=tag;write_word[M_DIRTY]=new_dirty;
                    write_word[M_MODE+:3]=new_mode;write_word[M_DELTA]=new_delta;
                    write_word[M_STABLE]=pred_stable;
                    write_word[M_CODEC+:4]=new_codec;
                    write_word[M_WRITES+:2]=new_writes;
                    write_word[M_PROBATION]=new_probation;
                    main_words[flat_id]<={encode_ecc(write_word),write_word};
                    if(side_id>=0)side_words[set_id*EXTRA+side_id]<=0;
                end
            end
            resp_valid<=1;state<=RESPONSE;
          end
          RESPONSE:if(resp_ready)begin resp_valid<=0;state<=IDLE;end
          default:state<=IDLE;
        endcase
        end
    end
endmodule

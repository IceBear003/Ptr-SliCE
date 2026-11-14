`timescale 1ns/1ps
// Per-bank 256-entry direct-mapped region predictor, protected 64+8-bit words.
// Shared read port: sweep > query > training. One read/modify/write in flight.
// V0 deliberately accepts one operation every two cycles; backpressure is explicit.
module pact_predictor #(
    parameter integer ENFORCE_TRAIN_EPOCH=0,EXTERNAL_CLOCK=0
)(
    input wire clk,reset,
    input wire query_valid,output wire query_ready,input wire [35:0] query_region,
    output reg result_valid,input wire result_ready,output reg result_known,
    output reg [2:0] write_risk,hazard_risk,delta_fit,output reg [1:0] support,
    input wire train_valid,output wire train_ready,input wire [35:0] train_region,
    input wire [2:0] train_event, // 0 resident-stable,1 update,2 shared-update,
                                // 3 shared-stable,4 delta-success,5 delta-overflow
    input wire [3:0] train_epoch,
    input wire [17:0] external_cycle_count,
    output reg ecc_error,training_dropped
);
    reg [71:0] table_words[0:255];
    reg [17:0] local_cycles;
    wire [17:0] cycles=EXTERNAL_CLOCK!=0?external_cycle_count:local_cycles;
    reg [7:0] sweep_index,index;
    reg pending,sweep_requested;
    reg [1:0] kind; // 0 query,1 training,2 sweep
    reg [35:0] region;
    reg [2:0] event_code;
    reg [3:0] event_epoch;
    reg [71:0] read_word;
    reg [63:0] data;
    reg [7:0] expected;
    reg [6:0] syndrome;
    reg overall,bad,matched;
    integer i,j,bit_index;
    wire sweep_due=cycles[5:0]==0;
    wire [3:0] epoch=cycles[17:14];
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
    function automatic [63:0] initial_word(input [35:0] tag,input [3:0] age);
        reg [63:0] v;
        begin v=0;v[35:0]=tag;v[36]=1;v[39:37]=3;
            v[42:40]=4;v[45:43]=3;v[51:48]=age;initial_word=v;end
    endfunction
    function automatic [2:0] up2(input [2:0] v);
        begin up2=v>5?7:v+2;end
    endfunction
    function automatic [2:0] down1(input [2:0] v);
        begin down1=v==0?0:v-1;end
    endfunction
    function automatic [2:0] neutral(input [2:0] v,input [2:0] n);
        begin neutral=v<n?v+1:v>n?v-1:v;end
    endfunction
    assign query_ready=!reset&&!pending&&!sweep_due&&!sweep_requested&&(!result_valid||result_ready);
    assign train_ready=query_ready&&!query_valid;
    always @(posedge clk)begin
        if(reset)begin
            local_cycles<=0;sweep_index<=0;pending<=0;sweep_requested<=0;result_valid<=0;result_known<=0;
            training_dropped<=0;
            write_risk<=3;hazard_risk<=4;delta_fit<=3;support<=0;ecc_error<=0;
            for(i=0;i<256;i=i+1)table_words[i]<=0;
        end else begin
            if(EXTERNAL_CLOCK==0)local_cycles<=local_cycles+1;
            training_dropped<=0;
            if(sweep_due)sweep_requested<=1;
            if(result_valid&&result_ready)result_valid<=0;
            if(pending)begin
                data=read_word[63:0];expected=encode_ecc(data);
                syndrome=expected[6:0]^read_word[70:64];overall=^read_word;
                bad=(syndrome!=0&&!overall)||(syndrome>71);
                if(bad)begin data=0;ecc_error<=1;end
                else if(overall&&syndrome!=0&&((syndrome&(syndrome-1))!=0))begin
                    bit_index=0;
                    for(j=1;j<72;j=j+1)if((j&(j-1))!=0)begin
                        if(j==int'(syndrome))data[bit_index]=~data[bit_index];bit_index=bit_index+1;
                    end
                end
                matched=data[36]&&data[35:0]==region;
                if(kind==0&&!matched)data=initial_word(region,epoch);
                if(kind==1&&(!matched||bad||(ENFORCE_TRAIN_EPOCH!=0&&event_epoch!=epoch)))training_dropped<=1;
                if(data[36]&&data[51:48]!=epoch)begin
                    data[39:37]=neutral(data[39:37],3);data[42:40]=neutral(data[42:40],4);
                    data[45:43]=neutral(data[45:43],3);data[47:46]=data[47:46]==0?0:data[47:46]-1;
                    data[51:48]=epoch;
                end
                if(kind==1&&matched&&!bad&&(ENFORCE_TRAIN_EPOCH==0||event_epoch==epoch))case(event_code)
                    0:begin data[39:37]=down1(data[39:37]);if(data[47:46]!=3)data[47:46]=data[47:46]+1;end
                    1:data[39:37]=up2(data[39:37]);
                    2:begin data[39:37]=up2(data[39:37]);data[42:40]=up2(data[42:40]);end
                    3:begin data[39:37]=down1(data[39:37]);data[42:40]=down1(data[42:40]);
                        if(data[47:46]!=3)data[47:46]=data[47:46]+1;end
                    4:if(data[45:43]!=7)data[45:43]=data[45:43]+1;
                    5:data[45:43]=data[45:43]>1?data[45:43]-2:0;
                    default:begin end
                endcase
                table_words[index]<={encode_ecc(data),data};
                if(kind==0)begin result_valid<=1;result_known<=matched&&!bad;
                    write_risk<=data[39:37];hazard_risk<=data[42:40];delta_fit<=data[45:43];support<=data[47:46];end
                pending<=0;
            end else if(sweep_due||sweep_requested)begin
                read_word<=table_words[sweep_index];index<=sweep_index;kind<=2;
                region<=0;sweep_index<=sweep_index+1;pending<=1;sweep_requested<=0;
            end else if(query_valid&&query_ready)begin
                index<=query_region[7:0]^query_region[15:8]^query_region[23:16];
                read_word<=table_words[query_region[7:0]^query_region[15:8]^query_region[23:16]];
                region<=query_region;kind<=0;pending<=1;
            end else if(train_valid&&train_ready)begin
                index<=train_region[7:0]^train_region[15:8]^train_region[23:16];
                read_word<=table_words[train_region[7:0]^train_region[15:8]^train_region[23:16]];
                region<=train_region;event_code<=train_event;event_epoch<=train_epoch;kind<=1;pending<=1;
            end
        end
    end
endmodule

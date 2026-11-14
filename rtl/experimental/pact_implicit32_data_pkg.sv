`timescale 1ns/1ps
package pact_implicit32_data_pkg;
    typedef struct packed {logic [3:0] codec;logic [6:0] length;logic [511:0] bytes;} encoded_t;
    typedef struct packed {logic error;logic [511:0] image;} decoded_t;
    typedef struct packed {logic fit;logic [255:0] bytes;} patch_t;
    typedef struct packed {logic error;logic [3:0] corrected;logic [255:0] bytes;} domain_t;
    typedef struct packed {logic error;logic [3:0] corrected;logic [511:0] bytes;} buffer_t;

    function automatic [7:0] data_ecc(input [63:0] value);
        reg [6:0] parity_bits;integer pos,bitn;
        begin
            parity_bits=0;bitn=0;
            for(pos=1;pos<=71;pos=pos+1)if((pos&(pos-1))!=0)begin
                if(value[bitn])parity_bits=parity_bits^7'(pos);bitn=bitn+1;
            end
            data_ecc={^value^ ^parity_bits,parity_bits};
        end
    endfunction
    function automatic [65:0] correct_word(input [71:0] raw);
        reg [63:0] value;reg [7:0] expected;reg [6:0] syndrome;
        reg overall,bad;integer pos,bitn;
        begin
            value=raw[63:0];expected=data_ecc(value);
            syndrome=expected[6:0]^raw[70:64];overall=^raw;
            bad=(syndrome!=0&&!overall)||(syndrome>71);
            if(!bad&&overall&&syndrome!=0&&((syndrome&(syndrome-1))!=0))begin
                bitn=0;
                for(pos=1;pos<=71;pos=pos+1)if((pos&(pos-1))!=0)begin
                    if(pos==int'(syndrome))value[bitn]=~value[bitn];bitn=bitn+1;
                end
            end
            correct_word={bad,overall&&!bad,value};
        end
    endfunction
    function automatic [287:0] encode_domain(input [255:0] bytes);
        reg [287:0] out;integer i;
        begin
            out=0;out[255:0]=bytes;
            for(i=0;i<4;i=i+1)out[256+8*i+:8]=data_ecc(bytes[64*i+:64]);
            encode_domain=out;
        end
    endfunction
    function automatic domain_t decode_domain(input [287:0] raw);
        domain_t out;reg [65:0] corrected;reg [255:0] decoded_bytes;integer i;
        begin
            out='0;decoded_bytes=0;
            for(i=0;i<4;i=i+1)begin
                corrected=correct_word({raw[256+8*i+:8],raw[64*i+:64]});
                out.error=out.error|corrected[65];out.corrected=out.corrected+4'(corrected[64]);
                decoded_bytes[64*i+:64]=corrected[63:0];
            end
            out.bytes=out.error?256'b0:decoded_bytes;
            decode_domain=out;
        end
    endfunction
    function automatic [575:0] encode_buffer(input [511:0] bytes);
        reg [575:0] result;integer i;
        begin
            result=0;result[511:0]=bytes;
            for(i=0;i<8;i=i+1)result[512+8*i+:8]=data_ecc(bytes[64*i+:64]);
            encode_buffer=result;
        end
    endfunction
    function automatic buffer_t decode_buffer(input [575:0] raw);
        buffer_t result;reg [65:0] word;reg [511:0] bytes;integer i;
        begin
            result='0;bytes=0;
            for(i=0;i<8;i=i+1)begin
                word=correct_word({raw[512+8*i+:8],raw[64*i+:64]});
                result.error=result.error|word[65];result.corrected=result.corrected+4'(word[64]);
                bytes[64*i+:64]=word[63:0];
            end
            result.bytes=result.error?512'b0:bytes;decode_buffer=result;
        end
    endfunction
    function automatic encoded_t encode_line(input [511:0] image,input bit allow_implicit32=0);
        encoded_t out;reg [511:0] candidate;reg same,fit;
        reg signed [64:0] difference;reg [63:0] base;integer i,f,len;
        begin
            out.codec=15;out.length=64;out.bytes=image;
            if(image==0)begin out.codec=0;out.length=0;out.bytes=0;end
            same=1;for(i=1;i<8;i=i+1)same=same&&(image[64*i+:64]==image[63:0]);
            if(same&&out.length>8)begin out.codec=1;out.length=8;out.bytes={448'b0,image[63:0]};end
            for(f=2;f<=4;f=f+1)begin
                candidate=0;fit=1;len=f==2?16:f==3?24:20;
                base=f==4?{32'b0,image[31:0]}:image[63:0];
                if(f==4)begin
                    candidate[31:0]=base[31:0];
                    for(i=0;i<16;i=i+1)begin
                        difference=$signed({33'b0,image[32*i+:32]})-$signed({1'b0,base});
                        if(difference < -65'sd128 || difference > 65'sd127)fit=0;
                        candidate[32+8*i+:8]=difference[7:0];
                    end
                end else begin
                    candidate[63:0]=base;
                    for(i=0;i<8;i=i+1)begin
                        difference=$signed({1'b0,image[64*i+:64]})-$signed({1'b0,base});
                        if(f==2)begin
                            if(difference < -65'sd128 || difference > 65'sd127)fit=0;
                            candidate[64+8*i+:8]=difference[7:0];
                        end else begin
                            if(difference < -65'sd32768 || difference > 65'sd32767)fit=0;
                            candidate[64+16*i+:16]=difference[15:0];
                        end
                    end
                end
                if(fit&&len<int'(out.length))begin out.codec=4'(f);out.length=7'(len);out.bytes=candidate;end
            end
            if(allow_implicit32)begin
                candidate=0;fit=1;
                for(i=0;i<8;i=i+1)begin
                    if(image[64*i+32+:32]!=0)fit=0;
                    candidate[32*i+:32]=image[64*i+:32];
                end
                if(fit&&out.length>32)begin out.codec=5;out.length=32;out.bytes=candidate;end
            end
            encode_line=out;
        end
    endfunction
    function automatic decoded_t decode_line(input [3:0] codec,input [511:0] bytes);
        decoded_t out;reg [511:0] result;reg [63:0] base;reg signed [64:0] delta,value;integer i;
        begin
            out='0;result=0;base=bytes[63:0];delta=0;value=0;
            case(codec)
              0:result=0;
              1:for(i=0;i<8;i=i+1)result[64*i+:64]=base;
              2,3:for(i=0;i<8;i=i+1)begin
                  if(codec==2)delta=$signed({{57{bytes[64+8*i+7]}},bytes[64+8*i+:8]});
                  else delta=$signed({{49{bytes[64+16*i+15]}},bytes[64+16*i+:16]});
                  value=$signed({1'b0,base})+delta;
                  if((i==0&&delta!=0)||value<0||value>65'sh0ffffffffffffffff)out.error=1;
                  result[64*i+:64]=value[63:0];
              end
              4:for(i=0;i<16;i=i+1)begin
                  delta=$signed({{57{bytes[32+8*i+7]}},bytes[32+8*i+:8]});value=$signed({33'b0,bytes[31:0]})+delta;
                  if((i==0&&delta!=0)||value<0||value>65'sh000000000ffffffff)out.error=1;
                  result[32*i+:32]=value[31:0];
              end
              5:for(i=0;i<8;i=i+1)result[64*i+:64]={32'b0,bytes[32*i+:32]};
              15:result=bytes;
              default:out.error=1;
            endcase
            out.image=out.error?512'b0:result;
            decode_line=out;
        end
    endfunction
    function automatic patch_t make_patch(input [511:0] base,input [511:0] image);
        patch_t out;reg [255:0] result;integer i,count;
        begin
            out='0;out.fit=1;result=0;count=0;
            for(i=0;i<64;i=i+1)if(base[8*i+:8]!=image[8*i+:8])begin
                result[i]=1;
                if(count<24)result[64+8*count+:8]=base[8*i+:8]^image[8*i+:8];else out.fit=0;
                count=count+1;
            end
            out.bytes=result;make_patch=out;
        end
    endfunction
    function automatic decoded_t apply_patch(input [511:0] base,input [255:0] bytes);
        decoded_t out;reg [511:0] result;integer i,count;
        begin
            out.error=0;result=base;count=0;
            for(i=0;i<64;i=i+1)if(bytes[i])begin
                if(count>=24)out.error=1;
                else begin
                    if(bytes[64+8*count+:8]==0)out.error=1;
                    result[8*i+:8]=base[8*i+:8]^bytes[64+8*count+:8];
                end
                count=count+1;
            end
            for(i=0;i<24;i=i+1)if(i>=count&&bytes[64+8*i+:8]!=0)out.error=1;
            out.image=out.error?512'b0:result;
            apply_patch=out;
        end
    endfunction
endpackage

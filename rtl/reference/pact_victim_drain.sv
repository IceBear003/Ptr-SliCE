`timescale 1ns/1ps
// One retirement transaction, at most two independently owned logical lines.
// The caller must freeze both addresses BEFORE begin. Event kind 4 means an
// actual downstream responsibility ACK, NOT merely local FIFO acceptance.
// This module does not implement the NoC, a directory, or physical programming.
module pact_victim_drain (
    input wire clk,reset,external_halt,
    input wire begin_valid,output wire begin_ready,
    input wire [63:0] begin_token,input wire [1:0] begin_count,
    input wire [47:0] begin_addr0,begin_addr1,
    input wire [7:0] begin_sharers0,begin_sharers1,
    input wire [1:0] begin_owner_valid,begin_array_current,begin_dirty,begin_notify,
    input wire [3:0] begin_owner0,begin_owner1,
    input wire evt_valid,output wire evt_ready,input wire [2:0] evt_kind,
    input wire [63:0] evt_token,input wire [47:0] evt_addr,
    input wire [3:0] evt_source,input wire [511:0] evt_data,
    input wire evt_dirty,downstream_accepted,
    output wire active,replies_complete,can_destroy,
    input wire image_index,output wire image_valid,output wire [511:0] image_data,
    output wire fatal_error,corrected,
    // Advisory adverse outcome at the protected owner-DATA capture edge.
    // Consumer may drop under bounded training congestion; never permission.
    output wire dirty_hint_valid,output wire [47:0] dirty_hint_addr
);
    import pact_data_pkg::*;
    // Exactly 4*72 + 2*576 protected bits, plus one sticky fatal latch.
    reg [71:0] token_word,control_word,metadata_words[0:1];
    reg [575:0] image_words[0:1];
    reg fatal_latched;
    reg [65:0] token_view,control_view,meta_view[0:1];
    reg [511:0] image_bytes[0:1];
    reg [1:0] data_errors,data_corrections;
    buffer_t decoded_image;
    reg storage_bad,correction,begin_ok,event_ok,all_replies,all_destroy;
    reg [1:0] count;
    reg live;
    reg [63:0] next_token,next_control,next_meta[0:1];
    reg [511:0] next_image[0:1];
    reg [47:0] incoming_addr[0:1];
    reg [7:0] incoming_sharers[0:1];
    reg [3:0] incoming_owner[0:1];
    reg found;
    integer selected;
    wire halted=fatal_error||external_halt;
    assign fatal_error=fatal_latched||storage_bad;
    assign corrected=correction&&!reset&&!halted;
    assign active=live&&!reset&&!halted;
    assign begin_ready=!live&&!reset&&!halted;
    // Busy begin is ordinary backpressure, NEVER a reason to block replies to
    // the live transaction. Accepted begin and live events are mutually exclusive.
    // Malformed accepted events latch fatal on the edge without modifying data.
    assign evt_ready=live&&!reset&&!halted;
    assign replies_complete=active&&all_replies;
    assign can_destroy=active&&all_destroy;
    assign image_valid=active&&int'(image_index)<int'(count)&&
        meta_view[image_index][58]&&meta_view[image_index][49:42]==0&&
        !meta_view[image_index][57];
    assign image_data=image_valid?image_bytes[image_index]:512'b0;
    assign dirty_hint_valid=evt_valid&&evt_ready&&event_ok&&evt_kind==1&&evt_dirty;
    assign dirty_hint_addr=dirty_hint_valid?evt_addr:48'b0;

    always @* begin
        token_view=correct_word(token_word);control_view=correct_word(control_word);
        live=control_view[0];count=control_view[2:1];
        storage_bad=token_view[65]||control_view[65]||control_view[63:3]!=0||count>2;
        correction=token_view[64]||control_view[64];
        all_replies=1;all_destroy=1;
        for(integer n=0;n<2;n=n+1)begin
            meta_view[n]=correct_word(metadata_words[n]);
            decoded_image=decode_buffer(image_words[n]);image_bytes[n]=decoded_image.bytes;
            data_errors[n]=decoded_image.error;data_corrections[n]=decoded_image.corrected!=0;
            storage_bad=storage_bad||meta_view[n][65]||data_errors[n]||meta_view[n][63:61]!=0;
            correction=correction||meta_view[n][64]||data_corrections[n];
            if(n<int'(count))begin
                // [41:0] address>>6; [49:42] pending sharers; [52:50] owner;
                // 53 owner-valid,54 array-current,55 dirty,56 notify-directory,
                // 57 await-owner,58 image-valid,59 handed-off,60 notified.
                storage_bad=storage_bad||(!meta_view[n][54]&&!meta_view[n][53])||
                    (meta_view[n][57]&&(!meta_view[n][53]||meta_view[n][54]||meta_view[n][58]))||
                    (meta_view[n][53]&&meta_view[n][42+int'(meta_view[n][52:50])])||
                    (!meta_view[n][56]&&!meta_view[n][60])||
                    (meta_view[n][59]&&(!meta_view[n][55]||!meta_view[n][58]||
                        !meta_view[n][60]||meta_view[n][57]||meta_view[n][49:42]!=0));
                all_replies=all_replies&&meta_view[n][49:42]==0&&!meta_view[n][57];
                all_destroy=all_destroy&&meta_view[n][49:42]==0&&!meta_view[n][57]&&
                    meta_view[n][60]&&(!meta_view[n][55]||meta_view[n][59]);
            end else storage_bad=storage_bad||meta_view[n][63:0]!=0||image_bytes[n]!=0;
        end
        storage_bad=storage_bad||(live&&token_view[63:0]==0)||
            (!live&&(count!=0||token_view[63:0]!=0))||
            (count==2&&meta_view[0][41:0]==meta_view[1][41:0]);
    end
    always @* begin
        incoming_addr[0]=begin_addr0;incoming_addr[1]=begin_addr1;
        incoming_sharers[0]=begin_sharers0;incoming_sharers[1]=begin_sharers1;
        incoming_owner[0]=begin_owner0;incoming_owner[1]=begin_owner1;
        begin_ok=begin_token!=0&&begin_count<=2;
        for(integer n=0;n<2;n=n+1)if(n<int'(begin_count))begin
            begin_ok=begin_ok&&incoming_addr[n][5:0]==0&&
                (begin_array_current[n]||begin_owner_valid[n]);
            if(begin_owner_valid[n])begin_ok=begin_ok&&incoming_owner[n]<8&&
                !begin_array_current[n]&&(incoming_sharers[n]&(8'b1<<incoming_owner[n]))==0;
        end
        if(begin_count==2)begin_ok=begin_ok&&begin_addr0!=begin_addr1;
        found=0;selected=0;
        for(integer n=0;n<2;n=n+1)if(n<int'(count)&&
            {meta_view[n][41:0],6'b0}==evt_addr)begin found=1;selected=n;end
        event_ok=evt_token==token_view[63:0];
        if(evt_kind==5)event_ok=event_ok&&all_destroy;
        else begin
            event_ok=event_ok&&found;
            case(evt_kind)
                0:event_ok=event_ok&&evt_source<8&&meta_view[selected][42+int'(evt_source)];
                1:event_ok=event_ok&&evt_source<8&&meta_view[selected][57]&&
                    meta_view[selected][52:50]==evt_source[2:0];
                2:event_ok=event_ok&&evt_source<8&&meta_view[selected][57]&&
                    !meta_view[selected][58]&&meta_view[selected][52:50]==evt_source[2:0];
                3:event_ok=event_ok&&meta_view[selected][54]&&!meta_view[selected][57]&&
                    !meta_view[selected][58];
                4:begin
                    event_ok=event_ok&&meta_view[selected][49:42]==0&&!meta_view[selected][57];
                    if(meta_view[selected][55])event_ok=event_ok&&meta_view[selected][58]&&
                        !meta_view[selected][59];
                    else event_ok=event_ok&&meta_view[selected][56]&&!meta_view[selected][60];
                end
                default:event_ok=0;
            endcase
        end
        next_token=token_view[63:0];next_control=control_view[63:0];
        for(integer n=0;n<2;n=n+1)begin
            next_meta[n]=meta_view[n][63:0];next_image[n]=image_bytes[n];
        end
        if(begin_valid&&begin_ready&&begin_ok)begin
            next_token=begin_token;next_control=0;next_control[0]=1;next_control[2:1]=begin_count;
            for(integer n=0;n<2;n=n+1)begin
                next_meta[n]=0;next_image[n]=0;
                if(n<int'(begin_count))begin
                    next_meta[n][41:0]=incoming_addr[n][47:6];
                    next_meta[n][49:42]=incoming_sharers[n];
                    next_meta[n][52:50]=begin_owner_valid[n]?incoming_owner[n][2:0]:3'b0;
                    next_meta[n][53]=begin_owner_valid[n];next_meta[n][54]=begin_array_current[n];
                    next_meta[n][55]=begin_dirty[n];next_meta[n][56]=begin_notify[n];
                    next_meta[n][57]=begin_owner_valid[n];next_meta[n][60]=!begin_notify[n];
                end
            end
        end else if(evt_valid&&evt_ready&&event_ok)begin
            case(evt_kind)
                0:next_meta[selected][42+int'(evt_source)]=0;
                1:begin
                    next_image[selected]=evt_data;next_meta[selected][58]=1;
                    next_meta[selected][57]=0;next_meta[selected][55]=next_meta[selected][55]||evt_dirty;
                end
                2:begin next_meta[selected][57]=0;next_meta[selected][54]=1;end
                3:begin next_image[selected]=evt_data;next_meta[selected][58]=1;end
                4:if(downstream_accepted)begin
                    next_meta[selected][60]=1;
                    if(next_meta[selected][55])next_meta[selected][59]=1;
                end
                5:begin
                    next_token=0;next_control=0;
                    for(integer n=0;n<2;n=n+1)begin next_meta[n]=0;next_image[n]=0;end
                end
                default:begin end
            endcase
        end
    end
    always @(posedge clk)begin
        if(reset)begin
            fatal_latched<=0;token_word<=0;control_word<=0;
            for(integer n=0;n<2;n=n+1)begin metadata_words[n]<=0;image_words[n]<=0;end
        end else if(halted||(begin_valid&&begin_ready&&!begin_ok)||
            (evt_valid&&evt_ready&&!event_ok))fatal_latched<=1;
        else begin
            token_word<={data_ecc(next_token),next_token};
            control_word<={data_ecc(next_control),next_control};
            for(integer n=0;n<2;n=n+1)begin
                metadata_words[n]<={data_ecc(next_meta[n]),next_meta[n]};
                image_words[n]<=encode_buffer(next_image[n]);
            end
        end
    end
endmodule

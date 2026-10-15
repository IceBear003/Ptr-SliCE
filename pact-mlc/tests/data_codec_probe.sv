`timescale 1ns/1ps
module data_codec_probe(
    input wire [511:0] image,base,decode_bytes,
    input wire [3:0] decode_codec,
    output wire [3:0] encoded_codec,output wire [6:0] encoded_length,
    output wire [511:0] encoded_bytes,decoded_image,patched_image,
    output wire decoded_error,patch_fit,patched_error,
    output wire [255:0] patch_bytes,input wire [255:0] apply_bytes,
    input wire [63:0] ecc_input,output wire [7:0] ecc_check,
    input wire [71:0] ecc_raw,output wire [63:0] ecc_value,
    output wire ecc_error,ecc_corrected
);
    import pact_data_pkg::*;
    encoded_t e;decoded_t d,p;patch_t patch;wire [65:0] corrected;
    always @* begin e=encode_line(image);d=decode_line(decode_codec,decode_bytes);
        patch=make_patch(base,image);p=apply_patch(base,apply_bytes);end
    assign encoded_codec=e.codec;assign encoded_length=e.length;assign encoded_bytes=e.bytes;
    assign decoded_image=d.image;assign decoded_error=d.error;
    assign patch_fit=patch.fit;assign patch_bytes=patch.bytes;
    assign patched_image=p.image;assign patched_error=p.error;
    assign ecc_check=data_ecc(ecc_input);assign corrected=correct_word(ecc_raw);
    assign ecc_value=corrected[63:0];assign ecc_error=corrected[65];assign ecc_corrected=corrected[64];
endmodule

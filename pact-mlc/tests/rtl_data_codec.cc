#include "Vdata_codec_probe.h"
#include "verilated.h"
#include "../core/codec.hh"
#include <iostream>
#include <random>
#include <stdexcept>
using namespace pact;
template<class Signal,size_t N>void drive(Signal &signal,const std::array<uint8_t,N> &bytes) {
    for(unsigned i=0;i<N/4;i++)signal[i]=word(bytes.data()+4*i,4);
}
template<size_t N,class Signal>std::array<uint8_t,N> read(const Signal &signal) {
    std::array<uint8_t,N> bytes{};for(unsigned i=0;i<N/4;i++)put(bytes.data()+4*i,signal[i],4);return bytes;
}
int main(int argc,char **argv) {
    Verilated::commandArgs(argc,argv);Vdata_codec_probe d;std::mt19937_64 random(20261014);
    unsigned checks=0;std::array<unsigned,16> formats{};
    auto check=[&](bool value,const char *message){++checks;if(!value)throw std::runtime_error(message);};
    for(unsigned n=0;n<6000;n++) {
        Line image{};for(auto &b:image)b=random();
        if(n%6==0)image.fill(0);
        if(n%6==1){uint64_t value=random();for(unsigned i=0;i<8;i++)put(image.data()+8*i,value,8);}
        if(n%6==2){uint64_t base=n%12==2?UINT64_MAX-128:128;for(unsigned i=0;i<8;i++)put(image.data()+8*i,base+int(i)-3,8);}
        if(n%6==3)for(unsigned i=0;i<8;i++)put(image.data()+8*i,100000+1024*i,8);
        if(n%6==4)for(unsigned i=0;i<16;i++)put(image.data()+4*i,1000000000+i,4);
        auto encoded=encode(image);drive(d.image,image);d.eval();
        check(d.encoded_codec==encoded.format&&d.encoded_length==encoded.length,"RTL format selection");
        check(read<64>(d.encoded_bytes)==encoded.bytes,"RTL exact packed bytes");++formats[encoded.format];
        d.decode_codec=encoded.format;drive(d.decode_bytes,encoded.bytes);d.eval();
        check(!d.decoded_error&&read<64>(d.decoded_image)==image,"RTL decode logical line");
        Line base=image;for(unsigned i=0;i<n%26;i++)image[i]^=uint8_t(i+1);
        Bytes patchBytes;bool fit=patch(base,image,patchBytes);
        drive(d.base,base);drive(d.image,image);d.eval();check(bool(d.patch_fit)==fit,"RTL patch fit boundary");
        if(fit){check(read<32>(d.patch_bytes)==patchBytes,"RTL exact fixed-base patch");
            drive(d.apply_bytes,patchBytes);d.eval();check(!d.patched_error&&read<64>(d.patched_image)==image,"RTL patch decode");}
    }
    for(unsigned f:{0u,1u,2u,3u,4u,15u})check(formats[f]>0,"missing format coverage");
    Line malformed{};d.decode_codec=5;drive(d.decode_bytes,malformed);d.eval();check(d.decoded_error,"unknown codec rejected");
    for(unsigned f:{2u,3u,4u}){
        malformed.fill(0);malformed[f==4?4:8]=1;d.decode_codec=f;drive(d.decode_bytes,malformed);d.eval();
        check(d.decoded_error,"nonzero first delta rejected");
    }
    malformed.fill(0);malformed[9]=255;d.decode_codec=2;drive(d.decode_bytes,malformed);d.eval();check(d.decoded_error,"decode unsigned underflow rejected");
    malformed.fill(0);put(malformed.data(),UINT64_MAX,8);malformed[9]=1;drive(d.decode_bytes,malformed);d.eval();check(d.decoded_error,"decode unsigned overflow rejected");
    Bytes bad{};Line zero{};drive(d.base,zero);
    bad[0]=1;drive(d.apply_bytes,bad);d.eval();check(d.patched_error,"zero XOR in patch rejected");
    bad.fill(0);bad[8]=1;drive(d.apply_bytes,bad);d.eval();check(d.patched_error,"patch padding rejected");
    bad.fill(0);put(bad.data(),(uint64_t(1)<<25)-1,8);drive(d.apply_bytes,bad);d.eval();check(d.patched_error,"oversize patch rejected");
    for(unsigned n=0;n<8;n++) {
        auto value=random();auto ecc=eccEncode(value);d.ecc_input=value;d.eval();check(d.ecc_check==ecc,"RTL ECC encoding");
        for(unsigned bit=0;bit<72;bit++) {
            uint64_t damaged=value;uint8_t checkword=ecc;
            if(bit<64)damaged^=uint64_t(1)<<bit;else checkword^=uint8_t(1u<<(bit-64));
            d.ecc_raw[0]=uint32_t(damaged);d.ecc_raw[1]=uint32_t(damaged>>32);d.ecc_raw[2]=checkword;d.eval();
            check(!d.ecc_error&&d.ecc_corrected&&d.ecc_value==value,"RTL every ECC single bit");
        }
    }
    for(unsigned a=0;a<72;a++)for(unsigned b=a+1;b<72;b++) {
        d.ecc_raw[0]=0;d.ecc_raw[1]=0;d.ecc_raw[2]=0;
        for(unsigned bit:{a,b})d.ecc_raw[bit/32]^=uint32_t(1u<<(bit%32));d.eval();
        check(d.ecc_error,"RTL every two-bit ECC combination");
    }
    std::cout<<"{\"status\":\"passed\",\"input_lines\":6000,\"checks\":"<<checks<<",\"all_six_formats\":true}\n";
}

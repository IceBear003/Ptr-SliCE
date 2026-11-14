#pragma once
#include <array>
#include <algorithm>
#include <cstdint>
#include <stdexcept>
#include <vector>

namespace pact {
using Line = std::array<uint8_t, 64>;
using Bytes = std::array<uint8_t, 32>;
inline uint64_t word(const uint8_t *p, unsigned n) {
    uint64_t v=0; for(unsigned i=0;i<n;i++) v |= uint64_t(p[i])<<(8*i); return v;
}
inline void put(uint8_t *p, uint64_t v, unsigned n) {
    for(unsigned i=0;i<n;i++) p[i]=uint8_t(v>>(8*i));
}
struct Encoded { uint8_t format=15, length=64; Line bytes{}; };
inline Encoded encode(const Line &x,bool implicit32=false) {
    Encoded best; best.bytes=x;
    auto offer=[&](const Encoded &e) { if(e.length<best.length ||
        (e.length==best.length && e.format<best.format)) best=e; };
    if(std::all_of(x.begin(),x.end(),[](auto b){return b==0;})) {
        Encoded e; e.format=0; e.length=0; offer(e);
    }
    bool same=true; for(unsigned i=8;i<64;i++) same &= x[i]==x[i%8];
    if(same) {Encoded e; e.format=1; e.length=8; std::copy_n(x.begin(),8,e.bytes.begin()); offer(e);}
    for(uint8_t f: {2,3,4}) {
        unsigned w=f==4?4:8, d=f==3?2:1;
        uint64_t b=word(x.data(),w); Encoded e; e.format=f; e.length=w+(64/w)*d;
        put(e.bytes.data(),b,w); bool fit=true;
        for(unsigned i=0;i<64/w;i++) {
            __int128 delta=__int128(word(x.data()+i*w,w))-__int128(b);
            if(delta<-(1<<(8*d-1)) || delta>((1<<(8*d-1))-1)) {fit=false; break;}
            put(e.bytes.data()+w+i*d,uint64_t(delta),d);
        }
        if(fit) offer(e);
    }
    if(implicit32) {
        Encoded e;e.format=5;e.length=32;bool fits=true;
        for(unsigned i=0;i<8;i++) {
            uint64_t value=word(x.data()+8*i,8);fits&=value<=UINT32_MAX;
            put(e.bytes.data()+4*i,uint32_t(value),4);
        }
        if(fits)offer(e); // No prefix table or extra per-owner bits.
    }
    return best;
}
inline unsigned length(uint8_t f) {
    switch(f) {case 0:return 0;case 1:return 8;case 2:return 16;
      case 3:return 24;case 4:return 20;case 5:return 32;case 15:return 64;
      default:throw std::runtime_error("unknown codec");}
}
inline Line decode(uint8_t f, const uint8_t *p) {
    Line x{};
    if(f==0) return x;
    if(f==15) {std::copy_n(p,64,x.begin()); return x;}
    if(f==1) {for(unsigned i=0;i<8;i++) std::copy_n(p,8,x.begin()+8*i); return x;}
    if(f==5) {for(unsigned i=0;i<8;i++)put(x.data()+8*i,word(p+4*i,4),8);return x;}
    if(f!=2 && f!=3 && f!=4) throw std::runtime_error("invalid codec");
    unsigned w=f==4?4:8,d=f==3?2:1; uint64_t b=word(p,w);
    for(unsigned i=0;i<64/w;i++) {
        uint64_t raw=word(p+w+i*d,d);
        int64_t delta=d==1?int8_t(raw):int16_t(raw);
        if(i==0 && delta) throw std::runtime_error("nonzero first delta");
        __int128 v=__int128(b)+delta;
        if(v<0 || v>(w==8?__int128(UINT64_MAX):__int128(UINT32_MAX)))
            throw std::runtime_error("codec range");
        put(x.data()+i*w,uint64_t(v),w);
    }
    return x;
}
inline bool patch(const Line &b,const Line &x, Bytes &out) {
    out.fill(0); uint64_t mask=0;unsigned k=0;
    for(unsigned i=0;i<64;i++) if(b[i]!=x[i]) {
        if(k==24) return false;
        mask |= uint64_t(1)<<i;out[8+k++]=b[i]^x[i];
    }
    put(out.data(),mask,8); return true;
}
inline Line unpatch(const Line &b,const Bytes &p) {
    uint64_t mask=word(p.data(),8);unsigned k=0;Line x=b;
    if(__builtin_popcountll(mask)>24) throw std::runtime_error("patch overflow");
    for(unsigned i=0;i<64;i++) if(mask&(uint64_t(1)<<i)) {
        if(!p[8+k]) throw std::runtime_error("noncanonical patch");
        x[i]^=p[8+k++];
    }
    for(unsigned i=8+k;i<32;i++) if(p[i]) throw std::runtime_error("patch padding");
    return x;
}
// Software acceleration of the same linear Hamming code, NOT a hardware
// table or a change to simulated ECC latency/area. Reference tests derive
// parity directly from bit positions, independently of these byte tables.
constexpr auto eccByteTables() {
    std::array<uint8_t,64> positions{};unsigned bit=0;
    for(unsigned pos=1;pos<=71;pos++)if(pos&(pos-1))positions[bit++]=uint8_t(pos);
    std::array<std::array<uint8_t,256>,8> tables{};
    for(unsigned lane=0;lane<8;lane++)for(unsigned value=0;value<256;value++) {
        uint8_t parity=0;unsigned overall=0;
        for(unsigned j=0;j<8;j++)if((value>>j)&1){parity^=positions[lane*8+j];overall^=1;}
        for(unsigned j=0;j<7;j++)overall^=(parity>>j)&1;
        tables[lane][value]=parity|uint8_t(overall<<7);
    }
    return tables;
}
inline constexpr auto EccBytes=eccByteTables();
// Shortened extended Hamming (72,64): positions 1..71, parity positions 1,2,..64.
inline uint8_t eccEncode(uint64_t x) {
    return EccBytes[0][uint8_t(x)]^EccBytes[1][uint8_t(x>>8)]^
        EccBytes[2][uint8_t(x>>16)]^EccBytes[3][uint8_t(x>>24)]^
        EccBytes[4][uint8_t(x>>32)]^EccBytes[5][uint8_t(x>>40)]^
        EccBytes[6][uint8_t(x>>48)]^EccBytes[7][uint8_t(x>>56)];
}
inline uint64_t eccDecode(uint64_t x,uint8_t check,uint64_t &corrected) {
    uint8_t expected=eccEncode(x);
    unsigned syndrome=(expected^check)&127;
    unsigned overall=__builtin_parityll(x)^__builtin_parity(check);
    if(syndrome && !overall) throw std::runtime_error("uncorrectable ECC");
    if(syndrome>71) throw std::runtime_error("invalid ECC syndrome");
    if(overall) {
        ++corrected;
        if(syndrome && (syndrome&(syndrome-1))) {
            unsigned bit=0;
            for(unsigned pos=1;pos<syndrome;pos++) if(pos&(pos-1)) ++bit;
            x ^= uint64_t(1)<<bit;
        }
    }
    return x;
}
struct Domain {
    Bytes bytes{}; std::array<uint8_t,4> ecc{};bool valid=false;
    void write(const Bytes &p) {bytes=p;valid=true;
        for(unsigned i=0;i<4;i++) ecc[i]=eccEncode(word(bytes.data()+8*i,8));}
    Bytes read(uint64_t &corrected) const {
        if(!valid) throw std::runtime_error("read invalid domain");
        Bytes p=bytes;
        for(unsigned i=0;i<4;i++) put(p.data()+8*i,
            eccDecode(word(p.data()+8*i,8),ecc[i],corrected),8);
        return p;
    }
};
} // namespace pact

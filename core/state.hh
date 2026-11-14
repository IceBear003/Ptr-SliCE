#pragma once
#include <array>
#include <vector>
#include <string>
#include <stdexcept>
#include <cstdint>
#include <limits>
namespace pact {
// Portable checkpoint encoding, NOT a memcpy of host objects / pointers.
// FNV-1a is accidental-corruption detection, not authentication/security.
inline uint64_t stateHash(const uint8_t *data,size_t size) {
    uint64_t h=14695981039346656037ULL;
    for(size_t i=0;i<size;i++)h=(h^data[i])*1099511628211ULL;return h;
}
class StateWriter {
    std::vector<uint8_t> data;
  public:
    explicit StateWriter(uint64_t kind){u64(0x3154455441544350ULL);u64(kind);u64(1);}
    void byte(uint8_t v){data.push_back(v);}
    void boolean(bool v){byte(v?1:0);}
    void u64(uint64_t v){for(unsigned i=0;i<8;i++)byte(uint8_t(v>>(8*i)));}
    template<size_t N>void raw(const std::array<uint8_t,N>&v){data.insert(data.end(),v.begin(),v.end());}
    void text(const std::string&s){u64(s.size());for(unsigned char c:s)byte(c);}
    std::vector<uint8_t> finish(){u64(stateHash(data.data(),data.size()));return data;}
};
class StateReader {
    const std::vector<uint8_t>&data;size_t cursor=0,limit;
  public:
    StateReader(const std::vector<uint8_t>&v,uint64_t kind):data(v),limit(v.size()>=8?v.size()-8:0){
        if(v.size()<32)throw std::runtime_error("truncated checkpoint state");
        uint64_t saved=0;for(unsigned i=0;i<8;i++)saved|=uint64_t(v[limit+i])<<(8*i);
        if(saved!=stateHash(v.data(),limit))throw std::runtime_error("checkpoint checksum mismatch");
        if(u64()!=0x3154455441544350ULL||u64()!=kind||u64()!=1)throw std::runtime_error("checkpoint format/version mismatch");
    }
    uint8_t byte(){if(cursor>=limit)throw std::runtime_error("truncated checkpoint field");return data[cursor++];}
    bool boolean(){auto v=byte();if(v>1)throw std::runtime_error("invalid checkpoint boolean");return v!=0;}
    uint64_t u64(){uint64_t v=0;for(unsigned i=0;i<8;i++)v|=uint64_t(byte())<<(8*i);return v;}
    unsigned integer(unsigned maximum=std::numeric_limits<unsigned>::max()){
        auto v=u64();if(v>maximum)throw std::runtime_error("checkpoint integer out of range");return unsigned(v);
    }
    template<size_t N>void raw(std::array<uint8_t,N>&v){for(auto &b:v)b=byte();}
    std::string text(unsigned maximum){auto n=integer(maximum);std::string s;s.reserve(n);for(unsigned i=0;i<n;i++)s+=char(byte());return s;}
    void end(){if(cursor!=limit)throw std::runtime_error("checkpoint trailing fields");}
};
inline std::string stateHex(const std::vector<uint8_t>&v){
    static const char digits[]="0123456789abcdef";std::string s;s.reserve(v.size()*2);
    for(auto b:v){s+=digits[b>>4];s+=digits[b&15];}return s;
}
inline std::vector<uint8_t> stateUnhex(const std::string&s){
    if(s.size()%2)throw std::runtime_error("odd checkpoint hex length");
    auto digit=[](char c)->unsigned{if(c>='0'&&c<='9')return c-'0';if(c>='a'&&c<='f')return c-'a'+10;
        throw std::runtime_error("invalid checkpoint hex digit");};
    std::vector<uint8_t> v;v.reserve(s.size()/2);
    for(size_t i=0;i<s.size();i+=2)v.push_back(uint8_t((digit(s[i])<<4)|digit(s[i+1])));return v;
}
}

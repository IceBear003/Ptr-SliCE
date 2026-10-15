#pragma once
#include "codec.hh"

namespace pact {
// Same 576-bit layout as pact_tbe_ram.sv: data[511:0], checks[575:512].
struct TbeWord {
    Line data{};std::array<uint8_t,8> ecc{};
    static TbeWord encode(const Line &bytes) {
        TbeWord value;value.data=bytes;
        for(unsigned i=0;i<8;i++)value.ecc[i]=eccEncode(word(bytes.data()+8*i,8));
        return value;
    }
    Line decode(uint64_t &corrected) const {
        Line bytes=data;
        for(unsigned i=0;i<8;i++)put(bytes.data()+8*i,eccDecode(word(data.data()+8*i,8),ecc[i],corrected),8);
        return bytes;
    }
    void flip(unsigned bit) {
        if(bit>=576)throw std::out_of_range("TBE codeword bit");
        if(bit<512)data[bit/8]^=uint8_t(1u<<(bit%8));
        else ecc[(bit-512)/8]^=uint8_t(1u<<(bit%8));
    }
};
class TbeRam {
  public:
    struct Input {
        unsigned readMask=0,writeMask=0;
        std::array<unsigned,4> readIndex{},writeIndex{};
        std::array<Line,4> writeData{};
    };
    struct Output {unsigned valid=0;std::array<TbeWord,4> words{};};
  private:
    unsigned slots;std::vector<TbeWord> storage;Output response;
  public:
    explicit TbeRam(unsigned count):slots(count),storage(4*count) {
        if(!count||count>64||(count&(count-1)))throw std::invalid_argument("TBE slots must be power-of-two 1..64");
    }
    // One accepted edge, four independent 1R/1W planes. Snapshot all reads
    // before changing any word; invalid indexes leave held read words intact.
    const Output &tick(const Input &input,bool reset=false) {
        if(reset){std::fill(storage.begin(),storage.end(),TbeWord{});response={};return response;}
        response.valid=0;
        for(unsigned p=0;p<4;p++)if((input.readMask&(1u<<p))&&input.readIndex[p]<slots) {
            response.words[p]=storage[p*slots+input.readIndex[p]];response.valid|=1u<<p;
        }
        for(unsigned p=0;p<4;p++)if((input.writeMask&(1u<<p))&&input.writeIndex[p]<slots)
            storage[p*slots+input.writeIndex[p]]=TbeWord::encode(input.writeData[p]);
        return response;
    }
    const Output &output() const {return response;}
    size_t encodedBytes() const {return size_t(4)*slots*72;}
    void inject(unsigned plane,unsigned slot,unsigned bit) {
        if(plane>=4||slot>=slots)throw std::out_of_range("TBE physical index");
        storage[plane*slots+slot].flip(bit);
    }
    void injectResponse(unsigned plane,unsigned bit) {
        if(plane>=4)throw std::out_of_range("TBE response plane");
        response.words[plane].flip(bit);
    }
};
}

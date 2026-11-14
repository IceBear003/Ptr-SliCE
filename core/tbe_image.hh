#pragma once
#include "manager.hh"

namespace pact {
enum class ImageSource : uint8_t {Mlc,Backing,Generated,Owner};
struct ImageDescriptor {
    Op op=Op::ReadH;uint8_t codec=15,victim=0;
    bool pair=true,delta=false;ReadPurpose purpose=ReadPurpose::Target;
    ImageSource source=ImageSource::Mlc;uint64_t address=0;
};
struct StoredImage {Line bytes{},control{};};
inline void validateDescriptor(const ImageDescriptor &d) {
    if((d.address&63)||(d.address>>48)||d.victim>1||unsigned(d.purpose)>2||unsigned(d.source)>3||
       (d.op!=Op::ReadS&&d.op!=Op::ReadH)||(d.codec>5&&d.codec!=15)||(d.pair&&d.delta)||
       (d.pair&&(d.op!=Op::ReadH||d.codec!=15))||(!d.pair&&d.codec==15)||
       (d.delta&&d.op!=Op::ReadH)||
       (d.purpose==ReadPurpose::Base&&(d.op!=Op::ReadH||d.pair||d.delta))||
       (d.source==ImageSource::Backing&&(d.purpose!=ReadPurpose::Target||!d.pair))||
       (d.source==ImageSource::Generated&&(d.purpose!=ReadPurpose::Target||!d.pair))||
       (d.source==ImageSource::Owner&&(d.purpose!=ReadPurpose::Victim||!d.pair)))
        throw std::runtime_error("invalid TBE image descriptor");
}
inline Line imageControl(Line prefix,const ImageDescriptor &d,uint8_t marker) {
    validateDescriptor(d);
    if(marker<0xb1||marker>0xb5)throw std::runtime_error("invalid image storage marker");
    std::fill(prefix.begin()+21,prefix.end(),0);
    prefix[29]=uint8_t(d.op);prefix[30]=d.codec;prefix[31]=d.pair|(d.delta<<1);
    prefix[32]=uint8_t(d.purpose);prefix[33]=d.victim;prefix[35]=marker;prefix[36]=1;
    put(prefix.data()+37,d.address,6);prefix[43]=uint8_t(d.source);
    return prefix;
}
inline StoredImage storeSense(const Line &prefix,const ImageDescriptor &d,const PhysicalImage &physical) {
    if(d.source!=ImageSource::Mlc)throw std::runtime_error("backing image cannot be an MLC sense");
    StoredImage out;out.control=imageControl(prefix,d,0xb1);
    if(d.op==Op::ReadS) {
        if(!physical.soft.valid)throw std::runtime_error("invalid sensed S domain");
        std::copy(physical.soft.bytes.begin(),physical.soft.bytes.end(),out.bytes.begin()+32);
        std::copy(physical.soft.ecc.begin(),physical.soft.ecc.end(),out.control.begin()+25);out.control[34]=2;
    }else {
        if(!physical.hard.valid||((d.pair||d.delta)&&!physical.soft.valid))throw std::runtime_error("invalid sensed H /pair domain");
        std::copy(physical.hard.bytes.begin(),physical.hard.bytes.end(),out.bytes.begin());
        std::copy(physical.hard.ecc.begin(),physical.hard.ecc.end(),out.control.begin()+21);out.control[34]=1;
        if(d.pair||d.delta) {
            std::copy(physical.soft.bytes.begin(),physical.soft.bytes.end(),out.bytes.begin()+32);
            std::copy(physical.soft.ecc.begin(),physical.soft.ecc.end(),out.control.begin()+25);out.control[34]|=2;
        }
    }
    return out;
}
inline ImageDescriptor imageDescriptor(const Line &control,uint8_t marker) {
    if(control[35]!=marker||control[36]!=1||control[31]>3||control[34]>3)
        throw std::runtime_error("invalid TBE image marker /flags");
    for(unsigned i=44;i<64;i++)if(control[i])throw std::runtime_error("TBE image padding");
    ImageDescriptor d;d.op=Op(control[29]);d.codec=control[30];d.pair=control[31]&1;d.delta=control[31]&2;
    d.purpose=ReadPurpose(control[32]);d.victim=control[33];d.address=word(control.data()+37,6);d.source=ImageSource(control[43]);
    validateDescriptor(d);
    if(marker!=0xb1)for(unsigned i=21;i<29;i++)if(control[i])throw std::runtime_error("logical image carries raw checks");
    if(marker!=0xb1&&marker!=0xb5&&control[34])throw std::runtime_error("logical image carries physical valid flags");
    if(marker==0xb3&&(!d.delta||d.source!=ImageSource::Mlc))throw std::runtime_error("expanded image is not an MLC delta");
    if(marker==0xb4&&d.purpose!=ReadPurpose::Base)throw std::runtime_error("patch is not relative to a frozen base");
    if(marker==0xb5&&(d.source!=ImageSource::Generated||!control[34]))throw std::runtime_error("invalid generated target mask");
    return d;
}
inline PhysicalImage restoreSense(const StoredImage &stored) {
    auto d=imageDescriptor(stored.control,0xb1);
    if(d.source!=ImageSource::Mlc||stored.control[34]!=(d.op==Op::ReadS?2:(d.pair||d.delta?3:1)))
        throw std::runtime_error("sensed domain mask mismatch");
    PhysicalImage out;out.hard.valid=stored.control[34]&1;out.soft.valid=stored.control[34]&2;
    std::copy_n(stored.bytes.begin(),32,out.hard.bytes.begin());std::copy_n(stored.bytes.begin()+32,32,out.soft.bytes.begin());
    std::copy_n(stored.control.begin()+21,4,out.hard.ecc.begin());std::copy_n(stored.control.begin()+25,4,out.soft.ecc.begin());
    if(!out.hard.valid) {
        if(out.hard.bytes!=Bytes{}||out.hard.ecc!=std::array<uint8_t,4>{})throw std::runtime_error("unused H snapshot is not zero");
    }
    if(!out.soft.valid) {
        if(out.soft.bytes!=Bytes{}||out.soft.ecc!=std::array<uint8_t,4>{})throw std::runtime_error("unused S snapshot is not zero");
    }
    return out;
}
}

#include "../core/codec.hh"
#include <iostream>
#include <iomanip>
#include <string>
int main() {
    std::string text;
    while(std::cin>>text) {
        if(text.size()!=128)return 2;pact::Line x;
        for(unsigned i=0;i<64;i++)x[i]=std::stoul(text.substr(2*i,2),nullptr,16);
        auto e=pact::encode(x);auto decoded=pact::decode(e.format,e.bytes.data());
        if(x!=decoded)return 3;
        std::cout<<std::dec<<unsigned(e.format)<<' ';
        for(unsigned i=0;i<e.length;i++)std::cout<<std::hex<<std::setw(2)<<std::setfill('0')<<unsigned(e.bytes[i]);
        std::cout<<'\n';
    }
}

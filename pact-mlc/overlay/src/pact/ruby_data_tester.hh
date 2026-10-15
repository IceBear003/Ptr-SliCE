#pragma once
#include "pact/ruby_data.hh"
#include "params/PactRubyDataTester.hh"
#include "sim/clocked_object.hh"
#include <array>
#include <map>
#include <string>
#include <vector>
namespace gem5 {
class PactRubyDataTester : public ClockedObject, public ruby::Consumer {
    using Image=std::array<uint8_t,64>;
    struct Op {Addr address;bool write,semantic,dirty;Image data;bool useCurrent=false;};
    PactRubyData *endpoint;std::string negative;
    std::map<Addr,Image> expected;std::vector<Op> program;
    EventFunctionWrapper event;
    std::ofstream wakeTrace;
    unsigned position=0,checks=0,done=0;uint64_t token=1;
    unsigned notifications=0;Tick burstRelease=0;
    bool pending=false,burst=false,burstSubmitted=false,negativeSubmitted=false;
    bool finished=false;
    std::array<Addr,8> burstAddresses{};std::array<uint64_t,8> burstTokens{};
    void check(bool value,const char *message);
    static Image seed(unsigned line,unsigned revision=0);
    static ruby::DataBlock block(const Image &bytes);
    void step();void finish();
  public:
    explicit PactRubyDataTester(const PactRubyDataTesterParams &p);
    void startup() override;
    void wakeup() override;
    void print(std::ostream &out) const override {out<<name();}
};
}

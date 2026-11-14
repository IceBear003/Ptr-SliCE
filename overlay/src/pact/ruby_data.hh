#pragma once
#include "../../../core/tbe_ram.hh"
#include "mem/packet.hh"
#include "mem/port.hh"
#include "mem/ruby/common/Consumer.hh"
#include "mem/ruby/common/DataBlock.hh"
#include "params/PactRubyData.hh"
#include "sim/clocked_object.hh"
#include <deque>
#include <fstream>
#include <memory>
#include <vector>
namespace gem5 {
// An asynchronous data API for the future Ruby LLC controller. NO resident
// address->DataBlock shadow. Each temporary record lives until caller retire.
class PactRubyData : public ClockedObject {
    enum class Phase {Free,QueuedWrite,WaitingWrite,DelayRead,QueuedRead,WaitingRead,QueuedRelease,WaitingRelease,Latching,Ready};
    struct State : Packet::SenderState {
        unsigned slot;uint64_t token;bool write,release;
        State(unsigned s,uint64_t t,bool w,bool r=false):slot(s),token(t),write(w),release(r){}
    };
    struct Frame {
        Addr address=0;uint64_t token=0;bool write=false,semantic=false,dirty=false,releasing=false;
        Phase phase=Phase::Free;PacketPtr packet=nullptr;pact::TbeWord data{};
        Tick accepted=0,ready=0;EventFunctionWrapper event;
        Frame(PactRubyData &owner,unsigned slot):event([&owner,slot]{owner.advance(slot);},
            owner.name()+".frame"+std::to_string(slot)){}
    };
    class DataPort : public RequestPort {
        PactRubyData &owner;
      public:
        DataPort(const std::string &n,PactRubyData &o):RequestPort(n),owner(o){}
        bool recvTimingResp(PacketPtr p) override {return owner.response(p);}
        void recvReqRetry() override;
    } port;
    std::vector<std::unique_ptr<Frame>> frames;
    std::deque<unsigned> sending;
    RequestorID requestor;bool blocked=false;
    bool commitForward=false;
    bool corruptNextReplyCommand=false;
    EventFunctionWrapper sendEvent;std::ofstream trace;
    ruby::Consumer *consumer=nullptr;
    uint64_t requests=0,retries=0,denied=0,corrected=0,completed=0;
    unsigned active=0,peak=0;
    bool submit(Addr address,uint64_t token,const ruby::DataBlock *bytes,bool semantic,bool dirty,bool release=false,bool cleanSupply=false);
    void queueRead(unsigned slot,bool cleanSupply=false);void send();bool response(PacketPtr packet);void advance(unsigned slot);
    Frame &find(Addr address,uint64_t token);
    void log(const char *phase,unsigned slot,const Frame &f);
    void wakeSend();Tick inputEdge(Tick arrival) const;
  public:
    explicit PactRubyData(const PactRubyDataParams &p);
    Port &getPort(const std::string &name,PortID id=InvalidPortID) override;
    void init() override;
    bool submitRead(Addr address,uint64_t token){return submit(address,token,nullptr,false,false);}
    bool submitCleanSupply(Addr address,uint64_t token){return submit(address,token,nullptr,false,false,false,true);}
    bool submitRelease(Addr address,uint64_t token){return submit(address,token,nullptr,false,false,true);}
    bool submitWrite(Addr address,uint64_t token,const ruby::DataBlock &data,bool semantic,bool dirty){
        return submit(address,token,&data,semantic,dirty);
    }
    bool ready(Addr address,uint64_t token) const;
    ruby::DataBlock getData(Addr address,uint64_t token);
    void retire(Addr address,uint64_t token);
    void bindConsumer(ruby::Consumer *value);
    void functionalWrite(Addr address,const ruby::DataBlock &data);
    // Simulator fault diagnostics, never used by placement or the protocol.
    void injectReadyBit(Addr address,uint64_t token,unsigned bit);
    void injectNextReplyCommand();
    unsigned inFlight() const {return active;}
    unsigned peakInFlight() const {return peak;}
    uint64_t requestRetries() const {return retries;}
    uint64_t deniedSubmissions() const {return denied;}
    uint64_t eccCorrections() const {return corrected;}
    uint64_t retiredTransactions() const {return completed;}
    DrainState drain() override;
};
}

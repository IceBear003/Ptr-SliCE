#pragma once
#include <algorithm>
#include <cstdint>
#include <numeric>
#include <stdexcept>
#include <vector>

namespace pact_cost {
// Cost proposal only: preserve gem5 LRU timestamp ordering and same-tick ties.
// One epoch and one touched-this-epoch bitmap per bank replace per-entry ticks.
// Rank groups encode timestamp equivalence classes, with tick zero as oldest.
class GroupedLRU {
    unsigned ways;
    std::vector<std::vector<unsigned>> rank;
    std::vector<bool> zero,touched;
    uint64_t epoch=0;
    void at(uint64_t tick) {
        if(tick<epoch)throw std::logic_error("LRU time reversed");
        if(tick!=epoch){std::fill(touched.begin(),touched.end(),false);epoch=tick;}
    }
    void remove(unsigned set,unsigned way) {
        auto &r=rank.at(set);auto old=r.at(way);
        unsigned highest=*std::max_element(r.begin(),r.end());bool remains=false;
        for(unsigned j=0;j<ways;++j)if(j!=way&&r[j]==old)remains=true;
        if(!remains){
            if(old==0)zero[set]=false;
            if(old==highest)touched[set]=false;
            for(unsigned j=0;j<ways;++j)if(j!=way&&r[j]>old)--r[j];
        }
    }
    unsigned next(unsigned set,unsigned way) const {
        unsigned largest=0;bool any=false;
        for(unsigned j=0;j<ways;++j)if(j!=way){largest=std::max(largest,rank[set][j]);any=true;}
        return any?largest+1:0;
    }
  public:
    GroupedLRU(unsigned sets,unsigned n):ways(n),rank(sets,std::vector<unsigned>(n)),zero(sets,true),touched(sets,true) {
        if(!sets||!n||n>32)throw std::invalid_argument("LRU geometry");
    }
    void touch(unsigned set,unsigned way,uint64_t tick) {
        at(tick);remove(set,way);
        if(tick==0){rank[set][way]=0;zero[set]=true;touched[set]=true;return;}
        unsigned n=next(set,way);
        rank[set][way]=touched[set]?n-1:n;touched[set]=true;
    }
    void invalidate(unsigned set,unsigned way,uint64_t tick) {
        at(tick);remove(set,way);
        if(!zero[set])for(unsigned j=0;j<ways;++j)if(j!=way)++rank[set][j];
        rank[set][way]=0;zero[set]=true;
        if(tick==0)touched[set]=true;
    }
    unsigned victim(unsigned set,const std::vector<unsigned> &candidates) const {
        if(candidates.empty())throw std::invalid_argument("No LRU candidates");
        unsigned v=candidates.front();
        for(auto c:candidates)if(rank.at(set).at(c)<rank[set][v])v=c;
        return v;
    }
    void verify(unsigned set,const std::vector<uint64_t> &ticks) const {
        const auto &r=rank.at(set);unsigned highest=*std::max_element(r.begin(),r.end());
        if(highest>=ways)throw std::logic_error("LRU rank overflow");
        for(unsigned k=0;k<=highest;++k)
            if(std::find(r.begin(),r.end(),k)==r.end())throw std::logic_error("LRU rank gap");
        for(unsigned i=0;i<ways;++i)for(unsigned j=0;j<ways;++j)
            if((r[i]<r[j])!=(ticks[i]<ticks[j])||(r[i]==r[j])!=(ticks[i]==ticks[j]))
                throw std::logic_error("LRU ordering or timestamp tie differs");
        if(zero[set]!=(std::find(ticks.begin(),ticks.end(),uint64_t(0))!=ticks.end()))throw std::logic_error("LRU zero group differs");
        bool current=std::find(ticks.begin(),ticks.end(),epoch)!=ticks.end();
        if(touched[set]!=current)throw std::logic_error("LRU current group differs");
    }
};
}

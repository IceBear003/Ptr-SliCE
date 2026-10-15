#include "../core/manager.hh"
#include <iostream>
#include <stdexcept>
using namespace pact;
int main(){
    Config c;c.banks=1;c.sets=1;c.ways=2;c.extra=0;c.predictor=false;c.delta=false;
    Manager m(c);unsigned checks=0;uint64_t tick=0;
    auto check=[&](bool ok){++checks;if(!ok)throw std::runtime_error("semantic / dirty invariant");};
    auto write=[&](uint64_t a,const Line&x,bool semantic,bool dirty){
        auto p=m.writePlan(a,x,tick,semantic,{},false,{}, {},nullptr,false,nullptr,false,dirty);
        m.run(p);tick+=p.cycles;auto found=m.lookup(a);check(bool(found));
        auto owner=found->second?m.tile(0,0,found->first).side:m.tile(0,0,found->first).main;
        check(m.load(a)==x);return owner;
    };
    Line x{};for(unsigned i=0;i<64;i++)x[i]=37*i+11;
    auto clean=write(0,x,false,false);check(!clean.dirty&&clean.writes==0);
    x[3]++;auto returned=write(0,x,false,true);check(returned.dirty&&returned.writes==0);
    x[9]++;auto rewritten=write(0,x,false,false);check(rewritten.dirty&&rewritten.writes==0);
    x[31]++;auto updated=write(0,x,true,true);check(updated.dirty&&updated.writes==1);
    auto before=m.saveState();bool rejected=false;
    try{m.writePlan(64,x,tick,true,{},false,{}, {},nullptr,false,nullptr,false,false);}
    catch(const std::invalid_argument&){rejected=true;}
    check(rejected&&before==m.saveState());
    std::cout<<"{\"status\":\"passed\",\"checks\":"<<checks<<",\"scope\":\"dirty owner return is not an application update\"}\n";
}

#include "../core/victim_drain.hh"
#include <iostream>
using namespace pact;
unsigned checks=0;
void check(bool yes){++checks;if(!yes)throw std::runtime_error("shared custody check");}
template<class F>void reject(F f){bool bad=false;try{f();}catch(const std::runtime_error&){bad=true;}check(bad);}
int main(){
 Line x{};x.fill(37);
 for(unsigned mask=1;mask<256;mask++)for(bool dirty:{false,true}){
  VictimDrain d;VictimDrain::Resident r;r.address=64;r.sharers=mask;r.dirty=dirty;r.notifyDirectory=true;r.dataOnly=true;
  unsigned chosen=0;while(!(mask&(1u<<chosen)))++chosen;check(r.custodian()==chosen);
  d.begin(1,{r});check(d.repliesComplete(1));check(d.canDestroy(1));
  reject([&]{d.image(1,64);});reject([&]{d.arrayData(1,64,x);});
  reject([&]{d.ownerData(1,64,chosen,x,dirty);});reject([&]{d.handoff(1,64,true);});reject([&]{d.cleanNotification(1,64,true);});
  for(unsigned c=0;c<8;c++)if(mask&(1u<<c))reject([&]{d.invalidateAck(1,64,c);});
  d.retire(1);reject([&]{d.canDestroy(1);});
  // The ordinary path still requires every actual ACK and real dirty image.
  r.dataOnly=false;d.begin(2,{r});check(!d.canDestroy(2));
  for(unsigned c=0;c<8;c++)if(mask&(1u<<c))d.invalidateAck(2,64,c);
  check(d.repliesComplete(2));check(!d.canDestroy(2));
  if(dirty){d.arrayData(2,64,x);check(d.image(2,64)==x);check(d.handoff(2,64,true));}
  else check(d.cleanNotification(2,64,true));
  check(d.canDestroy(2));d.retire(2);
 }
 VictimDrain d;VictimDrain::Resident r;r.dataOnly=true;r.notifyDirectory=true;
 reject([&]{d.begin(3,{r});});r.sharers=3;r.retained=true;reject([&]{d.begin(3,{r});});
 r.retained=false;r.notifyDirectory=false;reject([&]{d.begin(3,{r});});
 std::cout<<"{\"status\":\"passed\",\"checks\":"<<checks<<",\"all_nonempty_8_core_masks\":255,\"scope\":\"pure responsibility contract, not SLICC or timing proof\"}\n";
}

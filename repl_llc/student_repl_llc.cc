#include "student_repl_llc.h"
#include "block.h"
#include <algorithm>

namespace {
int group(uint32_t md) {return (md&0xffffffccu)==0xc3000000u ? int(((md>>4)&3)*4+(md&3)) : -1;}
bool sampled(unsigned s){return (s&31)==((s>>5)&31);}
}
long student_repl_llc::find_victim(uint32_t,uint64_t,long set,const champsim::cache_block* lines,
    champsim::address,champsim::address,access_type) {
  if(set<0 || set>=16384) return 0;
  const unsigned base=unsigned(set)*12;
  // At fill time metadata still belongs to the victim. Resolve the last fresh
  // insertion on the next replacement lookup, from the now-resident block.
  const unsigned pf=pending(set);
  if(pf && pf<=12 && lines[pf-1].valid) {
    const int g=group(lines[pf-1].pf_metadata);
    if(g>=0) put(base+pf-1,score[g]>=4 ? 1 : score[g]<=-4 ? 3 : 2);
  }
  mark(set,0);
  unsigned way=0;
  for(unsigned w=0;w<12;++w) {
    if(!lines[w].valid) return w;
    if(age(base+w)>age(base+way)) way=w;
  }
  const unsigned bump=3-age(base+way);
  if(bump) for(unsigned w=0;w<12;++w) put(base+w,age(base+w)+bump);
  if(sampled(set)) {
    auto& state=sample[(set/32)*12+way];
    const int g=group(lines[way].pf_metadata);
    if(state && g>=0) score[g]=std::clamp(int(score[g])+(state==2 ? 1 : -1),-8,8);
    state=0;
  }
  return way;
}
void student_repl_llc::replacement_cache_fill(uint32_t,long set,long way,champsim::address,
    champsim::address,champsim::address,access_type type) {
  if(set<0 || set>=16384 || way<0 || way>=12) return;
  put(set*12+way,2); // neutral fallback, including untagged prefetches
  if(type==access_type::PREFETCH) mark(set,way+1);
  else if(pending(set)==unsigned(way+1)) mark(set,0);
  if(sampled(set)) sample[(set/32)*12+way]=type==access_type::PREFETCH;
}
void student_repl_llc::update_replacement_state(uint32_t,long set,long way,champsim::address,
    champsim::address,champsim::address,access_type type,uint8_t hit) {
  if(!hit || set<0 || set>=16384 || way<0 || way>=12 ||
      (type!=access_type::LOAD && type!=access_type::RFO)) return;
  put(set*12+way,0);
  if(pending(set)==unsigned(way+1)) mark(set,0);
  if(sampled(set)) {
    auto& state=sample[(set/32)*12+way];if(state) state=2;
  }
}
static_assert(sizeof(student_repl_llc)<=65536,"LLC storage");

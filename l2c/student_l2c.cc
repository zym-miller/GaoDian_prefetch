#include "student_l2c.h"
#include "dpc_api.h"
#include <algorithm>
#include <iostream>

uint32_t student_l2c::hash(uint64_t x) {
  x ^= x >> 32; x *= 0x9e3779b97f4a7c15ULL;
  return static_cast<uint32_t>(x ^ (x >> 33));
}
uint32_t student_l2c::source(unsigned id) const {
  return 0xc3000000u | ((intern_->cpu & 3u)<<4) | id;
}
void student_l2c::schedule(uint64_t line,unsigned owner,int d) {
  const auto& t=tracks[owner%tracks.size()];
  if (!t.valid || t.count<2 || (hash(t.pc)&65535)!=owner || t.stride!=d ||
      !d || (line>>6)!=(t.line>>6)) return;
  const int origin=int(t.line&63), pos=int(line&63), gap=pos-origin;
  if(gap%d || gap/d<0 || gap/d>8) return;
  auto& j=jobs[owner%jobs.size()];
  const int limit=origin+(t.count>=3 ? 16 : 8)*d;
  const int start=pos+d;
  if(j.d==d && j.owner==owner && j.page==(line>>6) && (j.next-start)*d>0)
    j.limit=limit;
  else j={line>>6,ticks+64,static_cast<uint16_t>(owner),start,limit,d};
  // Hints may advance the start but cannot extend the demand-relative limit.
  j.deadline=ticks+64;
}
void student_l2c::prefetcher_cycle_operate() {
  ++ticks;
  if(get_dram_bw()>=11 || intern_->get_mshr_occupancy_ratio()>=0.5) {
    for(auto& j:jobs) j.d=0;
    return;
  }
  for(unsigned i=0;i<jobs.size();++i) {
    auto& j=jobs[cursor++%jobs.size()];
    if(!j.d) continue;
    const auto& t=tracks[j.owner%tracks.size()];
    if(ticks>j.deadline || !t.valid || (hash(t.pc)&65535)!=j.owner ||
       (t.line>>6)!=j.page || t.stride!=j.d || t.count<2) {j.d=0;continue;}
    Page* page=nullptr;
    for(auto& p:pages[hash(j.page)%pages.size()]) if(p.valid && p.number==j.page) page=&p;
    if(!page) {j.d=0;continue;}
    const int pos=j.next;
    if(pos<0 || pos>=64 || (pos-j.limit)*j.d>0) {j.d=0;continue;}
    const auto bit=uint64_t{1}<<pos;
    if(!((page->seen|page->upper|page->issued)&bit)) {
      if(!prefetch_line(champsim::address{((j.page<<6)+pos)<<6},true,source(0))) return;
      page->issued|=bit; if(!intern_->warmup) ++relay_issued;
    }
    j.next+=j.d;return;
  }
}
student_l2c::Page& student_l2c::visit(uint64_t number) {
  const unsigned idx=hash(number)%pages.size();
  auto& set=pages[idx];
  for (auto& p:set) if(p.valid && p.number==number) return p;
  Page* dst=nullptr;
  for(auto& p:set) if(!p.valid) {dst=&p;break;}
  if(!dst) {dst=&set[page_rr[idx]];page_rr[idx]=(page_rr[idx]+1)%4;}
  retire(*dst); *dst={};dst->valid=true;dst->number=number;
  return *dst;
}
student_l2c::Pattern* student_l2c::pattern(uint64_t key,bool allocate) {
  const unsigned idx=hash(key)%history.size();
  auto& set=history[idx];
  for(auto& p:set) if(p.samples && p.key==key) return &p;
  if(!allocate) return nullptr;
  Pattern* dst=nullptr;
  for(auto& p:set) if(!p.samples) {dst=&p;break;}
  if(!dst) {dst=&set[history_rr[idx]];history_rr[idx]^=1;}
  *dst={};dst->key=key;return dst;
}
void student_l2c::retire(const Page& p) {
  if (!use_footprint || !p.valid) return;
  for (unsigned half=0; half<2; ++half) {
    const auto& r = p.regions[half];
    if (!r.open) continue;
    auto& h = *pattern(r.key,true);
    h.previous=h.last; h.last=static_cast<uint32_t>(p.seen >> (32*half));
    if(r.second<32) {
      const uint64_t key=((r.key & 0x1fffffU)<<5)|r.second;
      auto& c=conditional[hash(key)%conditional.size()];
      c.common=(c.valid && c.key==key) ? c.last & h.last : 0;
      c.last=h.last;c.key=key;c.valid=true;
    }
    h.samples=std::min(2,int(h.samples)+1);
  }
}
uint32_t student_l2c::prefetcher_cache_operate(champsim::address addr,champsim::address ip,
    bool, bool, access_type type,uint32_t md) {
  const uint64_t line=addr.to<uint64_t>() >> 6, page=line >> 6;
  const unsigned pos=line & 63, half=pos/32, shift=32*half;
  const uint64_t bit=uint64_t{1} << pos;
  if (type == access_type::PREFETCH) {
    // Upper traffic cannot train demand patterns or evict a demand recorder.
    Page* active=nullptr;
    for(auto& p:pages[hash(page)%pages.size()])
      if(p.valid && p.number==page) {p.upper|=bit;active=&p;break;}
    if(get_dram_bw()>=11 || intern_->get_mshr_occupancy_ratio()>=0.5) return md;
    const unsigned owner=(md>>8)&65535;
    const int step=int(md&255)-64;
    if((md>>24)==0xa1) schedule(line,owner,step);
    if((md>>24)==0xa2 && step && int(pos%32)-step>=0 && int(pos%32)-step<32) {
      const unsigned origin=int(pos%32)-step;
      const uint64_t key=((uint64_t{owner}<<5 | origin)<<5)|(pos%32);
      auto& c=conditional[hash(key)%conditional.size()];
      if(c.valid && c.key==key) {
        uint64_t mask=uint64_t{c.common & ~(1u<<origin) & ~(1u<<(pos%32))}<<shift;
        if(active) mask &= ~(active->seen|active->upper|active->issued);
        if(mask) {
          const unsigned dst=__builtin_ctzll(mask);
          const auto target=(page<<6)+dst;
          auto& prior=recent_delta[hash(target)%recent_delta.size()];
          if(prior!=target+1 && prefetch_line(champsim::address{target<<6},true,source(2))) {
            prior=target+1;if(active) active->issued|=uint64_t{1}<<dst;
            if(!intern_->warmup) ++delta_issued;
          }
        }
      }
    }
    return md;
  }
  if (type!=access_type::LOAD) return md;
  auto& p=visit(page);
  const uint64_t pc=ip.to<uint64_t>();
  auto& r=p.regions[half];
  if (use_footprint && !r.open) {
    r.open=true; r.key=(uint64_t{hash(pc)} << 5) | (pos & 31);
  } else if(r.second==32 && (pos%32)!=(r.key&31)) r.second=pos%32;
  p.seen |= bit;
  auto& t=tracks[hash(pc)%tracks.size()];
  uint64_t stream=0;
  int d=0;
  if (use_stride) {
    if (!t.valid || t.pc!=pc || (t.line>>6)!=page) {
      t={}; t.valid=true; t.pc=pc; t.line=line;
    } else if (t.line!=line) {
      d=int(pos)-int(t.line & 63);
      if (d!=t.stride) { t.stride=d; t.count=0; t.has_head=false; }
      t.count=std::min(3,int(t.count)+1); t.line=line;
      if (t.count>=2)
        for (int step=1;step<=12;++step) {
          const int dst=int(pos)+step*d;
          if (dst<0 || dst>=64) break;
          if (t.has_head && (d>0 ? dst<=int(t.head&63) : dst>=int(t.head&63))) continue;
          stream |= uint64_t{1} << dst;
        }
    }
  }
  const auto* h=pattern(r.key,false);
  const uint32_t both=h && h->samples>=2 ? h->last & h->previous : 0;
  const uint32_t either=h && h->samples>=2 ? h->last | h->previous : 0;
  const uint64_t strong=uint64_t{both}<<shift,weak=uint64_t{either & ~both}<<shift;
  const uint64_t exclude=p.seen|p.issued|p.upper;
  const bool roi=!intern_->warmup;
  if (roi) masked+=__builtin_popcountll((stream|strong|weak)&exclude);
  const double occ=intern_->get_mshr_occupancy_ratio();
  if (occ>=0.75) { if (roi) ++stopped; return md; }
  const bool roomy=occ<0.5 && get_dram_bw()<11;
  if (roi && !roomy) ++tight;
  if(roomy && stream) schedule(line,hash(pc)&65535,d);
  const bool compatible=(static_cast<uint32_t>(p.seen>>shift) & ~either)==0;
  const uint64_t fp=strong | (roomy && compatible ? weak : 0);
  const uint64_t joint=stream & fp;
  if (roi) {
    proposed[0]+=__builtin_popcountll(stream & ~fp & ~exclude);
    proposed[1]+=__builtin_popcountll(fp & ~stream & ~exclude);
    proposed[2]+=__builtin_popcountll(joint & ~exclude);
  }
  unsigned slots=roomy ? 4 : 1;
  const std::array<uint64_t,4> bands={joint,stream & ~joint,strong & ~stream,fp & ~strong & ~stream};
  for (unsigned b=0;b<bands.size();++b) {
    uint64_t todo=bands[b] & ~exclude;
    while (slots && todo) {
      const uint64_t below=(bit-1)&todo, above=todo & ~(bit|(bit-1));
      const int lo=below ? 63-__builtin_clzll(below) : -128;
      const int hi=above ? __builtin_ctzll(above) : 128;
      const int dst=int(pos)-lo < hi-int(pos) ? lo : hi;
      const uint64_t flag=uint64_t{1} << dst, target=(page<<6)+dst;
      if (!prefetch_line(champsim::address{target<<6},true,source(b==0 ? 3 : b==1 ? 0 : 1))) return md;
      p.issued |= flag; todo &= ~flag; --slots;
      if (roi) ++accepted[b<2 ? (b==0 ? 2 : 0) : 1];
      if ((flag&stream) && (!t.has_head || (d>0 ? target>t.head : target<t.head))) {
        t.has_head=true; t.head=target;
      }
    }
  }
  return md;
}
void student_l2c::prefetcher_final_stats() {
  std::cout<<"COMPASS_L2 proposed="<<proposed[0]<<","<<proposed[1]<<","<<proposed[2]
    <<" issued="<<accepted[0]<<","<<accepted[1]<<","<<accepted[2]<<" masked="<<masked
    <<" relay="<<relay_issued<<" delta="<<delta_issued<<" tight="<<tight<<" stopped="<<stopped<<'\n';
}
static_assert(sizeof(student_l2c)<=32768,"L2 storage");

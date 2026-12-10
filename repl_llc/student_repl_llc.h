#pragma once
#include "champsim.h"
#include "modules.h"
#include <array>
#include <cstdint>
class student_repl_llc : public champsim::modules::replacement {
public:
  using replacement::replacement;
  long find_victim(uint32_t,uint64_t,long,const champsim::cache_block*,champsim::address,champsim::address,access_type);
  void replacement_cache_fill(uint32_t,long,long,champsim::address,champsim::address,champsim::address,access_type);
  void update_replacement_state(uint32_t,long,long,champsim::address,champsim::address,champsim::address,access_type,uint8_t);
private:
  std::array<uint8_t,49152> ages{};
  std::array<uint8_t,8192> fresh{}; // last speculative way+1 per set
  std::array<uint8_t,6144> sample{}; // 0 non-PF, 1 not reused, 2 reused
  std::array<int8_t,16> score{};
  unsigned age(unsigned i) const {return (ages[i/4]>>(2*(i%4)))&3;}
  void put(unsigned i,unsigned v) {unsigned sh=2*(i%4);ages[i/4]=(ages[i/4]&~(3u<<sh))|(v<<sh);}
  unsigned pending(unsigned s) const {return (fresh[s/2]>>(4*(s%2)))&15;}
  void mark(unsigned s,unsigned v) {unsigned sh=4*(s%2);fresh[s/2]=(fresh[s/2]&~(15u<<sh))|(v<<sh);}
};

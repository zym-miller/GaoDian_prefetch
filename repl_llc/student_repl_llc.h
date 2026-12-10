#pragma once

#include "modules.h"
#include <array>
#include <cstdint>

class student_repl_llc : public champsim::modules::replacement {
public:
  using replacement::replacement;
  long find_victim(uint32_t, uint64_t, long set, const champsim::cache_block* blocks,
                   champsim::address, champsim::address, access_type type);
  void replacement_cache_fill(uint32_t cpu, long set, long way, champsim::address, champsim::address,
                              champsim::address, access_type type);
  void update_replacement_state(uint32_t, long set, long way, champsim::address, champsim::address,
                                champsim::address, access_type type, uint8_t hit);

private:
  static constexpr long ways = 12;
  // Four 2-bit re-reference predictions per byte. An unused way starts at age 3.
  struct Ages {
    std::array<uint8_t, 3> packed{255,255,255};
    unsigned get(unsigned way) const;
    void put(unsigned way, unsigned value);
  };
  std::array<Ages, 16384> sets{};
  std::array<unsigned short, 4> selector{512,512,512,512};
  unsigned insert_count = 0;
  // Recent LLC hits saved a read from DRAM or absorbed an upper-level writeback.
  uint8_t hits = 0;
  uint8_t write_hits = 0;
  bool favor_dirty() const { return hits >= 16 && 2 * write_hits >= hits; }
  void observe_hit(access_type type);
  unsigned demand_age(uint32_t cpu, long set);
};

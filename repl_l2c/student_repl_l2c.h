#pragma once
#include "cache.h"
#include "modules.h"
#include <array>
#include <cstdint>

class student_repl_l2c : public champsim::modules::replacement {
public:
  using replacement::replacement;
  long find_victim(uint32_t, uint64_t, long, const champsim::cache_block*, champsim::address,
                   champsim::address, access_type);
  void replacement_cache_fill(uint32_t, long, long, champsim::address, champsim::address,
                              champsim::address, access_type);
  void update_replacement_state(uint32_t, long, long, champsim::address, champsim::address,
                                champsim::address, access_type, uint8_t);

private:
  static constexpr unsigned sets = 2048, ways = 16;
  std::array<uint16_t, sets> used{};
  std::array<uint8_t, sets / 2> hands{};
};

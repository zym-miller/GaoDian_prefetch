#ifndef STUDENT_L2C_H
#define STUDENT_L2C_H

#include <array>
#include <cstdint>

#include "champsim.h"
#include "dpc_api.h"
#include "modules.h"

class student_l2c : public champsim::modules::prefetcher
{
public:
  using prefetcher::prefetcher;

  struct TrackerEntry {
    uint64_t ip_tag = 0;
    uint64_t last_cl = 0;
    int32_t stride = 0;
    uint8_t conf = 0;
    bool valid = false;
  };

  static constexpr std::size_t kEntries = 256;
  std::array<TrackerEntry, kEntries> table_{};

  void prefetcher_initialize();
  uint32_t prefetcher_cache_operate(champsim::address addr, champsim::address ip,
                                    uint8_t cache_hit, bool useful_prefetch,
                                    access_type type, uint32_t metadata_in);
  uint32_t prefetcher_cache_fill(champsim::address addr, long set, long way,
                                 uint8_t prefetch, champsim::address evicted_addr,
                                 uint32_t metadata_in);
  void prefetcher_cycle_operate();
  void prefetcher_final_stats();
};

#endif

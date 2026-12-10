#pragma once

#include "modules.h"
#include <array>
#include <cstdint>

class student_l1d : public champsim::modules::prefetcher {
public:
  using prefetcher::prefetcher;
  uint32_t prefetcher_cache_operate(champsim::address addr, champsim::address ip,
                                    bool hit, bool useful_prefetch, access_type type, uint32_t metadata);

private:
  // Zero last_line_plus_one marks an empty slot, including when physical line zero is legal.
  struct Stride {
    uint64_t pc = 0;
    uint64_t last_line_plus_one = 0;
    int step = 0;
    unsigned repeats = 0;
    unsigned late = 0; // Consecutive misses on targets previously requested for L1.
  };
  struct Page {
    uint64_t number = 0;
    uint64_t waiting_for_demand = 0; // Accepted L1-fill requests not yet demanded.
    uint64_t unavailable = 0; // Demand accesses and accepted L1 prefetches.
  };
  std::array<Stride, 128> strides{};
  std::array<Page, 64> pages{};

  Stride& observe_stride(uint64_t pc, uint64_t line);
  bool issue(Page& page, int target, bool fill_l1);
};

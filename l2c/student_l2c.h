#pragma once

#include "modules.h"
#include <array>
#include <cstdint>

class student_l2c : public champsim::modules::prefetcher {
public:
  using prefetcher::prefetcher;
  uint32_t prefetcher_cache_operate(champsim::address addr, champsim::address ip,
                                    bool hit, bool useful, access_type type, uint32_t metadata);

private:
  struct Page {
    uint64_t number = 0;
    uint64_t signature = 0;
    uint64_t demanded = 0;
    uint64_t prefetched = 0;
  };
  struct History {
    uint64_t signature = 0;
    uint64_t latest = 0;
    uint64_t preceding = 0;
    uint64_t corroborated = 0; // Latest footprint, confirmed by either of the preceding two.
  };
  std::array<Page, 256> active{};
  std::array<History, 512> history{};
  void begin_visit(Page& page, uint64_t number, uint64_t signature);
};

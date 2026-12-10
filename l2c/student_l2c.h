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
  struct Pattern {
    uint64_t tag = 0;
    uint64_t low = 0, high = 0; // Bit planes of 64 independent 2-bit saturating counters.
    void train(uint64_t key, uint64_t seen);
  };
  struct Page {
    uint64_t number = 0, pc = 0;
    uint64_t demanded = 0, claimed_elsewhere = 0, issued = 0;
    unsigned first = 0;
    uint64_t key() const { return pc ^ (uint64_t(first) * 65); }
  };
  std::array<Page, 256> active{};
  std::array<Pattern, 512> exact{};
  std::array<Pattern, 128> relative{};
  unsigned tested = 0, consumed = 0;
  void retire(const Page& page);
};

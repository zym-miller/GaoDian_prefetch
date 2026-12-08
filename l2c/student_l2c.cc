#include "student_l2c.h"
#include "cache.h"

#include <algorithm>
#include <cstdlib>

void student_l2c::prefetcher_initialize() {}

uint32_t student_l2c::prefetcher_cache_operate(champsim::address addr, champsim::address ip,
                                               uint8_t cache_hit, bool useful_prefetch,
                                               access_type type, uint32_t metadata_in)
{
  (void)cache_hit;
  (void)useful_prefetch;
  (void)type;

  const uint64_t cl_addr = addr.to<uint64_t>() >> LOG2_BLOCK_SIZE;
  const uint64_t ip_val = ip.to<uint64_t>();
  const std::size_t idx = ip_val % kEntries;
  const uint64_t tag = (ip_val / kEntries) & 0xffffULL;

  auto& e = table_[idx];
  if (e.valid && e.ip_tag == tag) {
    const int64_t diff = static_cast<int64_t>(cl_addr) - static_cast<int64_t>(e.last_cl);
    if (diff != 0 && std::abs(diff) <= 64) {
      const int32_t d = static_cast<int32_t>(diff);
      if (d == e.stride) {
        if (e.conf < 3) e.conf++;
      } else {
        e.stride = d;
        e.conf = 1;
      }

      if (e.conf >= 2) {
        const uint8_t bw = get_dram_bw(); // 0..15
        const int degree = (bw >= 12) ? 1 : (bw >= 8 ? 2 : 3);
        const double mshr_ratio = intern_->get_mshr_occupancy_ratio();
        for (int k = 1; k <= degree; ++k) {
          const int64_t pf_cl = static_cast<int64_t>(cl_addr) + static_cast<int64_t>(e.stride) * k;
          if (pf_cl <= 0) break;
          // Stay within 4KB physical page at L2C
          if ((static_cast<uint64_t>(pf_cl) >> (LOG2_PAGE_SIZE - LOG2_BLOCK_SIZE)) !=
              (cl_addr >> (LOG2_PAGE_SIZE - LOG2_BLOCK_SIZE))) {
            break;
          }
          const bool fill_l2 = (mshr_ratio < 0.75);
          prefetch_line(champsim::address{static_cast<uint64_t>(pf_cl) << LOG2_BLOCK_SIZE}, fill_l2, metadata_in);
        }
      }
    }
    e.last_cl = cl_addr;
  } else {
    e.ip_tag = tag;
    e.last_cl = cl_addr;
    e.stride = 0;
    e.conf = 0;
    e.valid = true;
  }

  return metadata_in;
}

uint32_t student_l2c::prefetcher_cache_fill(champsim::address addr, long set, long way,
                                            uint8_t prefetch, champsim::address evicted_addr,
                                            uint32_t metadata_in)
{
  (void)addr;
  (void)set;
  (void)way;
  (void)prefetch;
  (void)evicted_addr;
  return metadata_in;
}

void student_l2c::prefetcher_cycle_operate() {}
void student_l2c::prefetcher_final_stats() {}

#ifndef STUDENT_REPL_LLC_H
#define STUDENT_REPL_LLC_H

/*
 * Prefetch-Aware SRRIP replacement policy example for LLC.
 *
 * To enable this module in your submission:
 * 1. In submission.json, set:
 *      "replacements": {
 *        "L1D": { "module": "default" },
 *        "L2C": { "module": "default" },
 *        "LLC": { "module": "student_repl_llc" }
 *      }
 * 2. In storage_budget.json, declare the LLC RRPV table (combined with any LLC prefetcher <= 65536 B):
 *      "LLC": {
 *        "tables": [
 *          { "name": "llc_rrpv", "entries": 196608, "bits_per_entry": 2 }
 *        ],
 *        "total_bytes": 49152
 *      }
 *    (4C LLC has 16384 sets * 12 ways = 196608 lines; 2 bits/line = 49152 B.)
 */

#include <cstdint>
#include <vector>

#include "champsim.h"
#include "modules.h"

class student_repl_llc : public champsim::modules::replacement
{
public:
  using replacement::replacement;

  static constexpr uint8_t kMaxRRPV = 3;

  void initialize_replacement();
  long find_victim(uint32_t triggering_cpu, uint64_t instr_id, long set,
                   const champsim::cache_block* current_set, champsim::address ip,
                   champsim::address full_addr, access_type type);
  void replacement_cache_fill(uint32_t triggering_cpu, long set, long way,
                              champsim::address full_addr, champsim::address ip,
                              champsim::address victim_addr, access_type type);
  void update_replacement_state(uint32_t triggering_cpu, long set, long way,
                                champsim::address full_addr, champsim::address ip,
                                champsim::address victim_addr, access_type type,
                                uint8_t hit);
  void replacement_final_stats();

private:
  uint32_t num_sets_ = 0;
  uint32_t num_ways_ = 0;
  std::vector<uint8_t> rrpv_packed_{};

  void ensure_initialized();
  uint8_t get_rrpv(long set, long way) const;
  void set_rrpv(long set, long way, uint8_t val);
};

#endif

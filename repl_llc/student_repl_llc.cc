#include "student_repl_llc.h"
#include "cache.h"

#include <algorithm>

void student_repl_llc::ensure_initialized()
{
  if (!rrpv_packed_.empty()) {
    return;
  }
  num_sets_ = intern_->get_num_sets();
  num_ways_ = intern_->get_num_ways();
  const std::size_t total_lines = static_cast<std::size_t>(num_sets_) * num_ways_;
  const std::size_t packed_bytes = (total_lines + 3U) / 4U;
  // Initialize all 2-bit RRPVs to kMaxRRPV (0xFF packs four 3s per byte)
  rrpv_packed_.assign(packed_bytes, 0xffU);
}

uint8_t student_repl_llc::get_rrpv(long set, long way) const
{
  const std::size_t idx = static_cast<std::size_t>(set) * num_ways_ + static_cast<std::size_t>(way);
  return (rrpv_packed_[idx >> 2U] >> ((idx & 3U) * 2U)) & 0x3U;
}

void student_repl_llc::set_rrpv(long set, long way, uint8_t val)
{
  const std::size_t idx = static_cast<std::size_t>(set) * num_ways_ + static_cast<std::size_t>(way);
  const std::size_t shift = (idx & 3U) * 2U;
  const uint8_t mask = static_cast<uint8_t>(~(0x3U << shift));
  rrpv_packed_[idx >> 2U] = static_cast<uint8_t>((rrpv_packed_[idx >> 2U] & mask) | ((val & 0x3U) << shift));
}

void student_repl_llc::initialize_replacement()
{
  rrpv_packed_.clear();
  ensure_initialized();
}

long student_repl_llc::find_victim(uint32_t triggering_cpu, uint64_t instr_id, long set,
                                   const champsim::cache_block* current_set, champsim::address ip,
                                   champsim::address full_addr, access_type type)
{
  (void)triggering_cpu;
  (void)instr_id;
  (void)ip;
  (void)full_addr;
  (void)type;

  ensure_initialized();

  uint8_t max_seen = 0;
  for (uint32_t w = 0; w < num_ways_; ++w) {
    max_seen = std::max(max_seen, get_rrpv(set, static_cast<long>(w)));
  }
  if (max_seen < kMaxRRPV) {
    const uint8_t delta = static_cast<uint8_t>(kMaxRRPV - max_seen);
    for (uint32_t w = 0; w < num_ways_; ++w) {
      set_rrpv(set, static_cast<long>(w), static_cast<uint8_t>(get_rrpv(set, static_cast<long>(w)) + delta));
    }
  }

  // Among kMaxRRPV candidates, prefer evicting unconsumed prefetches (especially low-priority metadata)
  long low_pf_victim = -1;
  long any_pf_victim = -1;
  long fallback_victim = 0;
  bool found_fallback = false;

  for (uint32_t w = 0; w < num_ways_; ++w) {
    const long way = static_cast<long>(w);
    if (get_rrpv(set, way) != kMaxRRPV) {
      continue;
    }
    if (!found_fallback) {
      fallback_victim = way;
      found_fallback = true;
    }
    // Note: block.prefetch is true only for prefetches issued by THIS level (LLC).
    // Upper-level (e.g. L2C) prefetches can still pass non-zero pf_metadata (e.g. bit 0 = high priority).
    if (current_set[way].prefetch || current_set[way].pf_metadata != 0U) {
      if (any_pf_victim < 0) {
        any_pf_victim = way;
      }
      if ((current_set[way].pf_metadata & 0x1U) == 0U && low_pf_victim < 0) {
        low_pf_victim = way;
      }
    }
  }

  if (low_pf_victim >= 0) {
    return low_pf_victim;
  }
  if (any_pf_victim >= 0) {
    return any_pf_victim;
  }
  return fallback_victim;
}

void student_repl_llc::replacement_cache_fill(uint32_t triggering_cpu, long set, long way,
                                              champsim::address full_addr, champsim::address ip,
                                              champsim::address victim_addr, access_type type)
{
  (void)triggering_cpu;
  (void)full_addr;
  (void)ip;
  (void)victim_addr;

  ensure_initialized();

  if (way < 0 || static_cast<uint32_t>(way) >= num_ways_) {
    return;
  }
  if (access_type{type} == access_type::WRITE || access_type{type} == access_type::PREFETCH) {
    // Insert writebacks and prefetches with distant re-reference prediction
    set_rrpv(set, way, kMaxRRPV);
  } else {
    // Insert demand fills with standard SRRIP long re-reference prediction
    set_rrpv(set, way, kMaxRRPV - 1U);
  }
}

void student_repl_llc::update_replacement_state(uint32_t triggering_cpu, long set, long way,
                                                champsim::address full_addr, champsim::address ip,
                                                champsim::address victim_addr, access_type type,
                                                uint8_t hit)
{
  (void)triggering_cpu;
  (void)full_addr;
  (void)ip;
  (void)victim_addr;

  ensure_initialized();

  if (!hit || way < 0 || static_cast<uint32_t>(way) >= num_ways_) {
    return;
  }
  const access_type at{type};
  if (at == access_type::WRITE) {
    set_rrpv(set, way, kMaxRRPV - 1U);
  } else if (at == access_type::PREFETCH) {
    const uint8_t cur = get_rrpv(set, way);
    set_rrpv(set, way, std::min<uint8_t>(cur, kMaxRRPV - 1U));
  } else {
    // Demand hit promotes line to MRU (RRPV = 0)
    set_rrpv(set, way, 0);
  }
}

void student_repl_llc::replacement_final_stats() {}

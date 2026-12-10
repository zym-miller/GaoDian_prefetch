#include "student_repl_llc.h"
#include <algorithm>
#include <cstddef>
#include "dpc_api.h"

unsigned student_repl_llc::Ages::get(unsigned way) const
{
  return (packed[way / 4] >> (2 * (way % 4))) & 3u;
}

void student_repl_llc::Ages::put(unsigned way, unsigned value)
{
  auto& group = packed[way / 4];
  const unsigned shift = 2 * (way % 4);
  group = static_cast<uint8_t>((group & ~(3u << shift)) | (value << shift));
}

long student_repl_llc::find_victim(uint32_t, uint64_t, long set, const champsim::cache_block* blocks,
                                   champsim::address, champsim::address, access_type type)
{
  const auto& ages = sets[static_cast<std::size_t>(set)];
  if (type == access_type::PREFETCH) {
    for (unsigned way = 0; way < ways; ++way)
      if (ages.get(way) == 3 && !blocks[way].dirty) return way;
    return ways;
  }
  const bool prefer_clean = favor_dirty() && get_dram_bw() >= 8;
  unsigned victim = 0;
  for (unsigned way = 1; way < ways; ++way) {
    const auto age = ages.get(way);
    const auto oldest = ages.get(victim);
    if (age > oldest || (age == oldest && prefer_clean && blocks[victim].dirty && !blocks[way].dirty))
      victim = way;
  }
  return victim;
}

unsigned student_repl_llc::demand_age(uint32_t cpu, long set)
{
  // Same 10-bit selector and 1-in-32 BRRIP insertion as the course DRRIP.
  auto& score = selector[cpu];
  const auto category = get_set_sample_category(set);
  if (category == 0 && score > 0) --score;
  if (category == 1 && score < 1023) ++score;
  const bool bimodal = category == 0 || (category != 1 && score >= 512);
  if (!bimodal) return 2;
  insert_count = (insert_count + 1) % 32;
  return insert_count == 0 ? 2 : 3;
}

void student_repl_llc::replacement_cache_fill(uint32_t cpu, long set, long way, champsim::address,
                                              champsim::address, champsim::address, access_type type)
{
  if (way == ways) return; // A bypass does not age resident lines.
  auto& ages = sets[static_cast<std::size_t>(set)];
  const unsigned slot = static_cast<unsigned>(way);
  const unsigned delta = 3 - ages.get(slot);
  if (delta != 0) {
    for (unsigned w = 0; w < ways; ++w)
      ages.put(w, std::min(3u, ages.get(w) + delta));
  }
  unsigned age = 3;
  if (type == access_type::WRITE) age = 2;
  else if (type != access_type::PREFETCH) age = demand_age(cpu, set);
  ages.put(slot, age);
}

void student_repl_llc::observe_hit(access_type type)
{
  if (hits == 64) {
    hits /= 2;
    write_hits /= 2;
  }
  ++hits;
  if (type == access_type::WRITE) ++write_hits;
}

void student_repl_llc::update_replacement_state(uint32_t, long set, long way, champsim::address, champsim::address,
                                                champsim::address, access_type type, uint8_t hit)
{
  if (!hit) return;
  observe_hit(type);
  auto& ages = sets[static_cast<std::size_t>(set)];
  const auto slot = static_cast<unsigned>(way);
  if (type == access_type::PREFETCH) {
    const unsigned old = ages.get(slot);
    if (old > 1) ages.put(slot, old - 1);
  } else {
    ages.put(slot, type == access_type::WRITE && !favor_dirty() ? 2u : 0u);
  }
}

static_assert(sizeof(student_repl_llc) <= 49176, "LLC storage declaration");

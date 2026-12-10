#include "student_repl_llc.h"
#include <algorithm>
#include <cstddef>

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
  unsigned victim = 0;
  for (unsigned way = 0; way < ways; ++way) {
    if (type == access_type::PREFETCH) {
      if (ages.get(way) == 3 && !blocks[way].dirty)
        return way;
    } else if (ages.get(way) > ages.get(victim)) {
      victim = way;
    }
  }
  return type == access_type::PREFETCH ? ways : static_cast<long>(victim);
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

void student_repl_llc::update_replacement_state(uint32_t, long set, long way, champsim::address, champsim::address,
                                                champsim::address, access_type type, uint8_t hit)
{
  if (hit && type != access_type::PREFETCH)
    sets[static_cast<std::size_t>(set)].put(static_cast<unsigned>(way), type == access_type::WRITE ? 2u : 0u);
}

static_assert(sizeof(student_repl_llc) <= 49176, "LLC storage declaration");

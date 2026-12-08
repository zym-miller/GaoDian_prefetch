#include "student_repl_l2c.h"

namespace {
bool is_demand(access_type type) {
  return type == access_type::LOAD || type == access_type::RFO || type == access_type::TRANSLATION;
}
}

long student_repl_l2c::find_victim(uint32_t, uint64_t, long set, const champsim::cache_block* lines,
                                   champsim::address, champsim::address, access_type type) {
  const unsigned start = (hands[set / 2] >> (4 * (set % 2))) & 15u;
  for (unsigned way = 0; way < ways; ++way)
    if (!lines[way].valid)
      return way;
  for (unsigned i = 0; i < ways; ++i) {
    const unsigned way = (start + i) % ways;
    if (!(used[set] & (1u << way)))
      return way;
  }
  // A speculative fill need not displace a full set of demand-referenced lines.
  return type == access_type::PREFETCH ? ways : start;
}

void student_repl_l2c::replacement_cache_fill(uint32_t, long set, long way, champsim::address,
                                               champsim::address, champsim::address, access_type type) {
  if (way < 0 || way >= ways)
    return;
  auto& mask = used[set];
  if (mask == UINT16_MAX)
    mask = 0;
  const auto bit = static_cast<uint16_t>(1u << way);
  if (is_demand(type))
    mask |= bit;
  else
    mask &= static_cast<uint16_t>(~bit);
  const unsigned shift = 4 * (set % 2);
  auto& packed = hands[set / 2];
  packed = static_cast<uint8_t>((packed & ~(15u << shift)) | (((way + 1) % ways) << shift));
}

void student_repl_l2c::update_replacement_state(uint32_t, long set, long way, champsim::address,
                                                 champsim::address, champsim::address, access_type type, uint8_t hit) {
  if (hit && way >= 0 && way < ways && is_demand(type))
    used[set] |= static_cast<uint16_t>(1u << way);
}

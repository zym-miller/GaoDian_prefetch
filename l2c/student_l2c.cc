#include "student_l2c.h"
#include "cache.h"
#include "dpc_api.h"

namespace {
constexpr unsigned line_bytes = 64;
constexpr unsigned lines_per_page = 64;
uint64_t fold(uint64_t key) { return key ^ (key >> 7) ^ (key >> 17); }

// Call with a nonempty mask that excludes the trigger. Ties go forward.
unsigned nearest(uint64_t mask, unsigned offset)
{
  const uint64_t below = mask & ((uint64_t{1} << offset) - 1);
  const uint64_t above = mask & ~below;
  if (!below) return unsigned(__builtin_ctzll(above));
  if (!above) return 63u - unsigned(__builtin_clzll(below));
  const unsigned left = 63u - unsigned(__builtin_clzll(below));
  const unsigned right = unsigned(__builtin_ctzll(above));
  return offset - left < right - offset ? left : right;
}
}

void student_l2c::begin_visit(Page& page, uint64_t number, uint64_t signature)
{
  if (page.demanded != 0) {
    auto& record = history[fold(page.signature) % history.size()];
    const bool matches = record.signature == page.signature;
    const uint64_t previous = matches ? record.latest : 0;
    const uint64_t older = matches ? record.preceding : 0;
    const uint64_t corroborated = page.demanded & (previous | older);
    record = {page.signature, page.demanded, previous, corroborated};
  }
  page = {number, signature, 0, 0};
}

uint32_t student_l2c::prefetcher_cache_operate(champsim::address addr, champsim::address ip,
                                               bool hit, bool useful, access_type type, uint32_t metadata)
{
  const uint64_t line = addr.to<uint64_t>() / line_bytes;
  const uint64_t number = line / lines_per_page;
  const unsigned offset = unsigned(line % lines_per_page);
  const uint64_t bit = uint64_t{1} << offset;
  auto& page = active[fold(number) % active.size()];

  // Seeing an upstream prefetch can suppress a duplicate. It cannot start or train a visit.
  if (type == access_type::PREFETCH) {
    if (page.number == number && page.demanded != 0)
      page.prefetched |= bit;
    return metadata;
  }
  if (type != access_type::LOAD && type != access_type::RFO)
    return metadata;

  if (page.demanded == 0 || page.number != number) {
    const uint64_t signature = ip.to<uint64_t>() ^ (uint64_t(offset) * (lines_per_page + 1));
    begin_visit(page, number, signature);
  }
  page.demanded |= bit;
  if ((hit && !useful) || (page.demanded & (page.demanded - 1)) == 0)
    return metadata;

  const unsigned bw = get_dram_bw();
  if (bw >= 12 || intern_->get_mshr_occupancy_ratio() >= 0.5)
    return metadata;
  const auto& record = history[fold(page.signature) % history.size()];
  if (record.signature != page.signature)
    return metadata;

  // Under pressure the last two completed visits must agree.
  const uint64_t predicted = (bw < 8) ? record.corroborated : (record.latest & record.preceding);
  if (!(predicted & bit)) return metadata;
  uint64_t candidates = predicted & ~(page.demanded | page.prefetched);
  const unsigned degree = bw < 8 ? 2 : 1;
  for (unsigned i = 0; i < degree && candidates != 0; ++i) {
    const unsigned target = nearest(candidates, offset);
    const uint64_t target_line = number * lines_per_page + target;
    if (!prefetch_line(champsim::address{target_line * line_bytes}, true, 0))
      break;
    const uint64_t accepted = uint64_t{1} << target;
    page.prefetched |= accepted;
    candidates &= ~accepted;
  }
  return metadata;
}

static_assert(sizeof(student_l2c) <= 24584, "L2C storage declaration");

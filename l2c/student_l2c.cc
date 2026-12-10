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
// Shift only within the mask. Clipped relative offsets cannot wrap around the page.
uint64_t shift_mask(uint64_t mask, int shift)
{
  return shift >= 0 ? mask << shift : mask >> -shift;
}
}

void student_l2c::Pattern::train(uint64_t key, uint64_t seen)
{
  if (tag != key) {
    *this = {key, seen, 0};
    return;
  }
  // Carry when increasing from an odd value, borrow when decreasing from an even one.
  const uint64_t up = seen & ~(high & low);
  const uint64_t down = ~seen & (high | low);
  high ^= (up & low) | (down & ~low);
  low ^= up | down;
}

void student_l2c::retire(const Page& page)
{
  exact[fold(page.key()) % exact.size()].train(page.key(), page.demanded);
  // Position 32 represents the first demand. Adjacent starts can share a relative footprint.
  auto& fallback = relative[fold(page.pc) % relative.size()];
  fallback.train(page.pc, shift_mask(page.demanded, 32 - int(page.first)));

  // Evaluate completed page visits: every accepted L2 target contributes at most once.
  if (tested >= 64 && page.issued != 0) {
    tested /= 2;
    consumed /= 2;
  }
  tested += unsigned(__builtin_popcountll(page.issued));
  consumed += unsigned(__builtin_popcountll(page.demanded & page.issued));
}

uint32_t student_l2c::prefetcher_cache_operate(champsim::address addr, champsim::address ip,
                                               bool hit, bool useful, access_type type, uint32_t metadata)
{
  const uint64_t line = addr.to<uint64_t>() / line_bytes;
  const uint64_t number = line / lines_per_page;
  const unsigned offset = unsigned(line % lines_per_page);
  const uint64_t bit = uint64_t{1} << offset;
  auto& page = active[fold(number) % active.size()];
  // Upper-level prefetches and write allocations can claim a target. Only LOAD trains the read footprint.
  if (type == access_type::PREFETCH || type == access_type::RFO) {
    if (page.demanded && page.number == number) page.claimed_elsewhere |= bit;
    return metadata;
  }
  if (type != access_type::LOAD)
    return metadata;
  if (!page.demanded || page.number != number) {
    if (page.demanded) retire(page);
    page = {number, ip.to<uint64_t>(), 0, 0, 0, offset};
  }
  page.demanded |= bit;
  if (hit && !useful) return metadata;

  const unsigned bw = get_dram_bw();
  if (bw >= 12 || intern_->get_mshr_occupancy_ratio() >= 0.5) return metadata;
  const bool cautious = tested >= 32 && 2 * consumed < tested;
  const bool confirmed = (page.demanded & (page.demanded - 1)) != 0;
  const auto& record = exact[fold(page.key()) % exact.size()];
  const uint64_t unavailable = page.demanded | page.claimed_elsewhere | page.issued;
  uint64_t candidates = 0;
  unsigned degree = 1;
  if (record.tag == page.key()) {
    // With no confirming access, probe only a saturated offset and only on a quiet bus.
    const bool strict = cautious || !confirmed;
    const uint64_t pattern = strict ? record.high & record.low : record.high;
    if ((pattern & bit) && (confirmed || (!cautious && bw < 8))) {
      candidates = pattern & ~unavailable;
      if (confirmed && !cautious && bw < 8) degree = 2;
    }
  }
  if (!candidates && confirmed && !cautious && bw < 8) {
    const auto& fallback = relative[fold(page.pc) % relative.size()];
    const uint64_t pattern = shift_mask(fallback.high & fallback.low, int(page.first) - 32);
    if (fallback.tag == page.pc && (pattern & bit)) {
      candidates = pattern & ~unavailable;
      degree = 1;
    }
  }
  for (unsigned i = 0; i < degree && candidates; ++i) {
    const unsigned target = nearest(candidates, offset);
    const uint64_t target_line = number * lines_per_page + target;
    if (!prefetch_line(champsim::address{target_line * line_bytes}, true, 0)) break;
    const uint64_t accepted = uint64_t{1} << target;
    page.issued |= accepted;
    candidates &= ~accepted;
  }
  return metadata;
}

static_assert(sizeof(student_l2c) <= 27664, "L2 storage declaration");

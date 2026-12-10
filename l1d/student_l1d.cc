#include "student_l1d.h"

#include "cache.h"
#include "dpc_api.h"
#include <algorithm>
#include <cstdlib>

namespace {
// LabPref uses 64-byte lines and 4 KiB physical pages at all three levels.
constexpr int line_bytes = 64;
constexpr int lines_per_page = 64;

uint64_t bit(int offset) { return uint64_t{1} << offset; }

// Mix higher address bits into the low bits used to index the small direct-mapped tables.
uint64_t fold(uint64_t key) { return key ^ (key >> 7) ^ (key >> 17); }
}

student_l1d::Stride& student_l1d::observe_stride(uint64_t pc, uint64_t line)
{
  auto& stream = strides[fold(pc) % strides.size()];
  if (stream.last_line_plus_one == 0 || stream.pc != pc) {
    stream = {pc, line + 1, 0, 0, 0};
    return stream;
  }

  const uint64_t previous = stream.last_line_plus_one - 1;
  stream.last_line_plus_one = line + 1;
  if (line / lines_per_page != previous / lines_per_page) {
    // Carry a trained step only if a real demand lands at the expected wrapped offset.
    // Physical page numbers need not be consecutive.
    const int next = int(previous % lines_per_page) + stream.step;
    if (stream.repeats >= 2 && (next < 0 || next >= lines_per_page)
        && (next + lines_per_page) % lines_per_page == int(line % lines_per_page))
      return stream;
    stream.step = 0;
    stream.repeats = 0;
    stream.late = 0;
  } else if (line != previous) {
    const int delta = int(line % lines_per_page) - int(previous % lines_per_page);
    if (delta != stream.step) stream.late = 0;
    stream.repeats = (delta == stream.step) ? std::min(3u, stream.repeats + 1) : 1;
    stream.step = delta;
  }
  return stream;
}

bool student_l1d::issue(Page& page, int target, bool fill_l1)
{
  const uint64_t mask = bit(target);
  const uint64_t line = page.number * lines_per_page + unsigned(target);
  if (!prefetch_line(champsim::address{line * line_bytes}, fill_l1, 0))
    return false;
  page.unavailable |= mask;
  if (fill_l1) page.waiting_for_demand |= mask;
  return true;
}

uint32_t student_l1d::prefetcher_cache_operate(champsim::address addr, champsim::address ip,
                                               bool hit, bool useful_prefetch, access_type type, uint32_t metadata)
{
  if (type != access_type::LOAD)
    return metadata;
  const uint64_t line = addr.to<uint64_t>() / line_bytes;
  const uint64_t number = line / lines_per_page;
  const int offset = int(line % lines_per_page);
  auto& stream = observe_stride(ip.to<uint64_t>(), line);
  auto& page = pages[fold(number) % pages.size()];
  if (page.number != number)
    page = {number, 0, 0};
  if (page.waiting_for_demand & bit(offset)) {
    if (stream.repeats >= 2)
      stream.late = hit ? 0u : std::min(2u, stream.late + 1);
    page.waiting_for_demand &= ~bit(offset);
  }
  page.unavailable |= bit(offset);
  if (hit && !useful_prefetch)
    return metadata;

  const unsigned bw = get_dram_bw(); // 0..15, in sixteenths of peak bandwidth.
  const double mshr = intern_->get_mshr_occupancy_ratio();
  const bool busy = bw >= 12;
  if (bw == 15 || (busy && mshr >= 0.75))
    return metadata;
  // A busy L1 can ask L2 to hold the data without reserving a new L1 MSHR.
  const bool fill_l1 = mshr < 0.5;
  if (stream.repeats < (busy ? 3u : 2u))
    return metadata;
  const bool spare = bw < 8 && fill_l1;
  const int room = stream.step > 0 ? lines_per_page - 1 - offset : offset;
  const int horizon = busy ? 1 : (spare && stream.late == 2 ? 8 : 4);
  const int lead = std::min(horizon, room / std::abs(stream.step));
  if (lead == 0) return metadata;

  // Advance the far end of the stream. With spare capacity, also close the nearest hole.
  const int far = offset + lead * stream.step;
  if (!(page.unavailable & bit(far))) {
    if (!issue(page, far, fill_l1) || !spare)
      return metadata;
  }
  if (!spare) return metadata;
  for (int k = 1; k < lead; ++k) {
    const int near = offset + k * stream.step;
    if (!(page.unavailable & bit(near))) {
      issue(page, near, fill_l1);
      break;
    }
  }
  return metadata;
}

static_assert(sizeof(student_l1d) <= 5640, "Update the storage declaration if the layout changes");

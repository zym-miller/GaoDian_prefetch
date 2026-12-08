#include "student_l1d.h"
#include "nano_feedback.h"
#include "dpc_api.h"
#include <algorithm>
#include <cmath>
#include <iostream>

uint32_t student_l1d::hash(uint64_t x) {
  x ^= x >> 32;
  x *= 0x9e3779b97f4a7c15ull;
  return static_cast<uint32_t>(x ^ (x >> 33));
}
uint64_t student_l1d::cycle() const {
  return static_cast<uint64_t>(intern_->current_time.time_since_epoch() /
                               intern_->clock_period);
}
void student_l1d::arbitrate() {
  if (NUM_CPUS != 1)
    return;
  auto now = cycle();
  if (now - epoch < 65536)
    return;
  auto count = static_cast<uint64_t>(
      get_retired_insts(static_cast<uint8_t>(intern_->cpu)));
  double ipc =
      static_cast<double>(count - retired) / static_cast<double>(now - epoch);
  epoch = now;
  retired = count;
  if (trial) {
    if (ipc > baseline_ipc)
      incumbent = choice;
    choice = incumbent;
  } else {
    baseline_ipc = ipc;
    if (next == incumbent)
      next = (next + 1) % 8;
    choice = next;
    next = (next + 1) % 8;
  }
  trial = !trial;
}
void student_l1d::train(const Pending &p, uint64_t delay) {
  auto key = p.pc_key;
  const unsigned ways = NUM_CPUS == 1 ? 32 : 8;
  const unsigned set = key % (512 / ways);
  const uint16_t pc = static_cast<uint16_t>((key >> 8) % 2047) + 1;
  auto &row = rows[key % rows.size()];
  if (row.pc != key || row.observations == 0) {
    row = {};
    row.pc = key;
  }
  if (row.observations == 63) {
    row.observations /= 2;
    for (auto &d : row.offsets)
      d.weight /= 2;
  }
  ++row.observations;
  std::array<int16_t, 16> seen{};
  unsigned candidates = 0;
  for (unsigned j = 0; j < ways && candidates < seen.size(); ++j) {
    auto &h = history[set * ways + (heads[set] + ways - 1 - j) % ways];
    auto age = static_cast<uint16_t>(p.time - h.time);
    if (h.pc != pc || age < delay || age >= 32768)
      continue;
    int32_t delta =
        static_cast<int32_t>((p.tagged_line - 1) & 0xffffff) - static_cast<int32_t>(h.line);
    if (!delta || std::abs(delta) > 2047 ||
        std::find(seen.begin(), seen.begin() + candidates, delta) !=
            seen.begin() + candidates)
      continue;
    seen[candidates++] = static_cast<int16_t>(delta);
    auto d = std::find_if(row.offsets.begin(), row.offsets.end(), [=](auto a) {
      return a.weight && a.distance == delta;
    });
    if (d == row.offsets.end()) {
      d = std::min_element(row.offsets.begin(), row.offsets.end(),
                           [](auto a, auto b) { return a.weight < b.weight; });
      if (d->weight >= 2)
        continue;
      *d = {static_cast<int16_t>(delta), 0};
    }
    ++d->weight;
  }
}
int student_l1d::update(Stream &s, uint64_t line) {
  auto diff = static_cast<int64_t>(line) - static_cast<int64_t>(s.last);
  if (!s.last || !diff || std::abs(diff) > 2047) {
    s = {line, 0, 0};
    return 0;
  }
  if (diff == s.stride)
    s.confidence = std::min(7u, s.confidence + 1);
  else {
    s.stride = static_cast<int32_t>(diff);
    s.confidence = 1;
  }
  s.last = line;
  return s.confidence >= 2 ? s.stride : 0;
}
bool student_l1d::issue(uint64_t line, int64_t delta, bool here, unsigned engine,
                     unsigned &left) {
  if (!left || !delta || backoff)
    return false;
  const int64_t target = static_cast<int64_t>(line) + delta;
  if (target <= 0 || static_cast<uint64_t>(target) > (UINT64_MAX >> 6))
    return false;
  const auto target_line = static_cast<uint64_t>(target);
  if ((target_line >> 6) != (line >> 6))
    return false;
  if (regular_phase) {
    const auto &ways = resident[target_line % resident.size()];
    const auto tag = static_cast<uint8_t>(1 + hash(target_line / resident.size()) % 255);
    if (std::find(ways.begin(), ways.end(), tag) != ways.end())
      return false;
  }
  auto &rec = recent[hash(target_line) % recent.size()];
  here = here && intern_->get_mshr_occupancy() < (regular_phase && engine == 5 ? 16u : 10u);
  // A far prediction staged in L2 may subsequently be promoted to L1.
  if (rec.engine && rec.line == static_cast<uint64_t>(target) &&
      (!here || rec.l1_fill))
    return false;
  if (engine == 2 && attempts[0] > 32 && good[0] * 4 < attempts[0] &&
      (cycle() & 7u))
    return false;
  if (engine == 4 && attempts[1] > 32 && good[1] * 4 < attempts[1] &&
      (cycle() & 7u))
    return false;
  if (!prefetch_line(champsim::address{static_cast<uint64_t>(target) << 6},
                     here, regular_phase ? nano_feedback::regular_stream : 0u))
    return false;
  --left;
  ++n_issued;
  rec = {static_cast<uint64_t>(target), static_cast<uint8_t>(engine), here};
  if (engine == 2 || engine == 4) {
    unsigned i = engine == 4;
    if (++attempts[i] >= 512) {
      attempts[i] /= 2;
      good[i] /= 2;
    }
  }
  return true;
}
void student_l1d::lookahead(uint64_t line, uint32_t pc_key) {
  constexpr unsigned degree = 4;
  auto &stream = pc_streams[pc_key % pc_streams.size()];
  if (!stream.last || stream.tag != pc_key) {
    stream = {line, pc_key, 0, 0};
    return;
  }
  const int64_t delta = static_cast<int64_t>(line) - static_cast<int64_t>(stream.last);
  if (!delta)
    return;
  // Tile resets interrupt a scan. Track how many page boundaries it has crossed.
  if (delta < -32 || delta > 64)
    stream.crossed_pages = 0;
  else if (delta > 0 && (stream.last >> 6) != (line >> 6))
    stream.crossed_pages = static_cast<uint8_t>(std::min<int>(31, stream.crossed_pages + 1));
  stream.last = line;
  const auto stride = static_cast<int16_t>(std::abs(delta) <= 64 ? delta : 0);
  if (stride == stream.stride) {
    stream.confidence = static_cast<uint8_t>(std::min<unsigned>(7, stream.confidence + 1));
  } else {
    stream.stride = stride;
    stream.confidence = 1;
  }
  const bool regular = stride != 0 && std::abs(stride) <= 4 && stream.confidence >= 7;
  regular_steps += regular;
  // The 8-bit counter wraps after 256 distinct-line transitions.
  if (++observed_steps == 0) {
    regular_phase = regular_steps >= 32;
    regular_steps = 0;
  }
  if (!stride || stream.confidence < 2)
    return;
  const bool extend = regular_phase && stream.confidence >= 5;
  const bool double_line = extend && stride == 2 && latency >= 32;
  if (double_line && stream.crossed_pages < 6)
    return;
  int distance = 12;
  if (double_line)
    distance = 32;
  else if (extend && std::abs(stride) == 1)
    distance = 64;
  unsigned left = degree;
  for (int step = distance; step < distance + static_cast<int>(degree); ++step)
    issue(line, step * stride, true, 5, left);
  if (extend) {
    unsigned far_slot = 1;
    issue(line, 2 * distance * stride, false, 5, far_slot);
  }
}
uint32_t student_l1d::prefetcher_cache_operate(champsim::address addr,
                                            champsim::address ip, bool hit,
                                            bool useful, access_type type,
                                            uint32_t metadata) {
  if (type != access_type::LOAD)
    return metadata;
  arbitrate();
  auto line = addr.to<uint64_t>() >> 6, pc = ip.to<uint64_t>(), now = cycle();
  auto key = hash(pc);
  auto &rec = recent[hash(line) % recent.size()];
  if (rec.line == line) {
    if (rec.engine == 2 || rec.engine == 4)
      ++good[rec.engine == 4];
    rec = {};
  }
  if (!hit) {
    auto &p = pending[hash(line) % pending.size()];
    if (p.tagged_line != line + 1)
      p = {line + 1, now, key};
  }
  const auto &pc_stream = pc_streams[key % pc_streams.size()];
  const bool changed_line = pc_stream.tag != key || pc_stream.last != line;
  const bool filtered_history = regular_phase;
  if (filtered_history && useful && latency >= 1)
    train({line + 1, now, key}, static_cast<uint64_t>(latency));
  if (filtered_history ? (changed_line && (!hit || useful)) : !hit) {
    unsigned ways = NUM_CPUS == 1 ? 32 : 8, set = key % (512 / ways);
    history[set * ways + heads[set]] = {
        static_cast<uint32_t>(line & 0xffffff), static_cast<uint16_t>(now),
        static_cast<uint16_t>(((key >> 8) % 2047) + 1)};
    heads[set] = static_cast<uint8_t>((heads[set] + 1) % ways);
  }
  lookahead(line, key);
  if (filtered_history && hit && !useful)
    return metadata;
  unsigned left = latency > 350 ? 1 : 2 + (choice % 4);
  auto &row = rows[key % rows.size()];
  const Delta *best = nullptr;
  if (row.pc == key && row.observations >= 3) {
    for (auto &d : row.offsets)
      if (d.weight >= 2 && 4u * d.weight >= row.observations &&
          (!best || d.weight > best->weight))
        best = &d;
    if (best) {
      issue(line, best->distance, 2u * best->weight >= row.observations,
            best->weight * 2u >= row.observations ? 1 : 4, left);
      if (!pollution && !backoff)
        for (int k = 2; k <= 3 + 2 * (choice / 4) && left; ++k)
          if (issue(line, k * best->distance, false, 4, left))
            ++n_deep;
      for (auto &d : row.offsets)
        if (&d != best && d.weight >= 2 && 4u * d.weight >= row.observations)
          issue(line, d.distance, 2u * d.weight >= row.observations,
                2u * d.weight >= row.observations ? 1 : 4, left);
    }
  }
  int stream = update(load_stream, line);
  auto &page = pages[(line >> 6) % pages.size()];
  if ((page.last >> 6) != (line >> 6))
    page = {};
  int local = update(page, line);
  if (get_dram_bw() < 12) {
    issue(line, stream, true, 2, left);
    issue(line, local, true, 3, left);
  }
  return metadata;
}
uint32_t student_l1d::prefetcher_cache_fill(champsim::address addr, long set, long way,
                                         uint8_t prefetch, champsim::address,
                                         uint32_t metadata) {
  nano_feedback::feedback_from_l2(metadata, pollution, backoff);
  auto line = addr.to<uint64_t>() >> 6;
  auto &p = pending[hash(line) % pending.size()];
  if (set >= 0 && static_cast<std::size_t>(set) < resident.size() &&
      way >= 0 && static_cast<std::size_t>(way) < resident.front().size())
    resident[static_cast<std::size_t>(set)][static_cast<std::size_t>(way)] =
        static_cast<uint8_t>(1 + hash(line / resident.size()) % 255);
  if (p.tagged_line == line + 1) {
    auto delay = cycle() - p.time;
    latency = latency > 0
                  ? 0.9375 * latency + 0.0625 * static_cast<double>(delay)
                  : static_cast<double>(delay);
    train(p, delay);
    p.tagged_line = 0;
  } else if (!prefetch && get_dram_bw() < 12) {
    unsigned left = 1;
    issue(line, update(store_stream, line), true, 2, left);
  }
  return metadata;
}
void student_l1d::prefetcher_final_stats() {
  std::cout << "student_l1d cpu=" << intern_->cpu << " issued=" << n_issued
            << " deep=" << n_deep << '\n';
}

// The complete fixed-size object includes predictor state, counters and ABI
// padding.
static_assert(sizeof(student_l1d) <= 8 * 1024, "LabPref storage limit");

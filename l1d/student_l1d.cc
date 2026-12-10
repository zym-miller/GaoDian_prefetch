#include "student_l1d.h"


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
uint32_t student_l1d::prefetcher_cache_operate(champsim::address addr, champsim::address ip,
    bool hit, bool useful, access_type type, uint32_t md) {
  if (type != access_type::LOAD) return md;
  const uint64_t line = addr.to<uint64_t>() >> 6, now = cycle();
  const auto pc = hash(ip.to<uint64_t>());
  auto& consumed = recent[hash(line) % recent.size()];
  if (consumed == line+1) consumed = 0;
  if (!hit) {
    auto& p = pending[hash(line) % pending.size()];
    if (p.tagged_line != line+1) p = {line+1, now, pc};
  }
  if (useful) train({line+1,now,pc}, latency);
  if (!hit || useful) {
    const unsigned ways = NUM_CPUS == 1 ? 32 : 8, set = pc % (512/ways);
    history[set*ways + heads[set]] = {static_cast<uint32_t>(line & 0xffffff),
        static_cast<uint16_t>(now), static_cast<uint16_t>(((pc >> 8) % 2047)+1)};
    heads[set] = (heads[set]+1) % ways;
  }

  auto& s = streams[pc % streams.size()];
  int offset = 0;
  bool regular = false;
  if (!s.pace || s.pc != pc || (s.last >> 6) != (line >> 6)) {
    s = {line,now,pc,16,0,0};
  } else if (s.last != line) {
    const int d = int(line & 63)-int(s.last & 63);
    const unsigned dt = std::clamp<uint64_t>(now-s.time,1,1024);
    s.pace = (s.stride == d) ? (3*s.pace+dt+2)/4 : dt;
    s.conf = (s.stride == d) ? std::min(3,int(s.conf)+1) : 1;
    s.last=line; s.time=now; s.stride=d;
    regular = s.conf >= 2;
    if (regular) offset = d*int(std::clamp((latency+s.pace-1)/s.pace,1u,4u));
  } else {
    regular = s.conf >= 2; // No new step to extend.
  }
  if (!regular && (!hit || useful)) {
    const auto& row = rows[pc % rows.size()];
    unsigned best = 0;
    if (row.pc == pc && row.observations >= 3)
      for (const auto& d : row.offsets)
        if (d.weight >= 2 && d.weight*2 >= row.observations && d.weight > best) {
          best = d.weight; offset = d.distance;
        }
  }
  const int pos = int(line & 63)+offset;
  if (!offset || pos < 0 || pos >= 64 || intern_->get_mshr_occupancy_ratio() >= 0.75) return md;
  const uint64_t target = (line & ~uint64_t{63}) + unsigned(pos);
  auto& tag = recent[hash(target) % recent.size()];
  if (tag != target+1 && prefetch_line(champsim::address{target << 6},true,0)) {
    tag = target+1;
    if (!intern_->warmup) ++(regular ? stream_issued : delta_issued);
  }
  return md;
}
uint32_t student_l1d::prefetcher_cache_fill(champsim::address addr,long,long,uint8_t,
    champsim::address,uint32_t md) {
  const auto line = addr.to<uint64_t>() >> 6;
  auto& p = pending[hash(line) % pending.size()];
  if (p.tagged_line == line+1) {
    const auto age = cycle()-p.time;
    latency = (15*latency+std::clamp<uint64_t>(age,1,2048)+8)/16;
    train(p,age); p.tagged_line=0;
  }
  return md;
}
void student_l1d::prefetcher_final_stats() {
  std::cout << "COMPASS_L1 stream=" << stream_issued << " delta=" << delta_issued << '\n';
}
static_assert(sizeof(student_l1d) <= 8192,"L1 storage");

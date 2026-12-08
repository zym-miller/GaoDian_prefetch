#include "student_l2c.h"
#include "nano_feedback.h"
#include "dpc_api.h"
#include <algorithm>
#include <cmath>
#include <iostream>

namespace {
constexpr unsigned pte_bits = 21;
constexpr uint64_t pte_mask = (1ull << pte_bits) - 1;
uint32_t pythia_tile(uint64_t state, unsigned tiling) {
  constexpr uint32_t salt[] = {0xaca081b9, 0x666a1c67, 0xc11d6a53};
  uint32_t k = static_cast<uint32_t>(state ^ (state >> 32)) ^ salt[tiling];
  k += k << 12;
  k ^= k >> 22;
  k += k << 4;
  k ^= k >> 9;
  k += k << 10;
  k ^= k >> 2;
  k += k << 7;
  k ^= k >> 12;
  return k % 32;
}
} // namespace
void student_l2c::prefetcher_initialize() {
  // Store Q values in Q8.8. Baseline Pythia initializes them to 1/(1-gamma).
  for (auto &tiling : weights)
    for (auto &tile : tiling)
      tile.fill(577);
}
uint32_t student_l2c::hash(uint64_t x) {
  x ^= x >> 31;
  x *= 0x9e3779b97f4a7c15ull;
  return static_cast<uint32_t>(x ^ (x >> 32));
}
bool student_l2c::congested() const {
  return backoff || (NUM_CPUS == 4 && intern_->get_mshr_occupancy() >= 16);
}
bool student_l2c::issue(uint64_t line, unsigned origin) {
  if (origin == 1 && regular_window && !high_miss_rate)
    return false;
  if (congested() || (origin != 3 && get_dram_bw() >= 14))
    return false;
  if (!prefetch_line(champsim::address{line << 6}, true, origin))
    return false;
  if (origin == 1) {
    ++rl_issued;
    ++issued_window;
  } else if (origin == 2)
    ++spatial_issued;
  else if (origin == 3) {
    ++pte_hits;
    return true;
  }
  issued_tags[hash(line) % issued_tags.size()] =
      static_cast<uint32_t>(line + 1);
  return true;
}
bool student_l2c::pythia_allowed(unsigned set) {
  if (congested())
    return false;
  if (NUM_CPUS == 1 && ((set % 64) == 1 || (set % 64 > 1 && duel > 0)))
    return false;
  bool severe = harm >= 8 && harm * 10 > 9 * std::max(1u, good);
  bool poor =
      get_dram_bw() >= 10 && issued_window >= 16 && uses * 3 < issued_window;
  return !(severe || poor) || (++sampler % 8 == 0);
}
void student_l2c::learn_and_predict(uint64_t line, uint64_t pc, unsigned set) {
  auto page = line >> 6;
  auto offset = static_cast<int>(line & 63);
  auto &p = pages[hash(page) % pages.size()];
  int delta = 0;
  if (p.valid && p.tag == page) {
    delta = offset - p.last;
    p.signature =
        ((p.signature << 3) ^ static_cast<uint32_t>(delta & 127)) & 4095;
  } else
    p = {static_cast<uint32_t>(page), 0, offset, true};
  p.last = offset;
  Features f{};
  for (unsigned t = 0; t < 6; ++t) {
    uint64_t state = t < 3 ? pc
                           : ((pc << 7) + static_cast<unsigned>(
                                              delta < 0 ? 64 - delta : delta));
    f.tile[t] = static_cast<uint8_t>(pythia_tile(state, t % 3));
  }
  auto q = [&](const Features &features, unsigned action) {
    int sums[2]{};
    for (unsigned t = 0; t < 6; ++t)
      sums[t / 3] += weights[t][features.tile[t]][action];
    return std::max(sums[0], sums[1]);
  };
  rng ^= rng << 13;
  rng ^= rng >> 17;
  rng ^= rng << 5;
  unsigned action = 0;
  for (unsigned a = 1; a < offsets.size(); ++a)
    if (q(f, a) > q(f, action))
      action = a;
  if (rng % 1000000 < 1823)
    action = rng % offsets.size();
  for (auto &a : actions)
    if (a.valid && !a.scored && a.predicted == line + 1) {
      a.reward = static_cast<int8_t>(a.filled ? 20 : 12);
      a.scored = true;
    }
  auto &old = actions[head];
  const auto &successor = actions[(head + 1) % actions.size()];
  if (old.valid && successor.valid) {
    int r = old.scored ? old.reward : (old.busy ? -14 : -8);
    for (unsigned t = 0; t < 6; ++t) {
      auto &w = weights[t][old.features.tile[t]][old.choice];
      int next = weights[t][successor.features.tile[t]][successor.choice];
      int step = static_cast<int>(
          std::lround(0.0065088 * (256.0 * r + 0.55630096 * next - w)));
      w = static_cast<int16_t>(std::clamp(w + step, -32768, 32767));
    }
  }
  old = {};
  old.valid = true;
  old.features = f;
  old.choice = static_cast<uint8_t>(action);
  old.busy = get_dram_bw() >= 12;
  head = (head + 1) % actions.size();
  const int predicted = offset + offsets[action];
  if (!offsets[action] || predicted < 0 || predicted >= 64) {
    old.scored = true;
    old.reward =
        static_cast<int8_t>(!offsets[action] ? (old.busy ? -2 : -4) : -12);
    return;
  }
  if (!pythia_allowed(set)) {
    old.valid = false;
    return;
  }
  unsigned slot = p.actions[0] == action ? 0 : 1;
  if (p.actions[slot] != action) {
    p.actions[1] = p.actions[0];
    p.conf[1] = p.conf[0];
    slot = 0;
    p.actions[0] = static_cast<uint8_t>(action);
    p.conf[0] = 0;
  }
  unsigned conf = p.conf[slot];
  p.conf[slot] = static_cast<uint8_t>(std::min(255u, conf + 1));
  const unsigned degree = harm >= 4 && harm * 2 > good ? 1u
                                                       : (conf <= 1   ? 1u
                                                          : conf <= 3 ? 2u
                                                          : conf <= 8 ? 4u
                                                                      : 6u);
  for (unsigned k = 1; k <= degree; ++k) {
    int off = offset + static_cast<int>(k) * offsets[action];
    if (off < 0 || off >= 64)
      break;
    uint64_t dest = page * 64 + static_cast<unsigned>(off);
    if (issue(dest, 1) && k == 1)
      old.predicted = static_cast<uint32_t>(dest + 1);
  }
}
void student_l2c::stream(uint64_t line, uint64_t pc, bool demand) {
  constexpr int depth = 1;
  constexpr int radius = 12;
  const uint64_t page = line >> 6;
  const int offset = static_cast<int>(line & 63);
  const unsigned slot = hash(page) % streams.size();
  auto &entry = streams[slot];
  auto &direction = predictors[hash(pc) % predictors.size()];
  const auto distance = static_cast<int64_t>(line) - static_cast<int64_t>(direction.line);
  if (demand && distance != 0 && std::abs(distance) <= radius)
    direction.confidence = std::clamp(direction.confidence + (distance > 0 ? 1 : -1), -8, 8);
  if (demand) direction.line = line;
  const bool fresh = !entry.valid || entry.page != page;
  if (fresh) {
    pending[slot] = 0;
    active_streams &= ~(uint64_t{1} << slot);
    entry = {};
    entry.page = page;
    entry.previous = static_cast<uint8_t>(offset);
    entry.valid = true;
    if (demand && std::abs(direction.confidence) >= 4)
      entry.direction = direction.confidence > 0 ? 1 : -1;
    if (regular_window && high_miss_rate && entry.direction == 0 && (offset < 16 || offset > 47))
      entry.direction = offset < 16 ? 1 : -1;
  }
  const uint64_t observed = uint64_t{1} << offset;
  if (demand && !(entry.demands & observed)) {
    // Only a new demand may credit the predictions made by earlier requests.
    if (entry.probes & observed)
      entry.trust = static_cast<int8_t>(std::min(7, entry.trust + 2));
    else if (entry.probes)
      entry.trust = static_cast<int8_t>(std::max(-4, entry.trust - 1));
    entry.demands |= observed;
    entry.probes &= ~observed;
    entry.nprobes = 0;
  }
  const int delta = offset - entry.previous;
  entry.previous = static_cast<uint8_t>(offset);
  if (delta == 0 && !fresh)
    return;
  if (delta != 0 && std::abs(delta) <= radius)
    entry.direction = static_cast<int8_t>(std::clamp(entry.direction + (delta > 0 ? 1 : -1), -6, 6));
  if (entry.direction == 0)
    return;
  const int sign = entry.direction > 0 ? 1 : -1;
  // Rehearse two forward offsets without generating memory traffic. Limit the
  // amount of unverified history one stream of upper-level requests can build.
  if (entry.nprobes >= 6) {
    entry.probes = 0;
    entry.nprobes = 0;
  }
  ++entry.nprobes;
  for (int step = 1; step <= 2; ++step) {
    const int next = offset + sign * step;
    if (next >= 0 && next < 64)
      entry.probes |= uint64_t{1} << next;
  }
  const bool productive = demand_credit && demand_credit + upper_credit / 2 >= 2 * wasted_credit + 2;
  const bool wasteful = wasted_credit >= 3 && wasted_credit > demand_credit;
  // Real demands establish whether this cache's spatial fills are paying off.
  // Sparse pages remain on probation if the shared signal is inconclusive.
  if (!demand && entry.trust <= 0 && !productive)
    return;
  const bool wide = productive && entry.trust >= 4 && __builtin_popcountll(entry.demands) >= 4;
  const int degree = wide ? (regular_window ? 12 : 8) :
      (wasteful && entry.trust <= 0 ? 1 : (regular_window ? 4 : 2));
  if (regular_window && high_miss_rate) {
    // An L1 lookahead may first touch the middle of a new page. Also
    // retrieve the lines between that address and the stream's leading edge.
    uint64_t candidates = ~entry.issued & ~(uint64_t{1} << offset);
    pending[slot] = 0;
    for (int count = 0; count < degree && candidates; ++count) {
      const unsigned target = sign > 0
          ? static_cast<unsigned>(__builtin_ctzll(candidates))
          : 63u - static_cast<unsigned>(__builtin_clzll(candidates));
      const uint64_t bit = uint64_t{1} << target;
      pending[slot] |= bit;
      candidates &= ~bit;
    }
    if (pending[slot])
      active_streams |= uint64_t{1} << slot;
    else
      active_streams &= ~(uint64_t{1} << slot);
    return;
  }
  for (int k = 0; k < degree; ++k) {
    const int target = offset + sign * (depth + k);
    if (target < 0 || target >= 64)
      break;
    const uint64_t bit = uint64_t{1} << target;
    if (!(entry.issued & bit) && issue((page << 6) + static_cast<unsigned>(target), 2))
      entry.issued |= bit;
  }
}
void student_l2c::prefetcher_cycle_operate() {
  if (!active_streams || congested())
    return;
  uint64_t remaining = active_streams & (~uint64_t{0} << cursor);
  const unsigned slot = static_cast<unsigned>(__builtin_ctzll(remaining ? remaining : active_streams));
  cursor = (slot + 1) % 64;
  auto &entry = streams[slot];
  const unsigned offset = entry.direction >= 0 ? static_cast<unsigned>(__builtin_ctzll(pending[slot])) :
      63u - static_cast<unsigned>(__builtin_clzll(pending[slot]));
  if (issue((entry.page << 6) + offset, 2)) {
    entry.issued |= uint64_t{1} << offset;
    pending[slot] &= ~(uint64_t{1} << offset);
    if (!pending[slot])
      active_streams &= ~(uint64_t{1} << slot);
  }
}
void student_l2c::spatial(uint64_t line, uint64_t pc, bool miss) {
  auto region = line / 32;
  unsigned off = line % 32;
  auto &a = active[hash(region) % active.size()];
  if (!a.valid || a.tag != region) {
    if (a.valid) {
      uint32_t key = hash((uint64_t{a.pc} << 5) | a.first);
      offset_patterns[key % offset_patterns.size()] = {key, a.bits};
      pc_patterns[a.pc % pc_patterns.size()] = {a.pc, a.bits};
    }
    uint32_t id = hash(pc), key = hash((uint64_t{id} << 5) | off);
    auto hist = offset_patterns[key % offset_patterns.size()];
    if (hist.key != key || !hist.bits) {
      hist = pc_patterns[id % pc_patterns.size()];
      if (hist.key != id)
        hist.bits = 0;
    }
    a = {static_cast<uint32_t>(region), id, 1u << off,
         static_cast<uint8_t>(off), true};
    unsigned count = 0;
    for (unsigned i = 0; i < 32 && count < 4; ++i)
      if (i != off && ((hist.bits >> i) & 1u))
        count += issue(region * 32 + i, 2);
  } else
    a.bits |= 1u << off;
  if (NUM_CPUS != 1 || !miss)
    return;
  for (auto &prev : last_misses) {
    int64_t d = static_cast<int64_t>(line) - prev.line;
    if (!prev.valid || (line >> 6) != (prev.line >> 6) || !d || d < -4 || d > 4)
      continue;
    unsigned k = static_cast<unsigned>(d < 0 ? d + 4 : d + 3);
    auto &n = neighbours[prev.pc % neighbours.size()];
    if (n.pc == prev.pc && !(prev.learned & (1u << k))) {
      ++n.hit[k];
      prev.learned |= static_cast<uint8_t>(1u << k);
    }
  }
  auto id = hash(pc);
  auto &n = neighbours[id % neighbours.size()];
  if (n.pc != id) {
    n = {};
    n.pc = id;
  }
  for (unsigned k = 0; k < 8; ++k)
    if (n.demand >= 4 && n.hit[k] * 2 >= n.demand) {
      int64_t dest =
          static_cast<int64_t>(line) +
          (k < 4 ? static_cast<int>(k) - 4 : static_cast<int>(k) - 3);
      // Relative neighbors must stay within the originating physical page.
      if (dest > 0 && (static_cast<uint64_t>(dest) >> 6) == (line >> 6))
        issue(static_cast<uint64_t>(dest), 2);
    }
  if (++n.demand >= 128) {
    n.demand /= 2;
    for (auto &v : n.hit)
      v /= 2;
  }
  last_misses[miss_head] = {static_cast<uint32_t>(line), id, 0, true};
  miss_head = (miss_head + 1) % last_misses.size();
}
void student_l2c::shadow_insert(uint64_t line) {
  unsigned set = line % 128;
  uint16_t tag = static_cast<uint16_t>(1024 | ((line / 128) & 1023));
  auto &tags = shadow[set];
  if (std::find(tags.begin(), tags.end(), tag) == tags.end()) {
    tags[shadow_rr[set] % 4] = tag;
    ++shadow_rr[set];
  }
}
void student_l2c::forget(uint64_t line) {
  unsigned set = static_cast<unsigned>(line % intern_->get_num_sets());
  auto &group = ptes[set % ptes.size()];
  const uint64_t tag = 1 + line / intern_->get_num_sets();
  for (unsigned shift = 0; shift < pte_bits; shift += pte_bits)
    if (((group >> shift) & pte_mask) == tag)
      group &= ~(pte_mask << shift);
}
void student_l2c::remember_pte(unsigned set, uint64_t line) {
  auto &group = ptes[set % ptes.size()];
  const uint64_t tag = 1 + line / intern_->get_num_sets();
  if (tag > pte_mask)
    return;
  for (unsigned shift = 0; shift < pte_bits; shift += pte_bits)
    if (((group >> shift) & pte_mask) == tag)
      return;
  group = static_cast<uint32_t>(tag);
}
void student_l2c::refresh(unsigned set, uint64_t line) {
  auto group = ptes[set % ptes.size()];
  for (unsigned shift = 0; shift < pte_bits; shift += pte_bits) {
    auto tag = (group >> shift) & pte_mask;
    if (tag) {
      auto target = (tag - 1) * intern_->get_num_sets() + set;
      if (target != line)
        issue(target, 3);
    }
  }
}
uint32_t student_l2c::prefetcher_cache_operate(champsim::address addr,
                                           champsim::address ip, bool hit,
                                           bool useful, access_type type,
                                           uint32_t metadata) {
  auto line = addr.to<uint64_t>() >> 6;
  unsigned set = static_cast<unsigned>(line % intern_->get_num_sets());
  if (type == access_type::PREFETCH && (metadata & nano_feedback::regular_stream))
    regular_window = 64;
  else if (regular_window && type == access_type::LOAD)
    --regular_window;
  metadata &= ~nano_feedback::regular_stream;
  if (type == access_type::LOAD || type == access_type::PREFETCH) {
    const uint32_t sample = hash(line);
    if (useful && !(sample & 31)) {
      auto &receipt = spatial_resident[(sample >> 5) % spatial_resident.size()];
      if (receipt == static_cast<uint32_t>(line + 1)) {
        if (type == access_type::LOAD) ++demand_credit;
        else ++upper_credit;
        receipt = 0;
      }
    }
    if (demand_credit + upper_credit + wasted_credit >= 64) {
      demand_credit /= 2;
      upper_credit /= 2;
      wasted_credit /= 2;
    }
    if (++accesses % 1024 == 0) {
      harm /= 2;
      good /= 2;
      issued_window /= 2;
      uses /= 2;
      duel /= 2;
    }
    if (type == access_type::LOAD) {
      demand_misses += !hit;
      if (++demand_observations == 128) {
        high_miss_rate = demand_misses > 48;
        demand_observations = demand_misses = 0;
      }
      if (NUM_CPUS == 1 && !hit) {
        if (set % 64 == 0)
          ++duel;
        if (set % 64 == 1)
          --duel;
      }
      if (useful) {
        ++good;
        ++uses;
      }
      auto &ghost = ghosts[hash(line) % ghosts.size()];
      if (ghost == line + 1) {
        ++harm;
        ghost = 0;
      }
      forget(line);
      auto &candidate = suspected[hash(line) % suspected.size()];
      if (candidate == line + 1)
        candidate = 0;
    }
    if (!hit)
      outstanding[hash(line) % outstanding.size()] =
          static_cast<uint32_t>(line + 1);
    shadow_insert(line);
    refresh(set, line);
    stream(line, ip.to<uint64_t>(), type == access_type::LOAD);
    if (type == access_type::LOAD) {
      learn_and_predict(line, ip.to<uint64_t>(), set);
      spatial(line, ip.to<uint64_t>(), !hit);
    }
  }
  return nano_feedback::tag_l2_response(
      metadata, harm >= 8 && 10 * harm > 9 * std::max(1u, good), backoff);
}
uint32_t student_l2c::prefetcher_cache_fill(champsim::address addr, long set, long way,
                                        uint8_t pf, champsim::address evicted,
                                        uint32_t metadata) {
  nano_feedback::backoff_from_llc(metadata, backoff);
  auto line = addr.to<uint64_t>() >> 6, victim = evicted.to<uint64_t>() >> 6;
  // A bypassed upper-level prefetch still returns data, but installs no L2 line.
  if (way < 0 || way >= intern_->get_num_ways()) {
    auto &request = outstanding[hash(line) % outstanding.size()];
    auto &prediction = issued_tags[hash(line) % issued_tags.size()];
    if (request == line + 1)
      request = 0;
    if (prediction == line + 1)
      prediction = 0;
    return nano_feedback::tag_l2_response(
        metadata, harm >= 8 && 10 * harm > 9 * std::max(1u, good), backoff);
  }
  if (victim) {
    const uint32_t sample = hash(victim);
    if (!(sample & 31)) {
      auto &receipt = spatial_resident[(sample >> 5) % spatial_resident.size()];
      if (receipt == static_cast<uint32_t>(victim + 1)) {
        ++wasted_credit;
        receipt = 0;
      }
    }
  }
  const uint32_t sample = hash(line);
  if (pf && (metadata & 15) == 2 && !(sample & 31))
    spatial_resident[(sample >> 5) % spatial_resident.size()] = static_cast<uint32_t>(line + 1);
  auto &obs = outstanding[hash(line) % outstanding.size()];
  auto &issued = issued_tags[hash(line) % issued_tags.size()];
  bool own = issued == line + 1;
  if (victim) {
    forget(victim);
    uint16_t tag = static_cast<uint16_t>(1024 | ((victim / 128) & 1023));
    auto &tags = shadow[victim % 128];
    auto iter = std::find(tags.begin(), tags.end(), tag);
    if (pf && own && (metadata & 0xfu) == 1) {
      if (iter == tags.end())
        ++harm;
      else
        ghosts[hash(victim) % ghosts.size()] =
            static_cast<uint32_t>(victim + 1);
    }
    if (iter != tags.end())
      *iter = 0;
  }
  if (obs != line + 1 && !pf && !own) {
    auto &key = suspected[hash(line) % suspected.size()];
    if (key == line + 1)
      remember_pte(static_cast<unsigned>(set), line);
    key = static_cast<uint32_t>(line + 1);
  } else
    shadow_insert(line);
  if (obs == line + 1)
    obs = 0;
  if (own)
    issued = 0;
  for (auto &a : actions)
    if (a.valid && a.predicted == line + 1)
      a.filled = true;
  return nano_feedback::tag_l2_response(
      metadata, harm >= 8 && 10 * harm > 9 * std::max(1u, good), backoff);
}
void student_l2c::prefetcher_final_stats() {
  std::cout << "student_l2c pythia=" << rl_issued << " spatial=" << spatial_issued
            << " PTE_refresh=" << pte_hits << '\n';
}

// The complete fixed-size object includes predictor state, counters and ABI
// padding.
static_assert(sizeof(student_l2c) <= 32 * 1024, "LabPref storage limit");

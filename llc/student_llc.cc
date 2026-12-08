#include "student_llc.h"
#include "nano_feedback.h"
#include "dpc_api.h"
#include <algorithm>
#include <iostream>

namespace {
constexpr uint64_t valid = 1ull << 42;
constexpr uint64_t key_mask = 0x3ff;
constexpr uint64_t pin_tag_mask = (1ull << 19) - 1;
constexpr unsigned pin_bits = 21;
constexpr uint64_t pin_mask = (1ull << pin_bits) - 1;
constexpr uint32_t internal_request = 1u << 24;
} // namespace

uint64_t student_llc::WayGroup::read(unsigned slot) const {
  const unsigned bit = slot * 43;
  uint64_t result = 0;
  for (unsigned i = 0; i < (43 + bit % 8 + 7) / 8; ++i)
    result |= uint64_t{bytes[bit / 8 + i]} << (8 * i);
  return (result >> (bit % 8)) & ((1ull << 43) - 1);
}
void student_llc::WayGroup::write(unsigned slot, uint64_t value) {
  const unsigned bit = slot * 43;
  for (unsigned i = 0; i < (43 + bit % 8 + 7) / 8; ++i) {
    uint64_t mask = ((1ull << 43) - 1) << (bit % 8);
    uint8_t field = static_cast<uint8_t>(mask >> (i * 8));
    auto &b = bytes[bit / 8 + i];
    b = static_cast<uint8_t>((b & ~field) |
                             (((value << (bit % 8)) >> (i * 8)) & field));
  }
}
uint64_t student_llc::read_pin(unsigned set) const {
  if (set >= 16384) return 0;
  uint64_t value = 0;
  for (unsigned i = 0; i < 21; ++i) {
    unsigned bit = set * 21 + i;
    value |= uint64_t{(pin_storage[bit / 8] >> (bit % 8)) & 1u} << i;
  }
  return value;
}
void student_llc::write_pin(unsigned set, uint64_t value) {
  if (set >= 16384) return;
  for (unsigned i = 0; i < 21; ++i) {
    unsigned bit = set * 21 + i;
    auto mask = static_cast<uint8_t>(1u << (bit % 8));
    pin_storage[bit / 8] = static_cast<uint8_t>((pin_storage[bit / 8] & ~mask) |
        (((value >> i) & 1u) ? mask : 0u));
  }
}
unsigned student_llc::ways() const { return 11; }
uint64_t student_llc::get(unsigned set, unsigned way) const {
  unsigned n = set * 11 + way;
  return table[n / 8].read(n % 8);
}
void student_llc::put(unsigned set, unsigned way, uint64_t value) {
  unsigned n = set * 11 + way;
  table[n / 8].write(n % 8, value);
}
uint64_t student_llc::hash(uint64_t x) {
  x ^= x >> 27;
  x *= 0x9e3779b97f4a7c15ull;
  return x ^ (x >> 32);
}
unsigned student_llc::index(uint64_t line) {
  return static_cast<unsigned>(hash(line) & 255);
}
bool student_llc::lookup(uint64_t line, uint64_t &next) const {
  const auto set = index(line);
  const auto tag = (hash(line) >> 8) & key_mask;
  for (unsigned w = 0; w < ways(); ++w) {
    auto entry = get(set, w);
    if ((entry & valid) && ((entry >> 32) & key_mask) == tag) {
      next = static_cast<uint32_t>(entry);
      return next != line;
    }
  }
  return false;
}
bool student_llc::train(uint64_t line, uint64_t next) {
  if (!line || next == line || next > UINT32_MAX)
    return false;
  const unsigned set = index(line);
  const auto tag = (hash(line) >> 8) & key_mask;
  unsigned dst = replacement[set % replacement.size()] % ways();
  bool match = false;
  for (unsigned w = 0; w < ways(); ++w) {
    auto e = get(set, w);
    if ((e & valid) && ((e >> 32) & key_mask) == tag) {
      dst = w;
      match = true;
      break;
    }
    if (!(e & valid))
      dst = w;
  }
  if (!match)
    replacement[set % replacement.size()] =
        static_cast<uint8_t>((dst + 1) % ways());
  put(set, dst, valid | (tag << 32) | next);
  return match;
}
bool student_llc::per_pc(uint64_t line) const {
  auto sample = index(line) % 64;
  return sample == 1 || (sample > 1 && duel > 0);
}
void student_llc::check_epoch() {
  if (NUM_CPUS != 4)
    return;
  const auto now = static_cast<uint64_t>(
      intern_->current_time.time_since_epoch() / intern_->clock_period);
  if (now - epoch < 65536)
    return;
  const auto cycles = now - epoch;
  epoch = now;
  int slow = -1;
  uint64_t lowest = cycles;
  std::array<uint64_t, 4> retired{};
  for (unsigned i = 0; i < 4; ++i) {
    auto &c = cores[i];
    const auto count =
        static_cast<uint64_t>(get_retired_insts(static_cast<uint8_t>(i)));
    retired[i] = count - c.insts;
    c.insts = count;
    if (2 * retired[i] < cycles && 1000ull * c.demands >= 5 * retired[i] &&
        c.demands && c.prefetches < 2 * c.demands && retired[i] < lowest) {
      slow = static_cast<int>(i);
      lowest = retired[i];
    }
    c.streaming = c.demands && 100ull * c.hits < 15ull * c.demands;
    c.sparse = (c.writes >= 16 && 16ull * c.matches < c.writes) ||
               (c.tested >= 16 && 100ull * c.correct < 31ull * c.tested);
  }
  victim = slow;
  if (slow >= 0)
    ++fairness;
  for (unsigned i = 0; i < 4; ++i) {
    auto &c = cores[i];
    c.backoff = slow >= 0 && static_cast<int>(i) != slow && retired[i] > lowest;
    c.demands = c.hits = c.prefetches = c.writes = c.matches = c.tested =
        c.correct = 0;
  }
}

uint32_t student_llc::prefetcher_cache_operate(champsim::address addr,
                                            champsim::address ip, bool hit,
                                            bool useful, access_type type,
                                            uint32_t metadata) {
  check_epoch();
  const unsigned core = intern_->cpu;
  auto &c = cores.at(core);
  const uint64_t line = addr.to<uint64_t>() >> 6;
  const auto phys_set = static_cast<unsigned>(line & (intern_->get_num_sets() - 1));
  bool demand = type == access_type::LOAD || type == access_type::RFO;
  if (type == access_type::PREFETCH)
    ++c.prefetches;
  if (demand) {
    ++c.demands;
    c.hits += hit;
    if (!(phys_set % 16)) {
      unsigned idx =
          static_cast<unsigned>((hash(line) >> 8) % accuracy_tags.size());
      uint16_t sig = static_cast<uint16_t>((hash(line) >> 28) | 1);
      if (accuracy_tags[idx] == sig) {
        c.correct += hit;
        accuracy_tags[idx] = 0;
      }
    }
    if (hit && static_cast<int>(core) == victim) {
      uint64_t tag = 1 + line / intern_->get_num_sets();
      if (phys_set < 16384 && tag <= pin_tag_mask)
        write_pin(phys_set, tag | (uint64_t{core} << 19));
    }
    if (!hit) {
      uint64_t prediction = 0;
      auto pc = ip.to<uint64_t>();
      auto &ctx = c.pc_history[hash(pc) % c.pc_history.size()];
      auto learn = [&](uint64_t prev, bool from_pc) {
        if (!prev || per_pc(prev) != from_pc)
          return;
        uint64_t pred = 0;
        bool right = lookup(prev, pred) && pred == line;
        unsigned sample = index(prev) % 64;
        if (sample < 2 && right)
          duel = std::clamp(duel + (sample == 1 ? 1 : -1), -255, 255);
        if (!c.sparse || !(++c.ticks % 8)) {
          ++c.writes;
          c.matches += train(prev, line);
        }
      };
      learn(c.last, false);
      if (ctx.tag == pc)
        learn(ctx.line, true);
      ctx = {line, pc};
      c.last = line;
      if (get_dram_bw() < 12 &&
          !(c.tested >= 32 && 100ull * c.correct < 31ull * c.tested &&
            (++c.ticks % 8))) {
        uint64_t cursor = line;
        for (unsigned depth = 0; depth < 3 && lookup(cursor, prediction);
             ++depth) {
          if (prediction == line || prediction >= (1ull << 50))
            break;
          auto b = hash(prediction) & 8191;
          uint8_t mask = static_cast<uint8_t>(1u << (b % 8));
          cursor = prediction;
          if (presence[b / 8] & mask)
            continue;
          if (!prefetch_line(champsim::address{prediction << 6}, true,
                             internal_request))
            break;
          ++issued;
          presence[b / 8] |= mask;
          if (!(prediction % 16)) {
            auto idx = (hash(prediction) >> 8) % accuracy_tags.size();
            accuracy_tags[idx] =
                static_cast<uint16_t>((hash(prediction) >> 28) | 1);
            ++c.tested;
          }
        }
      }
    }
  }
  (void)useful;
  return nano_feedback::tag_response(metadata, c.backoff);
}
uint32_t student_llc::prefetcher_cache_fill(champsim::address addr, long set, long,
                                         uint8_t /* prefetch */,
                                         champsim::address evicted,
                                         uint32_t metadata) {
  const auto core = intern_->cpu;
  auto &c = cores.at(core);
  const uint64_t line = addr.to<uint64_t>() >> 6,
                 old = evicted.to<uint64_t>() >> 6;
  auto h = hash(old) & 8191;
  presence[h / 8] &= static_cast<uint8_t>(~(1u << (h % 8)));
  h = hash(line) & 8191;
  presence[h / 8] |= static_cast<uint8_t>(1u << (h % 8));
  if (NUM_CPUS == 4) {
    unsigned s = static_cast<unsigned>(set);
    auto tag = read_pin(s);
    auto owner = static_cast<int>(tag >> 19);
    tag &= pin_tag_mask;
    auto pinned = tag ? (tag - 1) * intern_->get_num_sets() + s : 0;
    if (tag && pinned == old)
      write_pin(s, 0);
    else if (tag && owner == victim && static_cast<int>(core) != victim &&
             (pinned & (intern_->get_num_sets() - 1)) == s &&
             prefetch_line(champsim::address{pinned << 6}, true,
                           internal_request))
      ++pins;
    if (!(metadata & internal_request) && victim >= 0 &&
        static_cast<int>(core) != victim && c.streaming &&
        (s % 8) == ((s >> 3) % 8)) {
      unsigned near = (s & ~7u) | ((s + 1) % 8);
      auto target =
          (line & ~static_cast<uint64_t>(intern_->get_num_sets() - 1)) | near;
      if (prefetch_line(champsim::address{target << 6}, true, internal_request))
        ++steers;
    }
  }
  return nano_feedback::tag_response(metadata, c.backoff);
}
void student_llc::prefetcher_final_stats() {
  std::cout << "student_llc replay=" << issued << " victim_epochs=" << fairness
            << " pin_refresh=" << pins << " steering=" << steers << '\n';
}

// The complete fixed-size object includes predictor state, counters and ABI
// padding.
static_assert(sizeof(student_llc) <= 64 * 1024, "LabPref storage limit");

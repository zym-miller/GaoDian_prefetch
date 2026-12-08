#pragma once
#include "cache.h"
#include "modules.h"
#include <array>
#include <cstdint>

class student_llc : public champsim::modules::prefetcher {
public:
  using prefetcher::prefetcher;
  uint32_t prefetcher_cache_operate(champsim::address, champsim::address, bool,
                                    bool, access_type, uint32_t);
  uint32_t prefetcher_cache_fill(champsim::address, long, long, uint8_t,
                                 champsim::address, uint32_t);
  void prefetcher_final_stats();

private:
  // 256x11 entries, each encoded in 43 bits (10-bit tag, 32-bit successor
  // physical line and valid flag). Pack densely, 8 entries per 43 bytes.
  struct WayGroup {
    std::array<uint8_t, 43> bytes{};
    uint64_t read(unsigned slot) const;
    void write(unsigned slot, uint64_t value);
  };
  std::array<WayGroup, 256 * 11 / 8> table{};
  std::array<uint8_t, 256> replacement{};
  // Four-core LLC has 16384 physical sets, one packed 21-bit pin per set.
  std::array<uint8_t, 43008> pin_storage{};
  uint64_t read_pin(unsigned set) const;
  void write_pin(unsigned set, uint64_t value);
  std::array<uint8_t, 1024> presence{};
  std::array<uint16_t, 256> accuracy_tags{};
  struct Context {
    uint64_t line = 0, tag = 0;
  };
  struct Core {
    uint64_t last = 0, insts = 0;
    std::array<Context, 32> pc_history{};
    uint32_t demands = 0, hits = 0, prefetches = 0, writes = 0, matches = 0,
             tested = 0, correct = 0, ticks = 0;
    bool backoff = false, streaming = false, sparse = false;
  };
  std::array<Core, 4> cores{};
  uint64_t epoch = 0, issued = 0, fairness = 0, pins = 0, steers = 0;
  int victim = -1, duel = 0;
  unsigned ways() const;
  uint64_t get(unsigned set, unsigned way) const;
  void put(unsigned set, unsigned way, uint64_t value);
  static uint64_t hash(uint64_t);
  static unsigned index(uint64_t line);
  bool lookup(uint64_t line, uint64_t &next) const;
  bool train(uint64_t line, uint64_t next);
  bool per_pc(uint64_t line) const;
  void check_epoch();
};

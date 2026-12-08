#pragma once
#include "cache.h"
#include "modules.h"
#include <array>
#include <cstdint>

class student_l2c : public champsim::modules::prefetcher {
public:
  using prefetcher::prefetcher;
  void prefetcher_initialize();
  uint32_t prefetcher_cache_operate(champsim::address, champsim::address, bool,
                                    bool, access_type, uint32_t);
  uint32_t prefetcher_cache_fill(champsim::address, long, long, uint8_t,
                                 champsim::address, uint32_t);
  void prefetcher_final_stats();
  void prefetcher_cycle_operate();

private:
  static constexpr std::array<int, 15> offsets{1,  3,  4,  5,  10, 11, 12, 22,
                                               23, 30, 32, -1, -3, -6, 0};
  struct Features {
    std::array<uint8_t, 6> tile{};
  };
  struct Action {
    Features features{};
    uint32_t predicted = 0;
    uint8_t choice = 0;
    int8_t reward = 0;
    bool valid = false, filled = false, scored = false, busy = false;
  };
  std::array<std::array<std::array<int16_t, 15>, 32>, 6> weights{};
  std::array<Action, 64> actions{};
  struct Page {
    uint32_t tag = 0, signature = 0;
    int last = 0;
    bool valid = false;
    std::array<uint8_t, 2> actions{255, 255}, conf{};
  };
  std::array<Page, 32> pages{};
  struct StreamPage {
    uint64_t page = 0;
    uint64_t issued = 0;
    uint64_t demands = 0, probes = 0;
    uint8_t previous = 0, nprobes = 0;
    int8_t direction = 0, trust = 0;
    bool valid = false;
  };
  std::array<StreamPage, 64> streams{};
  std::array<uint64_t, 64> pending{};
  uint64_t active_streams = 0;
  uint16_t demand_observations = 0, demand_misses = 0;
  bool high_miss_rate = false;
  // Remaining demand loads for which an L1 stream hint stays active.
  uint8_t regular_window = 0;
  unsigned cursor = 0;
  // Sample resident L2 spatial-prefetch fills. Keep actual demand confirmations,
  // transfers to upper caches, and unused evictions separate.
  std::array<uint32_t, 256> spatial_resident{};
  uint16_t demand_credit = 0, upper_credit = 0, wasted_credit = 0;
  struct Direction {
    uint64_t line = 0;
    int confidence = 0;
  };
  std::array<Direction, 64> predictors{};
  void stream(uint64_t line, uint64_t pc, bool demand);
  unsigned head = 0;
  uint32_t rng = 200;
  struct Active {
    uint32_t tag = 0, pc = 0, bits = 0;
    uint8_t first = 0;
    bool valid = false;
  };
  struct Footprint {
    uint32_t key = 0, bits = 0;
  };
  std::array<Active, 32> active{};
  std::array<Footprint, 128> offset_patterns{}, pc_patterns{};
  struct Neighbours {
    uint32_t pc = 0;
    uint16_t demand = 0;
    std::array<uint16_t, 8> hit{};
  };
  std::array<Neighbours, 32> neighbours{};
  struct Miss {
    uint32_t line = 0, pc = 0;
    uint8_t learned = 0;
    bool valid = false;
  };
  std::array<Miss, 8> last_misses{};
  unsigned miss_head = 0;
  std::array<std::array<uint16_t, 4>, 128> shadow{};
  std::array<uint8_t, 128> shadow_rr{};
  std::array<uint32_t, 128> ghosts{}, outstanding{}, issued_tags{};
  std::array<uint32_t, 64> suspected{};
  // One high-address tag per set. Set is implicit; physical lines
  // in official DPC4 fit in the chosen tag width.
  std::array<uint32_t, 2048> ptes{};
  unsigned harm = 0, good = 0, issued_window = 0, uses = 0, accesses = 0,
           sampler = 0;
  int duel = 0;
  bool backoff = false;
  uint64_t rl_issued = 0, spatial_issued = 0, pte_hits = 0;
  static uint32_t hash(uint64_t);
  bool congested() const;
  bool issue(uint64_t line, unsigned origin);
  bool pythia_allowed(unsigned set);
  void learn_and_predict(uint64_t line, uint64_t pc, unsigned set);
  void spatial(uint64_t line, uint64_t pc, bool miss);
  void remember_pte(unsigned set, uint64_t line);
  void refresh(unsigned set, uint64_t line);
  void shadow_insert(uint64_t line);
  void forget(uint64_t line);
};

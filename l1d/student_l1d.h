#pragma once
#include "cache.h"
#include "modules.h"
#include <array>
#include <cstdint>

class student_l1d : public champsim::modules::prefetcher {
public:
  using prefetcher::prefetcher;
  uint32_t prefetcher_cache_operate(champsim::address, champsim::address, bool,
                                    bool, access_type, uint32_t);
  uint32_t prefetcher_cache_fill(champsim::address, long, long, uint8_t,
                                 champsim::address, uint32_t);
  void prefetcher_final_stats();

private:
// Each history record has a 24-bit physical line suffix, 16-bit time
// and 11-bit PC fingerprint. The circular heads bound the training scan.
#pragma pack(push, 1)
  struct History {
    uint64_t line : 24;
    uint64_t time : 16;
    uint64_t pc : 11;
  };
#pragma pack(pop)
  std::array<History, 512> history{};
  std::array<uint8_t, 64> heads{};
#pragma pack(push, 1)
  struct Delta {
    int16_t distance = 0;
    uint8_t weight = 0;
  };
  struct Row {
    uint32_t pc = 0;
    uint8_t observations = 0;
    std::array<Delta, 16> offsets{};
  };
#pragma pack(pop)
  std::array<Row, 32> rows{};
  // Save the PC hash used by training. A zero tagged_line marks a free slot.
#pragma pack(push, 1)
  struct Pending {
    uint64_t tagged_line = 0, time = 0;
    uint32_t pc_key = 0;
  };
#pragma pack(pop)
  struct Stream {
    uint64_t last{}, time{};
    uint32_t pc{};
    uint16_t pace{};
    int8_t stride{};
    uint8_t conf{};
  };
  std::array<Pending,16> pending{};
  std::array<Stream,64> streams{};
  std::array<uint64_t,32> recent{};
  struct Receipt {
    uint64_t token{};
    uint32_t pc{};
    uint16_t stamp{};
    uint8_t state{}; // 1 pending, 2 filled; cleared on first demand
  };
  static_assert(sizeof(Receipt)==16);
  std::array<Receipt,16> receipts{};
  std::array<uint8_t,64> samples{}, late{}, extended{};
  unsigned latency = 32;
  uint64_t stream_issued{}, delta_issued{};
  uint64_t cycle() const;
  static uint32_t hash(uint64_t);
  void train(const Pending&, uint64_t);
};

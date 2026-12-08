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
  // One nonzero physical-line fingerprint per DPC4 L1D set and way.
  std::array<std::array<uint8_t, 12>, 64> resident{};
  uint16_t regular_steps = 0;
  uint8_t observed_steps = 0;
  bool regular_phase = false;
  std::array<Pending, 16> pending{};
  struct Stream {
    uint64_t last = 0;
    int32_t stride = 0;
    unsigned confidence = 0;
  };
  std::array<Stream, 16> pages{};
  Stream load_stream{}, store_stream{};
  struct Prediction {
    // A 64-byte block address fits in 58 bits.
    uint64_t line : 58;
    uint64_t engine : 3;
    uint64_t l1_fill : 1;
  };
  struct PcStream {
    uint64_t last = 0;
    uint32_t tag = 0;
    int16_t stride = 0;
    uint8_t confidence = 0;
    uint8_t crossed_pages = 0;
  };
  std::array<PcStream, 32> pc_streams{};
  std::array<Prediction, 32> recent{};
  std::array<unsigned, 2> attempts{}, good{};
  bool pollution = false, backoff = false;
  uint64_t epoch = 0, retired = 0;
  uint8_t incumbent = 0, choice = 0, next = 1;
  bool trial = false;
  double baseline_ipc = 0, latency = 0;
  uint64_t n_issued = 0, n_deep = 0;
  uint64_t cycle() const;
  static uint32_t hash(uint64_t);
  void arbitrate();
  void train(const Pending &, uint64_t);
  int update(Stream &, uint64_t);
  void lookahead(uint64_t line, uint32_t pc_key);
  bool issue(uint64_t, int64_t, bool, unsigned, unsigned &);
};

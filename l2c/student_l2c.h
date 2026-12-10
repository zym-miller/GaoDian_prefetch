#pragma once
#include "cache.h"
#include "modules.h"
#include <array>
#include <cstdint>

class student_l2c : public champsim::modules::prefetcher {
public:
  using prefetcher::prefetcher;
  uint32_t prefetcher_cache_operate(champsim::address,champsim::address,bool,bool,access_type,uint32_t);
  void prefetcher_final_stats();
  void prefetcher_cycle_operate();
private:
  static constexpr bool use_stride = true, use_footprint = true;
  struct Region {
    uint64_t key{};
    uint8_t second=32;
    bool open{};
  };
  struct Page {
    uint64_t number{}, seen{}, issued{}, upper{};
    std::array<Region,2> regions{};
    bool valid{};
  };
  struct Pattern {
    uint64_t key{};
    uint32_t last{}, previous{};
    uint8_t samples{};
  };
  struct Track {
    uint64_t line{}, head{}, pc{};
    int8_t stride{};
    uint8_t count{};
    bool valid{}, has_head{};
  };
  std::array<std::array<Page,4>,64> pages{};
  std::array<uint8_t,64> page_rr{};
  std::array<std::array<Pattern,2>,128> history{};
  std::array<uint8_t,128> history_rr{};
  std::array<Track,64> tracks{};
  std::array<uint64_t,3> proposed{}, accepted{}; // stride, footprint, joint
  struct Conditional { uint64_t key{}; uint32_t last{}, common{}; bool valid{}; };
  struct Job { uint64_t page{}, deadline{}; uint16_t owner{}; int next{}, limit{}, d{}; };
  std::array<Conditional,128> conditional{};
  std::array<Job,8> jobs{};
  std::array<uint64_t,16> recent_delta{};
  unsigned cursor{};
  uint64_t ticks{}, relay_issued{}, delta_issued{};
  uint32_t source(unsigned id) const;
  void schedule(uint64_t line, unsigned owner, int d);
  uint64_t masked{}, tight{}, stopped{};
  static uint32_t hash(uint64_t);
  Page& visit(uint64_t number);
  Pattern* pattern(uint64_t key, bool allocate);
  void retire(const Page&);
};

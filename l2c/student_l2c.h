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
private:
  static constexpr bool use_stride = true, use_footprint = true;
  struct Region {
    uint64_t key{};
    uint32_t both{}, either{};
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
  uint64_t masked{}, tight{}, stopped{};
  static uint32_t hash(uint64_t);
  Page& visit(uint64_t number);
  Pattern* pattern(uint64_t key, bool allocate);
  void retire(const Page&);
};

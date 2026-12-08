#ifndef DUOARCH_NANO_FEEDBACK_H
#define DUOARCH_NANO_FEEDBACK_H

#include <cstdint>

// Feedback rides existing DPC4 hit/fill responses. A valid, cleared bit
// releases a prior throttle. Ordinary responses carry no new information.
namespace nano_feedback {
constexpr uint32_t llc_valid = 1u << 31;
constexpr uint32_t l2_valid = 1u << 30;
constexpr uint32_t backoff_bit = 1u << 29;
constexpr uint32_t pollution_bit = 1u << 28;
// A private L1 can mark a prefetch sent during a sustained regular phase.
constexpr uint32_t regular_stream = 1u << 22;
constexpr uint32_t control_bits = llc_valid | l2_valid | backoff_bit | pollution_bit;

inline uint32_t tag_response(uint32_t metadata, bool backoff)
{
  return (metadata & ~control_bits) | llc_valid | (backoff ? backoff_bit : 0u);
}

inline void backoff_from_llc(uint32_t metadata, bool& backoff)
{
  if (metadata & llc_valid)
    backoff = (metadata & backoff_bit) != 0;
}

inline uint32_t tag_l2_response(uint32_t metadata, bool pollution, bool backoff)
{
  return (metadata & ~control_bits) | l2_valid | (pollution ? pollution_bit : 0u) | (backoff ? backoff_bit : 0u);
}

inline void feedback_from_l2(uint32_t metadata, bool& pollution, bool& backoff)
{
  if (metadata & l2_valid) {
    pollution = (metadata & pollution_bit) != 0;
    backoff = (metadata & backoff_bit) != 0;
  }
}
} // namespace nano_feedback
#endif

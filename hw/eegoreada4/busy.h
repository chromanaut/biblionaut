#pragma once

#include <cstdint>

#include "hw/busy_watch.h"

namespace bn::hw::eegoreada4 {

// On an A4 Lite the rising-edge interrupt fires about 25 us after a refresh
// command, although samples every 0.23 us show BUSY falling once at about
// 20 us and staying low. Ignore the interrupt until BUSY has settled low.
template <typename Delay, typename BusyLow, typename Now>
bool WatchBusy(BusyWatch& watch, const BusySpell& spell, Delay delayUs, BusyLow busyLow, Now nowUs) noexcept {
  constexpr std::uint32_t kMostSettlingUs = 2'000;
  constexpr std::uint32_t kSettledUs = 200;
  constexpr std::uint32_t kLookEveryUs = 5;
  std::uint32_t low = 0;
  for (std::uint32_t waited = 0; waited < kMostSettlingUs && low < kSettledUs; waited += kLookEveryUs) {
    delayUs(kLookEveryUs);
    low = busyLow() ? low + kLookEveryUs : 0;
  }

  // Arm before sampling again so a rise between the two cannot go missing.
  watch.Expect(spell);
  if (busyLow()) {
    return true;
  }
  watch.StopExpecting();
  // The task may have missed the whole spell while another task ran.
  // The shortest spell takes about 40 ms. Allow a factor of two before
  // treating a line that never settled low as a missed spell.
  constexpr std::int64_t kShortestSpellUs = 20'000;
  return low >= kSettledUs || nowUs() - spell.sinceUs >= kShortestSpellUs;
}

}  // namespace bn::hw::eegoreada4

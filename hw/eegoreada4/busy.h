#pragma once

#include <cstdint>

#include "hw/busy_watch.h"

namespace bn::hw::eegoreada4 {

// Watches for the end of `spell`, a period in which BUSY is low. Call it just
// after sending the command that begins the spell. Returns false if the
// controller did not begin it.
//
// The interrupt for BUSY's rising edge also fires as a refresh begins. On an A4
// Lite it fires about 25 us after the command, although BUSY, sampled every
// 0.23 us, falls once after about 20 us and stays low. So this function waits
// until BUSY has settled low before it arms the watch.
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

  // Arm the watch before sampling BUSY again, to catch a rise between the two.
  watch.Expect(spell);
  if (busyLow()) {
    return true;
  }
  watch.StopExpecting();
  // BUSY is high. The spell may have begun and ended while another task ran. If
  // BUSY never settled low, assume that it did only if at least half of the
  // shortest spell, which lasts about 40 ms, has passed since the command.
  constexpr std::int64_t kShortestSpellUs = 20'000;
  return low >= kSettledUs || nowUs() - spell.sinceUs >= kShortestSpellUs;
}

}  // namespace bn::hw::eegoreada4

#pragma once

#include <cstdint>

namespace bn::hw {

// The ways in which a device accepts more ghosts for faster responses. A trial
// (BN_REFRESH_TRIAL) can replace this policy.
struct RefreshPolicy {
  // How long the panel keeps its voltages on for a queued page turn
  // (core::Display::HurryForTurn()). 0 if it does not wait.
  std::uint64_t turnWaitUs = 0;
  // Whether a fast refresh may show a book that the reader opens from another
  // book.
  bool fastBookSelection = false;
  // Whether a fast refresh shows the page after a turn into another chapter.
  // Every trial turns this off.
  bool fastChapters = false;
  // Whether a half refresh, instead of a full one, shows the first page after a
  // run that ended in order (core::EndedInOrder()). No trial changes this.
  bool halfAtStart = false;
};

// The value of RefreshPolicy::turnWaitUs for a panel that waits. It leaves time
// to lay out skipped pages and draw the last one.
inline constexpr std::uint64_t kTurnWaitUs = 200'000;

// Returns the policy that the panel and the book viewer use for the whole run.
RefreshPolicy SystemRefreshPolicy() noexcept;

}  // namespace bn::hw

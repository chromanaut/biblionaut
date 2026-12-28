#pragma once

#include <cstddef>

#include "reader/page_index.h"
#include "storage_fakes.h"

namespace bn::test {

// Takes one step of a page index, and sets `held` to whether the step did no
// more than reader/page_index.h promises: one read or one write, of at most
// two sectors, or one sync.
inline reader::PageIndexStatus StepPageIndex(reader::PageIndex& index, const FakeStorage& card, bool& held) {
  constexpr std::size_t kMostBytes = 1024;
  const std::size_t reads = card.reads.size();
  const std::size_t written = card.written.size();
  const int syncs = card.syncs;
  const reader::PageIndexStatus status = index.Step();
  const auto did =
      (card.reads.size() - reads) + (card.written.size() - written) + static_cast<std::size_t>(card.syncs - syncs);
  held = did <= 1 && (card.reads.size() == reads || card.reads.back().size <= kMostBytes) &&
         (card.written.size() == written || card.written.back().size <= kMostBytes);
  return status;
}

}  // namespace bn::test

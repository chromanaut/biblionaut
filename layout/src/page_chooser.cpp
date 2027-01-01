#include "layout/page_chooser.h"

#include <algorithm>

#include "core/flags.h"

namespace bn::layout {

namespace {

using core::Has;

// The flags of an entry.
constexpr std::uint32_t kMayBegin = 0x01;  // A page may begin with the line.
constexpr std::uint32_t kStarts = 0x02;    // The line always begins a page.

// The limit of PageHolding's sums, far higher than any page. A step adds at
// most two 16-bit numbers, so a sum limited to this never overflows 32 bits.
constexpr std::uint32_t kFarTooHigh = 1U << 30U;

}  // namespace

// Callers provide an array of entries, so a larger entry would cost memory.
static_assert(sizeof(PageFromBottom::Entry) == 12);

const char* PageStatusName(PageStatus status) noexcept {
  switch (status) {
    case PageStatus::kOk:
      return "ok";
    case PageStatus::kNotStarted:
      return "not started";
    case PageStatus::kNoMemory:
      return "no memory";
    case PageStatus::kBadHeight:
      return "bad height";
  }
  return "unknown";
}

// ---- Down from the first line ----

PageStatus PageFromTop::Begin(std::uint16_t height) noexcept {
  // Discards the previous page even if this one cannot begin.
  over_ = false;
  tooTall_ = false;
  pageHeight_ = height;
  lines_ = 0;
  height_ = 0;
  top_ = 0;
  endLines_ = 0;
  endHeight_ = 0;
  status_ = height == 0 ? PageStatus::kBadHeight : PageStatus::kOk;
  return status_;
}

bool PageFromTop::Add(const PageLine& line) noexcept {
  if (status_ != PageStatus::kOk || over_) {
    return false;
  }
  if (lines_ == 0) {
    // The page holds its first line whatever the line's height. The gap above
    // it counts only if the line starts a page.
    top_ = line.startsPage ? line.gapBefore : 0U;
    height_ = top_ + line.height;
    lines_ = 1;
    tooTall_ = height_ > pageHeight_;
    return true;
  }
  if (line.startsPage) {
    over_ = true;
    return false;
  }
  const std::uint32_t top = height_ + line.gapBefore;
  const std::uint32_t bottom = top + line.height;
  if (bottom <= pageHeight_) {
    if (!line.keepWithPrevious) {
      // The page may end above this line.
      endLines_ = lines_;
      endHeight_ = height_;
    }
    top_ = top;
    height_ = bottom;
    ++lines_;
    return true;
  }
  // The line does not fit. If it is kept with the previous line, the page ends
  // at the last place where it may end. If there is no such place, the lines
  // kept together need more than a page, and the page ends here.
  over_ = true;
  if (line.keepWithPrevious && endLines_ != 0) {
    lines_ = endLines_;
    height_ = endHeight_;
  }
  return false;
}

// ---- Up from the last line ----

PageFromBottom::PageFromBottom(std::span<Entry> entries) noexcept : entries_(entries) {}

PageStatus PageFromBottom::Begin(std::uint16_t height) noexcept {
  // Discards the previous page even if this one cannot begin.
  done_ = false;
  tooTall_ = false;
  cutShort_ = false;
  pageHeight_ = height;
  blocksEnded_ = 0;
  highest_ = Start{};
  mayBegin_ = Start{};
  topGap_ = 0;
  inBlock_ = false;
  cut_ = false;
  head_ = 0;
  size_ = 0;
  blockLines_ = 0;
  bottom_ = 0;
  room_ = 0;
  last_ = PageLine{};
  status_ = PageStatus::kOk;
  if (entries_.size() < kMinEntries) {
    status_ = PageStatus::kNoMemory;
  } else if (height == 0) {
    status_ = PageStatus::kBadHeight;
  }
  return status_;
}

void PageFromBottom::BeginBlock() noexcept {
  if (status_ != PageStatus::kOk || done_) {
    return;
  }
  inBlock_ = true;
  cut_ = false;
  head_ = 0;
  size_ = 0;
  blockLines_ = 0;
  bottom_ = 0;
  // The lines of this block may occupy the page less the lines below them and
  // the gap between the two.
  room_ = static_cast<std::int32_t>(pageHeight_);
  if (highest_.lines != 0) {
    room_ -= static_cast<std::int32_t>(highest_.height) + static_cast<std::int32_t>(topGap_);
  }
}

void PageFromBottom::DropOldest() noexcept {
  head_ = (head_ + 1) % entries_.size();
  --size_;
  cut_ = true;
}

void PageFromBottom::Add(const PageLine& line) noexcept {
  if (status_ != PageStatus::kOk || done_) {
    return;
  }
  if (!inBlock_) {
    BeginBlock();
  }
  // Distances from the top of the block can wrap around in a very long block.
  // PageFromBottom uses only the difference between two of them, which is right
  // because the entries span at most a page and the line being added.
  const bool first = blockLines_ == 0;
  const std::uint32_t top = first ? 0U : bottom_ + line.gapBefore;
  bottom_ = top + line.height;
  ++blockLines_;
  last_ = line;

  if (line.startsPage && !first) {
    // No line above it can be on its page.
    size_ = 0;
    cut_ = true;
  }
  if (size_ == entries_.size()) {
    // No entry is free, so the page can no longer begin with the oldest line.
    DropOldest();
    cutShort_ = true;
  }
  Entry& entry = At(size_);
  ++size_;
  // The gap above a line that starts a page is on the page, so the entry begins
  // at the top of the gap.
  entry.top = line.startsPage ? top - line.gapBefore : top;
  entry.tag = line.tag;
  entry.gap = line.gapBefore;
  entry.flags = static_cast<std::uint8_t>((line.startsPage || !line.keepWithPrevious ? kMayBegin : 0U) |
                                          (line.startsPage ? kStarts : 0U));

  // Drops the oldest lines until the others fit. The page cannot begin with a
  // dropped line later either, because further lines only add to the height.
  while (size_ != 0 && (room_ < 0 || bottom_ - At(0).top > static_cast<std::uint32_t>(room_))) {
    DropOldest();
  }
}

bool PageFromBottom::EndBlock() noexcept {
  if (status_ != PageStatus::kOk || done_) {
    return true;
  }
  inBlock_ = false;
  const std::uint32_t block = blocksEnded_;
  ++blocksEnded_;
  if (blockLines_ == 0) {
    return false;  // The block has no lines, so the page still needs the block above.
  }
  blockLines_ = 0;

  if (size_ == 0) {
    if (highest_.lines == 0) {
      // Even the page's last line does not fit, so it has the page to itself.
      highest_.tag = last_.tag;
      highest_.block = block;
      highest_.lines = 1;
      highest_.height = std::uint32_t{last_.height} + (last_.startsPage ? last_.gapBefore : 0U);
      highest_.starts = last_.startsPage;
      mayBegin_ = highest_;
      tooTall_ = highest_.height > pageHeight_;
    }
    // Otherwise, no line of this block fits above the lines already accepted.
    done_ = true;
    return true;
  }

  // The entries are the lines of this block that fit, the highest first. Below
  // them, after a gap, are the lines accepted from the earlier blocks.
  const std::uint32_t below = highest_.lines == 0 ? 0U : highest_.height + topGap_;
  const std::uint32_t linesBelow = highest_.lines;
  const Entry& oldest = At(0);
  highest_.tag = oldest.tag;
  highest_.block = block;
  highest_.lines = linesBelow + static_cast<std::uint32_t>(size_);
  highest_.height = (bottom_ - oldest.top) + below;
  highest_.starts = Has(oldest.flags, kStarts);
  topGap_ = oldest.gap;

  // Finds the highest of them that may begin a page. If there is none,
  // `mayBegin_` still holds the line found in an earlier block.
  for (std::size_t n = 0; n < size_; ++n) {
    const Entry& entry = At(n);
    if (Has(entry.flags, kMayBegin)) {
      mayBegin_.tag = entry.tag;
      mayBegin_.block = block;
      mayBegin_.lines = linesBelow + static_cast<std::uint32_t>(size_ - n);
      mayBegin_.height = (bottom_ - entry.top) + below;
      mayBegin_.starts = Has(entry.flags, kStarts);
      break;
    }
  }

  // The page needs the block above only if it holds every line of this block
  // and the first of them does not start a page.
  done_ = cut_ || highest_.starts;
  return done_;
}

// ---- Around a line in the middle ----

PageStatus PageHolding::Begin(std::uint16_t height) noexcept {
  // Discards the previous page even if this one cannot begin.
  done_ = false;
  pageHeight_ = height;
  blocksEnded_ = 0;
  asked_ = Start{};
  highest_ = Start{};
  chosen_ = Start{};
  topGap_ = 0;
  inBlock_ = false;
  blockLines_ = 0;
  blockHeight_ = 0;
  sinceBegin_ = 0;
  mayBegin_ = false;
  last_ = PageLine{};
  status_ = height == 0 ? PageStatus::kBadHeight : PageStatus::kOk;
  return status_;
}

void PageHolding::BeginBlock() noexcept {
  if (status_ != PageStatus::kOk || done_) {
    return;
  }
  inBlock_ = true;
  blockLines_ = 0;
  blockHeight_ = 0;
  sinceBegin_ = 0;
  mayBegin_ = false;
}

void PageHolding::Add(const PageLine& line) noexcept {
  if (status_ != PageStatus::kOk || done_) {
    return;
  }
  if (!inBlock_) {
    BeginBlock();
  }
  const bool first = blockLines_ == 0;
  const std::uint32_t step = std::uint32_t{line.height} + (first ? 0U : line.gapBefore);
  blockHeight_ = std::min(blockHeight_ + step, kFarTooHigh);
  if (first) {
    firstTag_ = line.tag;
    firstGap_ = line.gapBefore;
  }
  if (line.startsPage || !line.keepWithPrevious) {
    // This is the lowest line so far that may begin a page. The gap above a
    // line that starts a page is on the page.
    mayBegin_ = true;
    beginTag_ = line.tag;
    beginLine_ = blockLines_;
    sinceBegin_ = std::uint32_t{line.height} + (line.startsPage ? line.gapBefore : 0U);
  } else if (mayBegin_) {
    sinceBegin_ = std::min(sinceBegin_ + step, kFarTooHigh);
  }
  ++blockLines_;
  last_ = line;
}

bool PageHolding::EndBlock() noexcept {
  if (status_ != PageStatus::kOk || done_) {
    return true;
  }
  inBlock_ = false;
  const std::uint32_t block = blocksEnded_;
  ++blocksEnded_;
  if (blockLines_ == 0) {
    return false;  // The block has no lines, so the page still needs the block above.
  }
  const std::uint32_t lines = blockLines_;
  blockLines_ = 0;

  const bool lowest = highest_.lines == 0;
  if (lowest) {
    // The requested line is the last line of the first block that has lines.
    asked_.tag = last_.tag;
    asked_.block = block;
    asked_.lines = 1;
    asked_.height = std::uint32_t{last_.height} + (last_.startsPage ? last_.gapBefore : 0U);
  }
  const std::uint32_t below = lowest ? 0U : highest_.height + topGap_;

  if (mayBegin_) {
    // The page begins with the lowest line that may begin one, if the requested
    // line then fits on the page. If the two are the same line, the page begins
    // with it at any height.
    const std::uint32_t height = sinceBegin_ + below;
    chosen_ = asked_;
    if (height <= pageHeight_ || (lowest && beginLine_ + 1 == lines)) {
      chosen_.tag = beginTag_;
      chosen_.block = block;
      chosen_.lines = highest_.lines + (lines - beginLine_);
      chosen_.height = height;
    }
    done_ = true;
    return true;
  }

  // None of this block's lines may begin a page. If they and the lines below
  // them need more than a page, a page from a higher line cannot hold the
  // requested line either.
  const std::uint32_t height = blockHeight_ + below;
  if (height > pageHeight_) {
    chosen_ = asked_;
    done_ = true;
    return true;
  }
  highest_.tag = firstTag_;
  highest_.block = block;
  highest_.lines += lines;
  highest_.height = height;
  topGap_ = firstGap_;
  return false;
}

}  // namespace bn::layout

#include "reader/page_count.h"

#include <algorithm>
#include <cstdio>
#include <limits>

namespace bn::reader {

using layout::ChapterPage;
using layout::ChapterPlace;

namespace {

bool Before(ChapterPlace a, ChapterPlace b) noexcept {
  return a.block < b.block || (a.block == b.block && a.into < b.into);
}

}  // namespace

void PageCount::Begin(std::size_t chapter) noexcept {
  Reset();
  chapter_ = chapter;
}

void PageCount::Reset() noexcept {
  // Field by field: a whole PageCount is too large a temporary for the
  // device's stack. Compaction clears the slots before their first use.
  chapter_.reset();
  next_ = {};
  pages_ = 0;
  apart_ = 1;
  state_ = State::kCounting;
}

void PageCount::LayoutFailed() noexcept {
  if (state_ == State::kCounting) {
    state_ = State::kFailed;
  } else if (state_ == State::kDone) {
    state_ = State::kPaused;
  }
}

void PageCount::Resume() noexcept {
  if (Paused()) {
    state_ = State::kDone;
  }
}

// ---- Places in 4 bytes ----

std::optional<std::uint32_t> PageCount::Pack(ChapterPlace place) noexcept {
  if (place.block > kMostBlock || place.into > kMostInto) {
    return std::nullopt;
  }
  return (place.block << kIntoBits) | place.into;
}

std::uint32_t PageCount::PackOrLast(ChapterPlace place) noexcept {
  return Pack(place).value_or(std::numeric_limits<std::uint32_t>::max());
}

ChapterPlace PageCount::Unpack(std::uint32_t packed) noexcept {
  return {.block = packed >> kIntoBits, .into = packed & kMostInto};
}

// ---- Stretches ----

std::size_t PageCount::StretchAt(std::uint32_t packed) const noexcept {
  const auto* const kept = kept_.data();
  const auto upTo = static_cast<std::size_t>(std::upper_bound(kept, kept + Kept(), packed) - kept);
  // Every chapter's first page begins at its first line, so no page begins
  // before the first page.
  return std::max<std::size_t>(upTo, 1) - 1;
}

std::size_t PageCount::PagesAfterFirst(std::size_t which) const noexcept {
  return std::min<std::size_t>(apart_, pages_ - (which * apart_)) - 1;
}

std::span<const std::uint32_t> PageCount::StartsIn(std::size_t which) const noexcept {
  if (apart_ == 1) {
    return {};
  }
  const std::size_t slot = Slot(which);
  const std::size_t tag = kept_[slot];
  if (tag / kMostApart != which) {
    return {};
  }
  return std::span(kept_).subspan(slot + 1, tag % kMostApart);
}

std::optional<std::size_t> PageCount::Missing(ChapterPlace target) const noexcept {
  if (apart_ == 1) {
    return std::nullopt;
  }
  const std::uint32_t packed = PackOrLast(target);
  const std::size_t at = StretchAt(packed);
  const auto starts = StartsIn(at);
  if (starts.size() < PagesAfterFirst(at) && packed > (starts.empty() ? kept_[at] : starts.back())) {
    return at;
  }
  if (at > 0 && StartsIn(at - 1).size() < PagesAfterFirst(at - 1)) {
    return at - 1;
  }
  return std::nullopt;
}

// ---- Counting ----

std::optional<PageCount::Page> PageCount::Next(ChapterPlace target) const noexcept {
  if (chapter_ && state_ == State::kCounting) {
    return Page{.first = next_, .number = pages_ + 1};
  }
  if (state_ != State::kDone) {
    return std::nullopt;
  }
  const std::optional<std::size_t> which = Missing(target);
  if (!which) {
    return std::nullopt;
  }
  const std::span<const std::uint32_t> starts = StartsIn(*which);
  return Page{.first = Unpack(starts.empty() ? kept_[*which] : starts.back()),
              .number = (*which * apart_) + starts.size() + 1};
}

void PageCount::Remember(const ChapterPage& page) noexcept {
  if (state_ != State::kDone || apart_ == 1 || !page.filledDown || page.cutShort) {
    return;
  }
  // Up can fill a different page. Even Down after a jump can start inside
  // a counted page. Only an exact match establishes the next boundary.
  const auto asked = Next(page.next);
  if (asked && asked->first == page.first) {
    Add(page.next, page, next_);
  }
}

void PageCount::Add(ChapterPlace target, const ChapterPage& page, ChapterPlace end) noexcept {
  const std::optional<Page> asked = Next(target);
  if (!asked) {
    return;
  }
  if (!page.found || page.lines == 0 || !page.filledDown) {
    LayoutFailed();
    return;
  }
  // After the first page we always request an exact line start. A page
  // that contradicts a known boundary makes the numbers unreliable.
  if ((pages_ != 0 && page.first != asked->first) || !Before(page.first, page.next) || Before(end, page.next) ||
      (Done() && end != next_)) {
    state_ = State::kFailed;
    return;
  }
  if (!Done()) {
    AddToChapter(page, end);
  } else {
    AddToStretch((asked->number - 1) / apart_, page.next, end);
  }
}

void PageCount::AddToChapter(const ChapterPage& page, ChapterPlace end) noexcept {
  // Where the page begins, as the finder reports a page that Down shows.
  const std::optional<std::uint32_t> begins = Pack(page.first);
  if (!begins) {
    state_ = State::kTooLong;
    return;
  }
  const std::size_t capacity = apart_ == 1 ? kMostKept : kSparse;
  if (pages_ == capacity * apart_) {
    // No room for another: keep every second one of those kept.
    for (std::size_t i = 1; i < capacity / 2; ++i) {
      kept_[i] = kept_[i * 2];
    }
    if (apart_ == 1) {
      // The last slots no longer hold chapter starts. Clear their tags.
      for (std::size_t i = 0; i < kStretches; ++i) {
        kept_[Slot(i)] = 0;
      }
    }
    apart_ *= 2;
  }
  if (pages_ % apart_ == 0) {
    kept_[pages_ / apart_] = *begins;
  }
  ++pages_;
  next_ = page.next;
  if (next_ == end) {
    state_ = State::kDone;
  } else if (pages_ == kMostPages) {
    // A further page would exceed the limit. No need to lay it out.
    state_ = State::kTooLong;
  }
}

void PageCount::AddToStretch(std::size_t which, ChapterPlace next, ChapterPlace end) noexcept {
  // The page after begins in the stretch too, unless the pager laid this page
  // out otherwise than it did when the whole chapter was counted.
  const std::uint32_t begins = PackOrLast(next);
  if (begins >= (which + 1 < Kept() ? kept_[which + 1] : PackOrLast(end))) {
    state_ = State::kFailed;
    return;
  }
  const std::size_t slot = Slot(which);
  const std::size_t count = StartsIn(which).size() + 1;
  kept_[slot + count] = begins;
  kept_[slot] = static_cast<std::uint32_t>(which * kMostApart + count);
}

// ---- Numbers ----

std::optional<PageCount::Number> PageCount::NumberOf(std::size_t chapter, ChapterPlace first) const noexcept {
  if (!Done() || chapter_ != chapter || !Before(first, next_)) {
    return std::nullopt;
  }
  const std::uint32_t packed = PackOrLast(first);
  const std::size_t which = StretchAt(packed);
  const std::size_t number = (which * apart_) + 1;
  if (packed == kept_[which]) {
    return Number{.page = number, .pages = pages_};
  }
  const std::span<const std::uint32_t> starts = StartsIn(which);
  // A partial stretch already answers every query up to its last known start.
  if (starts.size() < PagesAfterFirst(which) && (starts.empty() || packed > starts.back())) {
    return std::nullopt;
  }
  const auto after = static_cast<std::size_t>(std::ranges::upper_bound(starts, packed) - starts.begin());
  return Number{.page = number + after, .pages = pages_};
}

std::string_view PageCount::Write(std::optional<Number> number, std::span<char> out) noexcept {
  if (!number || out.empty()) {
    return {};
  }
  const int written = std::snprintf(out.data(), out.size(), "%zu/%zu", number->page, number->pages);
  if (written <= 0 || static_cast<std::size_t>(written) >= out.size()) {
    return {};
  }
  return {out.data(), static_cast<std::size_t>(written)};
}

}  // namespace bn::reader

#include "reader/page_count.h"

#include <algorithm>
#include <cstdio>

namespace bn::reader {

void PageCount::Begin(std::size_t chapter) noexcept {
  Reset();
  chapter_ = chapter;
}

void PageCount::Reset() noexcept {
  // Field by field: a whole PageCount is too large a temporary for the
  // device's stack. The starts past pages_ are never read.
  chapter_.reset();
  next_ = {};
  pages_ = 0;
  done_ = false;
  tooLong_ = false;
  failed_ = false;
}

std::optional<std::uint32_t> PageCount::Pack(layout::ChapterPlace place) noexcept {
  if (place.block > kMostBlock || place.into > kMostInto) {
    return std::nullopt;
  }
  return (place.block << kIntoBits) | place.into;
}

void PageCount::Add(const layout::ChapterPage& page, layout::ChapterPlace end) noexcept {
  if (Over() || !chapter_) {
    return;
  }
  // A page that does not move on would be counted again and again.
  if (!page.found || page.lines == 0 || page.next == next_) {
    failed_ = true;
    return;
  }
  // Where the page begins, as the finder reports a page that Down shows.
  const std::optional<std::uint32_t> packed = Pack(page.first);
  if (pages_ == kMostPages || !packed) {
    tooLong_ = true;
    return;
  }
  starts_[pages_++] = *packed;
  next_ = page.next;
  done_ = next_ == end;
}

std::optional<PageCount::Number> PageCount::NumberOf(std::size_t chapter, layout::ChapterPlace first) const noexcept {
  if (!done_ || chapter_ != chapter || pages_ == 0) {
    return std::nullopt;
  }
  // A place too far into the chapter to pack is past every page start.
  const std::optional<std::uint32_t> packed = Pack(first);
  const auto* const starts = starts_.data();
  const std::size_t page =
      packed ? static_cast<std::size_t>(std::upper_bound(starts, starts + pages_, *packed) - starts) : pages_;
  // Every chapter's first page begins at its first line, so no page begins
  // before the first page.
  return Number{.page = std::max<std::size_t>(page, 1), .pages = pages_};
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

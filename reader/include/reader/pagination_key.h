#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>

#include "epub/bundle.h"
#include "layout/chapter_hyphenators.h"
#include "layout/reading_choices.h"

namespace bn::reader {

// Raise this when a change to measurement, line breaking or paging can move a
// page boundary with all the inputs below unchanged. A firmware release alone
// leaves the rules unchanged.
inline constexpr std::uint32_t kPaginationRules = 4;

// Both parts must match to reuse the count of a chapter. The layout is shared
// by a book's chapters. Each chapter also depends on its imported content and
// the hyphenation tables that the setting selected for its languages.
struct PaginationKey {
  std::uint32_t layout = 0;
  std::uint32_t chapter = 0;

  bool operator==(const PaginationKey&) const noexcept = default;
};

// Pass the font image's layout checksum and the choices the setting applied.
// Returns no key for a chapter outside the book or a hyphenation table whose
// identity the reader does not know.
std::optional<PaginationKey> MakePaginationKey(std::uint32_t fonts, const layout::ReadingChoices& choices,
                                               const layout::ChapterHyphenators& hyphenators,
                                               const epub::BundleBook& book, std::size_t chapter,
                                               const epub::BundleChapter& record) noexcept;

}  // namespace bn::reader

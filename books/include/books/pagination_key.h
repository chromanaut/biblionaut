#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>

#include "epub/bundle.h"
#include "layout/chapter_hyphenators.h"
#include "layout/reading_choices.h"

namespace bn::reader {

// The version of the rules that turn the inputs of the key into pages. Raise it
// when a change to measuring, line breaking, hyphenation, or page breaking can
// move a page's start for the same inputs.
inline constexpr std::uint32_t kPaginationRules = 6;

// Identifies everything that decides where a chapter's pages begin. A saved
// count is valid only if both parts match. docs/pagination-key.md lists what
// each part covers.
struct PaginationKey {
  std::uint32_t layout = 0;   // The fonts and the reading choices, the same for all of a book's chapters.
  std::uint32_t chapter = 0;  // The chapter's imported content and its hyphenation tables.

  bool operator==(const PaginationKey&) const noexcept = default;
};

// Returns the key for `chapter`, whose record is `record`. `fonts` is the
// layout checksum of the fonts, and `choices` are the choices that the setting
// applied (FaceSetting::Choices()). Returns nothing if the book has no such
// chapter, or if a hyphenation table is not a built-in one.
std::optional<PaginationKey> MakePaginationKey(std::uint32_t fonts, const layout::ReadingChoices& choices,
                                               const layout::ChapterHyphenators& hyphenators,
                                               const epub::BundleBook& book, std::size_t chapter,
                                               const epub::BundleChapter& record) noexcept;

}  // namespace bn::reader

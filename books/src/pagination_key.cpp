#include "books/pagination_key.h"

#include <array>
#include <cstdint>
#include <optional>
#include <utility>

#include "core/checksum.h"
#include "core/endian.h"
#include "hyphenation/built_in.h"
#include "layout/hyphenator.h"

namespace bn::reader {
namespace {

// A CRC-32 over little-endian 32-bit numbers, so that padding and the host's
// byte order do not affect it.
class KeySum {
 public:
  KeySum& Add(std::uint32_t value) noexcept {
    std::array<std::uint8_t, 4> bytes{};
    core::StoreLe32(bytes, value);
    sum_ = core::Crc32(bytes, sum_);
    return *this;
  }

  std::uint32_t Sum() const noexcept { return sum_; }

 private:
  std::uint32_t sum_ = 0;
};

// The structured bindings here and in LayoutKey() fail to compile when a struct
// gains a field, so that whoever adds one decides whether the key covers it.
void AddGaps(KeySum& sum, const layout::HyphenGaps& gaps) noexcept {
  const auto& [hyphen, inARow, beforeLastLine] = gaps;
  sum.Add(hyphen).Add(inARow).Add(beforeLastLine);
}

std::uint32_t LayoutKey(std::uint32_t fonts, const layout::ReadingChoices& choices) noexcept {
  const auto& [kind, family, size, body, pageWidth, pageHeight, pageMargin, justification, spacing, raggedHyphens,
               justifiedHyphens] = choices;
  KeySum sum;
  sum.Add(kPaginationRules).Add(fonts);
  // Family 0 adds nothing to the role's number, so an image without named
  // families gives the role's number alone.
  sum.Add(std::to_underlying(kind) | (std::uint32_t{family} << 8U)).Add(size).Add(std::to_underlying(body));
  sum.Add(pageWidth).Add(pageHeight).Add(pageMargin).Add(std::to_underlying(justification));
  const auto& [mostMargin, mostIndent, mostSpace, leastLineHeight, mostLineHeight, mostLetterSpacing,
               mostLetterTightening] = spacing;
  sum.Add(mostMargin).Add(mostIndent).Add(mostSpace).Add(leastLineHeight).Add(mostLineHeight);
  sum.Add(mostLetterSpacing).Add(mostLetterTightening);
  AddGaps(sum, raggedHyphens);
  AddGaps(sum, justifiedHyphens);
  return sum.Sum();
}

// Recognizes a built-in table by its address. The identifier does not depend on
// where the linker placed the table.
std::optional<std::uint32_t> TableId(const layout::Hyphenator& hyphenator) noexcept {
  const auto table = hyphenator.Table();
  for (const auto& patterns : hyphenation::BuiltIn()) {
    if (patterns.table.data() == table.data() && patterns.table.size() == table.size()) {
      return patterns.id;
    }
  }
  return std::nullopt;
}

}  // namespace

std::optional<PaginationKey> MakePaginationKey(std::uint32_t fonts, const layout::ReadingChoices& choices,
                                               const layout::ChapterHyphenators& hyphenators,
                                               const epub::BundleBook& book, std::size_t chapter,
                                               const epub::BundleChapter& record) noexcept {
  if (chapter >= book.documents) {
    return std::nullopt;
  }
  KeySum sum;
  sum.Add(book.textRules).Add(book.importer);
  sum.Add(book.epubBytes).Add(book.epubDirectoryChecksum).Add(book.packageChecksum);
  sum.Add(static_cast<std::uint32_t>(chapter)).Add(std::to_underlying(record.state));
  sum.Add(record.segmentBytes).Add(record.directoryChecksum).Add(record.blocks).Add(record.characters);
  // Adds only the numbers that have a table, so a language without one, or a
  // different spelling of a tag, does not change the key.
  for (std::uint8_t language = 0; language < layout::ChapterHyphenators::kNumbers; ++language) {
    if (const auto* hyphenator = hyphenators.For(language)) {
      const auto id = TableId(*hyphenator);
      if (!id) {
        return std::nullopt;
      }
      sum.Add(language).Add(*id);
    }
  }
  return PaginationKey{.layout = LayoutKey(fonts, choices), .chapter = sum.Sum()};
}

}  // namespace bn::reader

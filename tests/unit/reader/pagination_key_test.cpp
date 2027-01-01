#include "books/pagination_key.h"

#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

#include "draw/font.h"
#include "hyphenation/built_in.h"
#include "layout/hyphenator.h"

namespace bn::reader {
namespace {

struct Inputs {
  std::uint32_t fonts = 0x12345678;
  layout::ReadingChoices choices{.pageWidth = 400, .pageHeight = 600, .pageMargin = 10, .spacing = {}};
  epub::BundleBook book{.textRules = 13,
                        .importer = 15,
                        .epubBytes = 8000,
                        .epubDirectoryChecksum = 1234,
                        .packageChecksum = 5678,
                        .documents = 3};
  std::size_t chapter = 1;
  epub::BundleChapter record{.state = epub::ChapterState::kWhole,
                             .segmentBytes = 2048,
                             .directoryChecksum = 987,
                             .blocks = 17,
                             .characters = 1890};

  std::optional<PaginationKey> Key(const layout::ChapterHyphenators& tables = {}) const {
    return MakePaginationKey(fonts, choices, tables, book, chapter, record);
  }
};

TEST(PaginationKey, HasAStableEncodingAcrossBuilds) {
  // Computed separately from the little-endian numbers, for kPaginationRules 6.
  constexpr PaginationKey kExpected{.layout = 0x9F28B19DU, .chapter = 0x5899C775U};
  EXPECT_EQ(Inputs().Key(), kExpected);
}

TEST(PaginationKey, SeparatesLayoutsOfTheSameChapter) {
  const auto original = Inputs().Key();
  ASSERT_TRUE(original);
  const auto change = [&](auto edit) {
    Inputs inputs;
    edit(inputs);
    const auto key = inputs.Key();
    ASSERT_TRUE(key);
    EXPECT_NE(key->layout, original->layout);
    EXPECT_EQ(key->chapter, original->chapter);
  };
  change([](Inputs& i) { ++i.fonts; });
  change([](Inputs& i) { i.choices.family = 1; });
  change([](Inputs& i) { i.choices.kind = draw::FaceRole::kSans; });
  change([](Inputs& i) { ++i.choices.size; });
  change([](Inputs& i) { i.choices.body = layout::BodyClass::kSans; });
  change([](Inputs& i) { ++i.choices.pageWidth; });
  change([](Inputs& i) { ++i.choices.pageHeight; });
  change([](Inputs& i) { ++i.choices.pageMargin; });
  change([](Inputs& i) { i.choices.justification = layout::Justification::kJustified; });
  change([](Inputs& i) { ++i.choices.spacing.mostMargin; });
  change([](Inputs& i) { ++i.choices.spacing.mostIndent; });
  change([](Inputs& i) { ++i.choices.spacing.mostSpace; });
  change([](Inputs& i) { ++i.choices.spacing.leastLineHeight; });
  change([](Inputs& i) { ++i.choices.spacing.mostLineHeight; });
  change([](Inputs& i) { ++i.choices.spacing.mostLetterSpacing; });
  change([](Inputs& i) { ++i.choices.spacing.mostLetterTightening; });
  change([](Inputs& i) { ++i.choices.raggedHyphens.hyphen; });
  change([](Inputs& i) { ++i.choices.raggedHyphens.inARow; });
  change([](Inputs& i) { ++i.choices.raggedHyphens.beforeLastLine; });
  change([](Inputs& i) { ++i.choices.justifiedHyphens.hyphen; });
  change([](Inputs& i) { ++i.choices.justifiedHyphens.inARow; });
  change([](Inputs& i) { ++i.choices.justifiedHyphens.beforeLastLine; });
}

TEST(PaginationKey, SeparatesBooksAndChaptersUnderTheSameLayout) {
  const auto original = Inputs().Key();
  ASSERT_TRUE(original);
  const auto change = [&](auto edit) {
    Inputs inputs;
    edit(inputs);
    const auto key = inputs.Key();
    ASSERT_TRUE(key);
    EXPECT_EQ(key->layout, original->layout);
    EXPECT_NE(key->chapter, original->chapter);
  };
  change([](Inputs& i) { ++i.book.textRules; });
  change([](Inputs& i) { ++i.book.importer; });
  change([](Inputs& i) { ++i.book.epubBytes; });
  change([](Inputs& i) { ++i.book.epubDirectoryChecksum; });
  change([](Inputs& i) { ++i.book.packageChecksum; });
  change([](Inputs& i) { ++i.chapter; });
  change([](Inputs& i) { i.record.state = epub::ChapterState::kCutShort; });
  change([](Inputs& i) { ++i.record.segmentBytes; });
  change([](Inputs& i) { ++i.record.directoryChecksum; });
  change([](Inputs& i) { ++i.record.blocks; });
  change([](Inputs& i) { ++i.record.characters; });
}

TEST(PaginationKey, IgnoresBuildTimeAndLocationButRequiresAChapterInTheBook) {
  Inputs inputs;
  inputs.book.madeBy[0] = 'x';
  inputs.book.epubModified = 4567;
  inputs.record.segmentOffset = 4096;
  EXPECT_EQ(inputs.Key(), Inputs().Key());
  inputs.chapter = inputs.book.documents;
  EXPECT_FALSE(inputs.Key());
}

TEST(PaginationKey, UsesTheSelectedTablesByLanguageNumber) {
  const Inputs inputs;
  const auto bytes = hyphenation::BuiltIn().front().table;
  std::array<layout::Hyphenator, 1> tables;
  ASSERT_EQ(tables[0].Open(bytes), layout::HyphenStatus::kOk);
  const auto key = [&](std::string_view fallback, std::string_view book, std::string_view passage) {
    const std::array<std::string_view, 1> tags = {passage};
    return inputs.Key(layout::ChapterHyphenators(tables, fallback, book, tags));
  };
  const auto english = key("en", "", "");
  if (!english) {
    FAIL() << "the built-in English table has no key";
  }
  EXPECT_EQ(key("de", "ENG", ""), english);
  EXPECT_EQ(key("en", "fr", ""), inputs.Key());
  EXPECT_NE(english, inputs.Key());
  const auto passage = key("de", "fr", "en-US");
  if (!passage) {
    FAIL() << "the English passage has no key";
  }
  EXPECT_EQ(passage->layout, english->layout);
  EXPECT_NE(passage->chapter, english->chapter);
  EXPECT_NE(passage, inputs.Key());

  // A copy of the table is not a built-in table, so it has no identifier.
  const std::vector<std::uint8_t> copy(bytes.begin(), bytes.end());
  ASSERT_EQ(tables[0].Open(copy), layout::HyphenStatus::kOk);
  EXPECT_FALSE(key("en", "", ""));
  EXPECT_EQ(key("en", "fr", ""), inputs.Key());
}

}  // namespace
}  // namespace bn::reader

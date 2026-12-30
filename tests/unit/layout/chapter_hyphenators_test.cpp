#include "layout/chapter_hyphenators.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <expected>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "bundle_builder.h"
#include "core/block_file.h"
#include "core/storage.h"
#include "epub/bundle.h"
#include "epub/segment.h"
#include "hyphen_patterns.h"
#include "layout/hyphenator.h"
#include "storage_fakes.h"

namespace {

using bn::layout::ChapterHyphenators;
using bn::layout::Hyphenator;
using bn::layout::LanguageCode;
using bn::layout::LanguageCodeAt;
using bn::layout::LanguageCodeCount;
using bn::layout::SameLanguage;

constexpr std::string_view kAmerican = "en-US";

TEST(SameLanguage, ComparesThePrimarySubtagCaseInsensitively) {
  for (const std::string_view written : {"en", "en-US", "EN-gb", "En", "en-Latn-US", "en-x-mine", "EN"}) {
    EXPECT_TRUE(SameLanguage(written, kAmerican)) << written;
    EXPECT_TRUE(SameLanguage(kAmerican, written)) << written;
  }
  EXPECT_TRUE(SameLanguage("de-1996", "DE"));
  for (const std::string_view written : {"de", "de-DE", "enm", "e", "fr-CA", "und", "x-en", "ger"}) {
    EXPECT_FALSE(SameLanguage(written, kAmerican)) << written;
  }
}

TEST(SameLanguage, AcceptsTheUnderscoreSomeBooksWriteForAHyphen) {
  EXPECT_TRUE(SameLanguage("en_US", kAmerican));
  EXPECT_TRUE(SameLanguage("EN_gb", "en"));
  EXPECT_FALSE(SameLanguage("enm_GB", kAmerican));
}

TEST(SameLanguage, ReadsAThreeLetterCodeAsItsTwoLetterOne) {
  EXPECT_TRUE(SameLanguage("eng", kAmerican));
  EXPECT_TRUE(SameLanguage("EN", "eng"));
  EXPECT_TRUE(SameLanguage("eng", "eng"));
  EXPECT_TRUE(SameLanguage("eng-US", "en"));
  EXPECT_TRUE(SameLanguage("ENG_gb", kAmerican));
  EXPECT_TRUE(SameLanguage("Eng", "EN-gb"));
  // German has a bibliographic code and a terminological one, as French and
  // Chinese do.
  EXPECT_TRUE(SameLanguage("ger", "de-1996"));
  EXPECT_TRUE(SameLanguage("DEU", "ger"));
  EXPECT_TRUE(SameLanguage("fre", "fra-FR"));
  EXPECT_TRUE(SameLanguage("chi", "zh-Hant"));
  EXPECT_TRUE(SameLanguage("zho", "chi"));
  EXPECT_FALSE(SameLanguage("enm", "eng"));
  EXPECT_FALSE(SameLanguage("engl", kAmerican));
  EXPECT_FALSE(SameLanguage("eng", "de"));
  EXPECT_FALSE(SameLanguage("ger", "fre"));
  EXPECT_FALSE(SameLanguage("eng", ""));
  // A code that has no two-letter form stands for itself.
  EXPECT_TRUE(SameLanguage("grc", "GRC"));
  EXPECT_FALSE(SameLanguage("grc", "el"));
}

TEST(SameLanguage, ReturnsFalseForATagWithNoPrimarySubtag) {
  for (const std::string_view written : {"", "-en", "_en", "-", "-US"}) {
    EXPECT_FALSE(SameLanguage(written, kAmerican)) << written;
    EXPECT_FALSE(SameLanguage(written, written)) << written;
  }
  EXPECT_FALSE(SameLanguage("en", ""));
}

TEST(LanguageCodes, AreSortedUniqueAndLowercaseWithATwoLetterCodeEach) {
  std::vector<LanguageCode> codes;
  codes.reserve(LanguageCodeCount());
  for (std::size_t i = 0; i < LanguageCodeCount(); ++i) {
    codes.push_back(LanguageCodeAt(i));
  }
  ASSERT_EQ(codes.size(), 203U);
  EXPECT_TRUE(LanguageCodeAt(codes.size()).three.empty()) << "nothing past the last";
  std::set<std::string_view> seen;
  for (std::size_t i = 0; i < codes.size(); ++i) {
    EXPECT_EQ(codes[i].three.size(), 3U) << i;
    EXPECT_EQ(codes[i].two.size(), 2U) << i;
    for (const std::string_view code : {codes[i].three, codes[i].two}) {
      EXPECT_TRUE(std::ranges::all_of(code, [](char ch) { return ch >= 'a' && ch <= 'z'; })) << code;
    }
    EXPECT_TRUE(seen.insert(codes[i].three).second) << codes[i].three << " twice";
    if (i != 0) {
      EXPECT_LT(codes[i - 1].three, codes[i].three) << i;
    }
  }
  // A few of the codes, as the list states them.
  const auto two = [&](std::string_view three) {
    const auto found = std::ranges::find(codes, three, &LanguageCode::three);
    return found == codes.end() ? std::string_view() : found->two;
  };
  EXPECT_EQ(two("eng"), "en");
  EXPECT_EQ(two("ger"), "de");
  EXPECT_EQ(two("deu"), "de");
  EXPECT_EQ(two("fre"), "fr");
  EXPECT_EQ(two("fra"), "fr");
  EXPECT_EQ(two("chi"), "zh");
  EXPECT_EQ(two("zho"), "zh");
  EXPECT_EQ(two("enm"), "") << "Middle English has no two-letter code";
}

// Hyphenators, each open on a table that names its language.
struct Tables {
  explicit Tables(const std::vector<std::string_view>& languages) {
    for (const std::string_view language : languages) {
      tables.push_back(bn::test::PlainHyphenTable({"1a"}, 1, 1, {}, language));
    }
    hyphenators.resize(tables.size());
    for (std::size_t i = 0; i < tables.size(); ++i) {
      EXPECT_EQ(hyphenators[i].Open(tables[i]), bn::layout::HyphenStatus::kOk);
    }
  }
  Hyphenator* At(std::size_t i) { return &hyphenators[i]; }

  std::vector<std::vector<std::uint8_t>> tables;
  std::vector<Hyphenator> hyphenators;
};

TEST(ChapterHyphenators, HasNoHyphenatorForAnyLanguageWhenGivenNoChapter) {
  const ChapterHyphenators none;
  for (unsigned language = 0; language < 256; ++language) {
    EXPECT_EQ(none.For(static_cast<std::uint8_t>(language)), nullptr) << language;
  }
}

TEST(ChapterHyphenators, UsesTheEnglishTableForAnEnglishBookAndTheGermanOneForItsGerman) {
  Tables tables({"en-US", "de-1996"});
  const std::array<std::string_view, 3> chapter = {"de", "la", "en-GB"};
  const ChapterHyphenators chosen(tables.hyphenators, "en", "en-GB", chapter);
  EXPECT_EQ(chosen.For(0), tables.At(0));
  EXPECT_EQ(chosen.For(1), tables.At(1));
  EXPECT_EQ(chosen.For(2), nullptr) << "no table of Latin";
  EXPECT_EQ(chosen.For(3), tables.At(0));
}

TEST(ChapterHyphenators, UsesTheEnglishTableForEnglishInAGermanBookAndNoneForTheBook) {
  Tables tables({"en-US"});
  const std::array<std::string_view, 2> chapter = {"en", "fr"};
  const ChapterHyphenators chosen(tables.hyphenators, "en", "de", chapter);
  EXPECT_EQ(chosen.For(0), nullptr);
  EXPECT_EQ(chosen.For(1), tables.At(0));
  EXPECT_EQ(chosen.For(2), nullptr);
}

TEST(ChapterHyphenators, MatchesTagsInEitherCaseWithRegionsAndOfThreeLetters) {
  Tables tables({"en-US"});
  const std::array<std::string_view, 6> chapter = {"En", "en-gb", "fr-CA", "EN_au", "ENM", "eng"};
  const ChapterHyphenators chosen(tables.hyphenators, "en", "eng", chapter);
  for (const int language : {0, 1, 2, 4, 6}) {
    EXPECT_EQ(chosen.For(static_cast<std::uint8_t>(language)), tables.At(0)) << language;
  }
  EXPECT_EQ(chosen.For(3), nullptr);
  EXPECT_EQ(chosen.For(5), nullptr);
  EXPECT_EQ(chosen.For(7), nullptr);
}

TEST(ChapterHyphenators, TreatsABookThatNamesNoLanguageAsInTheDefaultLanguage) {
  Tables tables({"en-US", "de"});
  const std::array<std::string_view, 2> chapter = {"de", "en"};
  EXPECT_EQ(ChapterHyphenators(tables.hyphenators, "en", "", chapter).For(0), tables.At(0));
  EXPECT_EQ(ChapterHyphenators(tables.hyphenators, "ger", "", chapter).For(0), tables.At(1));
  EXPECT_EQ(ChapterHyphenators(tables.hyphenators, "fr", "", chapter).For(0), nullptr);
  EXPECT_EQ(ChapterHyphenators(tables.hyphenators, "", "", chapter).For(0), nullptr);
  // A book whose language tag has no primary subtag is in no language.
  EXPECT_EQ(ChapterHyphenators(tables.hyphenators, "en", "-", chapter).For(0), nullptr);
}

TEST(ChapterHyphenators, ChoosesTheFirstHyphenatorWithATableOfTheLanguageOpen) {
  Tables tables({"de-AT", "de-DE", "en"});
  // ChapterHyphenators skips a hyphenator that has no table open.
  tables.hyphenators.insert(tables.hyphenators.begin(), Hyphenator());
  const std::array<std::string_view, 1> chapter = {"DE"};
  const ChapterHyphenators chosen(tables.hyphenators, "en", "en", chapter);
  EXPECT_EQ(chosen.For(0), tables.At(3));
  EXPECT_EQ(chosen.For(1), tables.At(1));
  // A table that names no language is used for no language.
  Tables unnamed({""});
  EXPECT_EQ(ChapterHyphenators(unnamed.hyphenators, "", "", chapter).For(0), nullptr);
}

TEST(ChapterHyphenators, HasNoHyphenatorForANumberTheChapterHasNoLanguageOf) {
  Tables tables({"en"});
  const std::array<std::string_view, 2> chapter = {"en", "en"};
  const ChapterHyphenators chosen(tables.hyphenators, "en", "en", chapter);
  EXPECT_EQ(chosen.For(2), tables.At(0));
  for (unsigned language = 3; language < 256; ++language) {
    EXPECT_EQ(chosen.For(static_cast<std::uint8_t>(language)), nullptr) << language;
  }
}

TEST(ChapterHyphenators, IgnoresTagsPastTheMostAChapterCanHave) {
  Tables tables({"en"});
  const std::vector<std::string_view> chapter(bn::epub::kSegmentLanguages + 3, "en");
  const ChapterHyphenators chosen(tables.hyphenators, "en", "en", chapter);
  for (unsigned language = 0; language <= bn::epub::kSegmentLanguages; ++language) {
    EXPECT_EQ(chosen.For(static_cast<std::uint8_t>(language)), tables.At(0)) << language;
  }
  EXPECT_EQ(chosen.For(static_cast<std::uint8_t>(bn::epub::kSegmentLanguages + 1)), nullptr);
}

TEST(ChapterHyphenators, ReadsTheLanguagesOfAnOpenSegment) {
  bn::test::FakeStorage storage;
  ASSERT_EQ(storage.Start(), bn::core::StorageStatus::kOk);
  bn::test::BookChapter chapter;
  chapter.blocks.push_back(bn::test::BookParagraph("Ein Satz."));
  chapter.languages = {"de-AT", "EN-gb", "la", "en"};
  ASSERT_TRUE(bn::test::WriteBundle(storage, "/b", {chapter}));

  alignas(4) std::array<std::uint8_t, 4096> buffer{};
  alignas(4) std::array<std::uint8_t, bn::epub::kBundlePageBytes> page{};
  alignas(4) std::array<std::uint8_t, bn::epub::kBundlePageBytes> readerPage{};
  bn::core::BlockFile file(buffer);
  ASSERT_EQ(file.Open(storage, "/b", bn::core::OpenMode::kRead), bn::core::StorageStatus::kOk);
  bn::epub::Bundle bundle(page);
  ASSERT_EQ(bundle.Open(file), bn::epub::BundleStatus::kOk);
  const std::expected<bn::epub::BundleChapter, bn::epub::BundleStatus> record = bundle.ReadChapter(0);
  ASSERT_TRUE(record.has_value());
  bn::epub::SegmentReader reader(readerPage);
  ASSERT_EQ(reader.Open(file, *record), bn::epub::SegmentStatus::kOk);
  ASSERT_EQ(reader.Languages(), 4U);

  Tables tables({"en-US"});
  const ChapterHyphenators chosen(tables.hyphenators, "en", "de", reader);
  EXPECT_EQ(chosen.For(0), nullptr);
  EXPECT_EQ(chosen.For(1), nullptr);
  EXPECT_EQ(chosen.For(2), tables.At(0));
  EXPECT_EQ(chosen.For(3), nullptr);
  EXPECT_EQ(chosen.For(4), tables.At(0));
  EXPECT_EQ(chosen.For(5), nullptr);

  // A segment that is not open names no languages.
  reader.Close();
  const ChapterHyphenators closed(tables.hyphenators, "en", "en", reader);
  EXPECT_EQ(closed.For(0), tables.At(0));
  EXPECT_EQ(closed.For(2), nullptr);
}

}  // namespace

#include "checks/pages_check.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "books/trace_ids.h"
#include "bundle_builder.h"
#include "check_fixture.h"
#include "core/block_file.h"
#include "core/storage.h"
#include "epub/bundle.h"
#include "epub/segment.h"
#include "hyphen_patterns.h"
#include "hyphenation/built_in.h"
#include "layout/chapter_hyphenators.h"
#include "layout/chapter_pager.h"
#include "layout/hyphenator.h"
#include "layout/line_breaker.h"
#include "layout/made_up_face.h"
#include "layout/made_up_setting.h"
#include "layout/page_chooser.h"
#include "layout/page_digest.h"
#include "layout/paragraph_setter.h"
#include "storage_fakes.h"
#include "test_bundles.h"

namespace {

using bn::checks::PagesCheck;
using bn::core::BlockFile;
using bn::core::OpenMode;
using bn::core::StorageStatus;
using bn::epub::Bundle;
using bn::epub::BundleChapter;
using bn::epub::BundleStatus;
using bn::epub::ChapterState;
using bn::epub::SegmentReader;
using bn::epub::SegmentStatus;
using bn::layout::ChapterPage;
using bn::layout::ChapterPager;
using bn::layout::ChapterPlace;
using bn::layout::Hyphenator;
using bn::layout::LineBreaker;
using bn::layout::PageDigest;
using bn::layout::PageFromBottom;
using bn::layout::PagerStatus;
using bn::layout::ParagraphSetter;
using bn::test::FakeStorage;
using bn::test::MadeUpChapter;
using bn::test::OneLongParagraph;
using bn::test::PutBundle;
using bn::test::TestChapter;
using Bytes = std::vector<std::uint8_t>;
using State = PagesCheck::State;
using Way = PagesCheck::Way;

// A table for English that allows a break between an a and a b.
Bytes BetweenAAndB() { return bn::test::PlainHyphenTable({"a1b"}, 1, 1, {}, "en-US"); }

// The application's default language.
constexpr std::string_view kDefaultLanguage = "en";

// ---- The pages of a bundle, from the test's own pager ----

struct Walked {
  std::uint64_t pages = 0;
  std::uint64_t lines = 0;
  std::uint32_t checksum = 0;
};

// Returns the figures of every chapter of the bundle at `path`, for down, up,
// and entered. This function calls the pager itself, and uses no code of the
// check.
std::array<Walked, 3> WalkByHand(FakeStorage& storage, const std::string& path, std::span<const std::uint8_t> table) {
  std::array<PageDigest, 3> digests;
  alignas(4) std::array<std::uint8_t, 4096> fileBuffer{};
  alignas(4) std::array<std::uint8_t, 4096> page{};
  alignas(4) std::array<std::uint8_t, 4096> readerPage{};
  BlockFile file{fileBuffer};
  Bundle bundle{page};
  SegmentReader reader{readerPage};
  EXPECT_EQ(file.Open(storage, path, OpenMode::kRead), StorageStatus::kOk);
  EXPECT_EQ(bundle.Open(file), BundleStatus::kOk);
  Hyphenator hyphenator;
  std::span<Hyphenator> hyphenators;
  if (!table.empty()) {
    EXPECT_EQ(hyphenator.Open(table), bn::layout::HyphenStatus::kOk);
    hyphenators = {&hyphenator, 1};
  }
  std::array<std::uint8_t, 23> room{};
  const std::string_view book = bundle.ReadString(bn::epub::BundleString::kLanguage, room).value_or(std::string_view{});
  bn::layout::MadeUpFace face;
  bn::layout::MadeUpSetting setting({});
  std::vector<LineBreaker::Node> nodes(LineBreaker::kUsualNodes);
  std::vector<ParagraphSetter::Record> records(ParagraphSetter::kUsualRecords);
  ParagraphSetter setter(nodes, records);
  std::vector<PageFromBottom::Entry> entries(PagesCheck::kLines);
  std::vector<bn::layout::ChapterLine> lines(PagesCheck::kLines);
  const std::uint16_t height = PagesCheck::kHeight;
  for (std::uint32_t number = 0; number < bundle.Book().documents; ++number) {
    const std::expected<BundleChapter, BundleStatus> record = bundle.ReadChapter(number);
    if (!record) {
      ADD_FAILURE() << "a chapter's record could not be read";
      return {};
    }
    if (record->state != ChapterState::kWhole) {
      continue;
    }
    EXPECT_EQ(reader.Open(file, *record), SegmentStatus::kOk);
    setting.HyphenateIn(bn::layout::ChapterHyphenators(hyphenators, kDefaultLanguage, book, reader));
    ChapterPager pager(reader, setter, face, setting, entries, lines);
    const auto finish = [&pager](PagerStatus begun) {
      EXPECT_EQ(begun, PagerStatus::kOk);
      while (pager.Step()) {
      }
      EXPECT_EQ(pager.Status(), PagerStatus::kOk);
      return pager.Page();
    };
    if (reader.Blocks() == 0) {
      continue;
    }
    for (ChapterPlace at{}; at != pager.End();) {
      const ChapterPage made = finish(pager.BeginDown(at, height));
      digests[0].Add(number, made, pager.Lines());
      at = made.next;
    }
    for (ChapterPlace at = pager.End(); at != ChapterPlace{};) {
      const ChapterPage made = finish(pager.BeginUp(at, height));
      digests[1].Add(number, made, pager.Lines());
      at = made.first;
    }
    for (ChapterPlace at{}; at != pager.End();) {
      const ChapterPage made = finish(pager.BeginAbout(at, height));
      digests[2].Add(number, made, pager.Lines());
      at = made.next;
    }
    reader.Close();
  }
  std::array<Walked, 3> walked;
  for (std::size_t way = 0; way < walked.size(); ++way) {
    walked[way] = {.pages = digests[way].Pages(), .lines = digests[way].Lines(), .checksum = digests[way].Checksum()};
  }
  return walked;
}

struct CheckFixture : bn::test::CheckFixture<PagesCheck> {
  // Makes the check again with `table` as its only built-in table.
  void GiveBuiltIn(const Bytes& table) {
    builtIn = table;
    tables = {bn::hyphenation::Patterns{.table = builtIn, .notice = {}}};
    check = std::make_unique<PagesCheck>(storage, clock, stream, tables, kDefaultLanguage);
  }

  const PagesCheck::WayFigures& Figures(Way way) const { return check->LastBundle().ways[std::to_underlying(way)]; }

  Bytes builtIn;
  std::array<bn::hyphenation::Patterns, 1> tables{};
};

std::string Hex8(std::uint32_t value) {
  std::array<char, 9> text{};
  std::snprintf(text.data(), text.size(), "%08x", static_cast<unsigned>(value));
  return text.data();
}

// ---- Tests ----

TEST(PagesCheck, DoesNothingUntilItIsBegun) {
  CheckFixture fixture;
  PutBundle(fixture.storage, "/.biblionaut/bundles/a.bundle", {MadeUpChapter(1, 10)});
  const std::size_t readsBefore = fixture.storage.reads.size();
  for (int turn = 0; turn < 10; ++turn) {
    fixture.check->Tick();
  }
  EXPECT_EQ(fixture.check->CurrentState(), State::kIdle);
  EXPECT_TRUE(fixture.Lines().empty());
  EXPECT_EQ(fixture.storage.reads.size(), readsBefore);
}

TEST(PagesCheck, GoesThroughEveryChapterOfABundleEachWayAndLogsTheResults) {
  CheckFixture fixture;
  const std::string path = "/.biblionaut/bundles/a.bundle";
  const TestChapter longOne = OneLongParagraph(4000);
  // The bundle stores the long paragraph as several blocks.
  const std::size_t longBlocks = bn::test::CutIntoBlocks(longOne.paragraphs[0]).size();
  ASSERT_GT(longBlocks, 1U);
  const std::size_t blocks = 90U + 40U + longBlocks;
  PutBundle(fixture.storage, path,
            {MadeUpChapter(2, 90), TestChapter{.paragraphs = {}, .imported = false}, MadeUpChapter(3, 40),
             TestChapter{.paragraphs = {}, .imported = true}, longOne});
  const std::array<Walked, 3> byHand = WalkByHand(fixture.storage, path, {});
  ASSERT_GT(byHand[0].pages, 8U);

  fixture.check->Begin();
  fixture.RunToTheEnd();
  ASSERT_EQ(fixture.check->CurrentState(), State::kPassed) << fixture.AllLines();
  EXPECT_EQ(fixture.check->Bundles(), 1U);
  EXPECT_EQ(fixture.check->BundlesFailed(), 0U);
  EXPECT_FALSE(fixture.check->Hyphenating());
  const PagesCheck::BundleFigures& bundle = fixture.check->LastBundle();
  EXPECT_EQ(bundle.documents, 5U);
  EXPECT_EQ(bundle.chapters, 4U);
  EXPECT_EQ(bundle.blocks, blocks);
  EXPECT_GT(bundle.openReads, 0U);
  EXPECT_GT(bundle.chaptersReads, 0U);
  EXPECT_GT(bundle.openUs, 0U);
  EXPECT_GE(bundle.chaptersUs, bundle.longestChapterUs);

  const std::array<Way, 3> ways = {Way::kDown, Way::kUp, Way::kEntered};
  for (std::size_t i = 0; i < ways.size(); ++i) {
    const PagesCheck::WayFigures& figures = fixture.Figures(ways[i]);
    const std::string name = PagesCheck::WayName(ways[i]);
    EXPECT_EQ(figures.pages, byHand[i].pages) << name;
    EXPECT_EQ(figures.lines, byHand[i].lines) << name;
    EXPECT_EQ(figures.checksum, byHand[i].checksum) << name;
    EXPECT_EQ(figures.cutShort, 0U) << name;
    EXPECT_GT(figures.us, figures.cardUs) << name;
    EXPECT_GT(figures.reads, 0U) << name;
    // A step makes one call. If the lines kept from the previous page fill a
    // page, its only step makes none.
    const std::uint64_t calls = figures.readerCalls + figures.setterCalls;
    EXPECT_GE(figures.steps, calls) << name;
    EXPECT_LE(figures.steps, calls + (ways[i] == Way::kDown ? figures.pages : 0U)) << name;
    EXPECT_GE(figures.linesSet, figures.lines) << name;
    EXPECT_GE(figures.blocksSet, blocks) << name;
    EXPECT_GT(figures.blocksFound, 0U) << name;
    if (ways[i] == Way::kDown) {
      // Each page continues from the previous one. So the pager looks for only
      // the first block of each chapter, and three chapters have blocks.
      EXPECT_EQ(figures.blocksFound + figures.blocksKnown, 3U);
    } else {
      // The pager reaches the first block of a page through the index or a
      // location that it remembered. For a block that covers several pages, it
      // uses the location for every page after the first.
      EXPECT_GT(figures.blocksKnown, 0U) << name;
      EXPECT_GE(figures.blocksFound + figures.blocksKnown, figures.pages) << name;
    }
    EXPECT_GE(figures.charactersSet, figures.charactersShown) << name;
    std::uint64_t counted = 0;
    for (const std::uint32_t pages : figures.within) {
      counted += pages;
    }
    EXPECT_EQ(counted, figures.pages) << name;
    EXPECT_GT(figures.longestUs, 0U) << name;
    EXPECT_NE(fixture.LineWith("pages check: bundle 1: " + name + ": " + std::to_string(figures.pages) + " pages, " +
                               std::to_string(figures.lines) + " lines, 0 cut short, "),
              "")
        << fixture.AllLines();
    EXPECT_NE(fixture.LineWith(name + ": ").find("checksum " + Hex8(figures.checksum) + "."), std::string::npos);
  }
  // On the way down, each line of a chapter is on one page. The pages therefore
  // have all the characters except the spaces where lines end.
  EXPECT_LE(fixture.Figures(Way::kDown).charactersShown, bundle.characters);
  EXPECT_GT(fixture.Figures(Way::kDown).charactersShown, bundle.characters * 9 / 10);
  EXPECT_GE(fixture.Figures(Way::kUp).charactersShown, fixture.Figures(Way::kDown).charactersShown);

  const PagesCheck::WayFigures& again = fixture.Figures(Way::kDownTimed);
  EXPECT_EQ(again.pages, byHand[0].pages);
  EXPECT_EQ(again.checksum, byHand[0].checksum);
  EXPECT_GT(again.longestStepUs, 0U);
  EXPECT_EQ(fixture.Figures(Way::kDown).longestStepUs, 0U);

  EXPECT_NE(fixture.LineWith("pages check: bundle 1 is /.biblionaut/bundles/a.bundle."), "") << fixture.AllLines();
  EXPECT_NE(
      fixture.LineWith("pages check: bundle 1: 4 chapters of 5 documents, " + std::to_string(blocks) + " blocks, "),
      "");
  EXPECT_NE(fixture.LineWith("pages check: bundle 1: down again, every step timed: the longest step "), "");
  EXPECT_NE(fixture.LineWith("pages check: 1 bundle, 4 chapters, " + std::to_string(blocks) + " blocks, "), "");
  EXPECT_NE(fixture.LineWith("pages check: passed."), "");
  EXPECT_NE(fixture.LineWith("words are not broken."), "");
  EXPECT_EQ(fixture.Recorded(bn::reader::kSpanPagesCheck), std::vector<std::uint32_t>{1});
}

TEST(PagesCheck, SetsABlockOnceOnTheWayDownAndAgainForEveryPageOnTheOtherWays) {
  CheckFixture fixture;
  // Makes a block of nearly the maximum length. Seven words with their spaces
  // have 38 characters. The paragraph's end has four more, and the block also
  // needs room for the line end.
  const TestChapter one = OneLongParagraph((bn::epub::kSegmentMostBlockCharacters - 5) / 38 * 7);
  ASSERT_EQ(bn::test::CutIntoBlocks(one.paragraphs[0]).size(), 1U);
  PutBundle(fixture.storage, "/.biblionaut/bundles/long.bundle", {one});
  fixture.check->Begin();
  fixture.RunToTheEnd();
  ASSERT_EQ(fixture.check->CurrentState(), State::kPassed) << fixture.AllLines();
  // On the way down, each page continues from the previous one.
  const std::uint64_t characters = fixture.check->LastBundle().characters;
  const PagesCheck::WayFigures& down = fixture.Figures(Way::kDown);
  ASSERT_GT(down.pages, 4U);
  EXPECT_EQ(down.blocksSet, 1U);
  EXPECT_EQ(down.charactersSet, characters);
  EXPECT_GT(down.charactersShown, characters * 9 / 10);
  // On the other ways, the pager lays out the block from its start twice for
  // most pages: first to find where the page begins, and then for its lines.
  for (const Way way : {Way::kUp, Way::kEntered}) {
    const PagesCheck::WayFigures& figures = fixture.Figures(way);
    const std::string name = PagesCheck::WayName(way);
    EXPECT_GT(figures.blocksSet, figures.pages) << name;
    EXPECT_GT(figures.charactersSet, (figures.pages / 2) * characters / 2) << name;
  }
  // So the slowest page that the third way enters is far into the block.
  const PagesCheck::WayFigures& entered = fixture.Figures(Way::kEntered);
  EXPECT_EQ(entered.longestChapter, 0U);
  EXPECT_EQ(entered.longestAt.block, 0U);
  EXPECT_GT(entered.longestAt.into, characters / 2);
}

TEST(PagesCheck, HyphenatesWithTheBuiltInTableItIsGiven) {
  CheckFixture plain;
  CheckFixture broken;
  broken.GiveBuiltIn(BetweenAAndB());
  for (CheckFixture* fixture : {&plain, &broken}) {
    PutBundle(fixture->storage, "/.biblionaut/bundles/a.bundle", {MadeUpChapter(5, 60)});
    fixture->check->Begin();
    fixture->RunToTheEnd();
    ASSERT_EQ(fixture->check->CurrentState(), State::kPassed) << fixture->AllLines();
  }
  EXPECT_TRUE(broken.check->Hyphenating());
  EXPECT_NE(broken.LineWith("words broken by the built-in table, "), "") << broken.AllLines();
  EXPECT_NE(broken.Figures(Way::kDown).checksum, plain.Figures(Way::kDown).checksum);
  const std::array<Walked, 3> byHand = WalkByHand(broken.storage, "/.biblionaut/bundles/a.bundle", broken.builtIn);
  EXPECT_EQ(broken.Figures(Way::kDown).checksum, byHand[0].checksum);
  EXPECT_EQ(broken.Figures(Way::kUp).checksum, byHand[1].checksum);
  EXPECT_EQ(broken.Figures(Way::kEntered).checksum, byHand[2].checksum);

  CheckFixture bad;
  bad.GiveBuiltIn({'n', 'o', 't', ' ', 'o', 'n', 'e'});
  PutBundle(bad.storage, "/.biblionaut/bundles/a.bundle", {MadeUpChapter(5, 60)});
  bad.check->Begin();
  bad.RunToTheEnd();
  ASSERT_EQ(bad.check->CurrentState(), State::kPassed) << bad.AllLines();
  EXPECT_FALSE(bad.check->Hyphenating());
  EXPECT_NE(bad.LineWith("the check cannot open the built-in table"), "") << bad.AllLines();
  EXPECT_EQ(bad.Figures(Way::kDown).checksum, plain.Figures(Way::kDown).checksum);
}

TEST(PagesCheck, HyphenatesOnlyTextInTheTablesLanguage) {
  // Returns the checksum of the pages on the way down. The chapter has words
  // that the table can break. `book` is the book's language, `tag` is the
  // chapter's language or empty, and `table` is whether the check has the
  // English table.
  const auto checksum = [](std::string_view book, std::string_view tag, bool table) {
    CheckFixture fixture;
    if (table) {
      fixture.GiveBuiltIn(BetweenAAndB());
    }
    bn::test::BookChapter chapter;
    if (!tag.empty()) {
      chapter.languages.emplace_back(tag);
    }
    for (const std::string& text : MadeUpChapter(5, 60).paragraphs) {
      bn::test::BookBlock block;
      if (!tag.empty()) {
        block.pieces.push_back(bn::test::BookStyle(bn::epub::RunStyle{.language = 1}));
      }
      block.pieces.push_back(bn::test::BookText(text));
      chapter.blocks.push_back(block);
    }
    EXPECT_EQ(bn::core::MakeDirectories(fixture.storage, "/.biblionaut/bundles"), StorageStatus::kOk);
    EXPECT_TRUE(bn::test::WriteBundle(fixture.storage, "/.biblionaut/bundles/a.bundle", {chapter}, 700, {}, {}, book));
    fixture.check->Begin();
    fixture.RunToTheEnd();
    EXPECT_EQ(fixture.check->CurrentState(), State::kPassed) << fixture.AllLines();
    return fixture.Figures(Way::kDown).checksum;
  };
  const std::uint32_t plain = checksum("en", "", false);
  EXPECT_NE(checksum("en-GB", "", true), plain);
  EXPECT_NE(checksum("", "", true), plain) << "a book that names no language";
  EXPECT_EQ(checksum("de", "", true), plain);
  EXPECT_NE(checksum("de", "EN", true), checksum("de", "EN", false));
  EXPECT_EQ(checksum("en", "fr-CA", true), checksum("en", "fr-CA", false));
}

TEST(PagesCheck, GoesThroughEveryBundleInTheFolderAndSkipsEverythingElse) {
  CheckFixture fixture;
  PutBundle(fixture.storage, "/.biblionaut/bundles/a.bundle", {MadeUpChapter(6, 30)});
  PutBundle(fixture.storage, "/.biblionaut/bundles/b.bundle", {MadeUpChapter(7, 50), MadeUpChapter(8, 20)});
  // A file that a Mac writes beside a copied file, a hidden file, a hidden
  // folder, and a folder. The check must not open any of them.
  fixture.storage.Put("/.biblionaut/bundles/._a.bundle", {1, 2, 3});
  fixture.storage.Put("/.biblionaut/bundles/.hidden", {1, 2, 3});
  fixture.storage.Put("/.biblionaut/bundles/.Trashes/c.bundle", {1, 2, 3});
  PutBundle(fixture.storage, "/.biblionaut/bundles/inside/c.bundle", {MadeUpChapter(9, 30)});
  const std::array<Walked, 3> first = WalkByHand(fixture.storage, "/.biblionaut/bundles/a.bundle", {});
  const std::array<Walked, 3> second = WalkByHand(fixture.storage, "/.biblionaut/bundles/b.bundle", {});

  fixture.check->Begin();
  fixture.RunToTheEnd();
  ASSERT_EQ(fixture.check->CurrentState(), State::kPassed) << fixture.AllLines();
  EXPECT_EQ(fixture.check->Bundles(), 2U);
  EXPECT_EQ(fixture.check->Totals().chapters, 3U);
  EXPECT_EQ(fixture.check->Totals().blocks, 100U);
  for (std::size_t way = 0; way < 3; ++way) {
    EXPECT_EQ(fixture.check->Totals().ways[way].pages, first[way].pages + second[way].pages);
    EXPECT_EQ(fixture.check->Totals().ways[way].lines, first[way].lines + second[way].lines);
  }
  EXPECT_EQ(fixture.Figures(Way::kDown).checksum, second[0].checksum);
  EXPECT_NE(fixture.LineWith("checksum " + Hex8(first[0].checksum) + "."), "") << fixture.AllLines();
  EXPECT_NE(fixture.LineWith("pages check: bundle 2 is /.biblionaut/bundles/b.bundle."), "");
  EXPECT_NE(fixture.LineWith("pages check: 2 bundles, 3 chapters, 100 blocks, "), "");
  EXPECT_EQ(fixture.LineWith("FAILED"), "");
  EXPECT_EQ(fixture.storage.OpenCount(), 0);
  EXPECT_EQ(fixture.storage.ListedCount(), 0);
}

TEST(PagesCheck, FailsWhenTheFolderIsMissingOrHasNoBundle) {
  CheckFixture none;
  none.check->Begin();
  none.RunToTheEnd();
  EXPECT_EQ(none.check->CurrentState(), State::kFailed);
  EXPECT_NE(none.LineWith("pages check: FAILED. The check cannot list /.biblionaut/bundles: "), "") << none.AllLines();
  EXPECT_EQ(none.LineWith("could not lay out"), "") << "there was no bundle to lay out";
  EXPECT_EQ(none.check->BundlesFailed(), 0U);

  CheckFixture empty;
  empty.storage.Put("/.biblionaut/bundles/.hidden", {1});
  empty.check->Begin();
  empty.RunToTheEnd();
  EXPECT_EQ(empty.check->CurrentState(), State::kFailed);
  EXPECT_NE(empty.LineWith("pages check: FAILED. /.biblionaut/bundles holds no bundle."), "") << empty.AllLines();
  EXPECT_EQ(empty.LineWith("could not lay out"), "") << "there was no bundle to lay out";
  EXPECT_EQ(empty.LineWith("pages check: passed."), "");
  EXPECT_EQ(empty.check->BundlesFailed(), 0U);
  EXPECT_EQ(empty.Recorded(bn::reader::kSpanPagesCheck), std::vector<std::uint32_t>{0});
  EXPECT_EQ(empty.storage.ListedCount(), 0);
}

TEST(PagesCheck, FailsWhenNoBundleHasAnImportedChapter) {
  // The book viewer makes a bundle like these two before it imports the first
  // chapter.
  CheckFixture fixture;
  const TestChapter none{.paragraphs = {}, .imported = false};
  PutBundle(fixture.storage, "/.biblionaut/bundles/a.bundle", {none, none});
  PutBundle(fixture.storage, "/.biblionaut/bundles/b.bundle", {none});
  fixture.check->Begin();
  fixture.RunToTheEnd();
  EXPECT_EQ(fixture.check->CurrentState(), State::kFailed);
  EXPECT_EQ(fixture.check->Bundles(), 2U);
  EXPECT_EQ(fixture.check->BundlesFailed(), 0U) << "each bundle is valid";
  EXPECT_NE(fixture.LineWith("pages check: 2 bundles, 0 chapters, "), "") << fixture.AllLines();
  EXPECT_NE(fixture.LineWith("pages check: FAILED. No bundle in /.biblionaut/bundles has an imported chapter: "), "")
      << fixture.AllLines();
  EXPECT_EQ(fixture.LineWith("could not lay out"), "") << fixture.AllLines();
  EXPECT_EQ(fixture.LineWith("pages check: passed."), "");
  EXPECT_EQ(fixture.Recorded(bn::reader::kSpanPagesCheck), std::vector<std::uint32_t>{0});
  for (const std::string& line : fixture.Lines()) {
    EXPECT_LT(line.size(), bn::core::kMaxTextLength - 24) << "room for larger figures: " << line;
  }

  // One imported chapter in any bundle is enough.
  PutBundle(fixture.storage, "/.biblionaut/bundles/c.bundle", {none, MadeUpChapter(6, 30)});
  fixture.check->Begin();
  fixture.RunToTheEnd();
  EXPECT_EQ(fixture.check->CurrentState(), State::kPassed) << fixture.AllLines();
  EXPECT_EQ(fixture.check->Bundles(), 3U);
}

TEST(PagesCheck, FailsARunWhoseListingStopsWithoutBlamingTheBundlesItLaidOut) {
  CheckFixture fixture;
  PutBundle(fixture.storage, "/.biblionaut/bundles/a.bundle", {MadeUpChapter(6, 30)});
  PutBundle(fixture.storage, "/.biblionaut/bundles/b.bundle", {MadeUpChapter(7, 30)});
  // The listing returns one bundle, and then fails.
  fixture.storage.failListingAfter = 1;
  fixture.check->Begin();
  fixture.RunToTheEnd();
  EXPECT_EQ(fixture.check->CurrentState(), State::kFailed);
  EXPECT_NE(fixture.LineWith("pages check: FAILED. The listing of /.biblionaut/bundles stopped: "), "")
      << fixture.AllLines();
  EXPECT_NE(fixture.LineWith("pages check: 1 bundle, 1 chapter, 30 blocks, "), "") << fixture.AllLines();
  EXPECT_EQ(fixture.LineWith("could not lay out"), "") << fixture.AllLines();
  EXPECT_EQ(fixture.LineWith("No bundle in"), "") << fixture.AllLines();
  EXPECT_EQ(fixture.LineWith("pages check: passed."), "");
  EXPECT_EQ(fixture.check->Bundles(), 1U);
  EXPECT_EQ(fixture.check->BundlesFailed(), 0U);
  EXPECT_EQ(fixture.Recorded(bn::reader::kSpanPagesCheck), std::vector<std::uint32_t>{0});

  // The card works again for the next run.
  fixture.storage.failListingAfter = -1;
  fixture.check->Begin();
  fixture.RunToTheEnd();
  EXPECT_EQ(fixture.check->CurrentState(), State::kPassed) << fixture.AllLines();
  EXPECT_EQ(fixture.check->Bundles(), 2U);
}

TEST(PagesCheck, LogsWhichFileIsNotABundleAndContinuesWithTheNext) {
  CheckFixture fixture;
  fixture.storage.Put("/.biblionaut/bundles/a-is-not.bundle", Bytes(9000, 0x5A));
  PutBundle(fixture.storage, "/.biblionaut/bundles/b.bundle", {MadeUpChapter(10, 30)});
  const std::array<Walked, 3> byHand = WalkByHand(fixture.storage, "/.biblionaut/bundles/b.bundle", {});

  fixture.check->Begin();
  fixture.RunToTheEnd();
  EXPECT_EQ(fixture.check->CurrentState(), State::kFailed);
  EXPECT_EQ(fixture.check->Bundles(), 2U);
  EXPECT_EQ(fixture.check->BundlesFailed(), 1U);
  EXPECT_NE(fixture.LineWith(
                "pages check: bundle 1: FAILED. /.biblionaut/bundles/a-is-not.bundle: the check cannot read it as a "),
            "")
      << fixture.AllLines();
  EXPECT_EQ(fixture.check->Totals().ways[0].pages, byHand[0].pages);
  EXPECT_EQ(fixture.Figures(Way::kDown).checksum, byHand[0].checksum);
  EXPECT_NE(fixture.LineWith("pages check: FAILED: the check could not lay out 1 of 2 bundles"), "");
  EXPECT_EQ(fixture.LineWith("pages check: passed."), "");
  EXPECT_EQ(fixture.storage.OpenCount(), 0);
}

TEST(PagesCheck, EndsWithItsFilesClosedWhereverTheCardStopsResponding) {
  // The first run counts the turns of a whole run. The card then fails after
  // different numbers of turns. A run can pass if the card fails after the
  // check's last read, so the test requires only that many of the runs fail.
  int whole = 0;
  {
    CheckFixture fixture;
    PutBundle(fixture.storage, "/.biblionaut/bundles/a.bundle", {MadeUpChapter(11, 40), MadeUpChapter(12, 10)});
    fixture.check->Begin();
    whole = fixture.RunToTheEnd();
    ASSERT_EQ(fixture.check->CurrentState(), State::kPassed) << fixture.AllLines();
  }
  ASSERT_GT(whole, 30);
  int failed = 0;
  for (int after = 0; after < whole - 1; after += std::max(1, whole / 23)) {
    CheckFixture fixture;
    PutBundle(fixture.storage, "/.biblionaut/bundles/a.bundle", {MadeUpChapter(11, 40), MadeUpChapter(12, 10)});
    fixture.check->Begin();
    for (int turn = 0; turn < after; ++turn) {
      fixture.check->Tick();
    }
    fixture.storage.failReads = true;
    fixture.storage.failListing = true;
    fixture.storage.failListingAfter = 0;
    const int turns = fixture.RunToTheEnd();
    EXPECT_LT(turns, 2'000'000) << "after " << after;
    if (fixture.check->CurrentState() == State::kFailed) {
      ++failed;
      EXPECT_NE(fixture.LineWith("FAILED"), "") << "after " << after;
    }
    EXPECT_NE(fixture.check->CurrentState(), State::kRunning) << "after " << after;
    EXPECT_EQ(fixture.storage.OpenCount(), 0) << "after " << after;
  }
  EXPECT_GT(failed, 10);
}

TEST(PagesCheck, StopsATurnOnceItHasWorkedASliceAndLogsNoMoreThanTheSerialLineHolds) {
  CheckFixture fixture;
  PutBundle(fixture.storage, "/.biblionaut/bundles/a.bundle", {MadeUpChapter(13, 120), OneLongParagraph(3000)});
  fixture.check->Begin();
  const CheckFixture::Turns turns = fixture.RunMeasured();
  ASSERT_EQ(fixture.check->CurrentState(), State::kPassed) << fixture.AllLines();
  EXPECT_GT(turns.count, 30);
  EXPECT_GT(turns.withoutAPause, 10) << "a turn that used up its slice needs no pause after it";
  EXPECT_FALSE(fixture.check->WorkWaiting());
  // A turn exceeds its time by at most its last step and the reads of the clock
  // around that step.
  EXPECT_LE(turns.longestUs, PagesCheck::kSliceUs + fixture.check->LongestStepUs() + (3 * fixture.clock.step));
  // The device's serial port buffers 2,048 bytes.
  EXPECT_LT(turns.mostBytesBeforeAPause, 1600U);
  EXPECT_GT(fixture.Lines().size(), 25U);
}

TEST(PagesCheck, ProducesTheSameResultsAgainAndIgnoresBeginWhileRunning) {
  CheckFixture fixture;
  PutBundle(fixture.storage, "/.biblionaut/bundles/a.bundle", {MadeUpChapter(14, 60)});
  fixture.check->Begin();
  for (int turn = 0; turn < 5; ++turn) {
    fixture.check->Tick();
  }
  fixture.check->Begin();  // The check is running, so this has no effect.
  fixture.RunToTheEnd();
  ASSERT_EQ(fixture.check->CurrentState(), State::kPassed) << fixture.AllLines();
  const PagesCheck::BundleFigures first = fixture.check->LastBundle();
  EXPECT_EQ(fixture.check->Bundles(), 1U);
  EXPECT_EQ(fixture.Recorded(bn::reader::kSpanPagesCheck), std::vector<std::uint32_t>{1});

  fixture.check->Begin();
  fixture.RunToTheEnd();
  ASSERT_EQ(fixture.check->CurrentState(), State::kPassed) << fixture.AllLines();
  EXPECT_EQ(fixture.check->Bundles(), 1U);
  for (std::size_t way = 0; way < PagesCheck::kWays; ++way) {
    const PagesCheck::WayFigures& again = fixture.check->LastBundle().ways[way];
    EXPECT_EQ(again.pages, first.ways[way].pages);
    EXPECT_EQ(again.checksum, first.ways[way].checksum);
    EXPECT_EQ(again.blocksSet, first.ways[way].blocksSet);
    EXPECT_EQ(again.charactersSet, first.ways[way].charactersSet);
    EXPECT_EQ(again.reads, first.ways[way].reads);
    EXPECT_EQ(again.steps, first.ways[way].steps);
  }
  EXPECT_EQ(fixture.check->Totals().chapters, 1U);
}

TEST(PagesCheck, LogsEachFindingInOneCompleteLine) {
  CheckFixture fixture;
  PutBundle(fixture.storage, "/.biblionaut/bundles/a.bundle", {MadeUpChapter(15, 80), OneLongParagraph(2000)});
  fixture.check->Begin();
  fixture.RunToTheEnd();
  ASSERT_EQ(fixture.check->CurrentState(), State::kPassed) << fixture.AllLines();
  for (const std::string& line : fixture.Lines()) {
    EXPECT_LT(line.size(), bn::core::kMaxTextLength - 24) << "room for larger figures: " << line;
    EXPECT_EQ(line.back(), '.') << line;
    EXPECT_EQ(line.rfind("pages check: ", 0), 0U) << line;
  }
}

}  // namespace

#include "checks/pages_check.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "bundle_builder.h"
#include "core/block_file.h"
#include "core/storage.h"
#include "core/trace_stream.h"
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
#include "reader/trace_ids.h"
#include "storage_fakes.h"
#include "stream_fakes.h"
#include "test_bundles.h"
#include "trace_fakes.h"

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

// A clock that advances a little each time code reads it, so that everything
// timed takes some time.
class SteppingClock final : public bn::core::Clock {
 public:
  std::uint64_t NowUs() noexcept override {
    now += step;
    return now;
  }
  std::uint64_t now = 0;
  std::uint64_t step = 50;
};

// A table of English in which a word may be broken between an a and a b.
Bytes BetweenAAndB() { return bn::test::PlainHyphenTable({"a1b"}, 1, 1, {}, "en-US"); }

// The application's default language.
constexpr std::string_view kDefaultLanguage = "en";

// ---- The pages of a bundle, found with the test's own pager ----

struct Walked {
  std::uint64_t pages = 0;
  std::uint64_t lines = 0;
  std::uint32_t checksum = 0;
};

// What walking every chapter of the bundle at `path` produces, down, up
// and entered, with this function driving the pager and none of the check
// involved.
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
  std::string_view book;
  static_cast<void>(bundle.ReadString(bn::epub::BundleString::kLanguage, room, book));
  bn::layout::MadeUpFace face;
  bn::layout::MadeUpSetting setting({});
  std::vector<LineBreaker::Node> nodes(LineBreaker::kUsualNodes);
  std::vector<ParagraphSetter::Record> records(ParagraphSetter::kUsualRecords);
  ParagraphSetter setter(nodes, records);
  std::vector<PageFromBottom::Entry> entries(PagesCheck::kLines);
  std::vector<bn::layout::ChapterLine> lines(PagesCheck::kLines);
  const std::uint16_t height = PagesCheck::kHeight;
  for (std::uint32_t number = 0; number < bundle.Book().documents; ++number) {
    BundleChapter record;
    EXPECT_EQ(bundle.ReadChapter(number, record), BundleStatus::kOk);
    if (record.state != ChapterState::kWhole) {
      continue;
    }
    EXPECT_EQ(reader.Open(file, record), SegmentStatus::kOk);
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

struct CheckFixture {
  CheckFixture() { EXPECT_EQ(storage.Start(), StorageStatus::kOk); }

  // Makes the check again, with `table` as its only built-in table.
  void GiveBuiltIn(const Bytes& table) {
    builtIn = table;
    tables = {bn::hyphenation::Patterns{.table = builtIn, .notice = {}}};
    check = std::make_unique<PagesCheck>(storage, clock, stream, tables, kDefaultLanguage);
  }

  // Runs turns until the check is no longer running. Returns how many it ran.
  // NOLINTNEXTLINE(readability-make-member-function-const): it changes the check, which is only pointed to.
  int RunToTheEnd() {
    int turns = 0;
    while (check->CurrentState() == State::kRunning && turns < 2'000'000) {
      check->Tick();
      ++turns;
    }
    return turns;
  }

  std::vector<std::string> Lines() const {
    std::vector<std::string> lines;
    for (const bn::test::StreamItem& item : bn::test::ParseStream(sink.received)) {
      if (item.isFrame && item.type == bn::core::FrameType::kText) {
        lines.push_back(item.Text());
      }
    }
    return lines;
  }
  std::string LineWith(const std::string& part) const {
    for (const std::string& line : Lines()) {
      if (line.find(part) != std::string::npos) {
        return line;
      }
    }
    return {};
  }
  std::string AllLines() const {
    std::string all;
    for (const std::string& line : Lines()) {
      all += line + "\n";
    }
    return all;
  }

  // What the trace holds under `id`, in order.
  std::vector<std::uint32_t> Recorded(bn::core::SpanId id) {
    std::array<bn::core::TraceRecord, 64> records{};
    const std::size_t count = trace.tracer.Drain(records);
    std::vector<std::uint32_t> numbers;
    for (std::size_t i = 0; i < count; ++i) {
      if (records[i].id == id) {
        numbers.push_back(records[i].arg);
      }
    }
    return numbers;
  }

  const PagesCheck::WayFigures& Figures(Way way) const { return check->LastBundle().ways[std::to_underlying(way)]; }

  bn::test::TraceFixture<64> trace;
  bn::test::FakeSink sink;
  bn::core::TraceStream stream{trace.tracer, sink};
  FakeStorage storage;
  SteppingClock clock;
  Bytes builtIn;
  std::array<bn::hyphenation::Patterns, 1> tables{};
  // On the heap, where the application keeps it.
  std::unique_ptr<PagesCheck> check = std::make_unique<PagesCheck>(storage, clock, stream);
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
  // The bundle holds the long paragraph as several blocks, each continuing the
  // one before.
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
  EXPECT_GT(bundle.chaptersReads, 4U);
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
    EXPECT_EQ(figures.steps, figures.readerCalls + figures.setterCalls) << name;
    EXPECT_GE(figures.linesSet, figures.lines) << name;
    EXPECT_GE(figures.blocksSet, blocks) << name;
    // The check finds a page's first block by the index or by a place that it
    // kept, and finds a block of more than one page by its place every time
    // after the first.
    EXPECT_GT(figures.blocksFound, 0U) << name;
    EXPECT_GT(figures.blocksKnown, 0U) << name;
    EXPECT_GE(figures.blocksFound + figures.blocksKnown, figures.pages) << name;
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
  // Going down, every line of a chapter is on one page, so the pages show all
  // of its characters except the spaces at which lines end.
  EXPECT_LE(fixture.Figures(Way::kDown).charactersShown, bundle.characters);
  EXPECT_GT(fixture.Figures(Way::kDown).charactersShown, bundle.characters * 9 / 10);
  EXPECT_GE(fixture.Figures(Way::kUp).charactersShown, fixture.Figures(Way::kDown).charactersShown);

  // The second pass down produces the same pages, with every step timed.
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

TEST(PagesCheck, SetsABlockFromItsStartForEveryPageFurtherDownIt) {
  CheckFixture fixture;
  // A block nearly as long as a block may be: every seven words of the
  // paragraph take 38 characters with their spaces, and the paragraph ends in
  // four more, before the line end that a block leaves room for.
  const TestChapter one = OneLongParagraph((bn::epub::kSegmentMostBlockCharacters - 5) / 38 * 7);
  ASSERT_EQ(bn::test::CutIntoBlocks(one.paragraphs[0]).size(), 1U);
  PutBundle(fixture.storage, "/.biblionaut/bundles/long.bundle", {one});
  fixture.check->Begin();
  fixture.RunToTheEnd();
  ASSERT_EQ(fixture.check->CurrentState(), State::kPassed) << fixture.AllLines();
  const PagesCheck::WayFigures& down = fixture.Figures(Way::kDown);
  ASSERT_GT(down.pages, 4U);
  // The check lays out the one block once for each page, as far as the page's
  // end.
  EXPECT_EQ(down.blocksSet, down.pages);
  EXPECT_GT(down.charactersShown, fixture.check->LastBundle().characters * 9 / 10);
  EXPECT_GT(down.charactersSet, (down.pages / 2) * down.charactersShown / 2);
  // Going up, the check lays it out twice for each page: once to find where the
  // page begins, and once for its lines.
  const PagesCheck::WayFigures& up = fixture.Figures(Way::kUp);
  EXPECT_GT(up.blocksSet, down.blocksSet);
  EXPECT_GT(up.charactersSet, down.charactersSet);
  // The page that took longest is the one furthest down the block.
  EXPECT_EQ(down.longestChapter, 0U);
  EXPECT_EQ(down.longestAt.block, 0U);
  EXPECT_GT(down.longestAt.into, down.charactersShown / 2);
  EXPECT_EQ(down.longestBlocksSet, 1U);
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
  // The checksum of the pages, going down, of a chapter of words that break
  // between an a and a b, in a book whose own language is `book`, or in the
  // chapter's language `tag` where one is given; laid out with the table, which
  // is English, or with no table.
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
  // What a Mac leaves beside a file it copies, a hidden file, a hidden folder
  // and a folder: none of them is a bundle for the check to open.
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

TEST(PagesCheck, FailsARunWhoseListingStopsWithoutBlamingTheBundlesItLaidOut) {
  CheckFixture fixture;
  PutBundle(fixture.storage, "/.biblionaut/bundles/a.bundle", {MadeUpChapter(6, 30)});
  PutBundle(fixture.storage, "/.biblionaut/bundles/b.bundle", {MadeUpChapter(7, 30)});
  // The listing returns one bundle, and then the card stops listing.
  fixture.storage.failListingAfter = 1;
  fixture.check->Begin();
  fixture.RunToTheEnd();
  EXPECT_EQ(fixture.check->CurrentState(), State::kFailed);
  EXPECT_NE(fixture.LineWith("pages check: FAILED. The listing of /.biblionaut/bundles stopped: "), "")
      << fixture.AllLines();
  EXPECT_NE(fixture.LineWith("pages check: 1 bundle, 1 chapter, 30 blocks, "), "") << fixture.AllLines();
  EXPECT_EQ(fixture.LineWith("could not lay out"), "") << fixture.AllLines();
  EXPECT_EQ(fixture.LineWith("pages check: passed."), "");
  EXPECT_EQ(fixture.check->Bundles(), 1U);
  EXPECT_EQ(fixture.check->BundlesFailed(), 0U);
  EXPECT_EQ(fixture.Recorded(bn::reader::kSpanPagesCheck), std::vector<std::uint32_t>{0});

  // The next run begins without that failure.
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
  // Count how many turns a whole run takes; then make the card fail after each
  // of several numbers of turns. A run whose card fails after the check has
  // read all it needs passes, so the test requires only that many runs fail.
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
    // If the card fails late enough, the check requests nothing more of it.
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
  int turns = 0;
  std::uint64_t longestTurnUs = 0;
  // The check may log lines in turns that follow one another without a pause.
  // The serial line gets time to send them only while the loop pauses.
  std::size_t bytesSinceAPause = 0;
  std::size_t mostBytesBeforeAPause = 0;
  int turnsWithoutAPause = 0;
  while (fixture.check->CurrentState() == State::kRunning && turns < 2'000'000) {
    const std::uint64_t before = fixture.clock.now;
    const std::size_t sent = fixture.sink.received.size();
    fixture.check->Tick();
    longestTurnUs = std::max(longestTurnUs, fixture.clock.now - before);
    bytesSinceAPause += fixture.sink.received.size() - sent;
    mostBytesBeforeAPause = std::max(mostBytesBeforeAPause, bytesSinceAPause);
    if (fixture.check->WorkWaiting()) {
      ++turnsWithoutAPause;
    } else {
      bytesSinceAPause = 0;
    }
    ++turns;
  }
  ASSERT_EQ(fixture.check->CurrentState(), State::kPassed) << fixture.AllLines();
  EXPECT_GT(turns, 30);
  EXPECT_GT(turnsWithoutAPause, 10) << "a turn that used up its slice needs no pause after it";
  EXPECT_FALSE(fixture.check->WorkWaiting());
  // A turn runs past its slice by no more than the step it was in, plus the
  // clock's reads on either side of that step.
  EXPECT_LE(longestTurnUs, PagesCheck::kSliceUs + fixture.check->LongestStepUs() + (3 * fixture.clock.step));
  // The device's serial line has 2,048 bytes for what waits to go out.
  EXPECT_LT(mostBytesBeforeAPause, 1600U);
  EXPECT_GT(fixture.Lines().size(), 25U);
}

TEST(PagesCheck, ProducesTheSameResultsAgainAndIgnoresBeginWhileRunning) {
  CheckFixture fixture;
  PutBundle(fixture.storage, "/.biblionaut/bundles/a.bundle", {MadeUpChapter(14, 60)});
  fixture.check->Begin();
  for (int turn = 0; turn < 5; ++turn) {
    fixture.check->Tick();
  }
  fixture.check->Begin();  // Does nothing while it runs.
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

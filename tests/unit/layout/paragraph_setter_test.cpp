#include "layout/paragraph_setter.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <random>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "address_reading.h"
#include "hyphen_patterns.h"
#include "hyphenation/built_in.h"
#include "layout/hyphenator.h"
#include "layout/line_breaker.h"
#include "text_measure.h"

namespace {

using bn::layout::Hyphenator;
using bn::layout::HyphenStatus;
using bn::layout::Line;
using bn::layout::LineBreaker;
using bn::layout::LineSink;
using bn::layout::ParagraphSetter;
using bn::layout::ParagraphSettings;
using bn::layout::ParagraphStatus;
using bn::layout::ParagraphStatusName;
using bn::layout::TextLine;
using bn::layout::TextLineSink;
using bn::test::TestMeasure;

// ---- A paragraph as the tests describe it, and its layout ----

// Some text in one style.
struct Run {
  std::string text;
  std::uint16_t style = 0;
};
using Runs = std::vector<Run>;

constexpr std::string_view kSoftHyphen = "\xC2\xAD";
constexpr std::string_view kZeroWidthSpace = "\xE2\x80\x8B";
// The two joiners: U+2060, and U+FEFF, the zero width no-break space.
constexpr std::string_view kWordJoiner = "\xE2\x81\xA0";
constexpr std::string_view kNoBreakNothing = "\xEF\xBB\xBF";

// How to lay out a paragraph.
struct Setting {
  std::uint16_t width = 200;
  // GCC requires every member that a designated initializer leaves out to have
  // a default value here, and clang-tidy reports this one as redundant.
  std::vector<std::uint16_t> first = {};  // NOLINT(readability-redundant-member-init)
  std::uint32_t penalty = 0;
  std::size_t nodes = LineBreaker::kUsualNodes;
  std::size_t records = ParagraphSetter::kUsualRecords;
  // How many bytes of a run each call offers: 0 for all of them.
  std::size_t atATime = 0;
  Hyphenator* hyphenator = nullptr;
  // The paragraph continues after this text (ParagraphSetter::Finish()).
  bool goesOn = false;
  // What lines that end with hyphens cost (ParagraphSettings::hyphenCosts).
  bn::layout::HyphenCosts costs = {};  // NOLINT(readability-redundant-member-init)
  // The spaces that begin a line are its indentation.
  bool keepsIndent = false;
};

class Kept final : public TextLineSink {
 public:
  void OnLine(const TextLine& line) noexcept override { lines.push_back(line); }

  std::vector<TextLine> lines;
};

// The result of laying out a paragraph.
struct Set {
  ParagraphStatus begun = ParagraphStatus::kNotStarted;
  std::string text;  // All its runs, end to end.
  std::vector<TextLine> lines;
  // The text of each line, without the marks that no line shows, and with a
  // hyphen after it where one is shown.
  std::vector<std::string> shown;
  std::uint32_t lastResortCuts = 0;
  std::uint32_t linesCutShort = 0;
  std::uint32_t wordsAsked = 0;
  std::uint32_t settledEarly = 0;
  std::uint32_t mostWork = 0;
  std::uint32_t breakerMostWork = 0;
  // Of all the calls: how many there were, and the most items that one call
  // passed to the breaker, words it passed to the hyphenator, and bytes it had
  // measured.
  std::size_t calls = 0;
  std::uint32_t mostItemsInACall = 0;
  std::uint32_t mostAskedInACall = 0;
  std::size_t mostMeasuredInACall = 0;
  // The setter needed more calls than the text accounts for.
  bool tooManyCalls = false;
};

std::string WithoutMarks(std::string text) {
  for (const std::string_view mark : {kSoftHyphen, kZeroWidthSpace}) {
    for (std::size_t at = text.find(mark); at != std::string::npos; at = text.find(mark, at)) {
      text.erase(at, mark.size());
    }
  }
  return text;
}

// Counts what each call does.
class Watch {
 public:
  Watch(const ParagraphSetter& setter, const TestMeasure& measure, Set& set) noexcept
      : setter_(setter), measure_(measure), set_(set) {}

  void Before() noexcept {
    items_ = setter_.Breaker().Items();
    asked_ = setter_.WordsAsked();
    measured_ = measure_.bytes;
  }
  void After() noexcept {
    ++set_.calls;
    set_.mostItemsInACall = std::max(set_.mostItemsInACall, setter_.Breaker().Items() - items_);
    set_.mostAskedInACall = std::max(set_.mostAskedInACall, setter_.WordsAsked() - asked_);
    set_.mostMeasuredInACall = std::max(set_.mostMeasuredInACall, measure_.bytes - measured_);
  }

 private:
  const ParagraphSetter& setter_;
  const TestMeasure& measure_;
  Set& set_;
  std::uint32_t items_ = 0;
  std::uint32_t asked_ = 0;
  std::size_t measured_ = 0;
};

Set SetRuns(const Runs& runs, TestMeasure& measure, const Setting& setup = {}) {
  Set set;
  std::vector<LineBreaker::Node> nodes(setup.nodes);
  std::vector<ParagraphSetter::Record> records(setup.records);
  ParagraphSetter setter(nodes, records);
  Kept kept;
  setter.UseHyphenator(setup.hyphenator);
  const ParagraphSettings settings{.widths = {.first = setup.first, .rest = setup.width},
                                   .hyphenPenalty = setup.penalty,
                                   .hyphenCosts = setup.costs,
                                   .keepsIndent = setup.keepsIndent};
  set.begun = setter.Begin(settings, measure, kept);
  if (set.begun != ParagraphStatus::kOk) {
    return set;
  }
  for (const Run& run : runs) {
    set.text += run.text;
  }
  // No paragraph should need more calls than this: a few for every byte.
  const std::size_t callsAllowed = 64 + (16 * set.text.size());
  Watch watch(setter, measure, set);
  for (const Run& run : runs) {
    std::string_view rest = run.text;
    while (!rest.empty() && set.calls < callsAllowed) {
      const std::string_view offered = setup.atATime == 0 ? rest : rest.substr(0, setup.atATime);
      watch.Before();
      const std::size_t taken = setter.AddText(offered, run.style);
      watch.After();
      EXPECT_LE(taken, offered.size());
      rest.remove_prefix(std::min(taken, rest.size()));
    }
  }
  bool finished = false;
  while (!finished && set.calls < callsAllowed) {
    watch.Before();
    finished = setter.Finish(setup.goesOn);
    watch.After();
  }
  set.tooManyCalls = !finished;

  set.lines = kept.lines;
  for (const TextLine& line : set.lines) {
    std::string shown;
    if (line.begin <= line.end && line.end <= set.text.size()) {
      shown = WithoutMarks(set.text.substr(line.begin, line.end - line.begin));
    } else {
      shown = "(not in the text)";
    }
    set.shown.push_back(shown + (line.hyphen ? "-" : ""));
  }
  set.lastResortCuts = setter.LastResortCuts();
  set.linesCutShort = setter.LinesCutShort();
  set.wordsAsked = setter.WordsAsked();
  set.settledEarly = setter.Breaker().SettledEarly();
  set.mostWork = setter.MostWork();
  set.breakerMostWork = setter.Breaker().MostWork();
  return set;
}

Set SetText(const std::string& text, TestMeasure& measure, const Setting& setup = {}) {
  return SetRuns({{.text = text, .style = 0}}, measure, setup);
}

using Shown = std::vector<std::string>;

// A measure in which every character, space and hyphen is 10 wide: a line
// 70 wide holds seven of them.
TestMeasure Tens() { return TestMeasure(10); }

// A language in which a word may be broken between an a and a b, and
// nowhere else.
class BetweenAAndB {
 public:
  BetweenAAndB() : table_(bn::test::PlainHyphenTable({"a1b"}, 1, 1)) {
    EXPECT_EQ(hyphenator_.Open(table_), HyphenStatus::kOk);
  }
  Hyphenator* Get() noexcept { return &hyphenator_; }

 private:
  std::vector<std::uint8_t> table_;
  Hyphenator hyphenator_;
};

// TeX's American English, the table the firmware has built in.
class AmericanEnglish {
 public:
  AmericanEnglish() { EXPECT_EQ(hyphenator_.Open(bn::hyphenation::BuiltIn().front().table), HyphenStatus::kOk); }
  Hyphenator* Get() noexcept { return &hyphenator_; }

 private:
  Hyphenator hyphenator_;
};

// ---- Words and spaces ----

TEST(ParagraphSetter, ReportsWhichBytesOfTheTextAreOnEachLine) {
  TestMeasure measure = Tens();
  const Set set = SetText("aaa bbb ccc ddd", measure, {.width = 70});

  EXPECT_EQ(set.shown, (Shown{"aaa bbb", "ccc ddd"}));
  ASSERT_EQ(set.lines.size(), 2U);
  EXPECT_EQ(set.lines[0].begin, 0U);
  EXPECT_EQ(set.lines[0].end, 7U);
  EXPECT_EQ(set.lines[0].width, 70U);
  EXPECT_EQ(set.lines[0].number, 0U);
  EXPECT_FALSE(set.lines[0].last);
  EXPECT_EQ(set.lines[1].begin, 8U);
  EXPECT_EQ(set.lines[1].end, 15U);
  EXPECT_EQ(set.lines[1].number, 1U);
  EXPECT_TRUE(set.lines[1].last);
  EXPECT_FALSE(set.lines[1].hyphen);
  EXPECT_FALSE(set.lines[1].overfull);
}

TEST(ParagraphSetter, SetsTheLastLineOfAParagraphThatContinuesAsItSetsAnyOther) {
  // Where the paragraph ends here, its last line may be short. Where it
  // continues after this text, its last line here is not a last line, and costs
  // what the other lines do, so the setter evens out the two lines.
  TestMeasure measure = Tens();
  EXPECT_EQ(SetText("aaaaaa bbb c", measure, {.width = 100}).shown, (Shown{"aaaaaa bbb", "c"}));
  const Set set = SetText("aaaaaa bbb c", measure, {.width = 100, .goesOn = true});
  EXPECT_EQ(set.shown, (Shown{"aaaaaa", "bbb c"}));
  ASSERT_EQ(set.lines.size(), 2U);
  EXPECT_FALSE(set.lines[1].last);
  EXPECT_EQ(set.lines[1].spaces, 1U);
  // A line that ends at a forced line end is still a last line.
  EXPECT_TRUE(SetText("aaaaaa bbb c\n", measure, {.width = 100, .goesOn = true}).lines.back().last);
}

TEST(ParagraphSetter, MakesTheLinesEvenRatherThanFillingEachInTurn) {
  // Filled in turn, the second line would be "cc" alone with most of the
  // line empty after it.
  TestMeasure measure = Tens();
  const Set set = SetText("aaaa bbb cc dddddddd ee", measure, {.width = 100});

  EXPECT_EQ(set.shown, (Shown{"aaaa", "bbb cc", "dddddddd", "ee"}));
}

TEST(ParagraphSetter, CountsSpacesInARowAsOneSpaceAsWideAsAllOfThem) {
  TestMeasure measure = Tens();
  const Set set = SetText("aaa   bbb\tccc", measure, {.width = 200});

  ASSERT_EQ(set.lines.size(), 1U);
  EXPECT_EQ(set.shown, (Shown{"aaa   bbb\tccc"}));
  EXPECT_EQ(set.lines[0].width, 130U);
  EXPECT_EQ(set.lines[0].spaces, 2U);
}

TEST(ParagraphSetter, LeavesOutTheSpacesAtEitherEndOfAParagraph) {
  TestMeasure measure = Tens();
  const Set set = SetText("  aaa bbb   ", measure, {.width = 200});

  ASSERT_EQ(set.lines.size(), 1U);
  EXPECT_EQ(set.lines[0].begin, 2U);
  EXPECT_EQ(set.lines[0].end, 9U);
  EXPECT_EQ(set.lines[0].width, 70U);
}

TEST(ParagraphSetter, LeavesTheSpaceWhereALineEndsOffBothLines) {
  TestMeasure measure = Tens();
  const Set set = SetText("aaa   bbb", measure, {.width = 40});

  EXPECT_EQ(set.shown, (Shown{"aaa", "bbb"}));
  ASSERT_EQ(set.lines.size(), 2U);
  EXPECT_EQ(set.lines[0].end, 3U);
  EXPECT_EQ(set.lines[1].begin, 6U);
  EXPECT_EQ(set.lines[0].spaces, 0U);
}

TEST(ParagraphSetter, CountsThePlacesWhereALineCanBeStretched) {
  TestMeasure measure = Tens();
  const Set set = SetText("a b c d e f g", measure, {.width = 70});

  ASSERT_EQ(set.lines.size(), 2U);
  EXPECT_EQ(set.shown, (Shown{"a b c d", "e f g"}));
  EXPECT_EQ(set.lines[0].spaces, 3U);
  EXPECT_EQ(set.lines[1].spaces, 2U);
}

TEST(ParagraphSetter, SetsTheFirstLinesToWidthsOfTheirOwn) {
  TestMeasure measure = Tens();
  const Set set = SetText("aaa bbb ccc ddd eee", measure, {.width = 70, .first = {30, 30}});

  EXPECT_EQ(set.shown, (Shown{"aaa", "bbb", "ccc ddd", "eee"}));
}

TEST(ParagraphSetter, EmitsNoLinesForAParagraphWithNoWords) {
  TestMeasure measure = Tens();

  EXPECT_TRUE(SetText("", measure).lines.empty());
  EXPECT_TRUE(SetText("   \t ", measure).lines.empty());
}

// ---- Forced line ends ----

TEST(ParagraphSetter, EndsALineAtALineFeed) {
  TestMeasure measure = Tens();
  const Set set = SetText("aaa bbb\nccc", measure, {.width = 200});

  EXPECT_EQ(set.shown, (Shown{"aaa bbb", "ccc"}));
  ASSERT_EQ(set.lines.size(), 2U);
  EXPECT_TRUE(set.lines[0].last);
  EXPECT_EQ(set.lines[0].end, 7U);
  EXPECT_EQ(set.lines[1].begin, 8U);
}

TEST(ParagraphSetter, LeavesTheSpacesAroundALineFeedOffBothLines) {
  TestMeasure measure = Tens();
  const Set set = SetText("aaa  \n  bbb", measure, {.width = 200});

  ASSERT_EQ(set.lines.size(), 2U);
  EXPECT_EQ(set.lines[0].begin, 0U);
  EXPECT_EQ(set.lines[0].end, 3U);
  EXPECT_EQ(set.lines[0].width, 30U);
  EXPECT_EQ(set.lines[1].begin, 8U);
  EXPECT_EQ(set.lines[1].width, 30U);
}

TEST(ParagraphSetter, EmitsAnEmptyLineForTwoLineFeedsInARow) {
  TestMeasure measure = Tens();
  const Set set = SetText("aaa\n\nbbb", measure, {.width = 200});

  EXPECT_EQ(set.shown, (Shown{"aaa", "", "bbb"}));
  ASSERT_EQ(set.lines.size(), 3U);
  EXPECT_EQ(set.lines[1].begin, 4U);
  EXPECT_EQ(set.lines[1].end, 4U);
  EXPECT_EQ(set.lines[1].width, 0U);
  EXPECT_TRUE(set.lines[1].last);
}

TEST(ParagraphSetter, EmitsNoLineAfterALineFeedThatNothingFollows) {
  TestMeasure measure = Tens();

  EXPECT_EQ(SetText("aaa\n", measure).shown, (Shown{"aaa"}));
  EXPECT_EQ(SetText("\naaa", measure).shown, (Shown{"", "aaa"}));
}

TEST(ParagraphSetter, EndsALineAtEndLineWithoutAddingAByteOfText) {
  TestMeasure measure = Tens();
  std::vector<LineBreaker::Node> nodes(LineBreaker::kUsualNodes);
  std::vector<ParagraphSetter::Record> records(ParagraphSetter::kUsualRecords);
  ParagraphSetter setter(nodes, records);
  Kept kept;
  ASSERT_EQ(setter.Begin({.widths = {.first = {}, .rest = 200}, .hyphenPenalty = 0, .hyphenCosts = {}}, measure, kept),
            ParagraphStatus::kOk);

  const auto add = [&setter](std::string_view text) {
    for (int calls = 0; !text.empty() && calls < 100; ++calls) {
      text.remove_prefix(setter.AddText(text, 0));
    }
  };
  add("aaa bbb");
  int calls = 0;
  while (!setter.EndLine() && calls < 100) {
    ++calls;
  }
  add("ccc");
  while (!setter.Finish() && calls < 200) {
    ++calls;
  }

  ASSERT_EQ(kept.lines.size(), 2U);
  EXPECT_EQ(kept.lines[0].begin, 0U);
  EXPECT_EQ(kept.lines[0].end, 7U);
  EXPECT_TRUE(kept.lines[0].last);
  EXPECT_EQ(kept.lines[1].begin, 7U);
  EXPECT_EQ(kept.lines[1].end, 10U);
  EXPECT_EQ(setter.Text(), 10U);
}

TEST(ParagraphSetter, IsAtALinesStartUntilAWordComesAndAgainOnceTheLineEnds) {
  TestMeasure measure = Tens();
  std::vector<LineBreaker::Node> nodes(LineBreaker::kUsualNodes);
  std::vector<ParagraphSetter::Record> records(ParagraphSetter::kUsualRecords);
  ParagraphSetter setter(nodes, records);
  EXPECT_TRUE(setter.AtLineStart());  // With no paragraph begun.
  Kept kept;
  ASSERT_EQ(setter.Begin({.widths = {.first = {}, .rest = 200}, .hyphenPenalty = 0, .hyphenCosts = {}}, measure, kept),
            ParagraphStatus::kOk);
  const auto add = [&setter](std::string_view text) {
    for (int calls = 0; !text.empty() && calls < 100; ++calls) {
      text.remove_prefix(setter.AddText(text, 0));
    }
  };
  EXPECT_TRUE(setter.AtLineStart());
  add("  ");
  EXPECT_TRUE(setter.AtLineStart());  // Spaces at the start of a line are on no line.
  EXPECT_TRUE(setter.AtParagraphStart());
  add("aaa");
  EXPECT_FALSE(setter.AtLineStart());  // A word, even before it ends.
  EXPECT_FALSE(setter.AtParagraphStart());
  add(" ");
  EXPECT_FALSE(setter.AtLineStart());
  int calls = 0;
  while (!setter.EndLine() && calls < 100) {
    ++calls;
  }
  EXPECT_TRUE(setter.AtLineStart());
  EXPECT_FALSE(setter.AtParagraphStart());
  add("bbb\n");
  EXPECT_TRUE(setter.AtLineStart());  // A line feed ends a line too.
  while (!setter.Finish() && calls < 200) {
    ++calls;
  }
  ASSERT_EQ(kept.lines.size(), 2U);
  EXPECT_EQ(kept.lines[0].end, 5U);
  EXPECT_EQ(kept.lines[1].begin, 6U);
}

// ---- Breaking words ----

TEST(ParagraphSetter, BreaksAWordWhereTheHyphenatorAllowsAndShowsAHyphen) {
  TestMeasure measure = Tens();
  BetweenAAndB language;
  const Set set = SetText("xx aaabbb", measure, {.width = 70, .hyphenator = language.Get()});

  EXPECT_EQ(set.shown, (Shown{"xx aaa-", "bbb"}));
  ASSERT_EQ(set.lines.size(), 2U);
  EXPECT_TRUE(set.lines[0].hyphen);
  EXPECT_EQ(set.lines[0].width, 70U);  // The hyphen's width is counted.
  EXPECT_EQ(set.lines[0].end, 6U);
  EXPECT_EQ(set.lines[1].begin, 6U);
  EXPECT_EQ(set.wordsAsked, 2U);
}

TEST(ParagraphSetter, CountsTheHyphenWidthOfThePlaceWhereALineEndsInsideAWord) {
  // A hyphen 10 wide, plus one for each byte of the measured stretch before it:
  // 13 after "aaa".
  TestMeasure measure = Tens();
  measure.hyphenWiderByPlace = 1;
  BetweenAAndB language;
  const Set set = SetText("xx aaabbb", measure, {.width = 73, .hyphenator = language.Get()});
  EXPECT_EQ(set.shown, (Shown{"xx aaa-", "bbb"}));
  ASSERT_EQ(set.lines.size(), 2U);
  EXPECT_EQ(set.lines[0].width, 73U);
  // A line one narrower has no room for it.
  EXPECT_EQ(SetText("xx aaabbb", measure, {.width = 72, .hyphenator = language.Get()}).shown, (Shown{"xx", "aaabbb"}));

  // A word that is longer before its break: 16 after "aaaaaa".
  const Set longer = SetText("xx aaaaaabbb", measure, {.width = 110, .hyphenator = language.Get()});
  EXPECT_EQ(longer.shown, (Shown{"xx aaaaaa-", "bbb"}));
  ASSERT_EQ(longer.lines.size(), 2U);
  EXPECT_EQ(longer.lines[0].width, 106U);

  // The measure counts the place within the stretch that it measured. A word in
  // two styles is measured as two stretches, and its break is two bytes into
  // the second: 12.
  const Set styled = SetRuns({{"xx a", 0}, {"aabbb", 1}}, measure, {.width = 73, .hyphenator = language.Get()});
  EXPECT_EQ(styled.shown, (Shown{"xx aaa-", "bbb"}));
  ASSERT_EQ(styled.lines.size(), 2U);
  EXPECT_EQ(styled.lines[0].width, 72U);

  // At a soft hyphen, the text before it is measured by itself: 13 after "aaa"
  // again.
  const Set soft = SetText(
      "xx aaa\xC2\xAD"
      "bbb",
      measure, {.width = 73});
  EXPECT_EQ(soft.shown, (Shown{"xx aaa-", "bbb"}));
  ASSERT_EQ(soft.lines.size(), 2U);
  EXPECT_EQ(soft.lines[0].width, 73U);

  // Each place has its own hyphen width: 11 after the "a" of a word with two
  // soft hyphens, and 15 after its "bbbbb", where the line ends.
  const Set two = SetText(
      "a\xC2\xAD"
      "bbbbb\xC2\xAD"
      "cccc",
      measure, {.width = 75});
  EXPECT_EQ(two.shown, (Shown{"abbbbb-", "cccc"}));
  ASSERT_EQ(two.lines.size(), 2U);
  EXPECT_EQ(two.lines[0].width, 75U);
}

TEST(ParagraphSetter, LeavesAWordWholeWhereBreakingItCostsMoreThanTheGap) {
  // Without the break the first line has 50 left on it, which costs 2,500.
  TestMeasure measure = Tens();
  BetweenAAndB language;

  EXPECT_EQ(SetText("xx aaabbb", measure, {.width = 70, .penalty = 2400, .hyphenator = language.Get()}).shown,
            (Shown{"xx aaa-", "bbb"}));
  EXPECT_EQ(SetText("xx aaabbb", measure, {.width = 70, .penalty = 2600, .hyphenator = language.Get()}).shown,
            (Shown{"xx", "aaabbb"}));
}

TEST(ParagraphSetter, BreaksNoWordWithoutAHyphenator) {
  TestMeasure measure = Tens();
  const Set set = SetText("xx aaabbb", measure, {.width = 70});

  EXPECT_EQ(set.shown, (Shown{"xx", "aaabbb"}));
  EXPECT_EQ(set.wordsAsked, 0U);
}

TEST(ParagraphSetter, BreaksAtASoftHyphenAndLeavesItOffBothLines) {
  TestMeasure measure = Tens();
  const Set set = SetText(
      "xx aaa\xC2\xAD"
      "bbb",
      measure, {.width = 70});

  EXPECT_EQ(set.shown, (Shown{"xx aaa-", "bbb"}));
  ASSERT_EQ(set.lines.size(), 2U);
  EXPECT_TRUE(set.lines[0].hyphen);
  EXPECT_EQ(set.lines[0].end, 6U);
  EXPECT_EQ(set.lines[1].begin, 8U);
  EXPECT_FALSE(measure.measuredAMark);
}

TEST(ParagraphSetter, CountsNoWidthForASoftHyphenWhereNoLineEndsAtIt) {
  TestMeasure measure = Tens();
  const Set set = SetText(
      "aaa\xC2\xAD"
      "bbb",
      measure, {.width = 200});

  ASSERT_EQ(set.lines.size(), 1U);
  EXPECT_EQ(set.shown, (Shown{"aaabbb"}));
  EXPECT_EQ(set.lines[0].width, 60U);
  EXPECT_FALSE(set.lines[0].hyphen);
  EXPECT_EQ(set.lines[0].end, 8U);
  EXPECT_FALSE(measure.measuredAMark);
}

TEST(ParagraphSetter, BreaksAWordWithASoftHyphenOnlyWhereItHasOne) {
  // The hyphenator would break it between the a and the b, but the book's soft
  // hyphen is after the first a, and the setter follows the book.
  TestMeasure measure = Tens();
  BetweenAAndB language;
  const Set set = SetText(
      "xxxx a\xC2\xAD"
      "aabbb",
      measure, {.width = 70, .hyphenator = language.Get()});

  EXPECT_EQ(set.shown, (Shown{"xxxx a-", "aabbb"}));
  EXPECT_EQ(set.wordsAsked, 1U);  // About "xxxx", and not about the other.
}

TEST(ParagraphSetter, EndsALineAfterAHyphenWrittenInAWordAndShowsNoOther) {
  TestMeasure measure = Tens();
  const Set set = SetText("xx aaa-bbb", measure, {.width = 70});

  EXPECT_EQ(set.shown, (Shown{"xx aaa-", "bbb"}));
  ASSERT_EQ(set.lines.size(), 2U);
  EXPECT_FALSE(set.lines[0].hyphen);
  EXPECT_EQ(set.lines[0].end, 7U);
  EXPECT_EQ(set.lines[0].width, 70U);
  EXPECT_EQ(set.lines[1].begin, 7U);
}

TEST(ParagraphSetter, EndsALineAfterADash) {
  TestMeasure measure = Tens();

  EXPECT_EQ(SetText("xx aaa\xE2\x80\x94"
                    "bbb",
                    measure, {.width = 70})
                .shown,
            (Shown{"xx aaa\xE2\x80\x94", "bbb"}));
  EXPECT_EQ(SetText("xx aaa\xE2\x80\x93"
                    "bbb",
                    measure, {.width = 70})
                .shown,
            (Shown{"xx aaa\xE2\x80\x93", "bbb"}));
}

TEST(ParagraphSetter, ChargesForHyphensOnlyWhereALineShowsOne) {
  // A hyphen on the line before the last costs far more than the gap of 50
  // that the first line has without it. So a word that the hyphenator breaks,
  // or one with a soft hyphen, stays whole; a line still ends after a dash or
  // inside an address, where it shows no hyphen.
  TestMeasure measure = Tens();
  BetweenAAndB language;
  const bn::layout::HyphenCosts costs{.inARow = 0, .beforeLastLine = 100000};

  EXPECT_EQ(SetText("xx aaabbb", measure, {.width = 70, .hyphenator = language.Get(), .costs = costs}).shown,
            (Shown{"xx", "aaabbb"}));
  EXPECT_EQ(SetText("xx aaa\xC2\xAD"
                    "bbb",
                    measure, {.width = 70, .costs = costs})
                .shown,
            (Shown{"xx", "aaabbb"}));
  EXPECT_EQ(SetText("xx aaa\xE2\x80\x94"
                    "bbb",
                    measure, {.width = 70, .costs = costs})
                .shown,
            (Shown{"xx aaa\xE2\x80\x94", "bbb"}));
  EXPECT_EQ(SetText("xx ab.cdef", measure, {.width = 70, .penalty = 2000, .costs = costs}).shown,
            (Shown{"xx ab", ".cdef"}));
}

TEST(ParagraphSetter, CountsWhatALineThatEndsAfterADashOrInsideAnAddressGainsAtItsEnd) {
  // Ending a line with nothing shown adds one for each byte of the measured
  // stretch before the line's end, as a measure adds what a line's last letter
  // gains by having nothing after it: 6 after "aaa" and an em dash of three
  // bytes.
  TestMeasure measure = Tens();
  measure.lineEndWiderByPlace = 1;
  const Set dash = SetText(
      "xx aaa\xE2\x80\x94"
      "bbb",
      measure, {.width = 76});
  EXPECT_EQ(dash.shown, (Shown{"xx aaa\xE2\x80\x94", "bbb"}));
  ASSERT_EQ(dash.lines.size(), 2U);
  EXPECT_FALSE(dash.lines[0].hyphen);
  EXPECT_EQ(dash.lines[0].width, 76U);
  EXPECT_EQ(dash.lines[1].width, 30U);  // The end of the word adds nothing.
  // A line one narrower has no room for it.
  EXPECT_EQ(SetText("xx aaa\xE2\x80\x94"
                    "bbb",
                    measure, {.width = 75})
                .shown,
            (Shown{"xx",
                   "aaa\xE2\x80\x94"
                   "bbb"}));

  // Inside an address: 2 after "ab".
  const Set address = SetText("xx ab.cdef", measure, {.width = 70, .penalty = 2000});
  EXPECT_EQ(address.shown, (Shown{"xx ab", ".cdef"}));
  ASSERT_EQ(address.lines.size(), 2U);
  EXPECT_EQ(address.lines[0].width, 52U);

  // Where a hyphen would not fit on the narrowest line, a line may end without
  // it, as a last resort, and is as wide as one that ends after a dash: 5
  // after "aaaaa", where the hyphen's 10 would make 60.
  BetweenAAndB language;
  const Set resort = SetText("aaaaabbb", measure, {.width = 55, .hyphenator = language.Get()});
  EXPECT_EQ(resort.shown, (Shown{"aaaaa", "bbb"}));
  ASSERT_EQ(resort.lines.size(), 2U);
  EXPECT_FALSE(resort.lines[0].hyphen);
  EXPECT_EQ(resort.lines[0].width, 55U);
  EXPECT_EQ(resort.lastResortCuts, 1U);

  // Before a zero width space, the text is measured by itself, and ends its
  // stretch: nothing is added.
  const Set space = SetText(
      "xx aaa\xE2\x80\x8B"
      "bbb",
      measure, {.width = 60});
  EXPECT_EQ(space.shown, (Shown{"xx aaa", "bbb"}));
  ASSERT_EQ(space.lines.size(), 2U);
  EXPECT_EQ(space.lines[0].width, 60U);
}

// Which of a paragraph's lines cut a word.
std::vector<bool> Cuts(const Set& set) {
  std::vector<bool> cuts;
  cuts.reserve(set.lines.size());
  for (const TextLine& line : set.lines) {
    cuts.push_back(line.cut);
  }
  return cuts;
}

TEST(ParagraphSetter, SaysWhichLinesCutAWord) {
  TestMeasure measure = Tens();
  // A number with nowhere to end a line, on lines of five. The line that ends at
  // a space, and the paragraph's last, cut nothing.
  Set set = SetText("aa 1234567 bb", measure, {.width = 50});
  EXPECT_EQ(set.shown, (Shown{"aa 12", "34567", "bb"}));
  EXPECT_EQ(Cuts(set), (std::vector<bool>{true, false, false}));
  // The same a byte at a time.
  EXPECT_EQ(Cuts(SetText("aa 1234567 bb", measure, {.width = 50, .atATime = 1})),
            (std::vector<bool>{true, false, false}));
  // A line that shows a hyphen cuts nothing, and one that has no room for the
  // hyphen does.
  BetweenAAndB language;
  set = SetText("aaaabbb", measure, {.width = 50, .hyphenator = language.Get()});
  EXPECT_EQ(set.shown, (Shown{"aaaa-", "bbb"}));
  EXPECT_EQ(Cuts(set), (std::vector<bool>{false, false}));
  set = SetText("aaaaabbb", measure, {.width = 50, .hyphenator = language.Get()});
  EXPECT_EQ(set.shown, (Shown{"aaaaa", "bbb"}));
  EXPECT_EQ(Cuts(set), (std::vector<bool>{true, false}));
  // Neither does one that ends after a dash, inside an address, or where the
  // text has a line end.
  EXPECT_EQ(Cuts(SetText("aaa-bbbb", measure, {.width = 50})), (std::vector<bool>{false, false}));
  EXPECT_EQ(Cuts(SetText("www.ab.cd", measure, {.width = 60})), (std::vector<bool>{false, false}));
  EXPECT_EQ(Cuts(SetText("aaaaa\nbbb", measure, {.width = 50})), (std::vector<bool>{false, false}));
}

TEST(ParagraphSetter, CutsNoWordBesideACharacterWhoseLinesMayEndAnywhere) {
  TestMeasure measure = Tens();
  const auto repeated = [](std::string_view character, int times) {
    std::string text;
    for (int i = 0; i < times; ++i) {
      text += character;
    }
    return text;
  };
  // Lines of five characters: Thai, Tibetan, Burmese, Khmer, kana, Chinese (of
  // three bytes and of four), Korean, and full-width letters.
  for (const std::string_view character :
       {"\xE0\xB8\x81", "\xE0\xBD\x80", "\xE1\x80\x80", "\xE1\x9E\x80", "\xE3\x81\x82", "\xE6\xBC\xA2",
        "\xF0\xA0\x80\x80", "\xEA\xB0\x80", "\xEF\xBC\xA1"}) {
    const Set set = SetText(repeated(character, 12), measure, {.width = 50});
    ASSERT_EQ(set.lines.size(), 3U) << character;
    EXPECT_GT(set.lastResortCuts, 0U) << character;
    EXPECT_EQ(Cuts(set), (std::vector<bool>{false, false, false})) << character;
  }
  // Greek, Cyrillic, Arabic and accented letters are of words, and so are bytes
  // that are no characters.
  for (const std::string_view character :
       {"\xCE\xB1", "\xD0\xB0", "\xD8\xA8", "\xC3\xA9", "\xE1\xBC\x80", "\xEF\xAC\x81", "\xFF"}) {
    const Set set = SetText(repeated(character, 12), measure, {.width = 50});
    ASSERT_EQ(set.lines.size(), 3U) << character;
    EXPECT_EQ(Cuts(set), (std::vector<bool>{true, true, false})) << character;
  }
  // One such character is enough, on either side of the line's end.
  EXPECT_EQ(Cuts(SetText("aaaa\xE6\xBC\xA2"
                         "aaa",
                         measure, {.width = 50})),
            (std::vector<bool>{false, false}));
  EXPECT_EQ(Cuts(SetText("aaaaa\xE6\xBC\xA2"
                         "aa",
                         measure, {.width = 50})),
            (std::vector<bool>{false, false}));
  EXPECT_EQ(Cuts(SetText("\xE6\xBC\xA2"
                         "aaaaaaa",
                         measure, {.width = 50})),
            (std::vector<bool>{true, false}));
}

TEST(ParagraphSetter, SaysWhetherALineCutsAWordWhereARunIsTooLongToBeOneWord) {
  TestMeasure measure = Tens();
  // The setter splits a run after 252 bytes: 84 Chinese characters. On lines of
  // one character, a line ends where the second part begins.
  std::string chinese;
  for (int i = 0; i < 84; ++i) {
    chinese += "\xE6\xBC\xA2";
  }
  std::vector<bool> want(84, false);
  want.insert(want.end(), {true, true, false});
  EXPECT_EQ(Cuts(SetText(chinese + "aaa", measure, {.width = 10})), want);
  // With letters on both sides of that place, that line cuts a word too.
  const std::string letters(252, 'a');
  want.assign(254, true);
  want.push_back(false);
  EXPECT_EQ(Cuts(SetText(letters + "aaa", measure, {.width = 10})), want);
  // What one run ended with says nothing of the next.
  want.assign(84, false);
  want.push_back(false);
  want.insert(want.end(), 254, true);
  want.push_back(false);
  EXPECT_EQ(Cuts(SetText(chinese + "a " + letters + "aaa", measure, {.width = 10})), want);
}

TEST(ParagraphSetter, CutsNoWordBesideAPicture) {
  TestMeasure measure = Tens();
  const std::uint16_t picture = bn::layout::PictureStyle(10);
  const auto cuts = [&measure](const Runs& runs) { return Cuts(SetRuns(runs, measure, {.width = 50})); };
  EXPECT_EQ(cuts({{.text = "aaaaa", .style = 0}, {.text = "\x1A", .style = picture}, {.text = "aa", .style = 0}}),
            (std::vector<bool>{false, false}));
  EXPECT_EQ(cuts({{.text = "aaaa", .style = 0}, {.text = "\x1A", .style = picture}, {.text = "aa", .style = 0}}),
            (std::vector<bool>{false, false}));
  EXPECT_EQ(cuts({{.text = "aaaaaaa", .style = 0}, {.text = "\x1A", .style = picture}}),
            (std::vector<bool>{true, false}));
}

TEST(ParagraphSetter, EndsNoLineAfterAHyphenThatMustStayWithWhatFollows) {
  TestMeasure measure = Tens();

  // A hyphen that begins the word.
  EXPECT_EQ(SetText("xxxx -bbb", measure, {.width = 60}).shown, (Shown{"xxxx", "-bbb"}));
  // A minus before a figure, where a hyphen before a letter would end the line.
  EXPECT_EQ(SetText("xxx a-1", measure, {.width = 60}).shown, (Shown{"xxx", "a-1"}));
  EXPECT_EQ(SetText("xxx a-b", measure, {.width = 60}).shown, (Shown{"xxx a-", "b"}));
  // The non-breaking hyphen (U+2011).
  EXPECT_EQ(SetText("xx aaa\xE2\x80\x91"
                    "bbb",
                    measure, {.width = 70})
                .shown,
            (Shown{"xx",
                   "aaa\xE2\x80\x91"
                   "bbb"}));
  // A hyphen that ends the word: the line ends at the space after it.
  EXPECT_EQ(SetText("aaa- bbb", measure, {.width = 40}).shown, (Shown{"aaa-", "bbb"}));
}

TEST(ParagraphSetter, EndsNoLineAfterADashFollowedByClosingPunctuation) {
  TestMeasure measure = Tens();

  // A question mark after a dash, the quotation mark that closes interrupted
  // speech, and the other marks that no line may begin with stay on the line
  // with the dash: the line ends at the space.
  for (const std::string_view dash : {"\xE2\x80\x94", "\xE2\x80\x93", "\xE2\x80\x90", "-"}) {
    for (const std::string_view mark :
         {".", ",", ";", ":", "!", "?", ")", "]", "}", ">", "\"", "'", "\xE2\x80\x99", "\xE2\x80\x9D", "\xC2\xBB"}) {
      const std::string word = "aaa" + std::string(dash) + std::string(mark);
      EXPECT_EQ(SetText("xx " + word, measure, {.width = 70}).shown, (Shown{"xx", word}))
          << "after " << dash << " before " << mark;
      EXPECT_EQ(SetText("xx " + word, measure, {.width = 70, .atATime = 1}).shown, (Shown{"xx", word}))
          << "after " << dash << " before " << mark << ", a byte at a time";
    }
  }
  // The mark in a different style from the dash.
  const Runs runs = {{.text = "xx aaa\xE2\x80\x94", .style = 0}, {.text = "\xE2\x80\x9D", .style = 1}};
  EXPECT_EQ(SetRuns(runs, measure, {.width = 70}).shown, (Shown{"xx", "aaa\xE2\x80\x94\xE2\x80\x9D"}));
  EXPECT_EQ(SetRuns(runs, measure, {.width = 70, .atATime = 1}).shown, (Shown{"xx", "aaa\xE2\x80\x94\xE2\x80\x9D"}));
  // An opening quotation mark is not such a mark: a line may end before it.
  EXPECT_EQ(SetText("xx aaa\xE2\x80\x94\xE2\x80\x9C"
                    "bbb",
                    measure, {.width = 70})
                .shown,
            (Shown{"xx aaa\xE2\x80\x94",
                   "\xE2\x80\x9C"
                   "bbb"}));
}

TEST(ParagraphSetter, EndsNoLineAfterADashFollowedByAJoiner) {
  TestMeasure measure = Tens();

  // With nothing between the dash and the next letter, a line ends there.
  EXPECT_EQ(SetText("xx aaa\xE2\x80\x94"
                    "bbb",
                    measure, {.width = 90})
                .shown,
            (Shown{"xx aaa\xE2\x80\x94", "bbb"}));
  // With a word joiner or U+FEFF after the dash, no line ends there: the line
  // ends at the space.
  for (const std::string_view joiner : {"\xE2\x81\xA0", "\xEF\xBB\xBF"}) {
    const std::string word = "aaa\xE2\x80\x94" + std::string(joiner) + "bbb";
    Set set = SetText("xx " + word, measure, {.width = 90});
    EXPECT_EQ(set.shown, (Shown{"xx", word}));
    EXPECT_EQ(set.lastResortCuts, 0U);
    // And the same a byte at a time.
    set = SetText("xx " + word, measure, {.width = 90, .atATime = 1});
    EXPECT_EQ(set.shown, (Shown{"xx", word}));
    // After a hyphen-minus as after a dash.
    EXPECT_EQ(SetText("xx aaa-" + std::string(joiner) + "bbb", measure, {.width = 90}).shown,
              (Shown{"xx", "aaa-" + std::string(joiner) + "bbb"}));
  }
  // A joiner at the end of its word still counts as a joiner.
  EXPECT_EQ(SetText("xx aaa\xE2\x80\x94\xE2\x81\xA0", measure, {.width = 60}).shown,
            (Shown{"xx", "aaa\xE2\x80\x94\xE2\x81\xA0"}));
  // Two years with a dash between them and a joiner on either side of it.
  const std::string years =
      "1914\xE2\x81\xA0\xE2\x80\x93\xE2\x81\xA0"
      "1918";
  EXPECT_EQ(SetText("xx " + years, measure, {.width = 120}).shown, (Shown{"xx", years}));
  // No line ends between two dashes with a joiner between them, and a line may
  // end after the second.
  const std::string dashes = "aa\xE2\x80\x94\xE2\x81\xA0\xE2\x80\x94";
  EXPECT_EQ(SetText("xx " + dashes + "bb", measure, {.width = 70}).shown, (Shown{"xx", dashes + "bb"}));
  EXPECT_EQ(SetText("xx " + dashes + "bb", measure, {.width = 80}).shown, (Shown{"xx " + dashes, "bb"}));
}

TEST(ParagraphSetter, EndsNoLineAfterADashFollowedByAJoinerInAnotherStyle) {
  TestMeasure measure = Tens();
  const Runs runs = {{.text = "xx aaa\xE2\x80\x94", .style = 0},
                     {.text = "\xE2\x81\xA0"
                              "bbb",
                      .style = 1}};

  EXPECT_EQ(SetRuns(runs, measure, {.width = 90}).shown, (Shown{"xx",
                                                                "aaa\xE2\x80\x94\xE2\x81\xA0"
                                                                "bbb"}));
  EXPECT_EQ(SetRuns(runs, measure, {.width = 90, .atATime = 1}).shown, (Shown{"xx",
                                                                              "aaa\xE2\x80\x94\xE2\x81\xA0"
                                                                              "bbb"}));
}

TEST(ParagraphSetter, LetsAJoinerPreventALineEndOnlyAfterADash) {
  TestMeasure measure = Tens();

  // A joiner before a dash: the line ends after the dash as it would without
  // one.
  EXPECT_EQ(SetText("xx aaa\xE2\x81\xA0\xE2\x80\x94"
                    "bbb",
                    measure, {.width = 90})
                .shown,
            (Shown{"xx aaa\xE2\x81\xA0\xE2\x80\x94", "bbb"}));
  // A joiner between a dash and a space: the line ends at the space.
  EXPECT_EQ(SetText("aaa\xE2\x80\x94\xE2\x81\xA0 bbb", measure, {.width = 50}).shown,
            (Shown{"aaa\xE2\x80\x94\xE2\x81\xA0", "bbb"}));
  // A joiner after a space.
  EXPECT_EQ(SetText("aaaa \xE2\x81\xA0"
                    "bbb",
                    measure, {.width = 50})
                .shown,
            (Shown{"aaaa",
                   "\xE2\x81\xA0"
                   "bbb"}));
  // A character that shares two of a joiner's three bytes is not a joiner:
  // U+2061, U+2020, U+20A0, U+FEFE, U+FF3F and U+EEFF.
  for (const std::string_view other :
       {"\xE2\x81\xA1", "\xE2\x80\xA0", "\xE2\x82\xA0", "\xEF\xBB\xBE", "\xEF\xBC\xBF", "\xEE\xBB\xBF"}) {
    EXPECT_EQ(SetText("xx aaa\xE2\x80\x94" + std::string(other) + "bbb", measure, {.width = 90}).shown,
              (Shown{"xx aaa\xE2\x80\x94", std::string(other) + "bbb"}));
  }
}

TEST(ParagraphSetter, EndsALineAfterTheLastOfHyphensInARow) {
  TestMeasure measure = Tens();
  const Set set = SetText("xx aa--bbb", measure, {.width = 70});

  EXPECT_EQ(set.shown, (Shown{"xx aa--", "bbb"}));
  EXPECT_EQ(set.lastResortCuts, 0U);
}

TEST(ParagraphSetter, BreaksThePartsOfAWordWithAHyphenInIt) {
  // The hyphenator looks at each side of the hyphen as a word.
  TestMeasure measure = Tens();
  BetweenAAndB language;
  const Set set = SetText("xxxxx ab-ab", measure, {.width = 110, .hyphenator = language.Get()});

  EXPECT_EQ(set.shown, (Shown{"xxxxx ab-a-", "b"}));
}

TEST(ParagraphSetter, EndsALineAtAZeroWidthSpaceWhichIsOnNeitherLine) {
  TestMeasure measure = Tens();
  const Set set = SetText(
      "xx aaa\xE2\x80\x8B"
      "bbb",
      measure, {.width = 60});

  EXPECT_EQ(set.shown, (Shown{"xx aaa", "bbb"}));
  ASSERT_EQ(set.lines.size(), 2U);
  EXPECT_FALSE(set.lines[0].hyphen);
  EXPECT_EQ(set.lines[0].end, 6U);
  EXPECT_EQ(set.lines[1].begin, 9U);
  EXPECT_FALSE(measure.measuredAMark);
}

TEST(ParagraphSetter, KeepsAWordWithANoBreakSpaceInItTogether) {
  TestMeasure measure = Tens();
  const Set set = SetText(
      "aaa\xC2\xA0"
      "bbb ccc",
      measure, {.width = 70});

  EXPECT_EQ(set.shown, (Shown{"aaa\xC2\xA0"
                              "bbb",
                              "ccc"}));
  ASSERT_EQ(set.lines.size(), 2U);
  EXPECT_EQ(set.lines[0].spaces, 0U);
  EXPECT_EQ(set.lines[0].width, 70U);
}

// ---- Addresses ----

TEST(ParagraphSetter, BreaksAnAddressBeforeASlashOrADotAndShowsNoHyphen) {
  // The hyphenator would break "guten-berg" and "li-cense".
  TestMeasure measure = Tens();
  AmericanEnglish language;
  const Set set = SetText("see www.gutenberg.org/license.", measure, {.width = 130, .hyphenator = language.Get()});

  EXPECT_EQ(set.shown, (Shown{"see www", ".gutenberg", ".org/license."}));
  ASSERT_EQ(set.lines.size(), 3U);
  EXPECT_FALSE(set.lines[0].hyphen);
  EXPECT_FALSE(set.lines[1].hyphen);
  EXPECT_EQ(set.lines[0].width, 70U);
  EXPECT_EQ(set.lines[1].begin, 7U);
  EXPECT_EQ(set.lastResortCuts, 0U);
  EXPECT_EQ(set.wordsAsked, 1U);  // About "see", and not about the address.
}

TEST(ParagraphSetter, HyphenatesAWordBesideAnAddressAsItWould) {
  TestMeasure measure = Tens();
  AmericanEnglish language;
  const Set set = SetText("xxxxxxx gutenberg www.gutenberg.org", measure, {.width = 140, .hyphenator = language.Get()});

  EXPECT_EQ(set.shown, (Shown{"xxxxxxx guten-", "berg www", ".gutenberg.org"}));
  ASSERT_EQ(set.lines.size(), 3U);
  EXPECT_TRUE(set.lines[0].hyphen);
  EXPECT_FALSE(set.lines[1].hyphen);
}

TEST(ParagraphSetter, BreaksAnAddressAtTheHyphenPenalty) {
  // Without the break, the first line has 50 left on it, which costs 2,500.
  // With it, the line has 20 left, which costs 400 plus the price.
  TestMeasure measure = Tens();

  const Set cheaper = SetText("xx ab.cdef", measure, {.width = 70, .penalty = 2000});
  EXPECT_EQ(cheaper.shown, (Shown{"xx ab", ".cdef"}));
  ASSERT_EQ(cheaper.lines.size(), 2U);
  EXPECT_EQ(cheaper.lines[0].width, 50U);
  EXPECT_FALSE(cheaper.lines[0].hyphen);
  EXPECT_EQ(SetText("xx ab.cdef", measure, {.width = 70, .penalty = 2200}).shown, (Shown{"xx", "ab.cdef"}));
}

TEST(ParagraphSetter, BreaksAnAddressBeforeAHyphenAndNeverAfterOne) {
  TestMeasure measure = Tens();

  EXPECT_EQ(SetText("ab.cd/efg-hij", measure, {.width = 100}).shown, (Shown{"ab.cd/efg", "-hij"}));
  // In a word that is not an address, after the hyphen and not before the
  // slash.
  EXPECT_EQ(SetText("abcd/efg-hij", measure, {.width = 100}).shown, (Shown{"abcd/efg-", "hij"}));
}

TEST(ParagraphSetter, BreaksAnAddressAfterADoubleSlashAndAColonButNotBetweenThem) {
  TestMeasure measure = Tens();

  // A break between "http:" and "//" would fill the first line.
  EXPECT_EQ(SetText("ab http://ex", measure, {.width = 80}).shown, (Shown{"ab", "http://", "ex"}));
  EXPECT_EQ(SetText("ab mailto:abc@de.fg", measure, {.width = 100}).shown, (Shown{"ab mailto:", "abc@de.fg"}));
}

TEST(ParagraphSetter, BreaksAnEMailAddressBeforeItsAtSign) {
  TestMeasure measure = Tens();

  EXPECT_EQ(SetText("xxxxx someone@example.org", measure, {.width = 130}).shown,
            (Shown{"xxxxx someone", "@example.org"}));
}

TEST(ParagraphSetter, BreaksAQueryBeforeAndAfterItsEqualsSignsAndAmpersands) {
  // Before the dot, the slash and the question mark, and before and after each
  // equals sign and ampersand: the number of bytes before each place.
  const std::string query = "ab.cd/ef?gh=ij&kl=mn";
  const std::vector<std::uint32_t> places = {2, 5, 8, 11, 12, 14, 15, 17, 18};
  std::vector<std::uint32_t> found;
  for (std::uint16_t width = 30; width <= 120; width += 10) {
    TestMeasure measure = Tens();
    const Set set = SetText(query, measure, {.width = width});
    EXPECT_EQ(set.lastResortCuts, 0U) << width;
    for (std::size_t i = 0; i + 1 < set.lines.size(); ++i) {
      EXPECT_FALSE(set.lines[i].hyphen) << width;
      EXPECT_NE(std::ranges::find(places, set.lines[i].end), places.end()) << width << ": " << set.shown[i];
      found.push_back(set.lines[i].end);
    }
  }
  for (const std::uint32_t place : {8U, 11U, 12U, 14U, 15U}) {
    EXPECT_NE(std::ranges::find(found, place), found.end()) << place;
  }
}

TEST(ParagraphSetter, EndsNoLineAtEitherEndOfAnAddress) {
  // A break before the slash would fill the first line, but what follows the
  // slash ends a sentence or closes a bracket or a quotation.
  TestMeasure measure = Tens();
  for (const std::string_view closing :
       {")", ".", ",", ";", ":", "!", "?", "'", "\"", "\xE2\x80\x9D", "\xE2\x80\x99"}) {
    const std::string text = "www.abcdef.gh/" + std::string(closing) + ".";
    EXPECT_EQ(SetText(text, measure, {.width = 140}).shown, (Shown{"www.abcdef", ".gh/" + std::string(closing) + "."}))
        << closing;
  }
  // A break before the hyphen would leave only the bracket on the first line,
  // which has no room for more than three characters.
  const Set opened = SetText("(-ab.cd", measure, {.width = 30});
  ASSERT_FALSE(opened.shown.empty());
  EXPECT_NE(opened.shown[0], "(");
}

// Whether the setter treats `word` as an address: laid out by itself on lines a
// character narrower than it, it is broken where an address is broken, and not
// cut as a last resort.
bool SetAsAnAddress(const std::string& word) {
  TestMeasure measure = Tens();
  const auto characters = static_cast<std::uint16_t>(std::count_if(
      word.begin(), word.end(), [](char ch) { return (static_cast<std::uint8_t>(ch) & 0xC0U) != 0x80U; }));
  const Set set = SetText(word, measure, {.width = static_cast<std::uint16_t>(10 * (characters - 1))});
  return set.lines.size() > 1 && set.lastResortCuts == 0;
}

TEST(ParagraphSetter, RecognizesWebAndEMailAddresses) {
  for (const std::string_view address : {
           "http://ab.cd",
           "HTTPS://AB",
           "ftp://x/y",
           "www.ab",
           "WWW.Ab",
           "(www.ab)",
           "<www.ab>,",
           "\xE2\x80\x9Cwww.ab\xE2\x80\x9D",
           "[\xE2\x80\x98www.ab",
           "ab@cd.ef",
           "first.last@cd.ef.",
           "Ab@Cd.EF",
           "ab.cd",
           "ab.cd.",
           "(ab.cd),",
           "ab.CD",
           "a-b.cd",
           "abc.def.ghijkl",
           "ab.cd/ef",
           "Gutenberg.org/ebooks/1342-h",
           "wwww.ab",
       }) {
    EXPECT_TRUE(SetAsAnAddress(std::string(address))) << address;
    EXPECT_TRUE(bn::test::IsAddress(address)) << address;
  }
  // Abbreviations and the like, a word missing the space after a period, and
  // text that is nearly an address.
  for (const std::string_view other : {
           "e.g.",
           "U.S.ab",
           "a.bc",
           "ab.c",
           "ab.cdefghi",
           "ab.c1",
           "ab.Cd",
           "ab.cd\xE2\x80\x99s",
           "ab..cd",
           ".ab.cd",
           "ab@cd",
           "@ab.cd",
           "ab@.cd",
           "1.5/2",
           "://ab",
           "and/or",
           "www.",
           "caf\xC3\xA9.fr",
       }) {
    EXPECT_FALSE(SetAsAnAddress(std::string(other))) << other;
    EXPECT_FALSE(bn::test::IsAddress(other)) << other;
  }
}

TEST(ParagraphSetter, BreaksAnAddressInTwoStylesWhereItWouldInOne) {
  // The style changes where a line may end, before the second dot.
  TestMeasure measure = Tens();
  const Set styled =
      SetRuns({{.text = "xx http://www.abcdef", .style = 0}, {.text = ".gh/ijk", .style = 1}}, measure, {.width = 90});
  const Set plain = SetText("xx http://www.abcdef.gh/ijk", measure, {.width = 90});

  EXPECT_EQ(styled.shown, plain.shown);
  EXPECT_EQ(styled.shown, (Shown{"xx", "http://", "www", ".abcdef", ".gh/ijk"}));
  EXPECT_EQ(styled.lastResortCuts, 0U);
}

TEST(ParagraphSetter, BreaksAnAddressAtASoftHyphenTheBookPutInIt) {
  TestMeasure measure = Tens();
  const Set set = SetText(
      "www.ab\xC2\xAD"
      "cdefgh.ij",
      measure, {.width = 100});

  EXPECT_EQ(set.shown, (Shown{"www.ab-", "cdefgh.ij"}));
  ASSERT_EQ(set.lines.size(), 2U);
  EXPECT_TRUE(set.lines[0].hyphen);
}

TEST(ParagraphSetter, TreatsTheRestOfAnAddressTooLongForAWordAsAnAddress) {
  // The setter splits the run into parts of 252 bytes, each of which begins
  // with the slash of a "/abcdefgh". The setter passes none of them to the
  // hyphenator, and a line ends before every slash, which is also where a part
  // begins.
  TestMeasure measure = Tens();
  BetweenAAndB language;
  std::string address = "http://example.org";
  while (address.size() < 3 * ParagraphSetter::kMaxWordBytes) {
    address += "/abcdefgh";
  }
  const Set set = SetText(address + "/end xx", measure, {.width = 100, .hyphenator = language.Get()});

  ASSERT_GT(set.lines.size(), 4U);
  EXPECT_EQ(set.shown[0], "http://");
  EXPECT_EQ(set.shown[1], "example");
  EXPECT_EQ(set.shown[2], ".org");
  for (std::size_t i = 3; i + 1 < set.lines.size(); ++i) {
    EXPECT_EQ(set.shown[i], "/abcdefgh") << i;
    EXPECT_FALSE(set.lines[i].hyphen) << i;
  }
  EXPECT_EQ(set.shown.back(), "/end xx");
  EXPECT_EQ(set.wordsAsked, 1U);  // About "xx".

  // Each part begins after a colon, which ends the part before.
  std::string colons = "ftp://ab:";
  while (colons.size() < 3 * ParagraphSetter::kMaxWordBytes) {
    colons += "abcdefgh:";
  }
  const Set after = SetText(colons + "end", measure, {.width = 90});
  ASSERT_GT(after.lines.size(), 2U);
  EXPECT_EQ(after.shown[0], "ftp://ab:");
  for (std::size_t i = 1; i + 1 < after.lines.size(); ++i) {
    EXPECT_EQ(after.shown[i], "abcdefgh:") << i;
  }
  EXPECT_EQ(after.shown.back(), "end");

  // A run as long that is not an address is cut where a line is full.
  std::string run = "http:example.org";
  while (run.size() < 3 * ParagraphSetter::kMaxWordBytes) {
    run += "/abcdefgh";
  }
  const Set cut = SetText(run, measure, {.width = 100});
  ASSERT_GT(cut.shown.size(), 1U);
  EXPECT_EQ(cut.shown[0], "http:examp");
}

// ---- Styles ----

TEST(ParagraphSetter, MeasuresEachPartOfAWordInItsOwnStyle) {
  // In style 1 every character is 5 wider.
  TestMeasure measure = Tens();
  measure.widerByStyle = 5;
  const Set set = SetRuns({{.text = "xx aaa", .style = 0}, {.text = "bbb cc", .style = 1}}, measure, {.width = 400});

  ASSERT_EQ(set.lines.size(), 1U);
  // xx, a space, aaa: 60. Then bbb, a space and cc at 15 each: 90.
  EXPECT_EQ(set.lines[0].width, 150U);
  EXPECT_EQ(set.lines[0].spaces, 2U);
}

TEST(ParagraphSetter, TreatsAWordThatChangesStyleAsOneWord) {
  // The setter passes the whole word to the hyphenator, and the hyphenator
  // breaks it where the style changes. The hyphen is in the style of the text
  // before it.
  TestMeasure measure = Tens();
  measure.widerByStyle = 5;
  BetweenAAndB language;
  const Set set = SetRuns({{.text = "xx aaa", .style = 0}, {.text = "bbb", .style = 1}}, measure,
                          {.width = 70, .hyphenator = language.Get()});

  EXPECT_EQ(set.shown, (Shown{"xx aaa-", "bbb"}));
  ASSERT_EQ(set.lines.size(), 2U);
  EXPECT_EQ(set.lines[0].width, 70U);
  EXPECT_EQ(set.lines[1].width, 45U);
  EXPECT_EQ(set.wordsAsked, 2U);
}

TEST(ParagraphSetter, EndsNoLineWhereOnlyTheStyleChanges) {
  TestMeasure measure = Tens();
  const Set set = SetRuns({{.text = "xx aaa", .style = 0}, {.text = "bbb", .style = 1}}, measure, {.width = 70});

  EXPECT_EQ(set.shown, (Shown{"xx", "aaabbb"}));
}

TEST(ParagraphSetter, SplitsAWordInMoreStylesThanAWordCanHoldIntoParts) {
  // No line ends where one part meets the next, and the setter passes none of
  // the word to the hyphenator.
  TestMeasure measure = Tens();
  measure.widerByStyle = 1;
  BetweenAAndB language;
  Runs runs;
  for (std::uint16_t style = 0; style < 12; ++style) {
    runs.push_back({.text = "ab", .style = style});
  }
  const Set set = SetRuns(runs, measure, {.width = 400, .hyphenator = language.Get()});

  EXPECT_EQ(set.shown, (Shown{"abababababababababababab"}));
  ASSERT_EQ(set.lines.size(), 1U);
  // Two characters in each of twelve styles, the first 10 wide.
  EXPECT_EQ(set.lines[0].width, 372U);
  EXPECT_EQ(set.wordsAsked, 0U);
}

TEST(ParagraphSetter, KeepsACharacterInTheStyleItsFirstByteArrivedIn) {
  // An e with an accent, whose second byte comes in a run of style 3, in which
  // everything is 15 wider, and then a soft hyphen and two letters in style 0.
  // The hyphen shown after the e is in the e's style, which is the style of its
  // first byte: 10 wide and not 25, so the line of 30 holds it.
  TestMeasure measure = Tens();
  measure.widerByStyle = 5;
  const Runs runs = {{.text = "x\xC3", .style = 0},
                     {.text = "\xA9", .style = 3},
                     {.text = std::string(kSoftHyphen) + "yy", .style = 0}};
  const Set set = SetRuns(runs, measure, {.width = 30});

  EXPECT_EQ(set.shown, (Shown{"x\xC3\xA9-", "yy"}));
  ASSERT_EQ(set.lines.size(), 2U);
  EXPECT_EQ(set.lines[0].width, 30U);
  EXPECT_FALSE(set.lines[0].overfull);
  EXPECT_FALSE(measure.cutInsideACharacter);

  // And the same a byte at a time.
  TestMeasure again = Tens();
  again.widerByStyle = 5;
  const Set slowly = SetRuns(runs, again, {.width = 30, .atATime = 1});
  EXPECT_EQ(slowly.shown, set.shown);
  EXPECT_FALSE(again.cutInsideACharacter);
}

TEST(ParagraphSetter, KeepsALoneContinuationByteInTheStyleItArrivedIn) {
  // After a space, a continuation byte begins a word, with no character before
  // it to continue. It is in the style it arrived in, 0, and not in the style
  // of the word before, in which everything is 15 wider. So the hyphen shown
  // after it is 10 wide, and the line of 85 holds two letters and a space of 25
  // each, and the hyphen.
  TestMeasure measure = Tens();
  measure.widerByStyle = 5;
  const Runs runs = {{.text = "ab ", .style = 3}, {.text = "\xA9" + std::string(kSoftHyphen) + "yy", .style = 0}};
  const Set set = SetRuns(runs, measure, {.width = 85});

  EXPECT_EQ(set.shown, (Shown{"ab \xA9-", "yy"}));
  ASSERT_EQ(set.lines.size(), 2U);
  EXPECT_EQ(set.lines[0].width, 85U);
}

TEST(ParagraphSetter, CutsAWordInTooManyStylesOnlyWhereACharacterBegins) {
  // Seven styles of "ab", and then a soft hyphen whose first byte comes in an
  // eighth style and whose second byte comes in a ninth, which is more styles
  // than a word can hold. The whole soft hyphen is in the eighth style, and the
  // setter cuts the word after it, where the next "ab" brings the ninth. The
  // setter does not cut the soft hyphen in two, which would have a part of it
  // measured as a character.
  TestMeasure measure = Tens();
  measure.widerByStyle = 1;
  Runs runs;
  for (std::uint16_t style = 0; style < 7; ++style) {
    runs.push_back({.text = "ab", .style = style});
  }
  runs.push_back({.text = "\xC2", .style = 7});
  runs.push_back({.text = "\xAD", .style = 8});
  runs.push_back({.text = "ab", .style = 9});
  const Set set = SetRuns(runs, measure, {.width = 400});

  EXPECT_EQ(set.shown, (Shown{"abababababababab"}));
  ASSERT_EQ(set.lines.size(), 1U);
  // Two characters in each of styles 0 to 6, and two in style 9.
  EXPECT_EQ(set.lines[0].width, 182U + 38U);
  EXPECT_FALSE(measure.cutInsideACharacter);
  EXPECT_FALSE(measure.measuredAMark);
  EXPECT_FALSE(measure.badPieces);
}

TEST(ParagraphSetter, KeepsABytesStyleAcrossACutOfARunTooLongForAWord) {
  // 252 letters, and then four continuation bytes that begin no character,
  // given in style 1. The fourth is past what a word holds, and begins the next
  // part of the run. It is still in the letters' style, as the three before it
  // are, and so is the hyphen shown after it at the soft hyphen: 10 wide and
  // not 15, which the line has just enough room for.
  TestMeasure measure = Tens();
  measure.widerByStyle = 5;
  const Runs runs = {{.text = std::string(ParagraphSetter::kMaxWordBytes, 'x'), .style = 0},
                     {.text = "\x80\x80\x80\x80" + std::string(kSoftHyphen) + "yy", .style = 1}};
  const Set set = SetRuns(runs, measure, {.width = 2530});

  ASSERT_EQ(set.lines.size(), 2U);
  EXPECT_TRUE(set.lines[0].hyphen);
  EXPECT_EQ(set.lines[0].width, 2530U);
  EXPECT_EQ(set.lines[0].end, ParagraphSetter::kMaxWordBytes + 4);
  EXPECT_EQ(set.lines[1].width, 30U);
}

TEST(ParagraphSetter, EndsALineWithoutAHyphenWhereThereIsNoRoomForOne) {
  // "aaa-" is wider than the line, and "aaa" is not. Rather than make the line
  // too wide, the setter breaks the word there and shows no hyphen.
  TestMeasure measure = Tens();
  BetweenAAndB language;
  const Set set = SetText("aaabbb", measure, {.width = 30, .hyphenator = language.Get()});

  EXPECT_EQ(set.shown, (Shown{"aaa", "bbb"}));
  ASSERT_EQ(set.lines.size(), 2U);
  EXPECT_FALSE(set.lines[0].hyphen);
  EXPECT_FALSE(set.lines[0].overfull);
  EXPECT_EQ(set.lastResortCuts, 1U);
}

// ---- Stretches too wide for a line ----

TEST(ParagraphSetter, CutsAWordThatIsWiderThanALine) {
  TestMeasure measure = Tens();
  const Set set = SetText("aaaaaaaaaaaa", measure, {.width = 50});

  EXPECT_EQ(set.shown, (Shown{"aaaaa", "aaaaa", "aa"}));
  // A line could have ended between any two of its letters.
  EXPECT_EQ(set.lastResortCuts, 11U);
  for (const TextLine& line : set.lines) {
    EXPECT_FALSE(line.overfull);
    EXPECT_FALSE(line.hyphen);
  }
}

TEST(ParagraphSetter, FillsTheLineBeforeAWordThatHasToBeCut) {
  // The setter does not move the word to a line of its own: it begins where
  // there is room for some of it.
  TestMeasure measure = Tens();
  const Set set = SetText("xx aaaaaaaaaaaa", measure, {.width = 50});

  EXPECT_EQ(set.shown, (Shown{"xx aa", "aaaaa", "aaaaa"}));
}

TEST(ParagraphSetter, CutsNoWordThatALineCanHold) {
  // The only possible cut is a last resort, and the setter does not make it.
  TestMeasure measure = Tens();
  const Set set = SetText("xx aaaaa", measure, {.width = 50});

  EXPECT_EQ(set.shown, (Shown{"xx", "aaaaa"}));
  EXPECT_EQ(set.lastResortCuts, 0U);
}

TEST(ParagraphSetter, CutsAStretchByTheNarrowestOfTheLines) {
  TestMeasure measure = Tens();
  const Set set = SetText("aaaaaaaa", measure, {.width = 60, .first = {30}});

  for (const TextLine& line : set.lines) {
    EXPECT_FALSE(line.overfull);
  }
  ASSERT_FALSE(set.shown.empty());
  EXPECT_EQ(set.shown[0], "aaa");
}

TEST(ParagraphSetter, CutsWhereAWordOfTwoStylesIsTooWideTogether) {
  // Each half fits on a line and the two together do not, and only the change
  // of style separates them.
  TestMeasure measure = Tens();
  const Set set = SetRuns({{.text = "aaaa", .style = 0}, {.text = "bbbb", .style = 1}}, measure, {.width = 60});

  EXPECT_EQ(set.shown, (Shown{"aaaa", "bbbb"}));
  EXPECT_EQ(set.lastResortCuts, 1U);
}

TEST(ParagraphSetter, LetsALineBeTooWideOnlyForACharacterWiderThanTheLine) {
  TestMeasure measure = Tens();
  const Set set = SetText("ab c", measure, {.width = 5});

  EXPECT_EQ(set.shown, (Shown{"a", "b", "c"}));
  for (const TextLine& line : set.lines) {
    EXPECT_TRUE(line.overfull);
    EXPECT_EQ(line.width, 10U);
  }
}

TEST(ParagraphSetter, DoesNotSeparateACombiningMarkFromItsLetter) {
  // Each e is followed by a combining acute accent, a character of its own.
  TestMeasure measure = Tens();
  const Set set = SetText(
      "e\xCC\x81"
      "e\xCC\x81"
      "e\xCC\x81",
      measure, {.width = 20});

  EXPECT_EQ(set.shown, (Shown{"e\xCC\x81"
                              "e\xCC\x81",
                              "e\xCC\x81"}));
  EXPECT_FALSE(measure.cutInsideACharacter);
}

TEST(ParagraphSetter, CutsARunOfBytesTooLongToAcceptAsOneWord) {
  TestMeasure measure = Tens();
  const std::string word(600, 'a');
  const Set set = SetText("xx " + word + " yy", measure, {.width = 100});

  ASSERT_EQ(set.shown.size(), 61U);
  EXPECT_EQ(set.shown.front(), "xx aaaaaaa");
  for (std::size_t i = 1; i + 1 < set.shown.size(); ++i) {
    EXPECT_EQ(set.shown[i], std::string(10, 'a')) << i;
  }
  EXPECT_EQ(set.shown.back(), "aaa yy");
  EXPECT_FALSE(set.tooManyCalls);
}

TEST(ParagraphSetter, CutsALongRunOfBytesBetweenCharacters) {
  // Each character is two bytes, and the setter cuts the run at 252 bytes or
  // just after, never inside a character.
  TestMeasure measure = Tens();
  std::string word;
  for (int i = 0; i < 400; ++i) {
    word += "\xC3\xA9";
  }
  const Set set = SetText("a" + word, measure, {.width = 1000});

  EXPECT_FALSE(measure.cutInsideACharacter);
  EXPECT_FALSE(measure.badPieces);
  std::size_t characters = 0;
  for (const TextLine& line : set.lines) {
    EXPECT_FALSE(line.overfull);
    characters += line.width / 10;
  }
  EXPECT_EQ(characters, 401U);
}

TEST(ParagraphSetter, DoesNotQueryTheHyphenatorAboutARunTooLongToBeAWord) {
  TestMeasure measure = Tens();
  BetweenAAndB language;
  std::string word;
  for (int i = 0; i < 200; ++i) {
    word += "ab";
  }
  const Set set = SetText(word, measure, {.width = 1000, .hyphenator = language.Get()});

  EXPECT_EQ(set.wordsAsked, 0U);
  for (const TextLine& line : set.lines) {
    EXPECT_FALSE(line.hyphen);
  }
}

// ---- However the text comes ----

TEST(ParagraphSetter, SetsAParagraphTheSameHoweverItsTextIsSplitAcrossCalls) {
  BetweenAAndB language;
  const std::string text =
      "  The aaabbb of well-known ab\xC2\xAD"
      "ab thi\xE2\x80\x8Bngs, 10-12 of\nthem  aabbaabbaabbaabbaabb "
      "and caf\xC3\xA9s\xE2\x80\x94"
      "all of it, at (www.ab.org/abab/ab-ab).  ";
  TestMeasure whole;
  const Set expected = SetText(text, whole, {.width = 400, .penalty = 500, .hyphenator = language.Get()});
  ASSERT_GT(expected.lines.size(), 3U);

  for (const std::size_t atATime : {1U, 2U, 3U, 5U, 13U, 64U}) {
    TestMeasure measure;
    const Set set =
        SetText(text, measure, {.width = 400, .penalty = 500, .atATime = atATime, .hyphenator = language.Get()});
    EXPECT_EQ(set.shown, expected.shown) << atATime << " bytes at a time";
    EXPECT_FALSE(measure.badPieces);
    EXPECT_FALSE(measure.cutInsideACharacter);
  }
}

// ---- Memory ----

TEST(ParagraphSetter, EmitsLinesEarlyWhenItsRecordsRunOut) {
  TestMeasure measure = Tens();
  std::string text;
  for (int i = 0; i < 400; ++i) {
    text += "aaa bb ";
  }
  const Set all = SetText(text, measure, {.width = 200, .nodes = 4096, .records = 16384});
  const Set few = SetText(text, measure, {.width = 200, .nodes = 4096, .records = ParagraphSetter::kMinRecords});

  EXPECT_EQ(all.settledEarly, 0U);
  EXPECT_GT(few.settledEarly, 0U);
  EXPECT_EQ(few.linesCutShort, 0U);
  // The same words, in the same order, on lines no wider.
  std::string words;
  for (const std::string& line : few.shown) {
    words += line + " ";
  }
  EXPECT_EQ(words, text);
  for (const TextLine& line : few.lines) {
    EXPECT_LE(line.width, 200U);
  }
}

TEST(ParagraphSetter, EndsALineAtTheCurrentPointWhenOneLineHasMoreItemsThanThereAreRecords) {
  // Nothing has any width, so that a line is never full.
  TestMeasure measure;
  measure.nothingHasWidth = true;
  std::string text;
  for (int i = 0; i < 300; ++i) {
    text += "a b ";
  }
  const Set set = SetText(text, measure, {.width = 100, .records = ParagraphSetter::kMinRecords});

  EXPECT_GT(set.linesCutShort, 0U);
  EXPECT_FALSE(set.tooManyCalls);
  std::string words;
  for (const std::string& line : set.shown) {
    words += line + " ";
  }
  EXPECT_EQ(words, text);
}

TEST(ParagraphSetter, RejectsTooLittleMemoryAndWidthsTheBreakerRejects) {
  TestMeasure measure = Tens();

  EXPECT_EQ(SetText("aaa", measure, {.records = ParagraphSetter::kMinRecords - 1}).begun, ParagraphStatus::kNoMemory);
  EXPECT_EQ(SetText("aaa", measure, {.nodes = LineBreaker::kMinNodes - 1}).begun, ParagraphStatus::kNoMemory);
  EXPECT_EQ(SetText("aaa", measure, {.width = 0}).begun, ParagraphStatus::kBadWidths);
  EXPECT_EQ(SetText("aaa", measure, {.records = ParagraphSetter::kMinRecords}).begun, ParagraphStatus::kOk);
}

TEST(ParagraphSetter, DoesNothingWithTextBeforeBegin) {
  TestMeasure measure = Tens();
  std::vector<LineBreaker::Node> nodes(LineBreaker::kUsualNodes);
  std::vector<ParagraphSetter::Record> records(ParagraphSetter::kUsualRecords);
  ParagraphSetter setter(nodes, records);

  EXPECT_EQ(setter.Status(), ParagraphStatus::kNotStarted);
  EXPECT_EQ(setter.AddText("aaa bbb", 0), 7U);
  EXPECT_TRUE(setter.EndLine());
  EXPECT_TRUE(setter.Finish());
  EXPECT_EQ(setter.Text(), 0U);
  EXPECT_EQ(measure.calls, 0U);
}

TEST(ParagraphSetter, SetsOneParagraphAfterAnother) {
  TestMeasure measure = Tens();
  std::vector<LineBreaker::Node> nodes(LineBreaker::kUsualNodes);
  std::vector<ParagraphSetter::Record> records(ParagraphSetter::kUsualRecords);
  ParagraphSetter setter(nodes, records);
  Kept kept;

  for (int paragraph = 0; paragraph < 3; ++paragraph) {
    kept.lines.clear();
    ASSERT_EQ(setter.Begin({.widths = {.first = {}, .rest = 70}, .hyphenPenalty = 0, .hyphenCosts = {}}, measure, kept),
              ParagraphStatus::kOk);
    std::string_view text = "aaa bbb ccc ddd";
    for (int calls = 0; !text.empty() && calls < 100; ++calls) {
      text.remove_prefix(setter.AddText(text, 0));
    }
    for (int calls = 0; !setter.Finish() && calls < 100; ++calls) {
    }
    EXPECT_EQ(setter.Status(), ParagraphStatus::kNotStarted);
    ASSERT_EQ(kept.lines.size(), 2U);
    EXPECT_EQ(kept.lines[1].begin, 8U);
    EXPECT_EQ(kept.lines[1].number, 1U);
  }
}

TEST(ParagraphSetter, NamesEveryStatus) {
  EXPECT_STREQ(ParagraphStatusName(ParagraphStatus::kOk), "ok");
  EXPECT_STREQ(ParagraphStatusName(ParagraphStatus::kNotStarted), "not started");
  EXPECT_STREQ(ParagraphStatusName(ParagraphStatus::kNoMemory), "no memory");
  EXPECT_STREQ(ParagraphStatusName(ParagraphStatus::kBadWidths), "bad widths");
}

// ---- Paragraphs made up at random ----

// One of `choices`, drawn by `upTo`.
template <typename UpTo>
const std::string& OneOf(const std::vector<std::string>& choices, UpTo& upTo) {
  return choices[upTo(static_cast<std::uint32_t>(choices.size() - 1))];
}

// A web or e-mail address that `upTo` makes up, with the punctuation that a
// sentence may put around it, or a word that is nearly an address.
template <typename UpTo>
std::string MadeUpAddress(UpTo& upTo) {
  const std::vector<std::string> openings = {"", "", "", "(", "\xE2\x80\x9C", "<", "'"};
  const std::vector<std::string> closings = {
      "",   "",  "",  ".",  ").",       ",",  "\xE2\x80\x9D", "/",
      "'s", ":", "?", "/)", "/.",       "./", ".'",           "/\xE2\x80\x99",
      "/;", "=", "&", "-",  "\xC2\xBB", "?)",
  };
  const std::vector<std::string> schemes = {"",    "",    "http://", "HTTPS://", "ftp://",
                                            "x:/", "://", "http:",   "mailto:",  "file:///"};
  const std::vector<std::string> hosts = {"", "", "www.", "WWW.", "Www.", "ww.", "www"};
  const std::vector<std::string> labels = {"ab", "a", "abc-d", "ABc", "a1", "www", "", "d\xC3\xA9", "bcdi"};
  const std::vector<std::string> lasts = {"org", "com", "ab", "ORG", "Org", "abcdefg", "c", "b1", "abcdef"};
  const std::vector<std::string> paths = {
      "/ab", "/",          "/a-b", "/~ab",  "/_a",  "/a.b", "/%a", "/#a",  "/1",   "//a",
      "/@a", "/a?b=c&d=e", "/a=b", ":80/a", "/a,b", "&",    "=",   "/a:b", "///a", "/-",
  };

  std::string address = OneOf(openings, upTo);
  if (upTo(3) == 0) {
    // For e-mail.
    address += OneOf(labels, upTo);
    address += upTo(3) == 0 ? "" : "@";
    address += OneOf(labels, upTo);
    address += upTo(3) == 0 ? "" : ".";
    address += OneOf(lasts, upTo);
  } else {
    address += OneOf(schemes, upTo);
    address += OneOf(hosts, upTo);
    const std::uint32_t more = upTo(2);
    for (std::uint32_t label = 0; label < more; ++label) {
      address += OneOf(labels, upTo);
      address += '.';
    }
    address += OneOf(lasts, upTo);
    const std::uint32_t steps = upTo(3);
    for (std::uint32_t step = 0; step < steps; ++step) {
      address += OneOf(paths, upTo);
    }
  }
  address += OneOf(closings, upTo);
  return address;
}

// Text of the kinds that a paragraph can hold, generated from `seed`. With
// `addresses`, about one word in eight is an address or something like one.
std::string MadeUpText(std::uint32_t seed, std::size_t words, bool longWords, bool addresses = false) {
  std::mt19937 random(seed);
  const auto upTo = [&random](std::uint32_t most) { return static_cast<std::uint32_t>(random() % (most + 1)); };
  const std::vector<std::string> between = {" ", " ", " ", " ", "  ", "\t", "\n", " \n ", "\r\n"};
  const std::vector<std::string> inside = {"-",
                                           "-",
                                           "\xC2\xAD",
                                           "\xE2\x80\x8B",
                                           "\xE2\x80\x94",
                                           "--",
                                           "\xC2\xA0",
                                           "'",
                                           "\xE2\x81\xA0",
                                           "\xE2\x80\x94\xE2\x81\xA0",
                                           "-\xEF\xBB\xBF",
                                           "\xE2\x80\x93\xE2\x81\xA0",
                                           "\xE2\x80\x94?",
                                           "\xE2\x80\x94\xE2\x80\x9D",
                                           "-)"};
  const std::vector<std::string> letters = {"a", "b", "a", "b", "c", "d", "\xC3\xA9", "1", "M", "i"};
  std::string text;
  for (std::size_t word = 0; word < words; ++word) {
    if (addresses && upTo(7) == 0) {
      text += MadeUpAddress(upTo);
      text += between[upTo(static_cast<std::uint32_t>(between.size() - 1))];
      continue;
    }
    const std::uint32_t length = longWords && upTo(9) == 0 ? 20 + upTo(60) : 1 + upTo(9);
    for (std::uint32_t i = 0; i < length; ++i) {
      text += upTo(11) == 0 ? inside[upTo(static_cast<std::uint32_t>(inside.size() - 1))]
                            : letters[upTo(static_cast<std::uint32_t>(letters.size() - 1))];
    }
    text += between[upTo(static_cast<std::uint32_t>(between.size() - 1))];
  }
  return text;
}

bool IsBetweenWords(char ch) { return ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n'; }

std::uint32_t NarrowestOf(const Setting& setup) {
  std::uint32_t narrowest = setup.width;
  for (const std::uint16_t width : setup.first) {
    narrowest = std::min<std::uint32_t>(narrowest, width);
  }
  return narrowest;
}

// How wide the spaces between a line end, or the start of the text, and the
// character at `at` are, with a tab stop every eight spaces. 0 where something
// other than spaces, and marks that no line shows, comes between.
std::uint32_t WrittenIndentAt(const std::string& text, std::size_t at, TestMeasure& measure) {
  const std::string before = text.substr(0, at);
  const std::string spaces = WithoutMarks(before.substr(before.rfind('\n') + 1));  // 0 after no line end.
  std::uint32_t columns = 0;
  for (const char ch : spaces) {
    if (!IsBetweenWords(ch)) {
      return 0;
    }
    columns = ch == '\t' ? columns + 8 - (columns % 8) : columns + 1;
  }
  return columns * measure.SpaceWidth(0);
}

// Checks what is true of the lines of any paragraph, whatever its text. Reports
// each failure, and returns how many there were.
int CheckLines(const Set& set, TestMeasure& measure, const Setting& setup, const std::string& what) {
  int failures = 0;
  const auto fail = [&](const std::string& why, std::size_t line) {
    ++failures;
    ADD_FAILURE() << what << ": line " << line << " " << why;
  };
  const std::string& text = set.text;
  // What is on no line: spaces and line ends between words, and marks.
  const auto onNoLine = [&](std::size_t from, std::size_t end) {
    std::string left = WithoutMarks(text.substr(from, end - from));
    return std::ranges::all_of(left, IsBetweenWords);
  };
  std::size_t before = 0;
  for (std::size_t i = 0; i < set.lines.size(); ++i) {
    const TextLine& line = set.lines[i];
    if (line.number != i) {
      fail("has the wrong line number", i);
    }
    if (line.begin > line.end || line.end > text.size() || line.begin < before) {
      fail("is not a range of the text after the previous line", i);
      return failures;
    }
    if (!onNoLine(before, line.begin)) {
      fail("skips text before it that is on no line", i);
    }
    before = line.end;
    const std::string_view on(text.data() + line.begin, line.end - line.begin);
    if (!on.empty() && (IsBetweenWords(on.front()) || IsBetweenWords(on.back()))) {
      fail("begins or ends with a space", i);
    }
    if (on.find('\n') != std::string_view::npos) {
      fail("contains a line feed", i);
    }
    // Its width, added up from its text: each space in a run of spaces is one
    // space wide, and the marks have no width.
    const std::string shown = WithoutMarks(std::string(on));
    std::uint32_t width = 0;
    std::uint32_t spaces = 0;
    std::uint32_t characters = 0;
    for (std::size_t at = 0; at < shown.size(); ++at) {
      if (IsBetweenWords(shown[at])) {
        width += measure.SpaceWidth(0);
        spaces += at == 0 || !IsBetweenWords(shown[at - 1]) ? 1U : 0U;
      } else {
        const std::uint16_t character = measure.CharacterWidth(shown[at], 0);
        width += character;
        characters += character != 0 ? 1U : 0U;
      }
    }
    width += line.hyphen ? measure.HyphenWidth(0) : 0U;
    if (line.width != width) {
      fail("has width " + std::to_string(line.width) + ", but its contents add up to " + std::to_string(width), i);
    }
    if (line.spaces != spaces) {
      fail("has a space count of " + std::to_string(line.spaces) + ", but its text has " + std::to_string(spaces) +
               " places between words",
           i);
    }
    const std::uint32_t allowed = i < setup.first.size() ? setup.first[i] : setup.width;
    if (line.overfull != (line.width + line.indent > allowed)) {
      fail("has an overfull flag that disagrees with its allowed width", i);
    }
    // Its indentation: all of the spaces written before it, where they take no
    // more than half the narrowest line and leave room for the first word.
    const std::uint32_t written =
        setup.keepsIndent && !on.empty() ? WrittenIndentAt(text, line.begin, measure) : std::uint32_t{0};
    const std::uint32_t narrowest = NarrowestOf(setup);
    const std::uint32_t most = std::min(written, narrowest / 2);
    const auto wordEnd = std::ranges::find_if(text.begin() + line.begin, text.end(), IsBetweenWords);
    const std::uint32_t word = measure.WidthOf(WithoutMarks(std::string(text.begin() + line.begin, wordEnd)), 0);
    if (line.indent > most) {
      fail("has an indentation of " + std::to_string(line.indent) + ", more than " + std::to_string(most), i);
    }
    if (most + word <= narrowest && line.indent != most) {
      fail("has an indentation of " + std::to_string(line.indent) + ", not " + std::to_string(most), i);
    }
    // One character can be wider than a line, and then nothing else that has
    // any width is on the line with it.
    if (line.overfull && (characters != 1 || spaces != 0)) {
      fail("is too wide and contains more than one character", i);
    }
  }
  if (!onNoLine(before, text.size())) {
    ++failures;
    ADD_FAILURE() << what << ": text after the last line is on no line";
  }
  if (set.tooManyCalls) {
    ++failures;
    ADD_FAILURE() << what << ": needed more calls than the length of the text allows";
  }
  return failures;
}

TEST(ParagraphSetter, PlacesAllOfAnyTextOnLinesWhoseWidthsAddUp) {
  BetweenAAndB language;
  int failures = 0;
  for (std::uint32_t seed = 1; seed <= 400 && failures == 0; ++seed) {
    std::mt19937 random(std::mt19937::result_type{seed} * 7919U);
    const std::string text = MadeUpText(seed, 5 + (random() % 60), seed % 3 == 0, seed % 4 == 1);
    Setting setup;
    setup.width = static_cast<std::uint16_t>(seed % 5 == 0 ? 30 + (random() % 60) : 150 + (random() % 900));
    if (seed % 4 == 0) {
      setup.first = {static_cast<std::uint16_t>(100 + (random() % 300)),
                     static_cast<std::uint16_t>(200 + (random() % 300))};
    }
    setup.penalty = seed % 2 == 0 ? 0 : 5000;
    setup.atATime = seed % 6 == 0 ? 0 : 1 + (random() % 40);
    setup.records = seed % 7 == 0 ? ParagraphSetter::kMinRecords : ParagraphSetter::kUsualRecords;
    setup.nodes = seed % 9 == 0 ? LineBreaker::kMinNodes : LineBreaker::kUsualNodes;
    setup.hyphenator = seed % 3 == 1 ? nullptr : language.Get();
    // The same text with its indentation kept, and without.
    for (const bool keeps : {false, true}) {
      setup.keepsIndent = keeps;
      TestMeasure measure;
      const Set set = SetText(text, measure, setup);

      const std::string what = "seed " + std::to_string(seed) + (keeps ? ", indented" : "");
      ASSERT_EQ(set.begun, ParagraphStatus::kOk) << what;
      failures += CheckLines(set, measure, setup, what);
      EXPECT_FALSE(measure.measuredAMark) << what;
      EXPECT_FALSE(measure.cutInsideACharacter) << what;
      EXPECT_FALSE(measure.badPieces) << what;
    }
  }
}

// ---- A second way of making a paragraph's items ----
//
// The whole paragraph at once, with all the memory it needs: the test finds,
// cuts and measures every word before it passes the breaker anything, and the
// breaker has enough nodes to hold the whole paragraph.

struct PlainItem {
  enum class Kind : std::uint8_t { kBox, kSpace, kHyphen, kFree, kAddress, kLineEnd, kIndent };
  Kind kind = Kind::kBox;
  std::uint16_t width = 0;
  std::uint32_t at = 0;   // Where in the text it begins,
  std::uint32_t end = 0;  // and, of a box, where it ends.
};

// How much of a line the word whose items begin at `first` needs after an
// indentation: all of it up to a place where a line may end freely, if that
// fits on a line `narrowest` wide; or else what comes before its first place
// to end a line; or else its first box.
std::uint32_t NeededBy(const std::vector<PlainItem>& items, std::size_t first, std::uint32_t narrowest,
                       std::uint16_t hyphen) {
  using Kind = PlainItem::Kind;
  std::uint32_t whole = 0;
  std::optional<std::uint32_t> toFirst;
  for (std::size_t i = first; i < items.size() && items[i].kind != Kind::kFree; ++i) {
    if (items[i].kind == Kind::kBox) {
      whole += items[i].width;
    } else if (!toFirst) {
      toFirst = whole + (items[i].kind == Kind::kHyphen ? hyphen : 0U);
    }
  }
  if (whole <= narrowest) {
    return whole;
  }
  return toFirst && *toFirst <= narrowest ? *toFirst : items[first].width;
}

std::vector<PlainItem> PlainItemsOf(const std::string& text, TestMeasure& measure, const Setting& setup) {
  Hyphenator* const hyphenator = setup.hyphenator;
  const std::uint32_t narrowest = NarrowestOf(setup);
  std::vector<PlainItem> items;
  std::size_t at = 0;
  bool lineStart = true;
  const auto dashAt = [&text](std::size_t i) -> std::size_t {
    if (i < text.size() && text[i] == '-') {
      return 1;
    }
    for (const std::string_view dash : {"\xE2\x80\x90", "\xE2\x80\x92", "\xE2\x80\x93", "\xE2\x80\x94"}) {
      if (text.compare(i, dash.size(), dash) == 0) {
        return dash.size();
      }
    }
    return 0;
  };
  while (at < text.size()) {
    if (text[at] == '\n') {
      items.push_back({.kind = PlainItem::Kind::kLineEnd, .width = 0, .at = static_cast<std::uint32_t>(at), .end = 0});
      lineStart = true;
      ++at;
      continue;
    }
    if (IsBetweenWords(text[at])) {
      std::size_t end = at;
      while (end < text.size() && IsBetweenWords(text[end]) && text[end] != '\n') {
        ++end;
      }
      if (!lineStart) {
        items.push_back({.kind = PlainItem::Kind::kSpace,
                         .width = static_cast<std::uint16_t>(measure.SpaceWidth(0) * (end - at)),
                         .at = static_cast<std::uint32_t>(at),
                         .end = 0});
      }
      at = end;
      continue;
    }
    std::size_t end = at;
    while (end < text.size() && !IsBetweenWords(text[end])) {
      ++end;
    }
    const std::string word = text.substr(at, end - at);
    const bool address = bn::test::IsAddress(word);
    // Where it may be broken with a hyphen shown: at its soft hyphens if it has
    // any, or else where the hyphenator finds places, if it is not an address.
    std::vector<std::size_t> hyphens;
    if (word.find(kSoftHyphen) == std::string::npos && hyphenator != nullptr && !address) {
      std::vector<std::uint8_t> places(Hyphenator::kMaxLetters);
      places.resize(hyphenator->Find(word, places));
      hyphens.assign(places.begin(), places.end());
    }
    std::size_t from = 0;
    bool letterSeen = false;
    const std::size_t wordItems = items.size();
    const auto box = [&](std::size_t to, PlainItem::Kind then) {
      if (to > from) {
        items.push_back({.kind = PlainItem::Kind::kBox,
                         .width = static_cast<std::uint16_t>(measure.WidthOf(word.substr(from, to - from), 0)),
                         .at = static_cast<std::uint32_t>(at + from),
                         .end = static_cast<std::uint32_t>(at + to)});
        if (then != PlainItem::Kind::kBox) {
          items.push_back({.kind = then, .width = 0, .at = static_cast<std::uint32_t>(at + to), .end = 0});
        }
      }
    };
    // Where an address may be broken, with nothing shown.
    const std::vector<std::size_t> addressBreaks = address ? bn::test::AddressBreaks(word) : std::vector<std::size_t>();
    for (std::size_t i = 0; i < word.size();) {
      if (std::ranges::find(hyphens, i) != hyphens.end()) {
        box(i, PlainItem::Kind::kHyphen);
        from = i;
      }
      if (std::ranges::find(addressBreaks, i) != addressBreaks.end()) {
        box(i, PlainItem::Kind::kAddress);
        from = i;
      }
      if (word.compare(i, kSoftHyphen.size(), kSoftHyphen) == 0) {
        box(i, PlainItem::Kind::kHyphen);
        i += kSoftHyphen.size();
        from = i;
      } else if (word.compare(i, kZeroWidthSpace.size(), kZeroWidthSpace) == 0) {
        box(i, PlainItem::Kind::kFree);
        i += kZeroWidthSpace.size();
        from = i;
      } else if (const std::size_t dash = dashAt(at + i); dash != 0) {
        i += dash;
        const bool another = i < word.size() && dashAt(at + i) != 0;
        const bool figure = dash == 1 && i < word.size() && word[i] >= '0' && word[i] <= '9';
        const bool joined = word.compare(i, kWordJoiner.size(), kWordJoiner) == 0 ||
                            word.compare(i, kNoBreakNothing.size(), kNoBreakNothing) == 0;
        // Punctuation that no line may begin with.
        bool closing = false;
        for (const std::string_view mark : {".", ",", ";", ":", "!", "?", ")", "]", "}", ">", "\"", "'", "\xE2\x80\x99",
                                            "\xE2\x80\x9D", "\xC2\xBB"}) {
          closing = closing || word.compare(i, mark.size(), mark) == 0;
        }
        const bool inAddress = address && dash == 1;
        if (letterSeen && i < word.size() && !another && !figure && !joined && !closing && !inAddress) {
          box(i, PlainItem::Kind::kFree);
          from = i;
        }
      } else {
        letterSeen = true;
        ++i;
      }
    }
    box(word.size(), PlainItem::Kind::kBox);
    const std::uint32_t written = setup.keepsIndent && lineStart ? WrittenIndentAt(text, at, measure) : 0U;
    if (items.size() > wordItems && written != 0) {
      const std::uint32_t needs = NeededBy(items, wordItems, narrowest, measure.HyphenWidth(0));
      const std::uint32_t indent = std::min({written, narrowest / 2, narrowest - std::min(needs, narrowest)});
      if (indent != 0) {
        items.insert(items.begin() + static_cast<std::ptrdiff_t>(wordItems),
                     {.kind = PlainItem::Kind::kIndent,
                      .width = static_cast<std::uint16_t>(indent),
                      .at = static_cast<std::uint32_t>(at),
                      .end = 0});
      }
    }
    lineStart = lineStart && items.size() == wordItems;  // A word of marks alone puts nothing on the line.
    at = end;
  }
  return items;
}

class KeptItems final : public LineSink {
 public:
  void OnLine(const Line& line) noexcept override { lines.push_back(line); }

  std::vector<Line> lines;
};

// The lines of a paragraph's text, laid out the second way.
std::vector<TextLine> PlainLinesOf(const std::string& text, TestMeasure& measure, const Setting& setup) {
  const std::vector<PlainItem> items = PlainItemsOf(text, measure, setup);
  std::vector<LineBreaker::Node> nodes(16384);
  LineBreaker breaker(nodes);
  KeptItems kept;
  EXPECT_EQ(breaker.Begin({.first = setup.first, .rest = setup.width}, kept), bn::layout::BreakStatus::kOk);
  for (const PlainItem& item : items) {
    switch (item.kind) {
      case PlainItem::Kind::kBox:
      case PlainItem::Kind::kIndent:
        breaker.AddBox(item.width);
        break;
      case PlainItem::Kind::kSpace:
        breaker.AddSpace(item.width);
        break;
      case PlainItem::Kind::kHyphen:
        breaker.AddBreak(measure.HyphenWidth(0), setup.penalty);
        break;
      case PlainItem::Kind::kFree:
        breaker.AddBreak(0, 0);
        break;
      case PlainItem::Kind::kAddress:
        breaker.AddBreak(0, setup.penalty);
        break;
      case PlainItem::Kind::kLineEnd:
        breaker.AddForcedBreak();
        break;
    }
  }
  EXPECT_EQ(breaker.Finish(), bn::layout::BreakStatus::kOk);
  EXPECT_EQ(breaker.SettledEarly(), 0U);

  std::vector<TextLine> lines;
  for (const Line& line : kept.lines) {
    TextLine out;
    // A line begins with its first box, and ends where its last box does.
    std::uint32_t lastBox = line.firstItem;
    bool any = false;
    for (std::uint32_t i = line.firstItem; i < line.endItem && i < items.size(); ++i) {
      if (items[i].kind == PlainItem::Kind::kBox) {
        lastBox = i;
        any = true;
      }
    }
    if (any) {
      out.begin = items[line.firstItem].at;
      out.end = items[lastBox].end;
    } else {
      out.begin = line.endItem < items.size() ? items[line.endItem].at : static_cast<std::uint32_t>(text.size());
      out.end = out.begin;
    }
    if (any && items[line.firstItem].kind == PlainItem::Kind::kIndent) {
      out.indent = items[line.firstItem].width;
      out.begin = items[line.firstItem + 1].at;
    }
    out.width = line.width - out.indent;
    out.number = line.number;
    out.hyphen = line.endItem < items.size() && items[line.endItem].kind == PlainItem::Kind::kHyphen;
    out.last = line.last;
    out.overfull = line.overfull;
    lines.push_back(out);
  }
  return lines;
}

// Checks the lines that the setter delivered for `text` against the lines of
// the second way.
void ExpectTheSecondWaysLines(const Set& set, const std::string& text, const Setting& setup, const std::string& what) {
  TestMeasure plain;
  const std::vector<TextLine> expected = PlainLinesOf(text, plain, setup);
  ASSERT_EQ(set.lines.size(), expected.size()) << what;
  for (std::size_t i = 0; i < expected.size(); ++i) {
    EXPECT_EQ(set.lines[i].begin, expected[i].begin) << what << ", line " << i;
    EXPECT_EQ(set.lines[i].end, expected[i].end) << what << ", line " << i;
    EXPECT_EQ(set.lines[i].width, expected[i].width) << what << ", line " << i;
    EXPECT_EQ(set.lines[i].indent, expected[i].indent) << what << ", line " << i;
    EXPECT_EQ(set.lines[i].hyphen, expected[i].hyphen) << what << ", line " << i;
    EXPECT_EQ(set.lines[i].last, expected[i].last) << what << ", line " << i;
  }
}

TEST(ParagraphSetter, SetsTheSameLinesAsASecondWayOfMakingTheItems) {
  BetweenAAndB language;
  int compared = 0;
  std::ptrdiff_t indented = 0;  // Lines that begin with an indentation.
  for (std::uint32_t seed = 1; seed <= 600; ++seed) {
    std::mt19937 random(std::mt19937::result_type{seed} * 104729U);
    const std::string text = MadeUpText(seed + 5000, 5 + (random() % 50), false, seed % 2 == 0);
    Setting setup;
    setup.width = static_cast<std::uint16_t>(500 + (random() % 900));
    if (seed % 4 == 0) {
      setup.first = {static_cast<std::uint16_t>(450 + (random() % 300))};
    }
    setup.penalty = seed % 2 == 0 ? 0 : 3000;
    setup.atATime = seed % 5 == 0 ? 0 : 1 + (random() % 30);
    setup.nodes = 4096;
    setup.records = 8192;
    setup.hyphenator = seed % 3 == 1 ? nullptr : language.Get();
    for (const bool keeps : {false, true}) {
      setup.keepsIndent = keeps;
      TestMeasure measure;
      const Set set = SetText(text, measure, setup);
      const std::string what = "seed " + std::to_string(seed) + (keeps ? ", indented" : "");
      ASSERT_EQ(set.begun, ParagraphStatus::kOk) << what;
      if (set.lastResortCuts != 0 || set.settledEarly != 0) {
        continue;  // Not what the second way does.
      }
      ++compared;
      indented += std::ranges::count_if(set.lines, [](const TextLine& line) { return line.indent != 0; });
      ExpectTheSecondWaysLines(set, text, setup, what);
    }
    if (::testing::Test::HasFailure()) {
      break;
    }
  }
  EXPECT_GT(compared, 1000);
  EXPECT_GT(indented, 500);
}

TEST(ParagraphSetter, SetsAddressesInTheSameLinesAsASecondWayOfMakingTheItems) {
  // Paragraphs mostly of addresses and words like them, on lines that hold one
  // or two of them, so that many lines end inside an address.
  BetweenAAndB language;
  int compared = 0;
  int insideAddresses = 0;  // Lines that end inside an address.
  for (std::uint32_t seed = 1; seed <= 600; ++seed) {
    std::mt19937 random(std::mt19937::result_type{seed} * 7727U);
    const auto upTo = [&random](std::uint32_t most) { return static_cast<std::uint32_t>(random() % (most + 1)); };
    std::string text;
    const std::uint32_t words = 3 + upTo(20);
    for (std::uint32_t word = 0; word < words; ++word) {
      const bool plainWord = upTo(3) == 0;
      text += plainWord ? std::string("aabb") : MadeUpAddress(upTo);
      text += ' ';
    }
    Setting setup;
    setup.width = static_cast<std::uint16_t>(400 + upTo(600));
    setup.penalty = seed % 2 == 0 ? 0 : 3000;
    setup.atATime = seed % 5 == 0 ? 0 : 1 + upTo(30);
    setup.nodes = 4096;
    setup.records = 8192;
    setup.hyphenator = seed % 3 == 1 ? nullptr : language.Get();
    TestMeasure measure;
    const Set set = SetText(text, measure, setup);
    const std::string what = "seed " + std::to_string(seed) + ": " + text;
    ASSERT_EQ(set.begun, ParagraphStatus::kOk) << what;
    if (set.lastResortCuts != 0 || set.settledEarly != 0) {
      continue;  // Not what the second way does.
    }
    ++compared;
    for (const TextLine& line : set.lines) {
      if (line.end < text.size() && text[line.end] != ' ') {
        const std::size_t begins = text.rfind(' ', line.end) + 1;  // 0 when there is no space before.
        const std::size_t ends = text.find(' ', line.end);
        insideAddresses += bn::test::IsAddress(text.substr(begins, ends - begins)) ? 1 : 0;
      }
    }
    ExpectTheSecondWaysLines(set, text, setup, what);
    if (::testing::Test::HasFailure()) {
      break;
    }
  }
  EXPECT_GT(compared, 300);
  EXPECT_GT(insideAddresses, 500);
}

// ---- The spaces that begin a line ----

using Indents = std::vector<std::uint32_t>;

Indents IndentsOf(const Set& set) {
  Indents indents;
  for (const TextLine& line : set.lines) {
    indents.push_back(line.indent);
  }
  return indents;
}

TEST(ParagraphSetter, ReportsTheSpacesThatBeginALineAsItsIndentation) {
  TestMeasure measure = Tens();
  const Set set = SetText("  aa\nbb cc\n    dd ee", measure, {.width = 200, .keepsIndent = true});

  EXPECT_EQ(set.shown, (Shown{"aa", "bb cc", "dd ee"}));
  EXPECT_EQ(IndentsOf(set), (Indents{20, 0, 40}));
  ASSERT_EQ(set.lines.size(), 3U);
  // The indentation is in neither the line's text nor its width, and is not
  // one of its places between words.
  EXPECT_EQ(set.lines[2].begin, 15U);
  EXPECT_EQ(set.lines[2].end, 20U);
  EXPECT_EQ(set.lines[2].width, 50U);
  EXPECT_EQ(set.lines[2].spaces, 1U);
}

TEST(ParagraphSetter, LeavesTheSpacesThatBeginALineOutWhereItKeepsNoIndentation) {
  TestMeasure measure = Tens();
  const Set set = SetText("  aa\n    bb\n\tcc", measure, {.width = 200});
  EXPECT_EQ(set.shown, (Shown{"aa", "bb", "cc"}));
  EXPECT_EQ(IndentsOf(set), (Indents{0, 0, 0}));
}

TEST(ParagraphSetter, GivesALineThatTheTextWrapsOntoNoIndentation) {
  TestMeasure measure = Tens();
  const Set set = SetText("  aaa bbb ccc", measure, {.width = 90, .keepsIndent = true});
  // The indentation takes its part of the line: with it, "aaa bbb" fills the
  // line, and without it "aaa bbb ccc" would not fit either.
  EXPECT_EQ(set.shown, (Shown{"aaa bbb", "ccc"}));
  EXPECT_EQ(IndentsOf(set), (Indents{20, 0}));
  const Set narrower = SetText("  aaa bbb ccc", measure, {.width = 80, .keepsIndent = true});
  EXPECT_EQ(narrower.shown, (Shown{"aaa", "bbb ccc"}));
  EXPECT_EQ(IndentsOf(narrower), (Indents{20, 0}));
}

TEST(ParagraphSetter, TakesATabInAnIndentationToTheNextEighthSpace) {
  TestMeasure measure = Tens();
  const Set set =
      SetText("\ta\n  \tb\n       \tc\n        \td\n\t\te\n \t f", measure, {.width = 600, .keepsIndent = true});
  EXPECT_EQ(set.shown, (Shown{"a", "b", "c", "d", "e", "f"}));
  EXPECT_EQ(IndentsOf(set), (Indents{80, 80, 80, 160, 160, 90}));
}

TEST(ParagraphSetter, SetsATabBetweenWordsAsWideAsASpace) {
  TestMeasure measure = Tens();
  const Set set = SetText("  a\tb", measure, {.width = 600, .keepsIndent = true});
  ASSERT_EQ(set.lines.size(), 1U);
  EXPECT_EQ(set.lines[0].width, 30U);
}

TEST(ParagraphSetter, SetsALineOfOnlySpacesAsAnEmptyLine) {
  for (const bool keeps : {false, true}) {
    TestMeasure measure = Tens();
    const Set set = SetText("a\n    \n  \t \nb\n   ", measure, {.width = 200, .keepsIndent = keeps});
    // The spaces after the last line end add no line.
    EXPECT_EQ(set.shown, (Shown{"a", "", "", "b"})) << keeps;
    EXPECT_EQ(IndentsOf(set), (Indents{0, 0, 0, 0})) << keeps;
    ASSERT_EQ(set.lines.size(), 4U);
    EXPECT_EQ(set.lines[1].begin, 6U) << keeps;
    EXPECT_EQ(set.lines[1].width, 0U) << keeps;
  }
}

TEST(ParagraphSetter, AddsUpAnIndentationInSeveralStylesAndCalls) {
  // A space in style 1 is 15 wide, and one in style 2 is 20.
  TestMeasure measure = Tens();
  measure.widerByStyle = 5;
  const Runs runs = {{.text = "aa\n ", .style = 0}, {.text = "  ", .style = 1}, {.text = " b", .style = 2}};
  for (const std::size_t atATime : std::vector<std::size_t>{0, 1}) {
    const Set set = SetRuns(runs, measure, {.width = 400, .atATime = atATime, .keepsIndent = true});
    EXPECT_EQ(set.shown, (Shown{"aa", "b"})) << atATime;
    EXPECT_EQ(IndentsOf(set), (Indents{0, 60})) << atATime;
  }
}

TEST(ParagraphSetter, IndentsALineByHalfTheNarrowestLineAtMost) {
  TestMeasure measure = Tens();
  const std::string text = std::string(60, ' ') + "aa\n" + std::string(9, ' ') + "bb";
  EXPECT_EQ(IndentsOf(SetText(text, measure, {.width = 200, .keepsIndent = true})), (Indents{100, 90}));
  // A paragraph whose first line is narrower keeps to that line throughout, so
  // that lines indented alike begin at the same place.
  EXPECT_EQ(IndentsOf(SetText(text, measure, {.width = 200, .first = {160}, .keepsIndent = true})), (Indents{80, 80}));
}

TEST(ParagraphSetter, IndentsALineByLessWhereItsFirstWordWouldNotFitAfterIt) {
  // A word of 15 letters fits on a line 200 wide by itself, and after an
  // indentation of no more than 50.
  TestMeasure measure = Tens();
  const Setting setup{.width = 200, .keepsIndent = true};
  const Set set = SetText("        abcdefghijklmno", measure, setup);
  EXPECT_EQ(set.shown, (Shown{"abcdefghijklmno"}));
  EXPECT_EQ(IndentsOf(set), (Indents{50}));
  EXPECT_EQ(set.lastResortCuts, 0U);

  // A word as wide as a line has no indentation, and neither has one that is
  // wider, which begins the line and goes on in the next.
  EXPECT_EQ(IndentsOf(SetText("    abcdefghijklmnopqrst", measure, setup)), (Indents{0}));
  const Set cut = SetText("    abcdefghijklmnopqrstuvwxyz", measure, setup);
  EXPECT_EQ(cut.shown, (Shown{"abcdefghijklmnop", "qrstuvwxyz"}));
  EXPECT_EQ(IndentsOf(cut), (Indents{40, 0}));
}

TEST(ParagraphSetter, LeavesRoomAfterAnIndentationForAWordAsFarAsItsFirstBreak) {
  TestMeasure measure = Tens();
  const Setting setup{.width = 100, .keepsIndent = true};
  // Freely after a hyphen that the text has: "abcdef-" needs 70.
  const Set dash = SetText("     abcdef-ghijk", measure, setup);
  EXPECT_EQ(dash.shown, (Shown{"abcdef-", "ghijk"}));
  EXPECT_EQ(IndentsOf(dash), (Indents{30, 0}));
  // A soft hyphen does not divide a word that fits on the line by itself.
  const Set whole = SetText(
      "     abcd\xC2\xAD"
      "efgh",
      measure, setup);
  EXPECT_EQ(whole.shown, (Shown{"abcdefgh"}));
  EXPECT_EQ(IndentsOf(whole), (Indents{20}));
  // It does divide one that does not: "abcdef-" needs 70 with its hyphen.
  const Set soft = SetText(
      "     abcdef\xC2\xAD"
      "ghijkl",
      measure, setup);
  EXPECT_EQ(soft.shown, (Shown{"abcdef-", "ghijkl"}));
  EXPECT_EQ(IndentsOf(soft), (Indents{30, 0}));
}

TEST(ParagraphSetter, LeavesRoomAfterAnIndentationForAWordInMoreStylesThanItHolds) {
  // A word of ten letters, each in another style than the letter before it.
  TestMeasure measure = Tens();
  Runs runs = {{.text = "         ", .style = 0}};
  for (std::uint16_t i = 0; i < 10; ++i) {
    runs.push_back({.text = "a", .style = static_cast<std::uint16_t>(1 + (i % 2))});
  }
  const Set set = SetRuns(runs, measure, {.width = 160, .keepsIndent = true});
  // The setter takes the first eight as one part, and leaves room for it.
  EXPECT_EQ(IndentsOf(set), (Indents{80, 0}));
  EXPECT_EQ(set.shown, (Shown{"aaaaaaaa", "aa"}));
}

TEST(ParagraphSetter, LeavesRoomAfterAnIndentationForTheFirstStyleOfAWordWiderThanTheLine) {
  // No line may end inside the word, except as a last resort where its style
  // changes: the first eight letters need 80.
  TestMeasure measure = Tens();
  const Runs runs = {{.text = "     ", .style = 0}, {.text = "abcdefgh", .style = 1}, {.text = "ijklmn", .style = 2}};
  const Set set = SetRuns(runs, measure, {.width = 100, .keepsIndent = true});
  EXPECT_FALSE(set.tooManyCalls);
  EXPECT_EQ(set.shown, (Shown{"abcdefgh", "ijklmn"}));
  EXPECT_EQ(IndentsOf(set), (Indents{20, 0}));
}

TEST(ParagraphSetter, SetsAWordWiderThanTheLineAfterNoIndentationOnANarrowLine) {
  // Not even one character has room after an indentation here.
  TestMeasure measure = Tens();
  for (const std::uint16_t width : std::vector<std::uint16_t>{5, 10, 15}) {
    const Set set = SetText("   ab", measure, {.width = width, .keepsIndent = true});
    EXPECT_FALSE(set.tooManyCalls) << width;
    EXPECT_EQ(set.shown, (Shown{"a", "b"})) << width;
    EXPECT_EQ(IndentsOf(set), (Indents{width == 15 ? 5U : 0U, 0U})) << width;
  }
}

TEST(ParagraphSetter, GivesALineAfterALineEndThatTheCallerRequestsNoIndentation) {
  std::vector<LineBreaker::Node> nodes(LineBreaker::kUsualNodes);
  std::vector<ParagraphSetter::Record> records(ParagraphSetter::kUsualRecords);
  ParagraphSetter setter(nodes, records);
  TestMeasure measure = Tens();
  Kept kept;
  ASSERT_EQ(
      setter.Begin({.widths = {.first = {}, .rest = 200}, .hyphenPenalty = 0, .hyphenCosts = {}, .keepsIndent = true},
                   measure, kept),
      ParagraphStatus::kOk);
  const auto add = [&setter](std::string_view text) {
    while (!text.empty()) {
      text.remove_prefix(setter.AddText(text, 0));
    }
  };
  add("aa  ");
  while (!setter.EndLine()) {
  }
  add("   bb\n   cc");
  while (!setter.Finish()) {
  }
  ASSERT_EQ(kept.lines.size(), 3U);
  EXPECT_EQ(kept.lines[0].indent, 0U);
  EXPECT_EQ(kept.lines[1].indent, 0U);
  EXPECT_EQ(kept.lines[1].begin, 7U);
  // The text itself ends the line before the third.
  EXPECT_EQ(kept.lines[2].indent, 30U);
}

// ---- One call's work ----

TEST(ParagraphSetter, DoesNoMoreWorkInOneCallThanItsStatedBound) {
  BetweenAAndB language;
  for (std::uint32_t seed = 1; seed <= 200; ++seed) {
    std::mt19937 random(std::mt19937::result_type{seed} * 31337U);
    const std::string text = MadeUpText(seed + 9000, 20 + (random() % 80), seed % 2 == 0, seed % 3 == 0);
    Setting setup;
    setup.width = static_cast<std::uint16_t>(seed % 4 == 0 ? 20 + (random() % 80) : 200 + (random() % 800));
    setup.atATime = seed % 3 == 0 ? 0 : 1 + (random() % 300);
    setup.records = seed % 2 == 0 ? ParagraphSetter::kMinRecords : ParagraphSetter::kUsualRecords;
    setup.nodes = seed % 5 == 0 ? LineBreaker::kMinNodes : LineBreaker::kUsualNodes;
    setup.hyphenator = language.Get();
    setup.keepsIndent = seed % 4 < 2;
    TestMeasure measure;
    if (seed % 10 == 0) {
      measure.nothingHasWidth = true;
    }
    const Set set = SetText(text, measure, setup);
    const std::string what = "seed " + std::to_string(seed);

    EXPECT_LE(set.mostWork, ParagraphSetter::MostWorkFor(setup.records)) << what;
    EXPECT_LE(set.breakerMostWork, LineBreaker::MostWorkFor(setup.nodes)) << what;
    EXPECT_LE(set.mostItemsInACall, 1U) << what;
    EXPECT_LE(set.mostAskedInACall, 1U) << what;
    EXPECT_LE(set.mostMeasuredInACall, ParagraphSetter::kMaxWordBytes + 3) << what;
    EXPECT_FALSE(set.tooManyCalls) << what;
  }
}

TEST(ParagraphSetter, KeepsEachCallWithinItsBoundOnAwkwardText) {
  // Texts laid out with the fewest records allowed: one run of bytes with no
  // space in it, with every character wider than the line, soft hyphens end to
  // end, a word in a new style at every letter, and hundreds of line feeds.
  BetweenAAndB language;
  std::string marks;
  for (int i = 0; i < 500; ++i) {
    marks += "a\xC2\xAD";
  }
  const std::vector<std::string> texts = {std::string(5000, 'a'), marks, std::string(700, '\n'),
                                          std::string(3000, '-') + "a", "a" + std::string(3000, ' ') + "b"};
  for (std::size_t which = 0; which < texts.size(); ++which) {
    for (const std::uint16_t width : std::vector<std::uint16_t>{5, 40, 3000}) {
      TestMeasure measure = Tens();
      Setting setup;
      setup.width = width;
      setup.records = ParagraphSetter::kMinRecords;
      setup.nodes = LineBreaker::kMinNodes;
      setup.hyphenator = language.Get();
      const Set set = SetText(texts[which], measure, setup);
      const std::string what = "text " + std::to_string(which) + " at " + std::to_string(width);

      EXPECT_LE(set.mostWork, ParagraphSetter::MostWorkFor(setup.records)) << what;
      EXPECT_LE(set.breakerMostWork, LineBreaker::MostWorkFor(setup.nodes)) << what;
      EXPECT_LE(set.mostItemsInACall, 1U) << what;
      EXPECT_LE(set.mostMeasuredInACall, ParagraphSetter::kMaxWordBytes + 3) << what;
      EXPECT_FALSE(set.tooManyCalls) << what;
      EXPECT_EQ(CheckLines(set, measure, setup, what), 0);
    }
  }

  // And the styles: twelve to a word, in a word that is also long.
  Runs runs;
  for (std::uint16_t i = 0; i < 400; ++i) {
    runs.push_back({.text = "ab", .style = static_cast<std::uint16_t>(i % 13)});
  }
  TestMeasure measure = Tens();
  const Set set = SetRuns(runs, measure, {.width = 100, .records = ParagraphSetter::kMinRecords});
  EXPECT_LE(set.mostWork, ParagraphSetter::MostWorkFor(ParagraphSetter::kMinRecords));
  EXPECT_LE(set.mostItemsInACall, 1U);
  EXPECT_FALSE(set.tooManyCalls);
  std::size_t characters = 0;
  for (const TextLine& line : set.lines) {
    EXPECT_FALSE(line.overfull);
    characters += line.end - line.begin;
  }
  EXPECT_EQ(characters, 800U);
}

}  // namespace

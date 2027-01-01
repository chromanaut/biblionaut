#include "layout/line_breaker.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "dice.h"

namespace {

using bn::layout::BreakStatus;
using bn::layout::BreakStatusName;
using bn::layout::HyphenCosts;
using bn::layout::Line;
using bn::layout::LineBreaker;
using bn::layout::LineSink;
using bn::layout::LineWidths;
using bn::test::Dice;

// ---- Paragraphs as the tests write them ----

enum class Kind : std::uint8_t { kBox, kSpace, kBreak, kForced };

struct Item {
  Kind kind = Kind::kBox;
  std::uint16_t width = 0;
  std::uint32_t penalty = 0;
  bool hyphen = false;  // Whether a break shows a hyphen (LineBreaker::AddBreak()).
  std::string text;     // The item's characters, for AsText().
};

Item Box(std::uint16_t width) {
  return {.kind = Kind::kBox, .width = width, .penalty = 0, .hyphen = false, .text = {}};
}
Item Space(std::uint16_t width) {
  return {.kind = Kind::kSpace, .width = width, .penalty = 0, .hyphen = false, .text = " "};
}
Item Break(std::uint16_t width, std::uint32_t penalty, bool hyphen = false) {
  return {.kind = Kind::kBreak, .width = width, .penalty = penalty, .hyphen = hyphen, .text = {}};
}
Item Forced() { return {.kind = Kind::kForced, .width = 0, .penalty = 0, .hyphen = false, .text = {}}; }

using Items = std::vector<Item>;
using Widths = std::vector<std::uint16_t>;

// Converts a text to items. Every character is one unit wide. A run of letters
// is a box, and a space is a space. '~' is a break with the penalty `penalty`
// that shows a hyphen, and '|' is a forced break.
Items FromText(std::string_view text, std::uint32_t penalty = 0) {
  Items items;
  std::string word;
  const auto endWord = [&] {
    if (!word.empty()) {
      Item box = Box(static_cast<std::uint16_t>(word.size()));
      box.text = word;
      items.push_back(box);
      word.clear();
    }
  };
  for (const char ch : text) {
    if (ch == ' ') {
      endWord();
      items.push_back(Space(1));
    } else if (ch == '~') {
      endWord();
      items.push_back(Break(1, penalty, true));
    } else if (ch == '|') {
      endWord();
      items.push_back(Forced());
    } else {
      word += ch;
    }
  }
  endWord();
  return items;
}

class Collector final : public LineSink {
 public:
  void OnLine(const Line& line) noexcept override { lines.push_back(line); }

  std::vector<Line> lines;
};

struct Broken {
  BreakStatus begun = BreakStatus::kNotStarted;
  BreakStatus finished = BreakStatus::kNotStarted;
  std::vector<Line> lines;
  std::uint32_t settledEarly = 0;
  std::uint32_t overfullLines = 0;
  std::size_t mostNodes = 0;
  std::uint32_t mostWork = 0;
  std::uint32_t furthestBehind = 0;  // The most items that were pending at once.
  bool pendingInOrder = true;        // Whether Pending() never decreased and never exceeded Items().
};

void Add(LineBreaker& breaker, const Item& item) {
  switch (item.kind) {
    case Kind::kBox:
      breaker.AddBox(item.width);
      break;
    case Kind::kSpace:
      breaker.AddSpace(item.width);
      break;
    case Kind::kBreak:
      breaker.AddBreak(item.width, item.penalty, item.hyphen);
      break;
    case Kind::kForced:
      breaker.AddForcedBreak();
      break;
  }
}

// Breaks a paragraph with `nodeCount` nodes, and checks that every call stays
// within MostWorkFor(). If `held` is not 0, it simulates a caller with memory
// for only that many items, which calls Settle() for half of them when they run
// out.
Broken BreakWith(const Items& items, const Widths& first, std::uint16_t rest, std::size_t nodeCount = 16384,
                 std::uint32_t held = 0, bool goesOn = false, const HyphenCosts& costs = {}) {
  std::vector<LineBreaker::Node> nodes(nodeCount);
  LineBreaker breaker(nodes);
  Collector collector;
  Broken broken;
  broken.begun = breaker.Begin(LineWidths{.first = first, .rest = rest}, collector, costs);
  std::uint32_t pendingBefore = 0;
  for (const Item& item : items) {
    Add(breaker, item);
    if (held != 0 && breaker.Items() - breaker.Pending() > held) {
      breaker.Settle(breaker.Items() - (held / 2));
    }
    const std::uint32_t pending = breaker.Pending();
    broken.pendingInOrder = broken.pendingInOrder && pending >= pendingBefore && pending <= breaker.Items();
    broken.furthestBehind = std::max(broken.furthestBehind, breaker.Items() - pending);
    pendingBefore = pending;
  }
  broken.finished = breaker.Finish(goesOn);
  broken.pendingInOrder = broken.pendingInOrder && breaker.Pending() == breaker.Items();
  broken.lines = collector.lines;
  broken.settledEarly = breaker.SettledEarly();
  broken.overfullLines = breaker.OverfullLines();
  broken.mostNodes = breaker.MostNodes();
  broken.mostWork = breaker.MostWork();
  EXPECT_LE(broken.mostWork, LineBreaker::MostWorkFor(nodeCount)) << "in one call, with " << nodeCount << " nodes";
  return broken;
}

// Returns the lines of a paragraph from FromText() as text, with a hyphen after
// a line that ends inside a word.
std::vector<std::string> AsText(const Items& items, const std::vector<Line>& lines) {
  std::vector<std::string> out;
  for (const Line& line : lines) {
    std::string text;
    for (std::uint32_t i = line.firstItem; i < line.endItem && i < items.size(); ++i) {
      text += items[i].text;
    }
    if (line.hyphenated) {
      text += '-';
    }
    out.push_back(text);
  }
  return out;
}

std::vector<std::string> LinesOf(std::string_view text, const Widths& first, std::uint16_t rest,
                                 std::uint32_t penalty = 0, const HyphenCosts& costs = {}) {
  const Items items = FromText(text, penalty);
  return AsText(items, BreakWith(items, first, rest, 16384, 0, false, costs).lines);
}

using Text = std::vector<std::string>;

// ---- Checks for the lines of any paragraph ----

std::uint16_t Allowed(const Widths& first, std::uint16_t rest, std::size_t line) {
  return line < first.size() ? first[line] : rest;
}

// Computes the width of a line from its items.
std::uint32_t WidthOn(const Items& items, const Line& line) {
  std::uint32_t width = 0;
  for (std::uint32_t i = line.firstItem; i < line.endItem; ++i) {
    if (items[i].kind == Kind::kBox || items[i].kind == Kind::kSpace) {
      width += items[i].width;
    }
  }
  if (line.hyphenated) {
    width += items[line.endItem].width;
  }
  return width;
}

// Checks that the lines contain every box once and in order, that each line
// reports the correct width and ending, and that only lines marked as overfull
// are too wide.
void ExpectSound(const Items& items, const std::vector<Line>& lines, const Widths& first, std::uint16_t rest,
                 bool goesOn = false) {
  std::uint32_t at = 0;
  for (std::size_t n = 0; n < lines.size(); ++n) {
    const Line& line = lines[n];
    ASSERT_EQ(line.number, n);
    ASSERT_LE(at, line.firstItem);
    ASSERT_LE(line.firstItem, line.endItem);
    ASSERT_LE(line.endItem, items.size());
    for (std::uint32_t i = at; i < line.firstItem; ++i) {
      ASSERT_NE(items[i].kind, Kind::kBox) << "item " << i << " is on no line";
    }
    ASSERT_EQ(line.width, WidthOn(items, line)) << "line " << n;
    const std::uint16_t allowed = Allowed(first, rest, n);
    if (line.overfull) {
      EXPECT_GT(line.width, allowed) << "line " << n;
    } else {
      EXPECT_LE(line.width, allowed) << "line " << n;
    }
    if (line.last || (goesOn && n + 1 == lines.size() && line.endItem == items.size())) {
      EXPECT_FALSE(line.hyphenated);
    } else {
      ASSERT_LT(line.endItem, items.size());
      const Kind kind = items[line.endItem].kind;
      EXPECT_TRUE(kind == Kind::kSpace || kind == Kind::kBreak) << "line " << n;
      EXPECT_EQ(line.hyphenated, kind == Kind::kBreak) << "line " << n;
      EXPECT_GT(line.endItem, line.firstItem) << "line " << n << " is empty";
    }
    at = line.endItem;
  }
  for (std::size_t i = at; i < items.size(); ++i) {
    ASSERT_NE(items[i].kind, Kind::kBox) << "item " << i << " is on no line";
  }
}

// Returns whether a line ends at a break that shows a hyphen.
bool EndsAtAHyphen(const Items& items, const Line& line) {
  return line.hyphenated && items[line.endItem].kind == Kind::kBreak && items[line.endItem].hyphen;
}

// Returns the part of HyphenCosts that applies to a line. `afterHyphen` is
// whether the previous line ends at a hyphen, and `atHyphen` whether this line
// does.
std::uint64_t HyphensCost(bool afterHyphen, bool atHyphen, bool last, const HyphenCosts& costs) {
  if (!afterHyphen) {
    return 0;
  }
  return (atHyphen ? std::uint64_t{costs.inARow} : 0) + (last ? std::uint64_t{costs.beforeLastLine} : 0);
}

// Returns the cost of a paragraph's lines (docs/line-breaker.md).
std::uint64_t CostOf(const Items& items, const std::vector<Line>& lines, const Widths& first, std::uint16_t rest,
                     const HyphenCosts& costs = {}) {
  std::uint64_t cost = 0;
  for (std::size_t n = 0; n < lines.size(); ++n) {
    const Line& line = lines[n];
    const std::uint64_t allowed = Allowed(first, rest, n);
    if (line.width > allowed) {
      const std::uint64_t over = line.width - allowed;
      cost += LineBreaker::kOverfullCost + over * over;
    } else if (!line.last) {
      const std::uint64_t slack = allowed - line.width;
      cost += slack * slack;
    }
    if (line.hyphenated) {
      cost += items[line.endItem].penalty;
    }
    cost += HyphensCost(n > 0 && EndsAtAHyphen(items, lines[n - 1]), EndsAtAHyphen(items, line), line.last, costs);
  }
  return cost;
}

// ---- Generated paragraphs, and two slower ways to break them ----
//
// A generated paragraph begins and ends with a box, and has exactly one space,
// break, or forced break between two boxes. So the breaker ignores and merges
// nothing. Every word fits on every line, so no line has to be overfull.

Items MadeUp(Dice& dice, std::size_t words, std::uint32_t widestWord, bool withForcedBreaks) {
  Items items;
  for (std::size_t word = 0; word < words; ++word) {
    if (word > 0) {
      if (withForcedBreaks && dice.Below(20) == 0) {
        items.push_back(Forced());
      } else {
        items.push_back(Space(static_cast<std::uint16_t>(dice.Between(1, 3))));
      }
    }
    std::uint32_t left = dice.Between(1, widestWord);
    const std::uint32_t pieces = std::min(left, dice.Between(1, 3));
    for (std::uint32_t piece = 0; piece < pieces; ++piece) {
      if (piece > 0) {
        // A break shows a hyphen unless its penalty is a multiple of 3.
        const std::uint32_t penalty = dice.Below(4) == 0 ? 0 : dice.Between(1, 300);
        items.push_back(Break(static_cast<std::uint16_t>(dice.Below(3)), penalty, penalty % 3 != 0));
      }
      const std::uint32_t piecesAfter = pieces - piece - 1;
      const std::uint32_t width = piecesAfter == 0 ? left : dice.Between(1, left - piecesAfter);
      items.push_back(Box(static_cast<std::uint16_t>(width)));
      left -= width;
    }
  }
  return items;
}

Widths MadeUpWidths(Dice& dice, std::uint32_t narrowest, std::uint32_t widest) {
  Widths first(dice.Below(4));
  for (std::uint16_t& width : first) {
    width = static_cast<std::uint16_t>(dice.Between(narrowest, widest));
  }
  return first;
}

bool EndsALine(const Item& item) { return item.kind != Kind::kBox; }

// Returns the hyphen costs for a round of a test: none in even rounds, and up
// to `most` in odd ones.
HyphenCosts CostsFor(int round, std::uint32_t most) {
  if (round % 2 == 0) {
    return {};
  }
  const auto share = static_cast<std::uint32_t>(round % 11);
  return {.inARow = (most * share) / 10, .beforeLastLine = (most * (10 - share)) / 10};
}

// Returns the cost of the cheapest lines, which it finds by trying every
// combination of spaces and breaks at which lines could end.
std::optional<std::uint64_t> CheapestOfEveryWay(const Items& items, const Widths& first, std::uint16_t rest,
                                                bool goesOn = false, const HyphenCosts& costs = {}) {
  std::vector<std::size_t> optional;
  for (std::size_t i = 0; i < items.size(); ++i) {
    if (items[i].kind == Kind::kSpace || items[i].kind == Kind::kBreak) {
      optional.push_back(i);
    }
  }
  std::optional<std::uint64_t> cheapest;
  for (std::uint32_t chosen = 0; chosen < (1U << optional.size()); ++chosen) {
    std::vector<bool> ends(items.size() + 1, false);
    ends[items.size()] = true;
    for (std::size_t i = 0; i < items.size(); ++i) {
      ends[i] = items[i].kind == Kind::kForced;
    }
    for (std::size_t bit = 0; bit < optional.size(); ++bit) {
      if (((chosen >> bit) & 1U) != 0) {
        ends[optional[bit]] = true;
      }
    }
    std::uint64_t cost = 0;
    std::uint64_t width = 0;
    std::size_t line = 0;
    bool fits = true;
    bool afterHyphen = false;
    for (std::size_t i = 0; i <= items.size() && fits; ++i) {
      if (!ends[i]) {
        // A break inside a line shows nothing, so it has no width.
        if (items[i].kind != Kind::kBreak) {
          width += items[i].width;
        }
        continue;
      }
      const bool atBreak = i < items.size() && items[i].kind == Kind::kBreak;
      const bool last = (i == items.size() && !goesOn) || (i < items.size() && items[i].kind == Kind::kForced);
      if (atBreak) {
        width += items[i].width;
      }
      const std::uint64_t allowed = Allowed(first, rest, line);
      fits = width <= allowed;
      if (fits && !last) {
        cost += (allowed - width) * (allowed - width);
      }
      if (atBreak) {
        cost += items[i].penalty;
      }
      const bool atHyphen = atBreak && items[i].hyphen;
      cost += HyphensCost(afterHyphen, atHyphen, last, costs);
      afterHyphen = atHyphen;
      width = 0;
      ++line;
    }
    if (fits && (!cheapest || cost < *cheapest)) {
      cheapest = cost;
    }
  }
  return cheapest;
}

// Returns the cost of the cheapest lines of a long paragraph. From each item at
// which a line can begin, it tries every end of that line. It stores the lowest
// cost for each item and each number of lines before it.
std::uint64_t CheapestWorkedForwards(const Items& items, const Widths& first, std::uint16_t rest,
                                     const HyphenCosts& hyphens = {}) {
  constexpr std::uint64_t kNever = std::numeric_limits<std::uint64_t>::max();
  const std::size_t counts = first.size() + 1;
  // costs[i][c] is the lowest cost at which a line begins at item i after c
  // lines. c stops at the number of first widths.
  std::vector<std::vector<std::uint64_t>> costs(items.size() + 2, std::vector<std::uint64_t>(counts, kNever));
  costs[0][0] = 0;
  std::vector<std::uint64_t> atEnd(counts, kNever);
  for (std::size_t begin = 0; begin < items.size(); ++begin) {
    if (begin > 0 && !EndsALine(items[begin - 1])) {
      continue;  // No line can begin here.
    }
    const bool afterHyphen = begin > 0 && items[begin - 1].kind == Kind::kBreak && items[begin - 1].hyphen;
    for (std::size_t count = 0; count < counts; ++count) {
      const std::uint64_t soFar = costs[begin][count];
      if (soFar == kNever) {
        continue;
      }
      const std::uint64_t allowed = Allowed(first, rest, count);
      const std::size_t next = std::min(count + 1, first.size());
      std::uint64_t width = 0;
      for (std::size_t end = begin; end <= items.size(); ++end) {
        const bool atEndOfAll = end == items.size();
        if (!atEndOfAll && !EndsALine(items[end])) {
          width += items[end].width;
          if (width > allowed) {
            break;
          }
          continue;
        }
        const bool atBreak = !atEndOfAll && items[end].kind == Kind::kBreak;
        const bool last = atEndOfAll || items[end].kind == Kind::kForced;
        const std::uint64_t shown = width + (atBreak ? items[end].width : 0);
        if (shown <= allowed) {
          const std::uint64_t cost = soFar + (last ? 0 : (allowed - shown) * (allowed - shown)) +
                                     (atBreak ? items[end].penalty : 0) +
                                     HyphensCost(afterHyphen, atBreak && items[end].hyphen, last, hyphens);
          std::uint64_t& into = atEndOfAll ? atEnd[next] : costs[end + 1][next];
          into = std::min(into, cost);
        }
        if (last) {
          break;
        }
        if (items[end].kind == Kind::kSpace) {
          width += items[end].width;
          if (width > allowed) {
            break;
          }
        }
      }
    }
  }
  return *std::ranges::min_element(atEnd);
}

// ---- Tests ----

TEST(LineBreaker, EmitsOneLineForAParagraphThatFits) {
  const Items items = FromText("one two three");
  const Broken broken = BreakWith(items, {}, 20);

  EXPECT_EQ(broken.begun, BreakStatus::kOk);
  EXPECT_EQ(broken.finished, BreakStatus::kOk);
  ASSERT_EQ(broken.lines.size(), 1U);
  EXPECT_EQ(broken.lines[0].firstItem, 0U);
  EXPECT_EQ(broken.lines[0].endItem, 5U);
  EXPECT_EQ(broken.lines[0].width, 13U);
  EXPECT_EQ(broken.lines[0].number, 0U);
  EXPECT_TRUE(broken.lines[0].last);
  EXPECT_FALSE(broken.lines[0].hyphenated);
  EXPECT_FALSE(broken.lines[0].overfull);
}

TEST(LineBreaker, EndsLinesAtSpacesAndLeavesThoseSpacesOut) {
  const Items items = FromText("aaaa bbbb cccc dddd");
  const Broken broken = BreakWith(items, {}, 9);

  EXPECT_EQ(AsText(items, broken.lines), (Text{"aaaa bbbb", "cccc dddd"}));
  ASSERT_EQ(broken.lines.size(), 2U);
  EXPECT_EQ(broken.lines[0].endItem, 3U);
  EXPECT_EQ(broken.lines[1].firstItem, 4U);
  EXPECT_EQ(broken.lines[0].width, 9U);
  EXPECT_FALSE(broken.lines[0].last);
  EXPECT_TRUE(broken.lines[1].last);
}

TEST(LineBreaker, MovesAWordDownEarlyToEvenOutTheLines) {
  // Lines that are as full as possible would be "aaa bb", "cc", and "ddddd",
  // with a gap of 4 after "cc". With "bb" on the second line, the gaps are 3
  // and 1.
  EXPECT_EQ(LinesOf("aaa bb cc ddddd", {}, 6), (Text{"aaa", "bb cc", "ddddd"}));
}

TEST(LineBreaker, LetsTheLastLineBeShort) {
  // "aaaaaa bbb" fills the first line exactly, so these lines cost nothing.
  EXPECT_EQ(LinesOf("aaaaaa bbb c", {}, 10), (Text{"aaaaaa bbb", "c"}));
}

TEST(LineBreaker, ChargesTheLastLineOfAParagraphThatContinues) {
  const Items items = FromText("aaaaaa bbb c");
  const Broken broken = BreakWith(items, {}, 10, 16384, 0, true);
  ASSERT_EQ(broken.finished, BreakStatus::kOk);
  EXPECT_EQ(AsText(items, broken.lines), (Text{"aaaaaa", "bbb c"}));
  ASSERT_EQ(broken.lines.size(), 2U);
  EXPECT_FALSE(broken.lines[0].last);
  EXPECT_FALSE(broken.lines[1].last);
  // A line that ends at a forced break is still a last line.
  const Items ended = FromText("aaaaaa bbb c|");
  EXPECT_TRUE(BreakWith(ended, {}, 10, 16384, 0, true).lines.back().last);
}

TEST(LineBreaker, BreaksEachOfTheFirstLinesToItsOwnWidth) {
  // Two narrow lines, as beside a drop cap.
  EXPECT_EQ(LinesOf("aa bb cc dd ee ff gg", {4, 4}, 10), (Text{"aa", "bb", "cc dd ee", "ff gg"}));
  // A narrower first line, as with an indent.
  EXPECT_EQ(LinesOf("aaa bbb ccc ddd eee", {5}, 7), (Text{"aaa", "bbb ccc", "ddd eee"}));
  // A wider first line.
  EXPECT_EQ(LinesOf("aaa bbb ccc ddd eee", {11}, 7), (Text{"aaa bbb ccc", "ddd eee"}));
}

TEST(LineBreaker, EndsALineInsideAWordOnlyWhenThatIsWorthItsPenalty) {
  // With the break, the first line is exactly full and costs only the penalty.
  // Without it, the gap of 6 costs 36.
  EXPECT_EQ(LinesOf("aaaa bbbb~cccc", {}, 10, 10), (Text{"aaaa bbbb-", "cccc"}));
  EXPECT_EQ(LinesOf("aaaa bbbb~cccc", {}, 10, 100), (Text{"aaaa", "bbbbcccc"}));
}

TEST(LineBreaker, ShowsTheHyphenAndCountsItsWidth) {
  const Items items = FromText("aaaa bbbb~cccc", 10);
  const Broken broken = BreakWith(items, {}, 10);

  ASSERT_EQ(broken.lines.size(), 2U);
  EXPECT_TRUE(broken.lines[0].hyphenated);
  EXPECT_EQ(broken.lines[0].endItem, 3U);  // The break.
  EXPECT_EQ(broken.lines[0].width, 10U);   // Eight letters, a space, and the hyphen.
  EXPECT_EQ(broken.lines[1].firstItem, 4U);
  EXPECT_FALSE(broken.lines[1].hyphenated);

  // The hyphen does not fit on a line of 9, so the line cannot end there.
  EXPECT_EQ(LinesOf("aaaa bbbb~cccc", {}, 9, 0), (Text{"aaaa", "bbbbcccc"}));
}

TEST(LineBreaker, ChargesMoreForAHyphenOnTheLineAfterAHyphen) {
  // The first line can end only at its hyphen. The second line costs 1 if it
  // ends at a hyphen (a gap of 1), and 25 if it ends at the space (a gap of 5).
  constexpr std::string_view kText = "aaaaaaaaa~bbbbb cc~ccc dddd";
  EXPECT_EQ(LinesOf(kText, {}, 10), (Text{"aaaaaaaaa-", "bbbbb cc-", "ccc dddd"}));
  EXPECT_EQ(LinesOf(kText, {}, 10, 0, {.inARow = 24, .beforeLastLine = 0}),
            (Text{"aaaaaaaaa-", "bbbbb cc-", "ccc dddd"}));
  EXPECT_EQ(LinesOf(kText, {}, 10, 0, {.inARow = 25, .beforeLastLine = 0}),
            (Text{"aaaaaaaaa-", "bbbbb", "ccccc dddd"}));
}

TEST(LineBreaker, ChargesMoreForAHyphenOnTheLineBeforeALastLine) {
  // With the hyphen, the first line is full. Without it, the gap of 6 costs 36.
  // A line that ends at a forced break is also a last line.
  EXPECT_EQ(LinesOf("aaaa bbbb~cc", {}, 10, 0, {.inARow = 0, .beforeLastLine = 35}), (Text{"aaaa bbbb-", "cc"}));
  EXPECT_EQ(LinesOf("aaaa bbbb~cc", {}, 10, 0, {.inARow = 0, .beforeLastLine = 37}), (Text{"aaaa", "bbbbcc"}));
  EXPECT_EQ(LinesOf("aaaa bbbb~cc|dd", {}, 10, 0, {.inARow = 0, .beforeLastLine = 37}), (Text{"aaaa", "bbbbcc", "dd"}));

  // A paragraph that continues has no last line, so beforeLastLine does not
  // apply. The two lines cost 0 and 25 with the hyphen, and 36 and 1 without
  // it.
  const Items items = FromText("aaaa bbbb~ccccc");
  const Broken broken = BreakWith(items, {}, 10, 16384, 0, true, {.inARow = 0, .beforeLastLine = 1000});
  EXPECT_EQ(AsText(items, broken.lines), (Text{"aaaa bbbb-", "ccccc"}));
  EXPECT_EQ(LinesOf("aaaa bbbb~ccccc", {}, 10, 0, {.inARow = 0, .beforeLastLine = 1000}), (Text{"aaaa", "bbbbccccc"}));
}

TEST(LineBreaker, ChargesNothingMoreForABreakThatIsNotAHyphen) {
  // Like a break after a dash, this break adds nothing to the line.
  const Items items = {Box(4), Space(1), Box(4), Break(0, 0), Box(2)};
  const Broken broken = BreakWith(items, {}, 10, 16384, 0, false, {.inARow = 1000, .beforeLastLine = 1000});
  ASSERT_EQ(broken.lines.size(), 2U);
  EXPECT_EQ(broken.lines[0].endItem, 3U);
  EXPECT_TRUE(broken.lines[0].hyphenated);
}

TEST(LineBreaker, KeepsChargingForAHyphenInARowAfterSettlingTheLineBefore) {
  // The same paragraph as in ChargesMoreForAHyphenOnTheLineAfterAHyphen, but
  // the breaker emits the first line early, and computes the rest from its
  // hyphen.
  const Items items = FromText("aaaaaaaaa~bbbbb cc~ccc dddd");
  std::vector<LineBreaker::Node> nodes(LineBreaker::kUsualNodes);
  LineBreaker breaker(nodes);
  Collector collector;
  ASSERT_EQ(breaker.Begin(LineWidths{.first = {}, .rest = 10}, collector, {.inARow = 25, .beforeLastLine = 0}),
            BreakStatus::kOk);
  for (const Item& item : items) {
    Add(breaker, item);
  }
  breaker.Settle(2);
  ASSERT_EQ(collector.lines.size(), 1U);
  ASSERT_EQ(breaker.Finish(), BreakStatus::kOk);
  EXPECT_EQ(AsText(items, collector.lines), (Text{"aaaaaaaaa-", "bbbbb", "ccccc dddd"}));
}

TEST(LineBreaker, KeepsABreakWhereNoLineEndsAmongTheItemsOfItsLine) {
  const Items items = FromText("aa~bb cc~dd");
  const Broken broken = BreakWith(items, {}, 20);

  ASSERT_EQ(broken.lines.size(), 1U);
  EXPECT_EQ(broken.lines[0].firstItem, 0U);
  EXPECT_EQ(broken.lines[0].endItem, 7U);
  EXPECT_EQ(broken.lines[0].width, 9U);  // The breaks add no width.
  EXPECT_EQ(AsText(items, broken.lines), (Text{"aabb ccdd"}));
}

TEST(LineBreaker, EndsALineAtAForcedBreak) {
  const Items items = FromText("aa bb|cc dd");
  const Broken broken = BreakWith(items, {}, 20);

  EXPECT_EQ(AsText(items, broken.lines), (Text{"aa bb", "cc dd"}));
  ASSERT_EQ(broken.lines.size(), 2U);
  EXPECT_TRUE(broken.lines[0].last);  // Even though text follows.
  EXPECT_EQ(broken.lines[0].endItem, 3U);
  EXPECT_EQ(broken.lines[1].firstItem, 4U);
}

TEST(LineBreaker, DoesNotCountTheGapBeforeAForcedBreak) {
  EXPECT_EQ(LinesOf("aa|bbbb cccc dddd", {}, 9), (Text{"aa", "bbbb cccc", "dddd"}));
}

TEST(LineBreaker, LeavesAnEmptyLineBetweenTwoForcedBreaks) {
  const Items items = FromText("aa||bb");
  const Broken broken = BreakWith(items, {}, 20);

  EXPECT_EQ(AsText(items, broken.lines), (Text{"aa", "", "bb"}));
  ASSERT_EQ(broken.lines.size(), 3U);
  EXPECT_EQ(broken.lines[1].firstItem, broken.lines[1].endItem);
  EXPECT_EQ(broken.lines[1].width, 0U);
  EXPECT_TRUE(broken.lines[1].last);
}

TEST(LineBreaker, EmitsNoLineAfterAForcedBreakThatNothingFollows) {
  EXPECT_EQ(LinesOf("aa bb|", {}, 20), (Text{"aa bb"}));
  EXPECT_EQ(LinesOf("aa bb| ", {}, 20), (Text{"aa bb"}));
}

TEST(LineBreaker, DropsSpacesAtTheStartAfterAForcedBreakAndAtTheEnd) {
  const Items items = FromText("  aa bb | cc  ");
  const Broken broken = BreakWith(items, {}, 20);

  EXPECT_EQ(AsText(items, broken.lines), (Text{"aa bb", "cc"}));
  ASSERT_EQ(broken.lines.size(), 2U);
  EXPECT_EQ(broken.lines[0].firstItem, 2U);  // After the two leading spaces.
  EXPECT_EQ(broken.lines[0].endItem, 5U);    // The space before the forced break.
  EXPECT_EQ(broken.lines[0].width, 5U);
  EXPECT_EQ(broken.lines[1].firstItem, 8U);  // After the forced break and a space.
  EXPECT_EQ(broken.lines[1].endItem, 9U);    // The first trailing space.
  EXPECT_EQ(broken.lines[1].width, 2U);
  EXPECT_TRUE(broken.pendingInOrder);
}

TEST(LineBreaker, MergesSpacesInARowIntoOne) {
  const Items apart = FromText("aa   bb");
  const Broken broken = BreakWith(apart, {}, 4);
  EXPECT_EQ(AsText(apart, broken.lines), (Text{"aa", "bb"}));
  ASSERT_EQ(broken.lines.size(), 2U);
  EXPECT_EQ(broken.lines[0].endItem, 1U);    // The first space.
  EXPECT_EQ(broken.lines[1].firstItem, 4U);  // After the last space.

  // If the boxes are on one line, the merged space is as wide as all three.
  const Broken together = BreakWith(apart, {}, 7);
  ASSERT_EQ(together.lines.size(), 1U);
  EXPECT_EQ(together.lines[0].width, 7U);
}

TEST(LineBreaker, PutsAStretchTooWideForAnyLineOnALineOfItsOwn) {
  const Items items = FromText("aa bbbbbbbbbbbb cc");
  const Broken broken = BreakWith(items, {}, 6);

  EXPECT_EQ(AsText(items, broken.lines), (Text{"aa", "bbbbbbbbbbbb", "cc"}));
  ASSERT_EQ(broken.lines.size(), 3U);
  EXPECT_FALSE(broken.lines[0].overfull);
  EXPECT_TRUE(broken.lines[1].overfull);
  EXPECT_EQ(broken.lines[1].width, 12U);
  EXPECT_FALSE(broken.lines[2].overfull);
  EXPECT_EQ(broken.overfullLines, 1U);
  ExpectSound(items, broken.lines, {}, 6);
}

TEST(LineBreaker, BreaksAStretchThatIsTooWideWhereItCan) {
  EXPECT_EQ(LinesOf("aaaaa~bbbbb~ccccc", {}, 6), (Text{"aaaaa-", "bbbbb-", "ccccc"}));
  // The first piece does not fit with its hyphen. Its line is too wide, and
  // ends at the first place.
  const Items items = FromText("aaaaaaa~bbb");
  const Broken broken = BreakWith(items, {}, 6);
  EXPECT_EQ(AsText(items, broken.lines), (Text{"aaaaaaa-", "bbb"}));
  EXPECT_EQ(broken.overfullLines, 1U);
}

TEST(LineBreaker, EmitsAParagraphThatIsAllOneStretchTooWideAsOneLine) {
  const Items items = FromText("aaaaaaaaaaaa");
  const Broken broken = BreakWith(items, {4}, 6);

  ASSERT_EQ(broken.lines.size(), 1U);
  EXPECT_TRUE(broken.lines[0].overfull);
  EXPECT_TRUE(broken.lines[0].last);
  EXPECT_EQ(broken.lines[0].width, 12U);
}

TEST(LineBreaker, IgnoresABreakWithNoBoxBeforeItOrAfterIt) {
  // The breaks are at the start, before a space, after a space, two in a row,
  // and at the end. Of these breaks, a line can end only at the first of the
  // two in a row.
  const Items items = FromText("~aa~ ~bb~~cc~");
  const Broken broken = BreakWith(items, {}, 3);

  EXPECT_EQ(AsText(items, broken.lines), (Text{"aa", "bb-", "cc"}));
  ExpectSound(items, broken.lines, {}, 3);
}

TEST(LineBreaker, EmitsNoLinesForAParagraphWithNoBoxes) {
  for (const std::string_view text : {"", "   ", "~", " ~ "}) {
    const Items items = FromText(text);
    const Broken broken = BreakWith(items, {}, 10);
    EXPECT_EQ(broken.finished, BreakStatus::kOk) << '"' << text << '"';
    EXPECT_TRUE(broken.lines.empty()) << '"' << text << '"';
    EXPECT_TRUE(broken.pendingInOrder) << '"' << text << '"';
  }
}

TEST(LineBreaker, NumbersTheLinesAndMarksWhichOnesEndTheParagraph) {
  const Items items = FromText("aa bb cc dd ee ff gg hh");
  const Broken broken = BreakWith(items, {}, 5);

  ASSERT_EQ(broken.lines.size(), 4U);
  for (std::size_t n = 0; n < broken.lines.size(); ++n) {
    EXPECT_EQ(broken.lines[n].number, n);
    EXPECT_EQ(broken.lines[n].last, n == 3);
  }
}

TEST(LineBreaker, RejectsTooFewNodesAndWidthsItCannotUse) {
  Collector collector;
  std::array<LineBreaker::Node, LineBreaker::kMinNodes> nodes{};

  const std::span<LineBreaker::Node> oneShort = std::span<LineBreaker::Node>(nodes).first(LineBreaker::kMinNodes - 1);
  LineBreaker tooFew(oneShort);
  EXPECT_EQ(tooFew.Begin(LineWidths{.first = {}, .rest = 10}, collector), BreakStatus::kNoMemory);
  EXPECT_EQ(tooFew.Status(), BreakStatus::kNoMemory);

  LineBreaker breaker(nodes);
  EXPECT_EQ(breaker.Begin(LineWidths{.first = {}, .rest = 0}, collector), BreakStatus::kBadWidths);
  EXPECT_EQ(breaker.Begin(LineWidths{.first = {}, .rest = LineBreaker::kMaxWidth + 1}, collector),
            BreakStatus::kBadWidths);
  const std::array<std::uint16_t, 2> withNone = {10, 0};
  EXPECT_EQ(breaker.Begin(LineWidths{.first = withNone, .rest = 10}, collector), BreakStatus::kBadWidths);
  const std::array<std::uint16_t, 1> tooWide = {LineBreaker::kMaxWidth + 1};
  EXPECT_EQ(breaker.Begin(LineWidths{.first = tooWide, .rest = 10}, collector), BreakStatus::kBadWidths);
  const std::array<std::uint16_t, LineBreaker::kMaxFirstLines + 1> tooMany = {1, 2, 3, 4, 5, 6, 7, 8, 9};
  EXPECT_EQ(breaker.Begin(LineWidths{.first = tooMany, .rest = 10}, collector), BreakStatus::kBadWidths);
  EXPECT_EQ(breaker.Status(), BreakStatus::kBadWidths);

  // After Begin() fails, the breaker ignores items.
  breaker.AddBox(3);
  EXPECT_EQ(breaker.Items(), 0U);
  EXPECT_EQ(breaker.Finish(), BreakStatus::kNotStarted);
  EXPECT_TRUE(collector.lines.empty());

  // The breaker accepts the widest line, and the most first lines.
  const std::array<std::uint16_t, LineBreaker::kMaxFirstLines> most = {1, 2, 3, 4, 5, 6, 7, 8};
  EXPECT_EQ(breaker.Begin(LineWidths{.first = most, .rest = LineBreaker::kMaxWidth}, collector), BreakStatus::kOk);
}

TEST(LineBreaker, DoesNothingBeforeBeginOrAfterFinish) {
  Collector collector;
  std::array<LineBreaker::Node, LineBreaker::kMinNodes> nodes{};
  LineBreaker breaker(nodes);

  EXPECT_EQ(breaker.Status(), BreakStatus::kNotStarted);
  breaker.AddBox(3);
  breaker.AddSpace(1);
  breaker.AddBreak(1, 0);
  breaker.AddForcedBreak();
  EXPECT_EQ(breaker.Items(), 0U);
  EXPECT_EQ(breaker.Finish(), BreakStatus::kNotStarted);

  ASSERT_EQ(breaker.Begin(LineWidths{.first = {}, .rest = 10}, collector), BreakStatus::kOk);
  breaker.AddBox(3);
  EXPECT_EQ(breaker.Finish(), BreakStatus::kOk);
  EXPECT_EQ(collector.lines.size(), 1U);
  EXPECT_EQ(breaker.Status(), BreakStatus::kNotStarted);

  breaker.AddBox(3);
  EXPECT_EQ(breaker.Items(), 1U);
  EXPECT_EQ(breaker.Finish(), BreakStatus::kNotStarted);
  EXPECT_EQ(collector.lines.size(), 1U);
}

TEST(LineBreaker, BreaksOneParagraphAfterAnother) {
  Collector collector;
  std::array<LineBreaker::Node, LineBreaker::kMinNodes> nodes{};
  LineBreaker breaker(nodes);

  for (int paragraph = 0; paragraph < 3; ++paragraph) {
    collector.lines.clear();
    ASSERT_EQ(breaker.Begin(LineWidths{.first = {}, .rest = 5}, collector), BreakStatus::kOk);
    const Items items = FromText("aa bb cc dd");
    for (const Item& item : items) {
      Add(breaker, item);
    }
    ASSERT_EQ(breaker.Finish(), BreakStatus::kOk);
    EXPECT_EQ(AsText(items, collector.lines), (Text{"aa bb", "cc dd"}));
    EXPECT_EQ(breaker.Lines(), 2U);
    EXPECT_EQ(breaker.Items(), 7U);
  }
}

TEST(LineBreaker, AbandonsAParagraphWhenBeginStartsAnother) {
  Collector collector;
  std::array<LineBreaker::Node, LineBreaker::kMinNodes> nodes{};
  LineBreaker breaker(nodes);

  ASSERT_EQ(breaker.Begin(LineWidths{.first = {}, .rest = 5}, collector), BreakStatus::kOk);
  breaker.AddBox(4);
  breaker.AddSpace(1);
  ASSERT_EQ(breaker.Begin(LineWidths{.first = {}, .rest = 5}, collector), BreakStatus::kOk);
  breaker.AddBox(2);
  ASSERT_EQ(breaker.Finish(), BreakStatus::kOk);

  ASSERT_EQ(collector.lines.size(), 1U);
  EXPECT_EQ(collector.lines[0].width, 2U);
  EXPECT_EQ(collector.lines[0].firstItem, 0U);
}

TEST(LineBreaker, NamesItsStatuses) {
  EXPECT_STREQ(BreakStatusName(BreakStatus::kOk), "ok");
  EXPECT_STREQ(BreakStatusName(BreakStatus::kNotStarted), "not started");
  EXPECT_STREQ(BreakStatusName(BreakStatus::kNoMemory), "no memory");
  EXPECT_STREQ(BreakStatusName(BreakStatus::kBadWidths), "bad widths");
}

TEST(LineBreaker, FindsACheapestWayWhereEveryWayCanBeTried) {
  Dice dice(2026);
  for (int round = 0; round < 600; ++round) {
    const Items items = MadeUp(dice, dice.Between(1, 7), 8, round % 3 == 0);
    const Widths first = MadeUpWidths(dice, 8, 20);
    const auto rest = static_cast<std::uint16_t>(dice.Between(8, 20));

    const HyphenCosts costs = CostsFor(round, 200);

    const Broken broken = BreakWith(items, first, rest, 16384, 0, false, costs);
    ASSERT_EQ(broken.finished, BreakStatus::kOk);
    ExpectSound(items, broken.lines, first, rest);
    EXPECT_EQ(broken.overfullLines, 0U) << "round " << round;
    EXPECT_EQ(broken.settledEarly, 0U) << "round " << round;

    const std::optional<std::uint64_t> cheapest = CheapestOfEveryWay(items, first, rest, false, costs);
    EXPECT_EQ(CostOf(items, broken.lines, first, rest, costs), cheapest) << "round " << round;
    if (::testing::Test::HasFailure()) {
      return;
    }
  }
}

TEST(LineBreaker, FindsACheapestWayForAParagraphThatContinuesWhereEveryWayCanBeTried) {
  Dice dice(2027);
  for (int round = 0; round < 300; ++round) {
    const Items items = MadeUp(dice, dice.Between(1, 7), 8, round % 3 == 0);
    const Widths first = MadeUpWidths(dice, 8, 20);
    const auto rest = static_cast<std::uint16_t>(dice.Between(8, 20));

    const HyphenCosts costs = CostsFor(round, 200);

    const Broken broken = BreakWith(items, first, rest, 16384, 0, true, costs);
    ASSERT_EQ(broken.finished, BreakStatus::kOk);
    ExpectSound(items, broken.lines, first, rest, true);
    ASSERT_FALSE(broken.lines.empty());
    EXPECT_FALSE(broken.lines.back().last) << "round " << round;
    const std::optional<std::uint64_t> cheapest = CheapestOfEveryWay(items, first, rest, true, costs);
    EXPECT_EQ(CostOf(items, broken.lines, first, rest, costs), cheapest) << "round " << round;
    if (::testing::Test::HasFailure()) {
      return;
    }
  }
}

TEST(CheapestWorkedForwards, AgreesWithTryingEveryBreakingOnShortParagraphs) {
  Dice dice(77);
  for (int round = 0; round < 300; ++round) {
    const Items items = MadeUp(dice, dice.Between(1, 7), 8, round % 2 == 0);
    const Widths first = MadeUpWidths(dice, 8, 20);
    const auto rest = static_cast<std::uint16_t>(dice.Between(8, 20));

    const HyphenCosts costs = CostsFor(round, 200);
    const std::optional<std::uint64_t> cheapest = CheapestOfEveryWay(items, first, rest, false, costs);
    ASSERT_EQ(CheapestWorkedForwards(items, first, rest, costs), cheapest) << "round " << round;
  }
}

TEST(LineBreaker, FindsACheapestWayThroughLongParagraphs) {
  Dice dice(11);
  for (int round = 0; round < 40; ++round) {
    const Items items = MadeUp(dice, dice.Between(200, 1500), 40, round % 2 == 0);
    const Widths first = MadeUpWidths(dice, 40, 300);
    const auto rest = static_cast<std::uint16_t>(dice.Between(40, 300));

    const HyphenCosts costs = CostsFor(round, 20000);

    const Broken broken = BreakWith(items, first, rest, 16384, 0, false, costs);
    ASSERT_EQ(broken.finished, BreakStatus::kOk);
    ExpectSound(items, broken.lines, first, rest);
    EXPECT_EQ(broken.overfullLines, 0U) << "round " << round;
    EXPECT_EQ(broken.settledEarly, 0U) << "round " << round;
    EXPECT_TRUE(broken.pendingInOrder) << "round " << round;
    EXPECT_EQ(CostOf(items, broken.lines, first, rest, costs), CheapestWorkedForwards(items, first, rest, costs))
        << "round " << round;
    if (::testing::Test::HasFailure()) {
      return;
    }
  }
}

TEST(LineBreaker, BreaksAParagraphThatFitsItsNodesTheCheapestWay) {
  // Most of these paragraphs fit in the nodes, and their lines must be the
  // cheapest.
  Dice dice(5);
  int fitted = 0;
  for (int round = 0; round < 120; ++round) {
    const Items items = MadeUp(dice, dice.Between(20, 110), 40, round % 2 == 0);
    const Widths first = MadeUpWidths(dice, 40, 300);
    const auto rest = static_cast<std::uint16_t>(dice.Between(40, 300));

    const HyphenCosts costs = CostsFor(round, 20000);

    const Broken broken = BreakWith(items, first, rest, LineBreaker::kUsualNodes, 0, false, costs);
    ASSERT_EQ(broken.finished, BreakStatus::kOk);
    ExpectSound(items, broken.lines, first, rest);
    EXPECT_LE(broken.mostNodes, LineBreaker::kUsualNodes);
    const std::uint64_t cheapest = CheapestWorkedForwards(items, first, rest, costs);
    if (broken.settledEarly == 0) {
      EXPECT_EQ(CostOf(items, broken.lines, first, rest, costs), cheapest) << "round " << round;
      ++fitted;
    } else {
      EXPECT_GE(CostOf(items, broken.lines, first, rest, costs), cheapest) << "round " << round;
    }
  }
  EXPECT_GT(fitted, 90);
}

TEST(LineBreaker, StaysNearTheCheapestWayWhenAParagraphOutgrowsItsNodes) {
  Dice dice(9);
  for (int round = 0; round < 30; ++round) {
    const Items items = MadeUp(dice, dice.Between(1000, 4000), 40, round % 2 == 0);
    const Widths first = MadeUpWidths(dice, 150, 300);
    const auto rest = static_cast<std::uint16_t>(dice.Between(150, 300));

    const HyphenCosts costs = CostsFor(round, 20000);

    const Broken broken = BreakWith(items, first, rest, LineBreaker::kUsualNodes, 0, false, costs);
    ASSERT_EQ(broken.finished, BreakStatus::kOk);
    ExpectSound(items, broken.lines, first, rest);
    EXPECT_EQ(broken.overfullLines, 0U) << "round " << round;
    EXPECT_GT(broken.settledEarly, 0U) << "round " << round;
    EXPECT_TRUE(broken.pendingInOrder) << "round " << round;
    EXPECT_LE(broken.mostNodes, LineBreaker::kUsualNodes);
    // Lines that the breaker settles early are not always the cheapest.
    const std::uint64_t cheapest = CheapestWorkedForwards(items, first, rest, costs);
    const std::uint64_t cost = CostOf(items, broken.lines, first, rest, costs);
    EXPECT_GE(cost, cheapest) << "round " << round;
    EXPECT_LE(cost, cheapest + (cheapest / 4)) << "round " << round;
    if (::testing::Test::HasFailure()) {
      return;
    }
  }
}

TEST(LineBreaker, StillEmitsLinesThatFitWithTheFewestNodes) {
  Dice dice(3);
  std::uint32_t forced = 0;
  for (int round = 0; round < 60; ++round) {
    // Short words on wide lines give one line more places than there are nodes.
    const Items items = MadeUp(dice, dice.Between(100, 600), 6, round % 2 == 0);
    const Widths first = MadeUpWidths(dice, 100, 300);
    const auto rest = static_cast<std::uint16_t>(dice.Between(100, 300));

    const HyphenCosts costs = CostsFor(round, 20000);

    const Broken broken = BreakWith(items, first, rest, LineBreaker::kMinNodes, 0, false, costs);
    ASSERT_EQ(broken.finished, BreakStatus::kOk);
    ExpectSound(items, broken.lines, first, rest);
    EXPECT_EQ(broken.overfullLines, 0U) << "round " << round;
    EXPECT_TRUE(broken.pendingInOrder) << "round " << round;
    EXPECT_LE(broken.mostNodes, LineBreaker::kMinNodes);
    EXPECT_GE(CostOf(items, broken.lines, first, rest, costs), CheapestWorkedForwards(items, first, rest, costs));
    forced += broken.settledEarly;
    if (::testing::Test::HasFailure()) {
      return;
    }
  }
  // The nodes must have run out, or the test proves nothing.
  EXPECT_GT(forced, 0U);
}

TEST(LineBreaker, BreaksAParagraphOfAnyLengthInTheSameMemory) {
  Dice dice(1);
  const Items items = MadeUp(dice, 60000, 40, false);
  const Broken broken = BreakWith(items, {150}, 200, LineBreaker::kUsualNodes);

  ASSERT_EQ(broken.finished, BreakStatus::kOk);
  ExpectSound(items, broken.lines, {150}, 200);
  EXPECT_EQ(broken.overfullLines, 0U);
  EXPECT_TRUE(broken.pendingInOrder);
  EXPECT_LE(broken.mostNodes, LineBreaker::kUsualNodes);
  // Here each node represents two items: a box, and the space or break after
  // it.
  EXPECT_LE(broken.furthestBehind, (2 * LineBreaker::kUsualNodes) + 2);
  const std::uint64_t cheapest = CheapestWorkedForwards(items, {150}, 200);
  const std::uint64_t cost = CostOf(items, broken.lines, {150}, 200);
  EXPECT_GE(cost, cheapest);
  EXPECT_LE(cost, cheapest + (cheapest / 4));
}

TEST(LineBreaker, BreaksAParagraphWhoseWidthsAddUpToMoreThan32BitsCanHold) {
  std::vector<LineBreaker::Node> nodes(LineBreaker::kUsualNodes);
  LineBreaker breaker(nodes);
  Collector collector;
  ASSERT_EQ(breaker.Begin(LineWidths{.first = {}, .rest = LineBreaker::kMaxWidth}, collector), BreakStatus::kOk);
  constexpr std::uint32_t kBoxes = 150000;
  for (std::uint32_t box = 0; box < kBoxes; ++box) {
    breaker.AddBox(29000);
    breaker.AddSpace(500);
  }
  ASSERT_EQ(breaker.Finish(), BreakStatus::kOk);

  // Only one box fits on a line.
  ASSERT_EQ(collector.lines.size(), kBoxes);
  for (const Line& line : collector.lines) {
    ASSERT_EQ(line.width, 29000U);
    ASSERT_FALSE(line.overfull);
    ASSERT_EQ(line.endItem, line.firstItem + 1);
  }
}

TEST(LineBreaker, SaturatesTheWidthOfAStretchWiderThan32BitsCanHold) {
  // There are only boxes, so the breaker cannot settle lines to reduce the
  // width.
  std::vector<LineBreaker::Node> nodes(LineBreaker::kMinNodes);
  LineBreaker breaker(nodes);
  Collector collector;
  ASSERT_EQ(breaker.Begin(LineWidths{.first = {}, .rest = 100}, collector), BreakStatus::kOk);
  constexpr std::uint32_t kBoxes = 70000;
  for (std::uint32_t box = 0; box < kBoxes; ++box) {
    breaker.AddBox(65535);
  }
  ASSERT_EQ(breaker.Finish(), BreakStatus::kOk);

  ASSERT_EQ(collector.lines.size(), 1U);
  EXPECT_TRUE(collector.lines[0].overfull);
  EXPECT_TRUE(collector.lines[0].last);
  EXPECT_EQ(collector.lines[0].firstItem, 0U);
  EXPECT_EQ(collector.lines[0].endItem, kBoxes);
  EXPECT_EQ(collector.lines[0].width, std::numeric_limits<std::uint32_t>::max());
}

TEST(LineBreaker, EmitsNoLinesBeforeTheEndWhileNothingForcesItTo) {
  const Items items = FromText("aa bb cc dd ee ff gg hh ii jj");
  std::array<LineBreaker::Node, LineBreaker::kMinNodes> nodes{};
  LineBreaker breaker(nodes);
  Collector collector;
  ASSERT_EQ(breaker.Begin(LineWidths{.first = {}, .rest = 5}, collector), BreakStatus::kOk);
  for (const Item& item : items) {
    Add(breaker, item);
  }

  EXPECT_TRUE(collector.lines.empty());
  EXPECT_EQ(breaker.Pending(), 0U);
  EXPECT_EQ(breaker.Finish(), BreakStatus::kOk);
  EXPECT_EQ(collector.lines.size(), 5U);
  EXPECT_EQ(breaker.SettledEarly(), 0U);
}

TEST(LineBreaker, SettlesOnlyAsManyLinesAsTheCallerRequests) {
  const Items items = FromText("aa bb cc dd ee ff");
  std::array<LineBreaker::Node, LineBreaker::kMinNodes> nodes{};
  LineBreaker breaker(nodes);
  Collector collector;
  ASSERT_EQ(breaker.Begin(LineWidths{.first = {}, .rest = 5}, collector), BreakStatus::kOk);
  for (const Item& item : items) {
    Add(breaker, item);
  }

  breaker.Settle(0);
  EXPECT_TRUE(collector.lines.empty());

  // Settle(1) requests the line with the first item.
  breaker.Settle(1);
  EXPECT_EQ(AsText(items, collector.lines), (Text{"aa bb"}));
  EXPECT_EQ(breaker.Pending(), 4U);
  EXPECT_EQ(breaker.SettledEarly(), 1U);
  breaker.Settle(4);
  EXPECT_EQ(collector.lines.size(), 1U);

  // Settle(1000) requests every line, but the third line can still grow, so the
  // breaker keeps it.
  breaker.Settle(1000);
  EXPECT_EQ(AsText(items, collector.lines), (Text{"aa bb", "cc dd"}));
  EXPECT_EQ(breaker.Pending(), 8U);
  breaker.Settle(1000);
  EXPECT_EQ(collector.lines.size(), 2U);

  ASSERT_EQ(breaker.Finish(), BreakStatus::kOk);
  EXPECT_EQ(AsText(items, collector.lines), (Text{"aa bb", "cc dd", "ee ff"}));
  EXPECT_EQ(breaker.SettledEarly(), 2U);
  ExpectSound(items, collector.lines, {}, 5);
}

TEST(LineBreaker, SettlesNothingWhileAllThatIsLeftWouldGoOnOneLine) {
  const Items items = FromText("aa bb cc");
  std::array<LineBreaker::Node, LineBreaker::kMinNodes> nodes{};
  LineBreaker breaker(nodes);
  Collector collector;
  ASSERT_EQ(breaker.Begin(LineWidths{.first = {}, .rest = 20}, collector), BreakStatus::kOk);
  for (const Item& item : items) {
    Add(breaker, item);
  }

  breaker.Settle(1000);
  EXPECT_TRUE(collector.lines.empty());
  ASSERT_EQ(breaker.Finish(), BreakStatus::kOk);
  EXPECT_EQ(AsText(items, collector.lines), (Text{"aa bb cc"}));
  EXPECT_EQ(breaker.SettledEarly(), 0U);
}

TEST(LineBreaker, LetsACallerHoldALimitedNumberOfItems) {
  // There are enough nodes, so the breaker emits lines early only when the
  // caller calls Settle(). The paragraph has no forced breaks, because Settle()
  // can always emit the lines before one.
  Dice dice(21);
  const Items items = MadeUp(dice, 20000, 40, false);
  const Widths first = {150};
  constexpr std::uint16_t kRest = 200;
  constexpr std::uint32_t kHeld = 300;

  std::vector<LineBreaker::Node> nodes(16384);
  LineBreaker breaker(nodes);
  Collector collector;
  ASSERT_EQ(breaker.Begin(LineWidths{.first = first, .rest = kRest}, collector), BreakStatus::kOk);
  std::uint32_t furthestBehind = 0;
  for (const Item& item : items) {
    Add(breaker, item);
    if (breaker.Items() - breaker.Pending() > kHeld) {
      breaker.Settle(breaker.Items() - (kHeld / 2));
    }
    furthestBehind = std::max(furthestBehind, breaker.Items() - breaker.Pending());
  }
  ASSERT_EQ(breaker.Finish(), BreakStatus::kOk);

  ExpectSound(items, collector.lines, first, kRest);
  EXPECT_EQ(breaker.OverfullLines(), 0U);
  EXPECT_GT(breaker.SettledEarly(), 0U);
  EXPECT_LE(furthestBehind, kHeld);
  const std::uint64_t cheapest = CheapestWorkedForwards(items, first, kRest);
  const std::uint64_t cost = CostOf(items, collector.lines, first, kRest);
  EXPECT_GE(cost, cheapest);
  EXPECT_LE(cost, cheapest + (cheapest / 4));
}

// ---- One call's work ----

// Returns a paragraph with the most work for one call. Its first line is
// exactly full, and all the later places are within the second line. When the
// nodes run out, the breaker can settle only the first line. For each later
// place, it then considers every place before it.
Items DearestToSettle(std::size_t places) {
  Items items = {Box(LineBreaker::kMaxWidth), Space(1)};
  for (std::size_t place = 0; place < places; ++place) {
    items.push_back(Box(1));
    items.push_back(Break(0, 0));
  }
  items.push_back(Box(1));
  return items;
}

TEST(LineBreaker, DoesNoMoreWorkInOneCallThanItsStatedBound) {
  for (const std::size_t nodeCount :
       {LineBreaker::kMinNodes, std::size_t{100}, LineBreaker::kUsualNodes, std::size_t{1000}}) {
    const Items items = DearestToSettle(3 * nodeCount);
    const Broken broken = BreakWith(items, {}, LineBreaker::kMaxWidth, nodeCount);

    ASSERT_EQ(broken.finished, BreakStatus::kOk);
    ExpectSound(items, broken.lines, {}, LineBreaker::kMaxWidth);
    EXPECT_EQ(broken.overfullLines, 0U);
    EXPECT_LE(broken.mostNodes, nodeCount);
    EXPECT_LE(broken.mostWork, LineBreaker::MostWorkFor(nodeCount)) << nodeCount;
    // The bound is not much higher than the real work.
    if (nodeCount >= LineBreaker::kUsualNodes) {
      EXPECT_GT(broken.mostWork, LineBreaker::MostWorkFor(nodeCount) / 8 * 7) << nodeCount;
    }
  }
}

TEST(LineBreaker, EndsALineEarlyWhenOneLineHasMorePlacesThanThereAreNodes) {
  // With all the first widths in use, one place can need kMaxFirstLines + 1
  // nodes. When the nodes run out, the breaker can settle only the first line,
  // which frees one node. So it must also end the second line early.
  const Widths first(LineBreaker::kMaxFirstLines, LineBreaker::kMaxWidth);
  const Items items = DearestToSettle(500);
  const Broken broken = BreakWith(items, first, LineBreaker::kMaxWidth, LineBreaker::kMinNodes);

  ASSERT_EQ(broken.finished, BreakStatus::kOk);
  ExpectSound(items, broken.lines, first, LineBreaker::kMaxWidth);
  EXPECT_EQ(broken.overfullLines, 0U);
  EXPECT_TRUE(broken.pendingInOrder);
  EXPECT_LE(broken.mostNodes, LineBreaker::kMinNodes);
  ASSERT_GT(broken.lines.size(), 2U);
  EXPECT_EQ(broken.lines[0].width, LineBreaker::kMaxWidth);
  EXPECT_LT(broken.lines[1].width, LineBreaker::kMinNodes);
}

// Generates a paragraph with extreme values: boxes and spaces without width,
// boxes wider than any line, and breaks with a penalty of 0 or kMaxPenalty. It
// has the same structure as the paragraphs of MadeUp().
Items Awkward(Dice& dice, std::size_t words, std::uint32_t lineWidth) {
  Items items;
  for (std::size_t word = 0; word < words; ++word) {
    if (word > 0) {
      const std::uint32_t kind = dice.Below(12);
      if (kind == 0) {
        items.push_back(Forced());
      } else if (kind < 6) {
        const std::uint32_t price = dice.Below(3);
        const std::uint32_t penalty = price == 0 ? 0 : (price == 1 ? dice.Between(1, 300) : LineBreaker::kMaxPenalty);
        items.push_back(Break(static_cast<std::uint16_t>(dice.Below(3)), penalty));
      } else {
        items.push_back(Space(static_cast<std::uint16_t>(dice.Below(3))));
      }
    }
    const std::uint32_t size = dice.Below(40);
    std::uint32_t width = dice.Below(2);
    if (size == 0) {
      width = dice.Between(lineWidth + 1, (2 * lineWidth) + 5);
    } else if (size >= 20) {
      width = dice.Between(1, std::max<std::uint32_t>(1, lineWidth / 4));
    }
    items.push_back(Box(static_cast<std::uint16_t>(width)));
  }
  return items;
}

TEST(LineBreaker, KeepsEachCallWithinItsBoundOnAwkwardParagraphs) {
  Dice dice(77);
  std::uint32_t settledEarly = 0;
  std::uint32_t overfull = 0;
  for (int round = 0; round < 400; ++round) {
    const std::size_t nodeCount = round % 3 == 0 ? LineBreaker::kMinNodes : dice.Between(LineBreaker::kMinNodes, 300);
    const auto rest = static_cast<std::uint16_t>(dice.Below(3) == 0 ? dice.Between(1, 40) : dice.Between(40, 30000));
    Widths first(dice.Below(LineBreaker::kMaxFirstLines + 1));
    for (std::uint16_t& width : first) {
      width = static_cast<std::uint16_t>(dice.Below(4) == 0 ? dice.Between(1, 30000) : dice.Between(1, rest));
    }
    const Items items = Awkward(dice, dice.Between(1, 1500), rest);
    // In every other round, the caller requests lines early.
    const std::uint32_t held = round % 2 == 0 ? 0 : dice.Between(2, 400);

    const Broken broken = BreakWith(items, first, rest, nodeCount, held);
    ASSERT_EQ(broken.finished, BreakStatus::kOk);
    ExpectSound(items, broken.lines, first, rest);
    EXPECT_TRUE(broken.pendingInOrder) << "round " << round;
    EXPECT_LE(broken.mostNodes, nodeCount) << "round " << round;
    EXPECT_LE(broken.mostWork, LineBreaker::MostWorkFor(nodeCount)) << "round " << round;
    settledEarly += broken.settledEarly;
    overfull += broken.overfullLines;
    if (::testing::Test::HasFailure()) {
      return;
    }
  }
  // The extreme cases must have occurred.
  EXPECT_GT(settledEarly, 0U);
  EXPECT_GT(overfull, 0U);
}

}  // namespace

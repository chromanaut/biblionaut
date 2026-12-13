#include "layout/line_breaker.h"

#include <algorithm>
#include <limits>

#include "core/metrics.h"

namespace bn::layout {

namespace {

// Lines emitted, those of them that were too wide, and those emitted before
// their paragraph ended.
core::Counter linesBroken{"lines_broken"};
core::Counter linesOverfull{"lines_overfull"};
core::Counter linesSettledEarly{"lines_settled_early"};

// In a node's `parent`: it has none.
constexpr std::uint16_t kNone = 0xFFFF;

// What a node's flags record about its place,
constexpr std::uint32_t kHyphen = 0x01;       // a line ending there ends at a break inside a word;
constexpr std::uint32_t kLast = 0x02;         // a line ending there ends at a forced break or with the paragraph;
constexpr std::uint32_t kShowsHyphen = 0x10;  // a line ending there ends at a break that is a hyphen;
constexpr std::uint32_t kOfThePlace = kHyphen | kLast | kShowsHyphen;
// and of the node itself:
constexpr std::uint32_t kOverfull = 0x04;     // the line that ends at it is too wide;
constexpr std::uint32_t kStartsPlace = 0x08;  // it is the first of its place's nodes.

constexpr std::uint32_t kCostCeiling = std::numeric_limits<std::uint32_t>::max();

// The breaker counts widths from the first node's place, and settles lines
// to move that place forward before the count passes this. Only a stretch
// with nowhere at all to end a line can take the count further, and then the
// count stops at the largest value 32 bits hold. Such a stretch is too wide
// for any line, which is all the breaker needs to know about it.
constexpr std::uint32_t kFarEnough = 1U << 31U;
constexpr std::uint32_t kWidthCeiling = std::numeric_limits<std::uint32_t>::max();

// The flags are stored in a byte. These functions do the arithmetic on them
// as plain unsigned numbers.
constexpr bool Has(std::uint8_t flags, std::uint32_t flag) noexcept { return (std::uint32_t{flags} & flag) != 0; }
constexpr std::uint8_t With(std::uint8_t flags, std::uint32_t flag) noexcept {
  return static_cast<std::uint8_t>(std::uint32_t{flags} | flag);
}
constexpr std::uint8_t Only(std::uint8_t flags, std::uint32_t mask) noexcept {
  return static_cast<std::uint8_t>(std::uint32_t{flags} & mask);
}

// A cost that overflows 32 bits stays at the largest value they hold.
constexpr std::uint32_t Capped(std::uint64_t cost) noexcept {
  return cost > kCostCeiling ? kCostCeiling : static_cast<std::uint32_t>(cost);
}

// The cheapest line found so far that ends at a place, for one count of
// lines before it.
struct Best {
  bool found = false;
  std::uint32_t cost = 0;
  std::uint16_t parent = kNone;
};

void Consider(Best& best, std::uint64_t cost, std::size_t parent) noexcept {
  const std::uint32_t capped = Capped(cost);
  if (!best.found || capped < best.cost) {
    best.found = true;
    best.cost = capped;
    best.parent = static_cast<std::uint16_t>(parent);
  }
}

}  // namespace

// The size that the header states.
static_assert(sizeof(LineBreaker::Node) == 32);
// A place creates a node for each count of lines that could come before it,
// and there must be room for at least two places.
static_assert(LineBreaker::kMinNodes >= 2 * (LineBreaker::kMaxFirstLines + 1));

const char* BreakStatusName(BreakStatus status) noexcept {
  switch (status) {
    case BreakStatus::kOk:
      return "ok";
    case BreakStatus::kNotStarted:
      return "not started";
    case BreakStatus::kNoMemory:
      return "no memory";
    case BreakStatus::kBadWidths:
      return "bad widths";
  }
  return "unknown";
}

// A node is identified by a 16-bit number, with one value reserved for "none".
static_assert(LineBreaker::kMaxNodes <= kNone);

LineBreaker::LineBreaker(std::span<Node> nodes) noexcept
    : nodes_(nodes.first(std::min<std::size_t>(nodes.size(), kMaxNodes))) {}

BreakStatus LineBreaker::Begin(const LineWidths& widths, LineSink& sink, const HyphenCosts& hyphens) noexcept {
  if (nodes_.size() < kMinNodes) {
    status_ = BreakStatus::kNoMemory;
    return status_;
  }
  status_ = BreakStatus::kBadWidths;
  if (widths.first.size() > kMaxFirstLines || widths.rest == 0 || widths.rest > kMaxWidth) {
    return status_;
  }
  std::uint16_t widest = widths.rest;
  for (std::size_t i = 0; i < widths.first.size(); ++i) {
    const std::uint16_t width = widths.first[i];
    if (width == 0 || width > kMaxWidth) {
      return status_;
    }
    first_[i] = width;
    widest = std::max(widest, width);
  }
  firstCount_ = static_cast<std::uint8_t>(widths.first.size());
  rest_ = widths.rest;
  widest_ = widest;
  hyphens_ = hyphens;
  sink_ = &sink;

  // The first node is the paragraph's start.
  nodes_[0] = Node{};
  nodes_[0].parent = kNone;
  nodes_[0].flags = With(std::uint8_t{0}, kStartsPlace);
  count_ = 1;
  barrier_ = 0;
  lastPlace_ = 0;
  mostNodes_ = 1;
  work_ = 0;
  mostWork_ = 0;
  total_ = 0;
  items_ = 0;
  boxSincePlace_ = false;
  waiting_ = Waiting::kNothing;
  lines_ = 0;
  overfull_ = 0;
  settledEarly_ = 0;
  status_ = BreakStatus::kOk;
  return status_;
}

std::uint32_t LineBreaker::Pending() const noexcept {
  return status_ == BreakStatus::kOk ? nodes_[0].nextItem : items_;
}

std::uint16_t LineBreaker::WidthOf(std::uint8_t line) const noexcept {
  return line < firstCount_ ? first_[line] : rest_;
}

std::uint64_t LineBreaker::HyphensCost(const Node& from, std::uint8_t flags) const noexcept {
  if (!Has(from.flags, kShowsHyphen)) {
    return 0;
  }
  std::uint64_t cost = 0;
  if (Has(flags, kShowsHyphen)) {
    cost += hyphens_.inARow;
  }
  if (Has(flags, kLast)) {
    cost += hyphens_.beforeLastLine;
  }
  return cost;
}

// ---- The items ----
//
// Whether a line can end at a space or a break depends on what follows it:
// only a box makes it a place worth ending a line. So each one waits until
// the next item decides, and the breaker ignores one that no box follows.
//
// Each call that visits nodes counts them from zero, and calls CallDone()
// when it is done.

void LineBreaker::CallDone() noexcept { mostWork_ = std::max(mostWork_, work_); }

void LineBreaker::AddBox(std::uint16_t width) noexcept {
  if (status_ != BreakStatus::kOk) {
    return;
  }
  if (waiting_ != Waiting::kNothing) {
    work_ = 0;
    PlaceWaiting();
    CallDone();
  }
  total_ += std::min<std::uint32_t>(width, kWidthCeiling - total_);
  boxSincePlace_ = true;
  ++items_;
}

void LineBreaker::AddSpace(std::uint16_t width) noexcept {
  if (status_ != BreakStatus::kOk) {
    return;
  }
  if (!boxSincePlace_) {
    // Nothing has come since the paragraph began, or since a forced break:
    // the breaker drops the space, and the line begins after it.
    for (std::size_t n = lastPlace_; n < count_; ++n) {
      nodes_[n].nextItem = items_ + 1;
    }
    work_ = static_cast<std::uint32_t>(count_ - lastPlace_);
    CallDone();
    ++items_;
    return;
  }
  if (waiting_ != Waiting::kSpace) {
    // The space replaces a break that was waiting: a line would not end at
    // a hyphen that a space follows.
    waiting_ = Waiting::kSpace;
    waitingEnd_ = total_;
    waitingItem_ = items_;
    waitingExtra_ = 0;
    waitingPenalty_ = 0;
  }
  total_ += std::min<std::uint32_t>(width, kWidthCeiling - total_);
  ++items_;
}

void LineBreaker::AddBreak(std::uint16_t width, std::uint32_t penalty, bool hyphen) noexcept {
  if (status_ != BreakStatus::kOk) {
    return;
  }
  if (boxSincePlace_ && waiting_ == Waiting::kNothing) {
    waiting_ = Waiting::kBreak;
    waitingEnd_ = total_;
    waitingItem_ = items_;
    waitingExtra_ = width;
    waitingPenalty_ = std::min(penalty, kMaxPenalty);
    waitingHyphen_ = hyphen;
  }
  ++items_;
}

void LineBreaker::AddForcedBreak() noexcept {
  if (status_ != BreakStatus::kOk) {
    return;
  }
  work_ = 0;
  MakeRoom();
  // A space straight before it is not on the line, and a break straight
  // before it has no effect.
  const bool afterSpace = waiting_ == Waiting::kSpace;
  Place place;
  place.end = afterSpace ? waitingEnd_ : total_;
  place.start = total_;
  place.endItem = afterSpace ? waitingItem_ : items_;
  place.nextItem = items_ + 1;
  place.flags = With(std::uint8_t{0}, kLast);
  waiting_ = Waiting::kNothing;
  AddPlace(place, nodes_.size() - count_);
  // No line reaches across it.
  barrier_ = lastPlace_;
  boxSincePlace_ = false;
  ++items_;
  CallDone();
}

void LineBreaker::PlaceWaiting() noexcept {
  MakeRoom();
  Place place;
  place.end = waitingEnd_;
  place.start = total_;
  place.endItem = waitingItem_;
  place.nextItem = items_;
  if (waiting_ == Waiting::kBreak) {
    place.extra = waitingExtra_;
    place.penalty = waitingPenalty_;
    place.flags = With(std::uint8_t{0}, waitingHyphen_ ? kHyphen | kShowsHyphen : kHyphen);
  }
  waiting_ = Waiting::kNothing;
  AddPlace(place, nodes_.size() - count_);
}

BreakStatus LineBreaker::Finish(bool goesOn) noexcept {
  if (status_ != BreakStatus::kOk) {
    return BreakStatus::kNotStarted;
  }
  work_ = 0;
  if (boxSincePlace_) {
    // The last line: what has come since the latest place a line could end.
    // Where the paragraph continues, it is not a last line.
    MakeRoom();
    const bool afterSpace = waiting_ == Waiting::kSpace;
    Place place;
    place.end = afterSpace ? waitingEnd_ : total_;
    place.start = total_;
    place.endItem = afterSpace ? waitingItem_ : items_;
    place.nextItem = items_;
    place.flags = goesOn ? std::uint8_t{0} : With(std::uint8_t{0}, kLast);
    AddPlace(place, nodes_.size() - count_);
  }
  waiting_ = Waiting::kNothing;

  // Emit the lines of the cheapest way to reach the end.
  const std::size_t leaf = CheapestAtLatestPlace();
  TurnChainRound(leaf);
  for (std::size_t at = 0; at != leaf;) {
    const std::size_t next = nodes_[at].parent;
    GiveOut(nodes_[at], nodes_[next]);
    at = next;
  }
  CallDone();
  status_ = BreakStatus::kNotStarted;
  return BreakStatus::kOk;
}

// ---- Places where a line could end ----
//
// The nodes are in the order of their places. A node's parent is the node
// where the line that ends at it begins, in the cheapest breaking. The first
// node has no parent: it is where the lines not yet emitted begin.

void LineBreaker::AddPlace(const Place& place, std::size_t room) noexcept {
  // There is one line that could end here for each node it could begin at.
  // Of the lines with the same number of lines before them, only the
  // cheapest is worth keeping: whatever comes after would cost the same after
  // any of them.
  std::array<Best, kMaxFirstLines + 1> best{};
  const bool last = Has(place.flags, kLast);
  bool any = false;
  std::uint32_t looks = 0;
  for (std::size_t n = count_; n-- > barrier_;) {
    ++looks;
    const Node& from = nodes_[n];
    const std::uint32_t width = place.end - from.start + place.extra;
    if (width > widest_) {
      break;  // Too much for any line, and every node before this one is further back still.
    }
    const std::uint16_t allowed = WidthOf(from.line);
    if (width > allowed) {
      continue;
    }
    const std::uint64_t slack = allowed - width;
    const std::uint64_t cost = from.cost + (last ? 0 : slack * slack) + place.penalty + HyphensCost(from, place.flags);
    Consider(best[std::min<std::size_t>(from.line + 1U, firstCount_)], cost, n);
    any = true;
  }

  std::uint8_t flags = place.flags;
  if (!any) {
    // Nothing fits, so the line is what has come since the latest place a
    // line could end, however wide that is.
    flags = With(flags, kOverfull);
    looks += static_cast<std::uint32_t>(count_ - lastPlace_);
    for (std::size_t n = lastPlace_; n < count_; ++n) {
      const Node& from = nodes_[n];
      const std::uint32_t width = place.end - from.start + place.extra;
      const std::uint16_t allowed = WidthOf(from.line);
      const std::uint64_t over = width > allowed ? width - allowed : 0;
      const std::uint64_t cost = from.cost + kOverfullCost + std::min<std::uint64_t>(over * over, kOverfullCost - 1) +
                                 place.penalty + HyphensCost(from, place.flags);
      Consider(best[std::min<std::size_t>(from.line + 1U, firstCount_)], cost, n);
    }
  }

  // Create no more nodes than there is room for, leaving out the most
  // expensive. That is needed only when the breaker walks the places
  // again from a later start, where a place can be reached with a count of
  // lines that could not reach it before.
  std::size_t found = 0;
  for (const Best& one : best) {
    found += one.found ? 1U : 0U;
  }
  for (; found > std::max<std::size_t>(room, 1); --found) {
    Best* dearest = nullptr;
    for (Best& one : best) {
      if (one.found && (dearest == nullptr || one.cost >= dearest->cost)) {
        dearest = &one;
      }
    }
    dearest->found = false;
  }

  const std::size_t firstNew = count_;
  for (std::size_t line = 0; line <= firstCount_; ++line) {
    if (!best[line].found) {
      continue;
    }
    Node& node = nodes_[count_];
    node.start = place.start;
    node.end = place.end;
    node.endItem = place.endItem;
    node.nextItem = place.nextItem;
    node.cost = best[line].cost;
    node.penalty = place.penalty;
    node.extra = place.extra;
    node.parent = best[line].parent;
    node.line = static_cast<std::uint8_t>(line);
    node.flags = count_ == firstNew ? With(flags, kStartsPlace) : flags;
    ++count_;
  }
  lastPlace_ = firstNew;
  mostNodes_ = std::max(mostNodes_, count_);
  work_ += looks;
}

std::size_t LineBreaker::CheapestAtLatestPlace() noexcept {
  // Among nodes of equal cost, take the one with the fewest lines before it,
  // which is the first.
  std::size_t cheapest = lastPlace_;
  for (std::size_t n = lastPlace_ + 1; n < count_; ++n) {
    if (nodes_[n].cost < nodes_[cheapest].cost) {
      cheapest = n;
    }
  }
  work_ += static_cast<std::uint32_t>(count_ - lastPlace_);
  return cheapest;
}

// ---- Emitting lines ----

void LineBreaker::GiveOut(const Node& from, const Node& to) noexcept {
  Line line;
  line.firstItem = from.nextItem;
  line.endItem = to.endItem;
  line.width = to.end - from.start + to.extra;
  line.number = lines_;
  line.hyphenated = Has(to.flags, kHyphen);
  line.last = Has(to.flags, kLast);
  line.overfull = Has(to.flags, kOverfull);
  ++lines_;
  ++work_;
  linesBroken.Add();
  if (line.overfull) {
    ++overfull_;
    linesOverfull.Add();
  }
  sink_->OnLine(line);
}

void LineBreaker::TurnChainRound(std::size_t leaf) noexcept {
  std::uint16_t towards = kNone;
  for (std::size_t at = leaf;;) {
    ++work_;
    const std::uint16_t up = nodes_[at].parent;
    nodes_[at].parent = towards;
    if (up == kNone) {
      break;
    }
    towards = static_cast<std::uint16_t>(at);
    at = up;
  }
}

std::size_t LineBreaker::CheapestOpenEnd() noexcept {
  // Treat the paragraph as if it ended with what has been added: its last
  // line would run from some node to there, and would cost nothing if it
  // fits, apart from a hyphen at the end of the line before it. The loop
  // skips the first node, since no line ends at it to settle.
  const std::uint32_t end = waiting_ == Waiting::kNothing ? total_ : waitingEnd_;
  const std::uint8_t last = With(std::uint8_t{0}, kLast);
  std::size_t cheapest = 0;
  std::uint64_t cheapestCost = 0;
  std::uint32_t looks = 0;
  for (std::size_t n = count_; n-- > std::max<std::size_t>(barrier_, 1);) {
    ++looks;
    const Node& from = nodes_[n];
    const std::uint32_t width = end - from.start;
    if (width > widest_) {
      break;
    }
    const std::uint64_t cost = from.cost + HyphensCost(from, last);
    if (width <= WidthOf(from.line) && (cheapest == 0 || cost < cheapestCost)) {
      cheapest = n;
      cheapestCost = cost;
    }
  }
  work_ += looks;
  // Where what has come since the latest place fits on no line, that place
  // is where the last line would have to begin.
  return cheapest != 0 ? cheapest : CheapestAtLatestPlace();
}

bool LineBreaker::OutOfRoom() const noexcept {
  return count_ + firstCount_ + 1U > nodes_.size() || total_ > kFarEnough;
}

void LineBreaker::MakeRoom() noexcept {
  // When the nodes run out, the breaker settles lines. It does the same if
  // the widths have been counted past kFarEnough. If the only node is the
  // first, there is no line to settle, and there is room enough.
  if (!OutOfRoom()) {
    return;
  }
  const std::size_t leaf = CheapestOpenEnd();
  if (leaf == 0) {
    return;
  }
  // The breaker settles the lines of the earlier half of the nodes: up to
  // the last node on the way to `leaf` that is no further than halfway. If
  // there is none, or settling to it would free fewer nodes than a place can
  // need, it settles up to the node after it on the way. Going back from
  // `leaf`, that is the first node found in the earlier half if it is far
  // enough along, and otherwise the node found before it.
  const std::size_t need = firstCount_ + 1U;
  std::size_t root = leaf;
  for (std::size_t at = leaf; at != 0 && at >= need; at = nodes_[at].parent) {
    ++work_;
    root = at;
    if (at <= count_ / 2) {
      break;
    }
  }
  TurnChainRound(root);
  SettleTo(root);
  // That leaves room unless the last line itself would begin among the very
  // first nodes, with nearly every place inside it: more places within one
  // line's width than there are nodes. Then the breaker ends a line at the
  // latest place, and only the node that begins the next line is left.
  if (OutOfRoom() && lastPlace_ != 0) {
    const std::size_t latest = CheapestAtLatestPlace();
    TurnChainRound(latest);
    SettleTo(latest);
  }
}

void LineBreaker::Settle(std::uint32_t item) noexcept {
  if (status_ != BreakStatus::kOk || nodes_[0].nextItem >= item) {
    return;
  }
  // While everything not yet emitted would go on one line, the cheapest
  // thing is to leave it there. (The first node's place is where widths are
  // counted from.)
  const std::uint32_t end = waiting_ == Waiting::kNothing ? total_ : waitingEnd_;
  if (barrier_ == 0 && end <= WidthOf(nodes_[0].line)) {
    return;
  }
  work_ = 0;
  const std::size_t leaf = CheapestOpenEnd();
  if (leaf != 0) {
    TurnChainRound(leaf);
    std::size_t root = nodes_[0].parent;
    while (root != leaf && nodes_[root].nextItem < item) {
      ++work_;
      root = nodes_[root].parent;
    }
    SettleTo(root);
  }
  CallDone();
}

void LineBreaker::SettleTo(std::size_t root) noexcept {
  for (std::size_t at = 0; at != root;) {
    const std::size_t next = nodes_[at].parent;
    GiveOut(nodes_[at], nodes_[next]);
    ++settledEarly_;
    linesSettledEarly.Add();
    at = next;
  }

  // `root` becomes the first node, and the breaker counts widths from its
  // place, which keeps them small however long the paragraph is. The other
  // nodes at its place stood for other counts of lines before it, which no
  // longer apply, so the breaker drops them.
  const Node base = nodes_[root];
  const std::size_t had = count_;
  work_ += static_cast<std::uint32_t>(had - root);  // The nodes after it, each read once below.
  std::size_t read = root + 1;
  while (read < had && !Has(nodes_[read].flags, kStartsPlace)) {
    ++read;
  }
  Node& first = nodes_[0];
  first = base;
  first.start = 0;
  first.end = 0;
  first.cost = 0;
  first.parent = kNone;
  // Whether the line before ends at a hyphen still counts for the line after.
  first.flags = With(Only(base.flags, kShowsHyphen), kStartsPlace);
  count_ = 1;
  barrier_ = 0;
  lastPlace_ = 0;

  // The breaker walks every place after it again, in order. It had
  // found the cheapest way to each place among all the ways from the old
  // first node, and now the way must pass through the new first node. A
  // place's new nodes overwrite nodes that the loop has already read, and
  // stay at least as far behind the next place's nodes as `root` was behind
  // the first node. So there is always room for one, and when the loop is
  // done, at least `root` fewer nodes are in use.
  while (read < had) {
    const Node old = nodes_[read];
    ++read;
    while (read < had && !Has(nodes_[read].flags, kStartsPlace)) {
      ++read;
    }
    Place place;
    place.end = old.end - base.start;
    place.start = old.start - base.start;
    place.endItem = old.endItem;
    place.nextItem = old.nextItem;
    place.penalty = old.penalty;
    place.extra = old.extra;
    place.flags = Only(old.flags, kOfThePlace);
    AddPlace(place, read - root - count_);
    if (Has(place.flags, kLast)) {
      barrier_ = lastPlace_;
    }
  }
  total_ -= base.start;
  if (waiting_ != Waiting::kNothing) {
    waitingEnd_ -= base.start;
  }
}

}  // namespace bn::layout

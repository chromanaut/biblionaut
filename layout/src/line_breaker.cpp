#include "layout/line_breaker.h"

#include <algorithm>
#include <limits>

#include "core/flags.h"
#include "core/metrics.h"

namespace bn::layout {

namespace {

using core::Has;
using core::With;

core::Counter linesBroken{"lines_broken"};
core::Counter linesOverfull{"lines_overfull"};
core::Counter linesSettledEarly{"lines_settled_early"};

// The `parent` of a node that has none.
constexpr std::uint16_t kNone = 0xFFFF;

// Flags that describe a place:
constexpr std::uint32_t kHyphen = 0x01;       // It is a break (Line::hyphenated).
constexpr std::uint32_t kLast = 0x02;         // A line that ends here is a last line (Line::last).
constexpr std::uint32_t kShowsHyphen = 0x10;  // It is a break that shows a hyphen.
constexpr std::uint32_t kOfThePlace = kHyphen | kLast | kShowsHyphen;
// Flags that describe a node:
constexpr std::uint32_t kOverfull = 0x04;     // The line that ends at it is too wide.
constexpr std::uint32_t kStartsPlace = 0x08;  // It is the first node of its place.

constexpr std::uint32_t kCostCeiling = std::numeric_limits<std::uint32_t>::max();

// total_ is the width since the first node. When it exceeds kFarEnough, the
// breaker settles lines, which moves the first node forward. In a stretch where
// no line can end, that is not possible, and total_ stops at kWidthCeiling.
// Such a stretch is too wide for any line, so its exact width does not matter.
constexpr std::uint32_t kFarEnough = 1U << 31U;
constexpr std::uint32_t kWidthCeiling = std::numeric_limits<std::uint32_t>::max();

constexpr std::uint8_t Only(std::uint8_t flags, std::uint32_t mask) noexcept {
  return static_cast<std::uint8_t>(std::uint32_t{flags} & mask);
}

constexpr std::uint32_t Capped(std::uint64_t cost) noexcept {
  return cost > kCostCeiling ? kCostCeiling : static_cast<std::uint32_t>(cost);
}

// The cheapest line that ends at a place, among those with the same number of
// lines before them.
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

// docs/line-breaker.md states the size of kUsualNodes nodes.
static_assert(sizeof(LineBreaker::Node) == 32);
// A place can need a node for each possible number of lines before it. The
// nodes of at least two places must fit.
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

// Node::parent has 16 bits, and kNone is reserved.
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
// A line can end at a space or a break only if a box follows. So the breaker
// keeps each space and break in the waiting members until the caller adds the
// next item.
//
// Each call that visits nodes sets work_ to 0 first, and calls CallDone() at
// the end.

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
    // The space is at the start of the paragraph, or after a forced break.
    // Ignore it, and begin the line after it.
    for (std::size_t n = lastPlace_; n < count_; ++n) {
      nodes_[n].nextItem = items_ + 1;
    }
    work_ = static_cast<std::uint32_t>(count_ - lastPlace_);
    CallDone();
    ++items_;
    return;
  }
  if (waiting_ != Waiting::kSpace) {
    // The space replaces a waiting break, because a line ends at the space and
    // not at a hyphen before it.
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
  // A waiting space is not on the line, and a waiting break has no effect.
  const bool afterSpace = waiting_ == Waiting::kSpace;
  Place place;
  place.end = afterSpace ? waitingEnd_ : total_;
  place.start = total_;
  place.endItem = afterSpace ? waitingItem_ : items_;
  place.nextItem = items_ + 1;
  place.flags = With(std::uint8_t{0}, kLast);
  waiting_ = Waiting::kNothing;
  AddPlace(place, nodes_.size() - count_);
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
    // The end of the paragraph is the last place.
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
// The nodes are in the order of their places. The chain of parents from a node
// to the first node gives the cheapest lines up to that node. The first node
// has no parent.

void LineBreaker::AddPlace(const Place& place, std::size_t room) noexcept {
  // Consider a line from each earlier node to this place. Keep only the
  // cheapest for each number of lines before it, because the cost of the later
  // lines depends only on that number and on the place.
  std::array<Best, kMaxFirstLines + 1> best{};
  const bool last = Has(place.flags, kLast);
  bool any = false;
  std::uint32_t looks = 0;
  for (std::size_t n = count_; n-- > barrier_;) {
    ++looks;
    const Node& from = nodes_[n];
    const std::uint32_t width = place.end - from.start + place.extra;
    if (width > widest_) {
      break;  // Earlier nodes are even further away.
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
    // No line fits, so the line begins at the latest place and is too wide.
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

  // Drop the most expensive results if there are more than `room`. This can
  // happen only in SettleTo(), where a place can need more nodes than it had
  // before.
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
  // Of several nodes with the same cost, the first has the fewest lines.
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
  // A last line costs nothing if it fits, except for a hyphen before it. Skip
  // the first node, because a last line that begins there leaves no line to
  // settle.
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
  // If no last line fits, it must begin at the latest place.
  return cheapest != 0 ? cheapest : CheapestAtLatestPlace();
}

bool LineBreaker::OutOfRoom() const noexcept {
  return count_ + firstCount_ + 1U > nodes_.size() || total_ > kFarEnough;
}

void LineBreaker::MakeRoom() noexcept {
  if (!OutOfRoom()) {
    return;
  }
  const std::size_t leaf = CheapestOpenEnd();
  if (leaf == 0) {
    return;  // There is only the first node, so there is no line to settle.
  }
  // Settle the lines in the earlier half of the nodes. SettleTo(root) frees at
  // least `root` nodes, so `root` must be at least `need`. The loop goes back
  // from `leaf`, and stops at the first node in the earlier half. If that node
  // is below `need`, `root` stays at the node that the loop visited before.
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
  // The nodes of one more place may still not fit if one line contains nearly
  // all the places. Then end that line at the latest place, which leaves only
  // one node.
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
  // If all the remaining items fit on one line, keep them, because that line
  // can still grow. `end` is their width, because the first node is at 0.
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

  // `root` becomes the first node, and widths start at 0 there, so they stay
  // small in a long paragraph. Drop the other nodes of its place, because they
  // are for other numbers of lines before it.
  const Node base = nodes_[root];
  const std::size_t had = count_;
  work_ += static_cast<std::uint32_t>(had - root);  // The loops below read each later node once.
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
  // HyphensCost() for the next line depends on this flag.
  first.flags = With(Only(base.flags, kShowsHyphen), kStartsPlace);
  count_ = 1;
  barrier_ = 0;
  lastPlace_ = 0;

  // Compute the later places again, because their cheapest lines must now pass
  // through the new first node. The new nodes overwrite nodes that the loop has
  // already read. AddPlace() gets a limit that keeps count_ at least `root`
  // below `read`, so at the end at least `root` nodes are free.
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

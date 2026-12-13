#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

// Breaking a paragraph into lines.
//
// The breaker chooses the lines of a paragraph together, not one at a time.
// Filling each line as full as it will go leaves some lines tight and others
// with a large gap at the end. By looking at the whole paragraph, the
// breaker can move a word down to the next line early so that the lines
// after it come out even. It minimizes the sum, over the lines, of the
// square of the space left on each line, so one line with a large gap costs
// more than several lines with small gaps. The last line of a paragraph is
// not counted: it may be short.
//
// The caller passes a paragraph as a sequence of items, in the order of its
// text:
//
//   - a box: something that is never broken, a word or a piece of one;
//   - a space: a place where a line may end. A space that ends a line is on
//     neither that line nor the next;
//   - a break: a place inside a word where a line may end, at a penalty,
//     with something extra shown at the end of the line if it does (a
//     hyphen). The caller says which breaks show a hyphen, and the breaker
//     charges more for lines that end with hyphens in a row, or before a
//     paragraph's last line (HyphenCosts);
//   - a forced break: where the line ends whatever else is true.
//
// Widths are whole numbers in whatever unit the caller measures text in. The
// breaker knows nothing about fonts, text or pixels.
//
// The first lines of a paragraph may each have their own width, and the rest
// share one width. Those widths indent a paragraph's first line, and leave
// room beside a drop cap that is several lines high.
//
// How even the lines can be depends on the whole paragraph: one more word at
// its end can shift a little of every line before it. So the best breaking
// is known only when the paragraph ends, and the breaker emits no lines
// before then unless something forces it to. Two things can. The breaker has
// room for only a limited number of places where a line could end, and the
// caller may have room for only a limited number of items. When the
// breaker's room runs out, it settles the lines of the earlier half of what
// it holds as they would be if the paragraph ended there. When the caller's
// room runs out, the breaker settles as many lines as the caller requests.
// It emits those lines and recomputes the rest from where they end. The
// breaker breaks a paragraph that fits in the cheapest way there is, and a
// longer one in the cheapest way within a window that moves along it.
//
// Nor can a paragraph make one call take long. Nearly every call does a
// small amount of work that depends on how many places a line could end at
// within one line's width. The calls that do more are the ones that settle
// lines, and their work is bounded by the number of nodes and by nothing in
// the paragraph: MostWorkFor().

namespace bn::layout {

// The state of breaking a paragraph.
enum class BreakStatus : std::uint8_t {
  kOk = 0,
  kNotStarted,  // Begin() has not been called, or the paragraph is finished.
  kNoMemory,    // Fewer nodes than LineBreaker::kMinNodes.
  kBadWidths,   // A line's width is 0 or over kMaxWidth, or there are more first widths than kMaxFirstLines.
};

// The name of a status, for diagnostics: "ok", "not started", ...
const char* BreakStatusName(BreakStatus status) noexcept;

// How wide the lines of a paragraph may be.
struct LineWidths {
  // The paragraph's first lines, in order: as many of them as differ from
  // the rest. None, for a paragraph whose lines are all one width.
  std::span<const std::uint16_t> first;
  // Every line after those.
  std::uint16_t rest = 0;
};

// What lines that end at a hyphen cost, in addition to the penalties of their
// breaks. A line ends at a hyphen where it ends at a break that the caller
// added as a hyphen (LineBreaker::AddBreak()).
struct HyphenCosts {
  // What a line that ends at a hyphen costs more when the line before it also
  // ends at one.
  std::uint32_t inARow = 0;
  // What a last line costs more when the line before it ends at a hyphen. The
  // last line of a paragraph that continues (LineBreaker::Finish()) is not a
  // last line.
  std::uint32_t beforeLastLine = 0;

  bool operator==(const HyphenCosts&) const noexcept = default;
};

// One line of a paragraph.
struct Line {
  // The items on the line: from `firstItem` up to, and not including,
  // `endItem`, counting the paragraph's items from 0 in the order they were
  // added. `endItem` is the space or the break the line ended at, or the
  // count of items if it ended with the paragraph. Spaces and breaks inside
  // the line are among its items; the space it ended at is not.
  std::uint32_t firstItem = 0;
  std::uint32_t endItem = 0;
  // How wide the line's contents are: its boxes and the spaces between them,
  // at the widths the caller gave them, and the hyphen if the line ends at a
  // break.
  std::uint32_t width = 0;
  // Which line of the paragraph: 0 for the first.
  std::uint32_t number = 0;
  // It ends at a break inside a word, and the code that draws the line must
  // draw whatever that break shows (its width is counted in `width`) after
  // the last box.
  bool hyphenated = false;
  // It ends at a forced break or at the paragraph's end. Such a line is not
  // justified to the full width when the others are.
  bool last = false;
  // It is wider than the line allows. That happens where a stretch of boxes
  // with nowhere to break is wider than the line it falls on, and the line
  // then holds that stretch and nothing else.
  bool overfull = false;
};

// Receives a paragraph's lines as the breaker emits them.
class LineSink {
 public:
  // Called for each line, in order. It must not call the breaker.
  virtual void OnLine(const Line& line) noexcept = 0;

 protected:
  ~LineSink() = default;  // Never destroyed through the interface.
};

// Breaks one paragraph after another.
//
// What a line costs, which is what "cheapest" means here:
//
//   - a line that is not a last line costs the square of the space left on
//     it: the width it was allowed minus the width of what is on it;
//   - a line that ends at a break also costs that break's penalty;
//   - a last line costs nothing;
//   - a line that ends at a hyphen costs HyphenCosts::inARow more when the
//     line before it ends at a hyphen too, and a last line costs
//     HyphenCosts::beforeLastLine more when the line before it ends at a
//     hyphen;
//   - a line is wider than it is allowed only where no line that fits can
//     end at that place, and then it costs kOverfullCost or more.
//
// What a line costs depends on where it begins and where it ends, and on
// nothing else, since a hyphen ends a line only at a break that is a hyphen.
// So the breaker still finds the cheapest breaking there is.
//
// What it does not do: shrink spaces to fit more on a line, or avoid a last
// line of one short word.
//
// Used by one task.
class LineBreaker final {
 public:
  // A place where a line could end, and the cheapest way found to reach it.
  // Only the breaker uses it: the caller only provides an array of them. 32
  // bytes each.
  struct Node {
    std::uint32_t start = 0;     // The width of everything before the line that would begin here.
    std::uint32_t end = 0;       // The width of everything before the place itself.
    std::uint32_t endItem = 0;   // The item a line ending here ends at.
    std::uint32_t nextItem = 0;  // The first item of the line that would begin here.
    std::uint32_t cost = 0;      // The cost of the cheapest way to break everything before here.
    std::uint32_t penalty = 0;   // What ending a line here costs in addition.
    std::uint16_t extra = 0;     // What a line ending here shows after its last box.
    std::uint16_t parent = 0;    // The node where the line ending here begins, in that cheapest way.
    std::uint8_t line = 0;       // How many lines come before here, counted no further than the first widths.
    std::uint8_t flags = 0;
  };

  // kMinNodes is the fewest nodes the breaker works with, and kUsualNodes a
  // sensible number for ordinary text. A place where a line could end uses
  // one node, and a few more near the start of a paragraph whose first lines
  // have their own widths. There should be enough nodes for several lines'
  // worth of places: with fewer than one line's worth, the breaker ends
  // lines before they are full.
  static constexpr std::size_t kMinNodes = 32;
  static constexpr std::size_t kUsualNodes = 256;
  // The most nodes the breaker uses, however many the caller provides.
  static constexpr std::size_t kMaxNodes = 65535;
  // The most first lines that may have their own widths.
  static constexpr std::size_t kMaxFirstLines = 8;
  // The widest a line may be.
  static constexpr std::uint16_t kMaxWidth = 30000;
  // The largest penalty a break can carry: the breaker treats a larger one
  // as this.
  static constexpr std::uint32_t kMaxPenalty = 100'000'000;
  // What a line that is too wide costs before its excess is counted: more
  // than any line that fits can cost.
  static constexpr std::uint32_t kOverfullCost = 1U << 30U;

  // The most work one call does with `nodes` nodes to work in, whatever the
  // paragraph. Work is counted in nodes visited: considered as the place a
  // line might begin, or skipped while finding lines and emitting them.
  //
  // The call that does the most is one that finds the nodes used up. It
  // settles some lines, and then recomputes the cheapest way to every place
  // after them, with each place looking back over the nodes before it: half
  // the square of the nodes at most. Everything else it does goes over the
  // nodes a few times, twenty at most. A call emits fewer lines than there
  // are nodes, except the call that ends a paragraph, which emits as many at
  // most.
  static constexpr std::uint32_t MostWorkFor(std::size_t nodes) noexcept {
    const std::uint64_t used = nodes < kMaxNodes ? nodes : kMaxNodes;
    return static_cast<std::uint32_t>((used * (used + 40)) / 2);
  }

  // `nodes` is the breaker's working memory, which the caller provides.
  explicit LineBreaker(std::span<Node> nodes) noexcept;

  LineBreaker(const LineBreaker&) = delete;
  LineBreaker& operator=(const LineBreaker&) = delete;
  ~LineBreaker() = default;

  // Starts a paragraph whose lines may be as wide as `widths` specifies, and
  // passes its lines to `sink`, which must stay alive until Finish()
  // returns. Lines that end at hyphens cost what `hyphens` specifies. The
  // breaker abandons a paragraph that was in progress.
  [[nodiscard]] BreakStatus Begin(const LineWidths& widths, LineSink& sink, const HyphenCosts& hyphens = {}) noexcept;

  // The paragraph's items, in the order of its text. Each counts as one
  // item, whatever the breaker does with it. Before Begin() these calls do
  // nothing.

  // Something `width` wide that is never broken.
  void AddBox(std::uint16_t width) noexcept;
  // A space `width` wide, where a line may end. The caller is expected to
  // add spaces one at a time. The breaker merges a space straight after
  // another into one wider space. It drops a space at the start of the
  // paragraph, or straight after a forced break, as it drops one at the
  // paragraph's end.
  void AddSpace(std::uint16_t width) noexcept;
  // A place inside a word where a line may end. A line that ends here costs
  // `penalty` more and shows something `width` wide after its last box. With
  // `hyphen`, what it shows is a hyphen, and HyphenCosts applies to the line.
  // The breaker ignores a break with no box straight before it or none
  // straight after it.
  void AddBreak(std::uint16_t width, std::uint32_t penalty, bool hyphen = false) noexcept;
  // The line ends here.
  void AddForcedBreak() noexcept;

  // For a caller that can hold no more items. Emits lines until `item` is
  // the first item not on an emitted line, or as near to that as it can. It
  // cannot emit the line being added to, and emits nothing while everything
  // left would go on one line. The lines are the ones the paragraph would
  // have if it ended with what has been added so far. The breaker chose
  // them without knowing what follows, so request no more than is needed.
  void Settle(std::uint32_t item) noexcept;

  // Ends the paragraph and emits every line not yet emitted. Returns kOk, or
  // kNotStarted if there was no paragraph to end. Pass `goesOn` when the
  // paragraph continues, to be broken separately from there (one of the
  // blocks that a paragraph too long for one block was cut into). Its last
  // line is then not a last line, and costs what any other line does.
  [[nodiscard]] BreakStatus Finish(bool goesOn = false) noexcept;

  BreakStatus Status() const noexcept { return status_; }
  // How many items the caller has added to the paragraph so far.
  std::uint32_t Items() const noexcept { return items_; }
  // The first item that is not yet on a line that the breaker has emitted.
  // The caller may free everything before it.
  std::uint32_t Pending() const noexcept;
  // How many lines of this paragraph the breaker has emitted.
  std::uint32_t Lines() const noexcept { return lines_; }
  // How many of those were too wide.
  std::uint32_t OverfullLines() const noexcept { return overfull_; }
  // How many of them the breaker emitted before the paragraph ended,
  // because it ran out of nodes or because the caller called Settle(). While
  // this is 0, the lines are a cheapest breaking of the whole paragraph.
  std::uint32_t SettledEarly() const noexcept { return settledEarly_; }
  // The most nodes this paragraph has had in use at once.
  std::size_t MostNodes() const noexcept { return mostNodes_; }
  // The most work one call has done on this paragraph, counted as
  // MostWorkFor() counts it, and never more than MostWorkFor() returns.
  std::uint32_t MostWork() const noexcept { return mostWork_; }

 private:
  // A space or a break that the caller has added and the breaker has not yet
  // acted on: whether a line can end there depends on what comes next.
  enum class Waiting : std::uint8_t { kNothing, kSpace, kBreak };

  // A place where a line could end.
  struct Place {
    std::uint32_t end = 0;       // The width of everything before it.
    std::uint32_t start = 0;     // The width of everything before the line that would begin after it.
    std::uint32_t endItem = 0;   // The item it is.
    std::uint32_t nextItem = 0;  // The first item after it.
    std::uint32_t penalty = 0;
    std::uint16_t extra = 0;
    std::uint8_t flags = 0;
  };

  std::uint16_t WidthOf(std::uint8_t line) const noexcept;
  // What a line from `from` to a place with `flags` costs because of
  // hyphens: HyphenCosts.
  std::uint64_t HyphensCost(const Node& from, std::uint8_t flags) const noexcept;
  // Makes the nodes for a place, no more than `room` of them.
  void AddPlace(const Place& place, std::size_t room) noexcept;
  // Acts on the space or the break that was waiting, now that a box follows.
  void PlaceWaiting() noexcept;
  // Makes sure that there is room for the nodes of one more place.
  void MakeRoom() noexcept;
  // Whether there is no room for them, or the counted widths are too large.
  bool OutOfRoom() const noexcept;
  // The cheapest of the nodes at the latest place.
  std::size_t CheapestAtLatestPlace() noexcept;
  // The node where the last line would begin, in the cheapest breaking, if
  // the paragraph ended with what has been added so far. Returns the first
  // node only if there is no other.
  std::size_t CheapestOpenEnd() noexcept;
  // Reverses the chain of parents from `leaf` back to the first node, so
  // that `parent` leads from each node on it to the next one toward `leaf`.
  void TurnChainRound(std::size_t leaf) noexcept;
  // Emits the lines from the first node to `root` along a chain that has
  // been reversed, makes `root` the first node, and recomputes the cheapest
  // way to every place after it.
  void SettleTo(std::size_t root) noexcept;
  void GiveOut(const Node& from, const Node& to) noexcept;
  // Called when a call that did work ends: records its work if it is the
  // most so far.
  void CallDone() noexcept;

  std::span<Node> nodes_;
  std::size_t count_ = 0;      // Nodes in use. The first is where the lines not yet emitted begin.
  std::size_t barrier_ = 0;    // No line can begin before this node: a forced break is there.
  std::size_t lastPlace_ = 0;  // The first node of the latest place a line could end.
  std::size_t mostNodes_ = 0;
  std::uint32_t work_ = 0;  // Nodes visited by the call in progress.
  std::uint32_t mostWork_ = 0;

  LineSink* sink_ = nullptr;
  BreakStatus status_ = BreakStatus::kNotStarted;
  std::array<std::uint16_t, kMaxFirstLines> first_{};
  std::uint8_t firstCount_ = 0;
  std::uint16_t rest_ = 0;
  std::uint16_t widest_ = 0;
  HyphenCosts hyphens_;

  std::uint32_t total_ = 0;  // The width of everything added since the first node's place.
  std::uint32_t items_ = 0;
  bool boxSincePlace_ = false;  // A box has come since the latest place a line could end.

  Waiting waiting_ = Waiting::kNothing;
  std::uint32_t waitingEnd_ = 0;   // The width of everything before it.
  std::uint32_t waitingItem_ = 0;  // Which item it is: for spaces in a row, the first of them.
  std::uint16_t waitingExtra_ = 0;
  std::uint32_t waitingPenalty_ = 0;
  bool waitingHyphen_ = false;

  std::uint32_t lines_ = 0;
  std::uint32_t overfull_ = 0;
  std::uint32_t settledEarly_ = 0;
};

}  // namespace bn::layout

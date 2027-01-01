#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace bn::layout {

// The state of breaking a paragraph.
enum class BreakStatus : std::uint8_t {
  kOk = 0,
  kNotStarted,  // Begin() has not been called, or the paragraph is finished.
  kNoMemory,    // Fewer nodes than LineBreaker::kMinNodes.
  kBadWidths,   // A line's width is 0 or over kMaxWidth, or there are more first widths than kMaxFirstLines.
};

// Returns the name of a status, for diagnostics: "ok", "not started", ...
const char* BreakStatusName(BreakStatus status) noexcept;

// The maximum widths of a paragraph's lines.
struct LineWidths {
  // The widths of the first lines, if they differ from `rest`. At most
  // LineBreaker::kMaxFirstLines. Begin() copies them.
  std::span<const std::uint16_t> first;
  // The width of every other line.
  std::uint16_t rest = 0;
};

// The costs of lines that end at hyphens, in addition to the penalties of their
// breaks. They apply to a break that the caller added with `hyphen`
// (LineBreaker::AddBreak()).
struct HyphenCosts {
  // The extra cost of a line if it and the previous line both end at hyphens.
  std::uint32_t inARow = 0;
  // The extra cost of a last line (Line::last) if the previous line ends at a
  // hyphen.
  std::uint32_t beforeLastLine = 0;

  bool operator==(const HyphenCosts&) const noexcept = default;
};

// One line of a paragraph.
struct Line {
  // The items on the line are [firstItem, endItem). The paragraph's items are
  // numbered from 0 in the order in which the caller added them. `endItem` is
  // the space or break at which the line ends, or the number of items if the
  // line ends with the paragraph.
  std::uint32_t firstItem = 0;
  std::uint32_t endItem = 0;
  // The total width of the line's boxes and spaces, plus the width of the break
  // if the line ends at one.
  std::uint32_t width = 0;
  // The number of the line in the paragraph, from 0.
  std::uint32_t number = 0;
  // Whether the line ends at a break. The code that draws the line must then
  // draw what that break shows, if anything, after the last box.
  bool hyphenated = false;
  // Whether the line ends at a forced break or at the end of a paragraph that
  // does not continue (LineBreaker::Finish()). Do not justify such a line.
  bool last = false;
  // Whether the line is wider than allowed. The line then contains only one
  // stretch of boxes in which no line could end.
  bool overfull = false;
};

// Receives a paragraph's lines as the breaker emits them.
class LineSink {
 public:
  // Receives the next line. The sink must not call the breaker.
  virtual void OnLine(const Line& line) noexcept = 0;

 protected:
  ~LineSink() = default;  // Never destroyed through the interface.
};

// Chooses where the lines of a paragraph end, so that the lines are as even as
// possible. docs/line-breaker.md explains the method and the cost of a line.
//
// The caller provides the working memory, and adds a paragraph as boxes,
// spaces, breaks, and forced breaks in the order of the text. Widths are in any
// unit, the same for all of them. For each paragraph, call Begin(), the Add
// functions, and Finish().
//
// A paragraph can have any length. The breaker normally passes the lines to the
// sink in Finish(), but AddBox() and AddForcedBreak() emit lines early if the
// nodes run out.
//
// Used by one task.
class LineBreaker final {
 public:
  // A place where a line could end, and the cheapest way to break the paragraph
  // up to there. The caller provides an array of nodes, and only the breaker
  // uses their contents. Widths are totals from the start of the first line
  // that the breaker has not emitted.
  struct Node {
    std::uint32_t start = 0;     // The width before a line that begins after this place.
    std::uint32_t end = 0;       // The width before the place.
    std::uint32_t endItem = 0;   // Line::endItem of a line that ends here.
    std::uint32_t nextItem = 0;  // Line::firstItem of a line that begins after this place.
    std::uint32_t cost = 0;      // The cost of all lines up to here.
    std::uint32_t penalty = 0;   // The penalty of a line that ends here.
    std::uint16_t extra = 0;     // The width that the break adds to a line that ends here.
    std::uint16_t parent = 0;    // The node at which the line that ends here begins.
    std::uint8_t line = 0;       // The number of lines up to here, or the number of first widths if that is less.
    std::uint8_t flags = 0;
  };

  // The fewest nodes that the breaker accepts, and a good number for ordinary
  // text. Most places need one node (docs/line-breaker.md). Provide enough for
  // the places of several lines. With fewer nodes than one line has places, the
  // breaker ends lines too early.
  static constexpr std::size_t kMinNodes = 32;
  static constexpr std::size_t kUsualNodes = 256;
  // The most nodes that the breaker uses. It ignores the rest.
  static constexpr std::size_t kMaxNodes = 65535;
  // The most first lines that can have separate widths.
  static constexpr std::size_t kMaxFirstLines = 8;
  // The largest width of a line.
  static constexpr std::uint16_t kMaxWidth = 30000;
  // The largest penalty of a break. The breaker reduces a larger one to this.
  static constexpr std::uint32_t kMaxPenalty = 100'000'000;
  // The minimum cost of a line that is too wide. It exceeds the cost of any gap
  // and penalty together.
  static constexpr std::uint32_t kOverfullCost = 1U << 30U;

  // Returns the most work that one call can do with `nodes` nodes, for any
  // paragraph. Work is the number of nodes that the call visits.
  //
  // A call that settles lines does the most. For each remaining place, it
  // considers again the earlier nodes within the width of a line. These visits
  // are at most half the square of the number of nodes. The rest of its work
  // visits each node at most 20 times.
  static constexpr std::uint32_t MostWorkFor(std::size_t nodes) noexcept {
    const std::uint64_t used = nodes < kMaxNodes ? nodes : kMaxNodes;
    return static_cast<std::uint32_t>((used * (used + 40)) / 2);
  }

  // `nodes` is the working memory, which must outlast the breaker.
  explicit LineBreaker(std::span<Node> nodes) noexcept;

  LineBreaker(const LineBreaker&) = delete;
  LineBreaker& operator=(const LineBreaker&) = delete;
  ~LineBreaker() = default;

  // Starts a paragraph, and discards any unfinished paragraph. `sink` receives
  // the lines, and must exist until Finish() returns.
  [[nodiscard]] BreakStatus Begin(const LineWidths& widths, LineSink& sink, const HyphenCosts& hyphens = {}) noexcept;

  // The next functions add items in the order of the text. Each call adds one
  // item, even if the breaker ignores or merges it. They do nothing if no
  // paragraph is in progress.

  // Adds a box, which the breaker never divides.
  void AddBox(std::uint16_t width) noexcept;
  // Adds a space, where a line may end. The breaker merges consecutive spaces
  // into one. It ignores spaces at the start and the end of the paragraph, and
  // directly after a forced break.
  void AddSpace(std::uint16_t width) noexcept;
  // Adds a place inside a word where a line may end. `penalty` is the extra
  // cost of a line that ends here. `width` is the width of what that line shows
  // after its last box. Set `hyphen` if it shows a hyphen, so that HyphenCosts
  // applies to the line. The breaker ignores a break that is not between two
  // boxes. Of several breaks in a row, it uses only the first.
  void AddBreak(std::uint16_t width, std::uint32_t penalty, bool hyphen = false) noexcept;
  // Ends the line here. Two forced breaks in a row leave an empty line.
  void AddForcedBreak() noexcept;

  // Emits lines early, for a caller that has no memory for more items. Stops
  // when Pending() is `item` or more, or when only the line in progress is
  // left. The breaker chooses these lines without the text that follows, so
  // request as few as possible.
  void Settle(std::uint32_t item) noexcept;

  // Ends the paragraph, and emits the remaining lines. Returns kNotStarted if
  // no paragraph is in progress. Set `goesOn` if these items are only a part of
  // a longer paragraph. The breaker then does not treat the final line as a
  // last line: the space left on it has a cost, and Line::last is false.
  [[nodiscard]] BreakStatus Finish(bool goesOn = false) noexcept;

  BreakStatus Status() const noexcept { return status_; }
  // Returns the number of items that the caller has added to the paragraph.
  std::uint32_t Items() const noexcept { return items_; }
  // Returns the first item that the breaker still needs. The caller may discard
  // the items before it, because they are on emitted lines.
  std::uint32_t Pending() const noexcept;
  // Returns the number of lines of this paragraph that the breaker has emitted.
  std::uint32_t Lines() const noexcept { return lines_; }
  // Returns how many of those lines were too wide.
  std::uint32_t OverfullLines() const noexcept { return overfull_; }
  // Returns how many of those lines the breaker settled before it had the whole
  // paragraph, because the nodes ran out or the caller called Settle(). If this
  // is 0 after Finish(), no other choice of lines for the paragraph costs less.
  std::uint32_t SettledEarly() const noexcept { return settledEarly_; }
  // Returns the most nodes that this paragraph has used at once.
  std::size_t MostNodes() const noexcept { return mostNodes_; }
  // Returns the most work that one call has done on this paragraph
  // (MostWorkFor()).
  std::uint32_t MostWork() const noexcept { return mostWork_; }

 private:
  // The kind of the waiting item, which is a space or a break for which the
  // breaker has made no nodes yet. The next item determines whether a line can
  // end there.
  enum class Waiting : std::uint8_t { kNothing, kSpace, kBreak };

  // A place where a line could end. Node explains the members.
  struct Place {
    std::uint32_t end = 0;
    std::uint32_t start = 0;
    std::uint32_t endItem = 0;
    std::uint32_t nextItem = 0;
    std::uint32_t penalty = 0;
    std::uint16_t extra = 0;
    std::uint8_t flags = 0;
  };

  std::uint16_t WidthOf(std::uint8_t line) const noexcept;
  // Returns the part of HyphenCosts that applies to a line from `from` to a
  // place with `flags`.
  std::uint64_t HyphensCost(const Node& from, std::uint8_t flags) const noexcept;
  // Creates the nodes for a place, at most `room` of them.
  void AddPlace(const Place& place, std::size_t room) noexcept;
  // Creates the nodes for the space or break in waiting_, because a box
  // follows.
  void PlaceWaiting() noexcept;
  // Ensures that the nodes of one more place fit. Settles lines if necessary.
  void MakeRoom() noexcept;
  // Returns whether the nodes of one more place do not fit, or total_ is close
  // to its limit.
  bool OutOfRoom() const noexcept;
  // Returns the cheapest node of the latest place.
  std::size_t CheapestAtLatestPlace() noexcept;
  // Returns the node at which the last line would begin if the paragraph ended
  // here. Returns the first node only if there is no other.
  std::size_t CheapestOpenEnd() noexcept;
  // Reverses the chain of parents from `leaf` to the first node, so that each
  // `parent` in the chain is the next node toward `leaf`.
  void TurnChainRound(std::size_t leaf) noexcept;
  // Emits the lines from the first node to `root`, along a chain that
  // TurnChainRound() has reversed. Then makes `root` the first node, and
  // computes the nodes of every later place again.
  void SettleTo(std::size_t root) noexcept;
  // Emits the line from `from` to `to`.
  void GiveOut(const Node& from, const Node& to) noexcept;
  // Updates mostWork_ at the end of a call.
  void CallDone() noexcept;

  std::span<Node> nodes_;
  std::size_t count_ = 0;      // Nodes in use. The first line that is not emitted begins at the first node.
  std::size_t barrier_ = 0;    // The first node of the latest forced break. No line can cross it.
  std::size_t lastPlace_ = 0;  // The first node of the latest place.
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

  std::uint32_t total_ = 0;  // The width of all items since the first node.
  std::uint32_t items_ = 0;
  bool boxSincePlace_ = false;  // Whether a box follows the latest place.

  Waiting waiting_ = Waiting::kNothing;
  std::uint32_t waitingEnd_ = 0;   // The width before the waiting item.
  std::uint32_t waitingItem_ = 0;  // The number of the waiting item, or of the first of several spaces.
  std::uint16_t waitingExtra_ = 0;
  std::uint32_t waitingPenalty_ = 0;
  bool waitingHyphen_ = false;

  std::uint32_t lines_ = 0;
  std::uint32_t overfull_ = 0;
  std::uint32_t settledEarly_ = 0;
};

}  // namespace bn::layout

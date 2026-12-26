#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

#include "core/block_file.h"
#include "core/clock.h"
#include "core/storage.h"
#include "core/trace_stream.h"
#include "layout/hyphenator.h"
#include "layout/line_breaker.h"
#include "layout/line_digest.h"
#include "layout/made_up_face.h"
#include "layout/paragraph_setter.h"
#include "reader/device_check.h"

namespace bn::reader {
class LogLine;
}  // namespace bn::reader

namespace bn::checks {

// Times the layout code on a device: the line breaker, the hyphenator and
// the paragraph setter. Each states its bounds in work, and this check
// measures what that work costs in time. It writes nothing to the card.
//
//   1. times the made-up face alone (layout/made_up_face.h), over 64 KB of
//      text held in memory, as the book check times its checksum: the check
//      measures the text in that face, and a real face will cost more;
//   2. breaks the paragraph that pushes one of the breaker's calls closest
//      to its bound (LineBreaker::MostWorkFor()) with 64, 256 and 1,024
//      nodes, and times every call;
//   3. reads the hyphenation table at kTablePath, if there is one, and
//      otherwise uses the table it was given, if any. The application
//      passes it the built-in table of the application's default language, the
//      language that the application assumes for plain text;
//   4. lays out text built to be awkward for the setter, timing every call,
//      and has the hyphenator find the hyphenation points in some long
//      words;
//   5. lays out the text at kTextPath (paragraphs.txt, which
//      tools/layout-text.py makes from books on a computer) as `bn-lines`
//      lays out a file: an empty line ends a paragraph, a line end inside a
//      paragraph makes the setter end a line there, and text between two
//      asterisks is in the second style. It lays out the text three times:
//      hyphenated, then unhyphenated, then hyphenated again with every call
//      timed. With no table at all, it lays out the text unhyphenated, then
//      again with every call timed;
//   6. logs what it found, as lines of text on the diagnostic stream.
//
// The check lays out the text in lines kWidth wide, with kNodes nodes and
// kRecords records, at kHyphenPenalty for a hyphen. For each pass it logs
// the figures that `bn-lines` prints for the same file and table with its
// defaults (`--figures`), the checksum of the lines (layout/line_digest.h)
// among them. So a device can be shown to lay out the same lines as the
// desktop.
//
// The check counts three times separately: the card's time reading the
// text; the time laying it out, which is everything the setter, the
// breaker, the hyphenator and the face do; and the face's share of that,
// which the check works out from the bytes the face measured and the rate
// it found in step 1. It times the first two passes a step at a time, so
// that timing costs them almost nothing. The third pass reads the clock
// around every call, which costs it something, and finds the longest call.
//
// The check works for about 20 ms each Tick() and then returns to the
// application, as the book check does. A step reads a block of the text,
// or lays out a kilobyte of it, no further than the end of a paragraph, or
// makes a few calls of the other kinds. The breaker's most expensive call
// with 1,024 nodes is a step by itself, and the longest step of all.
//
// Used by one task. It is about 94 KB, most of it the breaker's nodes and
// the space for the table: too big for a stack.
class LayoutCheck final : public reader::DeviceCheck {
 public:
  enum class State : std::uint8_t {
    kIdle,  // Never run.
    kRunning,
    kPassed,  // The text was laid out every way, in the same lines each time it was hyphenated alike.
    kFailed,
  };

  // Where the text and the table are on the card.
  static constexpr std::string_view kTextPath = "/layout/paragraphs.txt";
  static constexpr std::string_view kTablePath = "/layout/hyphenation.bnhy";
  // The largest table there is room for. The built-in table is 38 KB.
  static constexpr std::size_t kTableBytes = 49152;
  // How the check lays out the text: as `bn-lines` does by default.
  static constexpr std::uint16_t kWidth = 1760;
  static constexpr std::uint32_t kHyphenPenalty = 12100;
  static constexpr std::size_t kNodes = layout::LineBreaker::kUsualNodes;
  static constexpr std::size_t kRecords = layout::ParagraphSetter::kUsualRecords;
  // The most nodes the check times the breaker with.
  static constexpr std::size_t kMostNodes = 1024;
  // How many lines the check assumes a page has, to report a page's time.
  static constexpr std::uint32_t kPageLines = 30;
  // How much text the check times the face over.
  static constexpr std::size_t kFaceBytes = 65536;
  // How much of the text the check reads at a time, and how much of that
  // it lays out in one step.
  static constexpr std::size_t kChunkBytes = 4096;
  static constexpr std::size_t kStepBytes = 1024;
  // How long one Tick() works before it returns.
  static constexpr std::uint64_t kSliceUs = 20'000;

  // The figures for one run of the most expensive calls: for the breaker
  // with some number of nodes, for the setter with awkward text, or for the
  // hyphenator.
  struct Dearest {
    std::uint64_t calls = 0;
    std::uint64_t allUs = 0;        // The time all of them took.
    std::uint64_t longestUs = 0;    // The longest call.
    std::uint32_t mostWork = 0;     // The most work a call did, as the piece counts it,
    std::uint32_t bound = 0;        // and the bound the piece states for one call.
    std::uint32_t breakerWork = 0;  // For the setter: the most work the breaker did in one of its calls.
  };

  // The figures for laying out the text one way.
  struct Pass {
    bool hyphenated = false;
    bool callByCall = false;  // Every call was timed.
    std::uint64_t paragraphs = 0;
    std::uint64_t bytes = 0;  // Of text, as the check gave it to the setter.
    std::uint64_t lines = 0;
    std::uint64_t hyphens = 0;
    std::uint64_t tooWide = 0;
    std::uint32_t checksum = 0;  // Of the lines (layout/line_digest.h).
    std::uint64_t wordsAsked = 0;
    std::uint64_t lastResortCuts = 0;
    std::uint64_t settledEarly = 0;
    std::uint64_t paragraphsSettledEarly = 0;
    std::uint64_t linesCutShort = 0;
    std::uint64_t bytesMeasured = 0;
    std::size_t mostNodes = 0;
    std::uint32_t mostSetterWork = 0;
    std::uint32_t mostBreakerWork = 0;
    std::uint32_t mostHyphenatorWork = 0;
    std::uint64_t calls = 0;
    std::uint64_t setUs = 0;   // Laying out the text.
    std::uint64_t cardUs = 0;  // Reading it from the card,
    std::uint32_t reads = 0;   // in this many reads.
    // The paragraph that took longest from its start to its end.
    std::uint64_t longestParagraphUs = 0;
    std::uint64_t longestParagraphBytes = 0;
    std::uint64_t longestParagraphLines = 0;
    std::uint64_t longestCallUs = 0;  // When every call was timed.
  };

  // `builtIn` is the table to use when the card has none, or none that the
  // check can use. It must stay in place for as long as the check exists.
  LayoutCheck(core::Storage& storage, core::Clock& clock, core::TraceStream& stream,
              std::span<const std::uint8_t> builtIn = {}) noexcept;

  LayoutCheck(const LayoutCheck&) = delete;
  LayoutCheck& operator=(const LayoutCheck&) = delete;
  ~LayoutCheck() override = default;

  // Starts a run from the beginning, unless one is under way.
  void Begin() noexcept override;

  // Does the next pieces of a run, if one is under way.
  void Tick() noexcept override;

  bool Working() const noexcept override { return state_ == State::kRunning; }
  bool WorkWaiting() const noexcept override { return Working(); }

  State CurrentState() const noexcept { return state_; }

  // For the last run, or for the run under way so far.
  std::uint64_t FaceUs() const noexcept { return faceUs_; }  // Measuring kFaceBytes.
  // The breaker with 64, 256 and 1,024 nodes.
  const Dearest& Breaker(std::size_t which) const noexcept { return breakerRuns_[which]; }
  const Dearest& Setter() const noexcept { return setterRun_; }
  const Dearest& Words() const noexcept { return wordRun_; }
  // Whether the check found and opened a table,
  bool Hyphenating() const noexcept { return tableOpen_; }
  // and whether it was the table the check was given rather than the card's.
  bool HyphenatingBuiltIn() const noexcept { return tableBuiltIn_; }
  // The passes over the text so far, in the order the check made them.
  std::size_t Passes() const noexcept { return passCount_; }
  const Pass& PassFigures(std::size_t which) const noexcept { return passes_[which]; }
  // How long the longest step took, and what it was doing.
  std::uint64_t LongestStepUs() const noexcept { return longestStepUs_; }
  const char* LongestStepName() const noexcept;

 private:
  enum class Step : std::uint8_t {
    kNone,
    kTimeFace,
    kBreak,
    kOpenTable,
    kReadTable,
    kSetAwkward,
    kFindWords,
    kOpenText,
    kReadText,
    kSetText,
    kEndPass,
  };

  // Counts the lines of the text as the setter produces them.
  class Lines final : public layout::TextLineSink {
   public:
    void OnLine(const layout::TextLine& line) noexcept override;
    void Clear() noexcept { *this = Lines(); }

    layout::LineDigest digest;
    std::uint64_t hyphens = 0;
    std::uint64_t tooWide = 0;
  };

  // Counts the breaker's lines in the most expensive calls, and does
  // nothing else.
  class BrokenLines final : public layout::LineSink {
   public:
    void OnLine(const layout::Line& /*line*/) noexcept override { ++count; }
    std::uint64_t count = 0;
  };

  void DoStep() noexcept;
  void TimeFace() noexcept;
  void Break() noexcept;
  void OpenTable() noexcept;
  void ReadTable() noexcept;
  // When the check cannot use the card's table: opens the table the check
  // was given, if any, and finishes `line` with the result.
  void OpenBuiltIn(reader::LogLine& line) noexcept;
  void SetAwkward() noexcept;
  void FindWords() noexcept;
  void OpenText() noexcept;
  void ReadText() noexcept;
  void SetText() noexcept;
  void EndPass() noexcept;

  // Puts the next part of the awkward text into chunk_: as much as fits,
  // or as much as is left.
  void FillAwkward() noexcept;
  // Starts the next setting of the text, or ends the run.
  void BeginPass() noexcept;
  // Passes `text` to the setter in the current style, in as many calls as
  // that needs.
  void Feed(std::string_view text) noexcept;
  // Called before a byte of the text, which begins a paragraph's text or
  // continues it: begins a paragraph if none is open.
  void BeginParagraphIfNone() noexcept;
  // The current paragraph has ended: has the setter finish it.
  void EndParagraph() noexcept;
  // Calls the setter's AddText() and Finish(), and times them when the
  // check times every call.
  std::size_t TimedAdd(std::string_view text) noexcept;
  bool TimedFinish() noexcept;
  // Records that a timed call took `us`.
  void CallTook(std::uint64_t us) noexcept;
  void Fail(std::string_view why) noexcept;
  void MoveTo(Step step) noexcept;
  void Finish() noexcept;
  void SayPass(const Pass& pass) noexcept;
  const char* PassName(const Pass& pass) const noexcept;

  core::Storage& storage_;
  core::Clock& clock_;
  core::TraceStream& stream_;

  State state_ = State::kIdle;
  Step step_ = Step::kNone;
  std::size_t count_ = 0;  // Pieces done within the step.
  bool failed_ = false;
  std::uint64_t longestStepUs_ = 0;
  Step longestStep_ = Step::kNone;
  std::uint32_t beganTrace_ = 0;
  std::uint32_t passBeganTrace_ = 0;

  // Steps 1 and 2.
  layout::MadeUpFace face_;
  std::uint64_t faceUs_ = 0;
  std::array<Dearest, 3> breakerRuns_{};
  std::optional<layout::LineBreaker> breaker_;
  BrokenLines brokenLines_;
  std::size_t breakerItems_ = 0;  // How many items the check has given the current paragraph.

  // Steps 3 and 4.
  std::span<const std::uint8_t> builtIn_;
  bool tableOpen_ = false;
  bool tableBuiltIn_ = false;
  std::uint32_t tableSize_ = 0;
  std::uint64_t tableUs_ = 0;  // Reading it.
  layout::Hyphenator hyphenator_;
  Dearest setterRun_{};
  Dearest wordRun_{};
  std::uint32_t awkwardAt_ = 0;  // How far the check is into the current awkward text.

  // Step 5.
  std::array<Pass, 3> passes_{};
  std::size_t passCount_ = 0;
  std::size_t passIndex_ = 0;  // Which of passes_ is under way, or was last.
  Pass& Current() noexcept { return passes_[passIndex_]; }
  std::size_t chunkLength_ = 0;  // How much of the text chunk_ holds,
  std::size_t chunkAt_ = 0;      // and how much of that the check has laid out.
  bool textEnded_ = false;
  // The current paragraph, and how far the check has read the file.
  bool paragraphOpen_ = false;
  bool lineHasText_ = false;  // The current line of the file has text on it.
  bool feedWaiting_ = false;  // A line of the file has ended inside the paragraph.
  bool crWaiting_ = false;    // The check has read a carriage return, but not what follows it.
  std::uint16_t style_ = 0;
  // The time the current paragraph has taken so far, and the lines before
  // it. When it is done, how many bytes and lines it had, so that the turn
  // can compare it with the longest once the turn has timed its last step.
  std::uint64_t paragraphUs_ = 0;
  std::uint64_t paragraphLinesBefore_ = 0;
  bool paragraphDone_ = false;
  std::uint64_t lastParagraphBytes_ = 0;
  std::uint64_t lastParagraphLines_ = 0;
  std::uint64_t measuredBefore_ = 0;  // What the face had measured when the pass began.

  // The setter and the memory it works in, for both the awkward text and
  // the text on the card.
  std::array<layout::LineBreaker::Node, kMostNodes> nodes_{};
  std::array<layout::ParagraphSetter::Record, kRecords> records_{};
  layout::ParagraphSetter setter_;
  layout::ParagraphSettings settings_;
  Lines lines_;
  bool timeEveryCall_ = false;
  Dearest* timing_ = nullptr;  // Where the check records each call's time, when it times every call.

  // Aligned, and a multiple of four bytes long, so that a device's card
  // driver uses them as they are.
  alignas(4) std::array<std::uint8_t, kChunkBytes> fileBuffer_{};
  alignas(4) std::array<std::uint8_t, kChunkBytes> chunk_{};
  alignas(4) std::array<std::uint8_t, kTableBytes> table_{};
  core::BlockFile file_;
};

}  // namespace bn::checks

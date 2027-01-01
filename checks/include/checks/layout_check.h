#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

#include "app/device_check.h"
#include "core/block_file.h"
#include "core/clock.h"
#include "core/storage.h"
#include "core/trace_stream.h"
#include "layout/hyphenator.h"
#include "layout/line_breaker.h"
#include "layout/line_digest.h"
#include "layout/made_up_face.h"
#include "layout/paragraph_setter.h"

namespace bn::core {
class LogLine;
}  // namespace bn::core

namespace bn::checks {

// Times the line breaker, the hyphenator, and the paragraph setter on a device.
// Also shows whether the device lays out text in the same lines as `bn-lines`
// on the desktop. docs/layout-check.md describes the check, its output, and how
// to make the text that it reads from the card. The check writes nothing to the
// card.
//
// A run has these parts, in this order: the made-up face alone, the breaker's
// most expensive paragraph, the hyphenation table, text that is difficult for
// the setter, and the text on the card. The check logs its figures as lines of
// text on the diagnostic stream.
//
// Each Tick() runs steps for about kSliceUs, and can overrun by the length of
// its last step. The longest step can be the step that makes the breaker's most
// expensive call with kMostNodes nodes.
//
// Used by one task. The object is too big for a stack, so allocate it on the
// heap. Most of it is the breaker's nodes and the space for the table.
class LayoutCheck final : public reader::DeviceCheck {
 public:
  enum class State : std::uint8_t {
    kIdle,  // Never run.
    kRunning,
    kPassed,  // The check completed every pass, and the first and last passes produced the same lines.
    kFailed,
  };

  // The text and the hyphenation table on the card.
  static constexpr std::string_view kTextPath = "/layout/paragraphs.txt";
  static constexpr std::string_view kTablePath = "/layout/hyphenation.bnhy";
  // The largest table that the check can read from the card.
  static constexpr std::size_t kTableBytes = 49152;
  // The settings with which the check lays out the text. They are the defaults
  // of `bn-lines`.
  static constexpr std::uint16_t kWidth = 1760;
  static constexpr std::uint32_t kHyphenPenalty = 12100;
  static constexpr std::size_t kNodes = layout::LineBreaker::kUsualNodes;
  static constexpr std::size_t kRecords = layout::ParagraphSetter::kUsualRecords;
  // The most nodes with which the check times the breaker.
  static constexpr std::size_t kMostNodes = 1024;
  // The lines of a page, for reporting the time of a page.
  static constexpr std::uint32_t kPageLines = 30;
  // The bytes of text that the face measures in the first part.
  static constexpr std::size_t kFaceBytes = 65536;
  // The bytes of the text that the check reads at once, and the bytes that it
  // lays out in one step.
  static constexpr std::size_t kChunkBytes = 4096;
  static constexpr std::size_t kStepBytes = 1024;
  // The time that one Tick() works before it returns.
  static constexpr std::uint64_t kSliceUs = 20'000;

  // The figures of a series of timed calls, and of the most expensive call
  // among them. The calls are to the breaker with one number of nodes, to the
  // setter with difficult text, or to the hyphenator.
  struct Dearest {
    std::uint64_t calls = 0;
    std::uint64_t allUs = 0;        // The time of all the calls.
    std::uint64_t longestUs = 0;    // The longest call. For the hyphenator, the longest series of calls for one word.
    std::uint32_t mostWork = 0;     // The most work that one call did.
    std::uint32_t bound = 0;        // The bound that the code states for the work of one call.
    std::uint32_t breakerWork = 0;  // For the setter: the most work that the breaker did in one call.
  };

  // The figures of one pass over the text.
  struct Pass {
    bool hyphenated = false;
    bool callByCall = false;  // Whether the check timed every call.
    std::uint64_t paragraphs = 0;
    std::uint64_t bytes = 0;  // The text that the setter received.
    std::uint64_t lines = 0;
    std::uint64_t hyphens = 0;
    std::uint64_t tooWide = 0;
    std::uint32_t checksum = 0;  // The checksum of the lines (layout/line_digest.h).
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
    std::uint64_t setUs = 0;   // The time of laying out the text.
    std::uint64_t cardUs = 0;  // The time of reading the text from the card.
    std::uint32_t reads = 0;   // The reads that returned text.
    // The paragraph that took the longest time.
    std::uint64_t longestParagraphUs = 0;
    std::uint64_t longestParagraphBytes = 0;
    std::uint64_t longestParagraphLines = 0;
    std::uint64_t longestCallUs = 0;  // Set only if the check timed every call.
  };

  // `builtIn` is the table that the check uses if it cannot use the card's
  // table. Everything passed in must outlast the check.
  LayoutCheck(core::Storage& storage, core::Clock& clock, core::TraceStream& stream,
              std::span<const std::uint8_t> builtIn = {}) noexcept;

  LayoutCheck(const LayoutCheck&) = delete;
  LayoutCheck& operator=(const LayoutCheck&) = delete;
  ~LayoutCheck() override = default;

  // Starts a run, unless one is active.
  void Begin() noexcept override;

  // Does the next steps of the run, if one is active.
  void Tick() noexcept override;

  bool Working() const noexcept override { return state_ == State::kRunning; }
  bool WorkWaiting() const noexcept override { return Working(); }

  State CurrentState() const noexcept { return state_; }

  // Return the figures of the current run, or of the last run.
  std::uint64_t FaceUs() const noexcept { return faceUs_; }  // The time of measuring kFaceBytes.
  // Returns the breaker's figures with 64, 256, and 1,024 nodes, for `which` 0,
  // 1, and 2.
  const Dearest& Breaker(std::size_t which) const noexcept { return breakerRuns_[which]; }
  const Dearest& Setter() const noexcept { return setterRun_; }
  const Dearest& Words() const noexcept { return wordRun_; }
  // Returns whether the check has opened a hyphenation table.
  bool Hyphenating() const noexcept { return tableOpen_; }
  // Returns whether that table is the built-in table, and not the card's.
  bool HyphenatingBuiltIn() const noexcept { return tableBuiltIn_; }
  // Return the passes over the text, in the order in which the check made them.
  std::size_t Passes() const noexcept { return passCount_; }
  const Pass& PassFigures(std::size_t which) const noexcept { return passes_[which]; }
  // Return how long the longest step took, and what it did.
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

  // Counts and checksums the lines that the setter produces.
  class Lines final : public layout::TextLineSink {
   public:
    void OnLine(const layout::TextLine& line) noexcept override;
    void Clear() noexcept { *this = Lines(); }

    layout::LineDigest digest;
    std::uint64_t hyphens = 0;
    std::uint64_t tooWide = 0;
  };

  // Counts the lines of the breaker's most expensive paragraph.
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
  // Opens the built-in table, if there is one, because the check cannot use the
  // card's. Adds the result to `line`, and logs it.
  void OpenBuiltIn(core::LogLine& line) noexcept;
  void SetAwkward() noexcept;
  void FindWords() noexcept;
  void OpenText() noexcept;
  void ReadText() noexcept;
  void SetText() noexcept;
  void EndPass() noexcept;

  // Writes the next part of the current difficult text to chunk_.
  void FillAwkward() noexcept;
  // Starts the next pass over the text, or ends the run.
  void BeginPass() noexcept;
  // Passes `text` to the setter in the current style, in as many calls as
  // necessary.
  void Feed(std::string_view text) noexcept;
  // Begins a paragraph if none is open. Call it before each byte of the text.
  void BeginParagraphIfNone() noexcept;
  // Finishes the current paragraph, and adds its figures to the pass.
  void EndParagraph() noexcept;
  // Call the setter's AddText() and Finish(), and time them if timeEveryCall_
  // is set.
  std::size_t TimedAdd(std::string_view text) noexcept;
  bool TimedFinish() noexcept;
  // Records a timed call that took `us` microseconds.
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
  std::size_t count_ = 0;  // The pieces done within the step.
  bool failed_ = false;
  std::uint64_t longestStepUs_ = 0;
  Step longestStep_ = Step::kNone;
  std::uint32_t beganTrace_ = 0;
  std::uint32_t passBeganTrace_ = 0;

  // For the face and the breaker.
  layout::MadeUpFace face_;
  std::uint64_t faceUs_ = 0;
  std::array<Dearest, 3> breakerRuns_{};
  std::optional<layout::LineBreaker> breaker_;
  BrokenLines brokenLines_;
  std::size_t breakerItems_ = 0;  // How many items of the current paragraph the breaker has received.

  // For the table and the difficult text.
  std::span<const std::uint8_t> builtIn_;
  bool tableOpen_ = false;
  bool tableBuiltIn_ = false;
  std::uint32_t tableSize_ = 0;
  std::uint64_t tableUs_ = 0;  // The time of reading the table.
  layout::Hyphenator hyphenator_;
  Dearest setterRun_{};
  Dearest wordRun_{};
  std::uint32_t awkwardAt_ = 0;  // The position in the current difficult text.

  // For the text on the card.
  std::array<Pass, 3> passes_{};
  std::size_t passCount_ = 0;
  std::size_t passIndex_ = 0;  // The current pass, or the last one.
  Pass& Current() noexcept { return passes_[passIndex_]; }
  std::size_t chunkLength_ = 0;  // How many bytes of text chunk_ has.
  std::size_t chunkAt_ = 0;      // How many of those bytes the check has laid out.
  bool textEnded_ = false;
  // The state of reading the file.
  bool paragraphOpen_ = false;
  bool lineHasText_ = false;  // Whether the current line of the file has text.
  bool feedWaiting_ = false;  // Whether the setter must receive a line end before the next text.
  bool crWaiting_ = false;    // Whether the last byte was a carriage return that the check has not handled yet.
  std::uint16_t style_ = 0;
  // The time of the current paragraph so far, and the number of lines before
  // the paragraph. After the paragraph ends, Tick() compares its time with the
  // longest paragraph's, and records its bytes and lines if it took longer.
  // Tick() does this because only Tick() knows the time of the last step.
  std::uint64_t paragraphUs_ = 0;
  std::uint64_t paragraphLinesBefore_ = 0;
  bool paragraphDone_ = false;
  std::uint64_t lastParagraphBytes_ = 0;
  std::uint64_t lastParagraphLines_ = 0;
  std::uint64_t measuredBefore_ = 0;  // The face's count of measured bytes when the pass began.

  // The setter and its memory, for the difficult text and for the text on the
  // card.
  std::array<layout::LineBreaker::Node, kMostNodes> nodes_{};
  std::array<layout::ParagraphSetter::Record, kRecords> records_{};
  layout::ParagraphSetter setter_;
  layout::ParagraphSettings settings_;
  Lines lines_;
  bool timeEveryCall_ = false;
  Dearest* timing_ =
      nullptr;  // Where to record the time of each call. Null while the check lays out the text on the card.

  // Aligned to four bytes, and a multiple of four bytes long, so that a
  // device's card driver can read into them directly.
  alignas(4) std::array<std::uint8_t, kChunkBytes> fileBuffer_{};
  alignas(4) std::array<std::uint8_t, kChunkBytes> chunk_{};
  alignas(4) std::array<std::uint8_t, kTableBytes> table_{};
  core::BlockFile file_;
};

}  // namespace bn::checks

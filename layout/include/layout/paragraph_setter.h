#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "layout/hyphenator.h"
#include "layout/line_breaker.h"

namespace bn::layout {

// Measures text for ParagraphSetter, in any unit. docs/paragraph-setter.md
// (Measuring) explains why Measure() returns three widths for each piece.
class TextMeasure {
 public:
  // Announces text that the caller may measure soon, so that an implementation
  // can prepare its measurements in batches. The caller still passes every word
  // that it measures to Measure(), and may never measure this text.
  virtual void Prefetch(std::string_view, std::uint16_t) noexcept {}

  // Measures `text`, a word or a part of a word in one style, in pieces. `ends`
  // contains the offset of the end of each piece, in order, and the last is the
  // size of `text`. No piece ends inside a UTF-8 character. For each piece,
  // Measure() writes:
  //
  //   - `widths`: the width of the piece. The widths of any piece and all the
  //     pieces after it must add up to the width of their text by itself.
  //   - `hyphens`: how much wider a line is than the pieces on it if the line
  //     ends after this piece with a hyphen. This is the hyphen's width, plus
  //     any change in the width of the text before the hyphen.
  //   - `lineEnds`: how much wider the line is if it ends after this piece
  //     without a hyphen. The value is 0 if the line would be narrower than its
  //     pieces, and for the last piece.
  //
  // `widths` and `hyphens` are as long as `ends`. `lineEnds` is as long or
  // empty.
  virtual void Measure(std::string_view text, std::uint16_t style, std::span<const std::uint8_t> ends,
                       std::span<std::uint16_t> widths, std::span<std::uint16_t> hyphens,
                       std::span<std::uint16_t> lineEnds) noexcept = 0;
  // The same without `lineEnds`.
  void Measure(std::string_view text, std::uint16_t style, std::span<const std::uint8_t> ends,
               std::span<std::uint16_t> widths, std::span<std::uint16_t> hyphens) noexcept {
    Measure(text, style, ends, widths, hyphens, {});
  }
  // Returns the width of a space between two words.
  virtual std::uint16_t SpaceWidth(std::uint16_t style) noexcept = 0;

 protected:
  ~TextMeasure() = default;  // Never destroyed through the interface.
};

// A style of kPictureStyle or more represents an inline picture, and contains
// the picture's width in the measure's unit. A measure must use lower numbers
// for its own styles, and must treat a picture style as follows:
//
//   - Each byte is as wide as the picture, except a UTF-8 continuation byte,
//     which has no width.
//   - A hyphen or a line end after the picture adds nothing.
//   - A space is as wide as in style 0.
inline constexpr std::uint16_t kPictureStyle = 0x8000;
inline constexpr std::uint16_t kWidestPicture = 0x7FFF;

// Returns whether `style` represents a picture.
constexpr bool IsPictureStyle(std::uint16_t style) noexcept { return style >= kPictureStyle; }
// Returns the style for a picture of this width, or of kWidestPicture if it is
// wider.
constexpr std::uint16_t PictureStyle(std::uint16_t width) noexcept {
  return static_cast<std::uint16_t>(kPictureStyle | (width < kWidestPicture ? width : kWidestPicture));
}
// Returns the width of the picture that a style represents, or 0 for another
// style.
constexpr std::uint16_t PictureWidth(std::uint16_t style) noexcept {
  return IsPictureStyle(style) ? static_cast<std::uint16_t>(style - kPictureStyle) : std::uint16_t{0};
}

// One line of a paragraph. Offsets are in bytes from the start of the
// paragraph's text, across all its runs.
struct TextLine {
  // The text on the line is [begin, end), from the first character of its first
  // word to the last character of its last word. It can contain soft hyphens
  // and zero width spaces, which the code that draws the line must not show. In
  // an empty line, `begin` equals `end`.
  std::uint32_t begin = 0;
  std::uint32_t end = 0;
  // The width of the line's words and spaces, and of what the measure adds for
  // the line's end, such as a hyphen. It does not include `indent`.
  std::uint32_t width = 0;
  // The number of the line in the paragraph, from 0.
  std::uint32_t number = 0;
  // The number of gaps between words, which can be widened to justify the line.
  // Several spaces in a row count as one gap.
  std::uint16_t spaces = 0;
  // Whether the line shows a hyphen that is not in its text, because it ends at
  // a hyphenation point or a soft hyphen.
  bool hyphen = false;
  // Whether the line ends at a forced line end or at the end of a paragraph
  // that does not continue (ParagraphSetter::Finish()). Do not justify such a
  // line.
  bool last = false;
  // Whether the line is wider than allowed.
  bool overfull = false;
  // Whether the line ends inside a word or a number without a hyphen, because
  // the text was too wide. It is false beside a picture, and beside a character
  // of a script such as Chinese or Thai (docs/paragraph-setter.md, Stretches
  // that are too wide).
  bool cut = false;
  // The distance from the start of the line to its text
  // (ParagraphSettings::keepsIndent). It can be less than the width of the
  // spaces there.
  std::uint16_t indent = 0;
};

// Receives a paragraph's lines as the setter emits them.
class TextLineSink {
 public:
  // Receives the next line. It must not call the setter.
  virtual void OnLine(const TextLine& line) noexcept = 0;

 protected:
  ~TextLineSink() = default;  // Never destroyed through the interface.
};

// The state of laying out a paragraph.
enum class ParagraphStatus : std::uint8_t {
  kOk = 0,
  kNotStarted,  // Begin() has not been called, or the paragraph is finished.
  kNoMemory,    // There are too few nodes (LineBreaker::kMinNodes) or records (kMinRecords).
  kBadWidths,   // The breaker rejected the lines' widths.
};

// Returns the name of a status, for diagnostics: "ok", "not started", ...
const char* ParagraphStatusName(ParagraphStatus status) noexcept;

// The settings for one paragraph.
struct ParagraphSettings {
  // The maximum widths of the lines.
  LineWidths widths;
  // The additional cost of a line that ends with a hyphen, or inside an
  // address. To make a hyphen cost as much as a gap of a certain width at the
  // end of a line, use the square of that width.
  std::uint32_t hyphenPenalty = 0;
  // The additional costs of hyphens in a row and of a hyphen before a last
  // line. They apply only to lines with TextLine::hyphen.
  HyphenCosts hyphenCosts;
  // Whether spaces at the start of the paragraph or after a line feed indent
  // the line (TextLine::indent). Otherwise the setter drops them.
  bool keepsIndent = false;
};

// Lays out a paragraph's text in lines: finds the words, their hyphenation
// points, and their widths, and passes them to a LineBreaker.
// docs/paragraph-setter.md explains where a line may end.
//
// The text is UTF-8, in runs that each have a style. A style is a number that
// the setter passes to the TextMeasure. Only a picture style (kPictureStyle)
// has a meaning for the setter. Invalid UTF-8 is part of a word, and the setter
// passes it to the measure unchanged.
//
// For each paragraph, call Begin(), then AddText() until it has accepted all
// the text, and then Finish() until it returns true. Each call does a limited
// amount of work (MostWorkFor()). Any of them except Begin() can emit lines.
//
// The caller provides the memory. A paragraph can have any length, but if the
// memory runs out, the setter emits lines early, and they may be less even.
//
// Used by one task.
class ParagraphSetter final : private LineSink {
 public:
  // The data of one of the breaker's items, which the setter keeps until it
  // emits the item's line. The caller provides an array, and only the setter
  // uses its contents.
  struct Record {
    std::uint32_t value = 0;
  };

  // The fewest records that the setter accepts, and a good number to use with
  // LineBreaker::kUsualNodes. The setter needs more records than nodes, because
  // each place where a line could end comes with at least one box.
  static constexpr std::size_t kMinRecords = 64;
  static constexpr std::size_t kUsualRecords = 768;
  // The most bytes in a word: enough for the longest word that the hyphenator
  // accepts, with four bytes for each letter. The setter splits a longer word
  // into parts. Each part ends at the first character boundary at or after this
  // size.
  static constexpr std::size_t kMaxWordBytes = 4 * Hyphenator::kMaxLetters;
  // The most stretches of one style in a word. A style that occurs again counts
  // again. The setter also splits a word with more stretches.
  static constexpr std::size_t kMaxStyles = 8;
  // The most bytes in a paragraph. The setter drops the rest of the text.
  static constexpr std::uint32_t kMaxText = (1U << 29U) - 1U;
  // The penalty of a line end between two characters of a stretch that is too
  // wide. It is more than the square of a gap of 4,000.
  static constexpr std::uint32_t kLastResortPenalty = 1U << 24U;
  // The distance between the tab stops in an indentation, in spaces. This is
  // the default of CSS's `tab-size`.
  static constexpr std::uint32_t kTabStop = 8;
  // An indentation is at most 1/kIndentShare of the paragraph's narrowest line.
  static constexpr std::uint32_t kIndentShare = 2;

  // Returns whether the setter treats `ch` as a space between words. Code that
  // reads a line's text, such as LinePlacer, must use the same rule.
  static constexpr bool IsSpace(char ch) noexcept { return ch == ' ' || ch == '\t' || ch == '\r'; }

  // Returns the most work that one call can do with `records` records, for any
  // text. Work is the number of bytes that the setter reads, bytes that it
  // passes to the measure, and records that it reads to emit lines. A call
  // reads a word at most twice, and passes it to the measure at most once.
  //
  // The work of the hyphenator and the breaker is not included. A call passes
  // at most one word to the hyphenator, and at most one item to the breaker, or
  // makes the breaker settle lines once.
  static constexpr std::uint32_t MostWorkFor(std::size_t records) noexcept {
    return static_cast<std::uint32_t>((3 * kWordBufferBytes) + records);
  }

  // `nodes` is the working memory of the breaker, and `records` that of the
  // setter. Both must outlast this object.
  ParagraphSetter(std::span<LineBreaker::Node> nodes, std::span<Record> records) noexcept;

  ParagraphSetter(const ParagraphSetter&) = delete;
  ParagraphSetter& operator=(const ParagraphSetter&) = delete;
  ~ParagraphSetter() = default;

  // Starts a paragraph, and discards an unfinished one. `measure` and `sink`
  // must exist until Finish() returns true. The setter keeps the hyphenator
  // from UseHyphenator().
  [[nodiscard]] ParagraphStatus Begin(const ParagraphSettings& settings, TextMeasure& measure,
                                      TextLineSink& sink) noexcept;

  // Sets the hyphenator for the words that end after this call, or null for
  // none. Call this inside a paragraph if the language changes. The hyphenator
  // must exist until the setter no longer uses it.
  void UseHyphenator(Hyphenator* hyphenator) noexcept { hyphenator_ = hyphenator; }

  // Adds text in one style. Returns how many bytes the setter accepted. The
  // caller must pass the other bytes again. The result can be 0 while the
  // setter still works on earlier text. If no paragraph is in progress, the
  // setter ignores the text and returns its size.
  [[nodiscard]] std::size_t AddText(std::string_view text, std::uint16_t style) noexcept;

  // Ends the line, as a line feed does, but adds nothing to the text. Returns
  // false if the caller must call it again. At the start of a line, this
  // creates an empty line.
  [[nodiscard]] bool EndLine() noexcept;
  // Returns whether only spaces follow the last line end or the start of the
  // paragraph, so that EndLine() would create an empty line. Returns true if no
  // paragraph is in progress.
  bool AtLineStart() const noexcept { return status_ != ParagraphStatus::kOk || (lineStart_ && wordSize_ == 0); }

  // Returns whether the paragraph has only spaces so far. A line end makes this
  // false, even if the setter has not emitted the line yet.
  bool AtParagraphStart() const noexcept { return AtLineStart() && breaker_.Items() == 0; }

  // Ends the paragraph, and emits the remaining lines. Returns false if the
  // caller must call it again. Set `goesOn` if this text is only a part of a
  // longer paragraph, so that its final line is not a last line
  // (LineBreaker::Finish()).
  [[nodiscard]] bool Finish(bool goesOn = false) noexcept;

  ParagraphStatus Status() const noexcept { return status_; }
  // Returns how many bytes of text the setter has accepted for this paragraph.
  std::uint32_t Text() const noexcept { return at_; }
  // Returns the number of lines of this paragraph that the setter has emitted.
  std::uint32_t Lines() const noexcept { return breaker_.Lines(); }
  // Returns how many lines the setter ended only because one line used all the
  // records.
  std::uint32_t LinesCutShort() const noexcept { return linesCutShort_; }
  // Returns how many breaks with kLastResortPenalty the setter added. A line
  // need not end at any of them.
  std::uint32_t LastResortCuts() const noexcept { return lastResortCuts_; }
  // Returns how many words the setter passed to the hyphenator.
  std::uint32_t WordsAsked() const noexcept { return wordsAsked_; }
  // Returns the most work that one call has done on this paragraph
  // (MostWorkFor()).
  std::uint32_t MostWork() const noexcept { return mostWork_; }
  // Returns how many paragraphs the setter has begun since construction. If the
  // number has not changed, no other code has begun a paragraph.
  std::uint32_t Uses() const noexcept { return uses_; }
  // Returns the breaker, for its figures about the paragraph.
  const LineBreaker& Breaker() const noexcept { return breaker_; }

 private:
  // A word, and the rest of a character that begins before kMaxWordBytes.
  static constexpr std::size_t kWordBufferBytes = kMaxWordBytes + 3;
  // The most pieces of a word that the setter measures at once. It handles a
  // word with more pieces in several steps.
  static constexpr std::size_t kMaxPieces = 64;

  // The kind of place after a piece of a word.
  enum class After : std::uint8_t {
    kNothing,     // No line may end here. The style changes, or the word ends.
    kHyphen,      // A line that ends here shows a hyphen, at the hyphen penalty.
    kFree,        // A line may end here without a penalty.
    kAddress,     // A line may end here, without a hyphen but at the hyphen penalty.
    kLastResort,  // A line may end here at kLastResortPenalty.
  };

  // The kind of item that a record describes. kCut is a break at which a line
  // would cut a word (TextLine::cut). A kIndent record contains the width of an
  // indentation instead of an offset in the text. An indentation is a box for
  // the breaker, and the next item is always a box of the line's first word.
  enum class Kind : std::uint8_t { kBox = 0, kSpace = 1, kHyphen = 2, kOther = 3, kCut = 4, kIndent = 5 };

  // The steps of Ready() when the records have run out, one in each call.
  enum class Room : std::uint8_t { kSettle, kEndLine, kGiveOut };

  // A piece of the current word: its bytes [begin, end), and its measurements
  // (TextMeasure::Measure()).
  struct Piece {
    std::uint8_t begin = 0;
    std::uint8_t end = 0;
    After after = After::kNothing;
    std::uint16_t width = 0;
    std::uint16_t hyphen = 0;
    std::uint16_t lineEnd = 0;
  };

  void OnLine(const Line& line) noexcept override;

  // Does one step of the work on a complete word. Returns false if there is
  // none.
  bool Step() noexcept;
  // Updates mostWork_ at the end of a call.
  void CallDone() noexcept;
  // Accepts bytes from `text` until a word is complete or a line ends. Returns
  // how many.
  std::size_t Gather(std::string_view text, std::uint16_t style) noexcept;
  // Marks the current word as complete. `cut` is whether the word has reached a
  // limit and its next part follows.
  void WordIsWhole(bool cut) noexcept;
  // Determines whether the current word is an address, and passes the word to
  // the hyphenator if it may be hyphenated.
  void AskHyphenator() noexcept;
  // Finds and measures the next pieces of the current word.
  void PreparePieces() noexcept;
  // Finds the end of the piece that begins at byte `from` of the word, the
  // start of the next piece, and the kind of place between them.
  void NextCut(std::size_t from, std::size_t& end, std::size_t& next, After& after) noexcept;
  // Returns whether the current word is an address in which a line may end
  // before byte `at` (docs/paragraph-setter.md, Addresses).
  bool AddressBreakAt(std::size_t at) const noexcept;
  // Measures the pieces [first, end), which must be adjacent and in one style.
  void MeasurePieces(std::size_t first, std::size_t end) noexcept;
  // Adds the next item of the current word to the breaker.
  void FeedWord() noexcept;
  // Adds the first character of `piece` to the breaker, or only a break if the
  // character is wider than `room` and a box of text follows the latest break.
  void FeedCharacterOf(Piece& piece, std::uint32_t room) noexcept;
  // Measures the first character of `piece` with its combining marks, and sets
  // `width`. Returns the offset in the word at which they end.
  std::size_t MeasureCharacterOf(const Piece& piece, std::uint16_t& width) noexcept;
  // Returns the width that an indentation must leave for the current word, which
  // is the first word of its line. This is the first of these widths that fits
  // on the narrowest line:
  //   - the word, or only its text before the first free break (After::kFree);
  //   - the text before its first break of any kind;
  //   - its first piece.
  // If none of them fits, or if the setter has split the word, the result is at
  // least the width of the first character. The function considers only the
  // pieces in pieces_.
  std::uint32_t FirstWordNeeds() noexcept;
  // Returns the style of byte `at` of the current word.
  std::uint16_t StyleAt(std::size_t at) const noexcept;
  // Returns whether a line that ends before byte `at` of the current word cuts
  // a word (TextLine::cut).
  bool CutsWordAt(std::size_t at) const noexcept;
  // Return whether a character is a picture or belongs to a script in
  // kBlocksWithoutSpaces. LinesEndFreelyAt() examines the character that begins
  // at byte `at` of the current word, and LinesEndFreelyBefore() the character
  // that ends there. A line that ends beside such a character cuts no word.
  bool LinesEndFreelyAt(std::size_t at) const noexcept;
  bool LinesEndFreelyBefore(std::size_t at) const noexcept;
  // Returns whether there are free records for one more item and for a line end
  // after it. If not, does one step to free records, and returns false.
  bool Ready() noexcept;

  // The Give functions add one item to the breaker, and its record. `at` is the
  // item's offset in the text.
  void GiveBox(std::uint16_t width, std::uint32_t at, std::uint32_t endAt) noexcept;
  void GiveSpace() noexcept;
  // Adds the line's indentation, within the limits of kIndentShare and
  // FirstWordNeeds().
  void GiveIndent() noexcept;
  // `hyphen` and `lineEnd` are the values of the piece before the break.
  void GiveBreak(After after, std::uint16_t hyphen, std::uint16_t lineEnd, std::uint32_t at) noexcept;
  void GiveLineEnd(std::uint32_t at) noexcept;
  void Remember(Kind kind, std::uint32_t at) noexcept;
  std::uint32_t PlaceOf(std::uint32_t item) const noexcept;
  Kind KindOf(std::uint32_t item) const noexcept;

  LineBreaker breaker_;
  std::span<Record> records_;
  TextMeasure* measure_ = nullptr;
  TextLineSink* sink_ = nullptr;
  Hyphenator* hyphenator_ = nullptr;
  ParagraphStatus status_ = ParagraphStatus::kNotStarted;
  std::uint32_t hyphenPenalty_ = 0;
  std::uint32_t narrowest_ = 0;  // The width of the paragraph's narrowest line.

  std::uint32_t at_ = 0;    // Bytes of text accepted so far.
  std::uint32_t work_ = 0;  // The work of the call in progress.
  std::uint32_t mostWork_ = 0;
  std::uint32_t uses_ = 0;
  std::uint32_t linesCutShort_ = 0;
  std::uint32_t lastResortCuts_ = 0;
  std::uint32_t wordsAsked_ = 0;

  // The state of the paragraph after the latest item for the breaker.
  std::uint32_t run_ = 0;      // The width since the latest place where a line could end.
  std::uint32_t boxEnd_ = 0;   // The offset in the text at which the latest box ends.
  bool afterBox_ = false;      // Whether the latest item is a box of text.
  bool lineStart_ = true;      // Whether no box of text follows the start or the latest line end.
  bool boxOnLine_ = false;     // The opposite of lineStart_.
  bool keepsIndent_ = false;   // ParagraphSettings::keepsIndent.
  bool indenting_ = false;     // Whether spaces at the start of the current line indent it.
  std::uint32_t indent_ = 0;   // The width of the indentation so far, or 0 after GiveIndent().
  Room room_ = Room::kSettle;  // The next step of Ready() if the records run out.

  // Spaces that the breaker does not have yet. The setter adds them as one item
  // when a word follows.
  bool spaceWaiting_ = false;
  std::uint32_t spaceWidth_ = 0;

  // The current word.
  std::array<char, kWordBufferBytes> word_{};
  std::size_t wordSize_ = 0;
  std::uint32_t wordAt_ = 0;  // The offset in the text at which it begins.
  bool wordWhole_ = false;    // Whether it is complete.
  bool wordCut_ = false;      // Whether it is a part of a split word, and another part follows.
  bool wordGoesOn_ = false;   // Whether it is a later part of a split word.
  bool wordAsked_ = false;    // Whether AskHyphenator() has run.
  bool letterSeen_ = false;   // Whether NextCut() has passed a character that is not a hyphen or a dash.
  bool address_ = false;      // Whether it is an address or a later part of one.
  bool breakFirst_ = false;   // Whether it is a later part of an address, and a line may end before it.
  // The range of the address in the word, without the punctuation around it. If
  // another part follows, the end is past the end of the word.
  std::size_t addressStart_ = 0;
  std::size_t addressEnd_ = 0;
  // The last two bytes of the previous part of a split word.
  char partLast_ = 0;
  char partBeforeLast_ = 0;
  bool partEndsFreely_ = false;  // LinesEndFreelyBefore() for the end of that part.
  // The first byte of each style in the word, and the style.
  std::array<std::uint8_t, kMaxStyles> styleFrom_{};
  std::array<std::uint16_t, kMaxStyles> styles_{};
  std::size_t styleCount_ = 0;
  // The style of the latest byte of a word. A continuation byte after it gets
  // the same style.
  std::uint16_t styleBefore_ = 0;
  // The word's hyphenation points (Hyphenator::Find()).
  std::array<std::uint8_t, Hyphenator::kMaxLetters> breaks_{};
  std::size_t breakCount_ = 0;
  std::size_t breakNext_ = 0;
  // The pieces that the setter has measured. Those from pieceNext_ are not with
  // the breaker yet.
  std::array<Piece, kMaxPieces> pieces_{};
  std::size_t pieceCount_ = 0;
  std::size_t pieceNext_ = 0;
  std::size_t piecesEnd_ = 0;     // The byte of the word at which the following pieces begin.
  bool pieceBoxed_ = false;       // Whether the breaker has the next piece, but not the break after it.
  bool byCharacters_ = false;     // Whether the setter adds the next piece one character at a time.
  bool breakBeforeRest_ = false;  // Whether a break must come before the rest of that piece.
};

}  // namespace bn::layout

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "layout/hyphenator.h"
#include "layout/line_breaker.h"

// Laying out a paragraph's text in lines.
//
// The line breaker chooses where lines end, and sees a paragraph only as
// widths. The setter sits between the breaker and the text. It accepts a
// paragraph's text as it arrives and finds the words. It queries where each
// word may be broken and how wide the word's pieces are, and passes all of
// that to the breaker. For each line that the breaker passes back, it
// reports which part of the paragraph's text is on the line.
//
// The text is UTF-8 and arrives in runs, each in a style: a number that
// means something to the code that measures text and nothing to the setter.
// A word may change style partway through. A character is in one style, the
// style its first byte arrived in. Where a run ends partway through a
// character, the setter puts the bytes that complete the character in that
// style, whatever the next run's style is. Places in the text are counted in
// bytes from the start of the paragraph, across all its runs.
//
// The setter queries a TextMeasure for how wide text is, in whatever unit the
// lines' widths are in. Nothing here knows about fonts or pixels.
//
// How the setter treats the text:
//
//   - A space or a tab is a place where a line may end. Several in a row
//     count as one space as wide as all of them together. The setter drops
//     the spaces at the start of the paragraph and the spaces after a forced
//     line end.
//   - In a paragraph that keeps its indentation (ParagraphSettings::
//     keepsIndent), as text that a book sets with its white space kept does,
//     those spaces are on no line either, but they move the line in. The
//     setter reports how far (TextLine::indent). A tab there reaches to the
//     next multiple of kTabStop spaces. A line has no indentation where the
//     breaker ended the one before, or a call to EndLine() did. The indentation
//     takes at most 1/kIndentShare of the narrowest line, and less where the
//     line's first word would otherwise not fit after it but fits on a line
//     by itself.
//   - A line feed is a forced line end. A carriage return is a space.
//   - Everything else is words: any other character, including a no-break
//     space, is part of the word it is in.
//   - A line may end inside a word where the hyphenator allows a break, at a
//     penalty, with a hyphen shown at the end of the line.
//   - A soft hyphen (U+00AD), which the book puts in the text, is such a
//     place as well. Except as that hyphen, it is never shown: it is on no
//     line, and the setter does not measure it. A word that has soft hyphens
//     is broken at them, and not where the hyphenator would have broken it.
//   - A line may end after a hyphen or a dash written in a word (U+002D,
//     U+2010, U+2012, U+2013, U+2014), with no penalty and nothing extra
//     shown. It may not end there after the hyphens and dashes that come
//     before the word's first other character, between two hyphens or
//     dashes, between a hyphen-minus and a figure, or where a word joiner
//     (U+2060) or U+FEFF follows immediately. Nor may it end there before
//     punctuation that ends a sentence or closes a bracket or a quotation
//     (. , ; : ! ? ) ] } > " ' and U+2019, U+201D, U+00BB), because no line
//     may begin with that punctuation (a question mark after a dash, or the
//     quotation mark that closes interrupted speech). A book puts a word
//     joiner where no line may end, for example on either side of the dash
//     between two years. A joiner prevents no other line end: a line may
//     still end at a space beside it.
//   - A line may end at a zero width space (U+200B) in the same way. The
//     zero width space is on no line either.
//   - The setter never breaks an address on the web or for e-mail with a
//     hyphen shown, except at a soft hyphen that the book put in it, and it
//     does not pass an address to the hyphenator. A line may end inside an
//     address where the Chicago Manual of Style states that a URL or an e-mail
//     address may be broken, at the penalty of a hyphen, with nothing extra
//     shown: after a colon, but not inside "://", and after a double slash;
//     before a single slash, a dot, a hyphen-minus, an underscore, a tilde,
//     a question mark, a number sign, a percent sign, a comma or an at sign,
//     so that the next line begins with that character and plainly
//     continues the address; and before or after an equals sign or an
//     ampersand. A line never ends at either end of the address: every break
//     has part of the address on both sides, and a line ends before a
//     character only if more of the address follows that character. An
//     address begins after the brackets and quotation marks that open its
//     word. It ends before the punctuation at the end of its word that
//     closes a bracket or a quotation or ends a sentence
//     (. , ; : ! ? ) ] } > " ' and U+2019, U+201D, U+00BB).
//     A word is an address if it has "://" with a letter before it; if it
//     begins with "www." followed by a letter or a figure; if it has an @
//     with a letter or a figure on either side and, after the @, a dot
//     followed by a letter; or if it is a domain name, from its start to its
//     end or to a slash. A domain name is a sequence of labels of letters,
//     figures and hyphens, with a dot between each two. Its next-to-last
//     label is two bytes or longer, and its last label is two to six
//     letters, either all lowercase or all uppercase. Letters and figures
//     are ASCII ones, and everywhere but in the last label, either case is
//     allowed. Brackets and quotation marks may open the word before an
//     address that has to be at the word's start. Punctuation that contains
//     no letter or figure may follow a domain name, including a period that
//     ends a sentence. When the setter splits a run of bytes too long to be
//     one word into parts, a later part is an address if the part before it
//     was. The same rule decides whether a line may end where the later part
//     begins, using the last bytes of the part before.
//   - Where a stretch with nowhere to end a line is wider than the
//     paragraph's narrowest line, a line may end between any two of its
//     characters, as a last resort. The setter then fills the lines that the
//     stretch runs over as it fills lines of words. It does the same where a
//     word may be broken and the narrowest line has no room for the hyphen:
//     a line may end there without one. So no line is too wide unless one
//     character is wider than a line.
//
// Bytes that are not UTF-8 are part of their word, and the setter passes
// them to the measure unchanged.
//
// A picture among the words reaches the setter as a byte of text in a style
// that stands for the picture (PictureStyle(), below), which the measure counts
// as the picture's width. The setter treats that style as any other: a picture
// beside letters is part of their word, and a line ends beside it only where a
// line could end beside a letter.
//
// What the setter does not do: put anything on a line but text; break lines by
// the rules of scripts that are written without spaces between words; or
// justify a line to its full width, though it reports what the code that does
// so needs.
//
// Its memory is the caller's: the breaker's nodes, and a 4-byte record for
// each of the paragraph's items that is not yet on a line passed to the
// sink. When the records run out, the setter calls the breaker's Settle() to
// emit lines early. If that frees no records, because one line holds more
// items than there are records, the setter ends the line at the current
// point in the text, as it ends a line at a forced line end.
//
// No call does much work, whatever the text. Each call looks at no more than
// a word's worth of bytes, passes the hyphenator one word at most, has the
// measure read no more than a word's worth of bytes, and passes the
// breaker one item at most, which may make the breaker emit lines:
// MostWorkFor(). So a paragraph takes many calls, and AddText() need not
// accept all the text it is offered.

namespace bn::layout {

// How wide text is.
class TextMeasure {
 public:
  // Optional lookahead for batching measurements. The caller still
  // submits every word to Measure and can end the page before this text.
  virtual void Prefetch(std::string_view, std::uint16_t) noexcept {}

  // Measures a stretch of text in one style: a word, or the part of a word
  // that is in that style. `ends` holds where the stretch is cut into
  // pieces: for each piece, in order, how many bytes of the stretch come
  // before the piece's end, so the last is the whole stretch. The measure
  // writes the width of each piece into `widths`, how much a hyphen shown
  // after each piece adds into `hyphens`, and how much ending a line after
  // each piece with nothing shown adds into `lineEnds`. The first two are as
  // long as `ends`; `lineEnds` is too, or empty where the caller needs none.
  //
  // The setter adds up the widths of the pieces that are on one line. A
  // stretch need not be as wide in two parts on two lines as it is whole: a
  // measure may move two letters closer together, or draw two letters as one
  // glyph, and can do neither with a line end between them. So the widths
  // must be those of the text from each cut onward: the widths of the pieces
  // from any one piece to the last add up to the width of the stretch from
  // that piece on, laid out by itself, which from the first piece is the
  // whole stretch. A piece's value in `hyphens` is how much wider a line
  // that ends after the piece, with a hyphen shown, is than the widths of the
  // pieces on it: the hyphen, plus whatever the text before the cut gains or
  // loses by being laid out with a hyphen after it instead of the text that
  // follows. A piece's value in `lineEnds` is the same for a line that ends
  // after the piece with nothing shown, as one may after a dash or inside an
  // address: whatever the text before the cut gains by being laid out with
  // nothing after it instead of the text that follows. It is never below
  // zero, so where the text would lose width, the setter counts such a line
  // as a little wider than it is drawn, and never as narrower. The value is 0
  // for the last piece. Every cut comes before the first byte of a character,
  // if the text is UTF-8.
  virtual void Measure(std::string_view text, std::uint16_t style, std::span<const std::uint8_t> ends,
                       std::span<std::uint16_t> widths, std::span<std::uint16_t> hyphens,
                       std::span<std::uint16_t> lineEnds) noexcept = 0;
  // Measures as above, for a caller that needs no `lineEnds`.
  void Measure(std::string_view text, std::uint16_t style, std::span<const std::uint8_t> ends,
               std::span<std::uint16_t> widths, std::span<std::uint16_t> hyphens) noexcept {
    Measure(text, style, ends, widths, hyphens, {});
  }
  // How wide a space between two words is.
  virtual std::uint16_t SpaceWidth(std::uint16_t style) noexcept = 0;

 protected:
  ~TextMeasure() = default;  // Never destroyed through the interface.
};

// The style numbers from kPictureStyle up stand for a picture among the
// words, and each carries the picture's width in the measure's unit: no more
// than kWidestPicture. In such a style, a measure counts every byte that does
// not continue a character as a picture that wide, and a byte that continues
// one as no width; a hyphen shown after a picture, or a line's end after it,
// adds nothing; and a space is as wide as in style 0. A measure's own styles
// are numbered below kPictureStyle.
inline constexpr std::uint16_t kPictureStyle = 0x8000;
inline constexpr std::uint16_t kWidestPicture = 0x7FFF;

// Whether `style` stands for a picture.
constexpr bool IsPictureStyle(std::uint16_t style) noexcept { return style >= kPictureStyle; }
// The style that stands for a picture `width` wide, or kWidestPicture wide
// where it is wider.
constexpr std::uint16_t PictureStyle(std::uint16_t width) noexcept {
  return static_cast<std::uint16_t>(kPictureStyle | (width < kWidestPicture ? width : kWidestPicture));
}
// The width that a style stands for: 0 for a style that is not a picture's.
constexpr std::uint16_t PictureWidth(std::uint16_t style) noexcept {
  return IsPictureStyle(style) ? static_cast<std::uint16_t>(style - kPictureStyle) : std::uint16_t{0};
}

// One line of a paragraph, as text.
struct TextLine {
  // The text on the line: from `begin` bytes into the paragraph up to, but
  // not including, `end`. It begins with the first character of its first
  // word and ends with the last character of its last word, so whatever the
  // line ended at (a space, a line feed, a soft hyphen) is not on it. A soft
  // hyphen or a zero width space inside the line is among its bytes, and the
  // code that draws the line must not show it. An empty line, which two line
  // feeds in a row make, has `begin` equal to `end`.
  std::uint32_t begin = 0;
  std::uint32_t end = 0;
  // How wide the line's contents are, as the measure reports: its words, the
  // spaces between them, and the hyphen if one is shown, as wide as the
  // measure reported a hyphen to be at that place. The indentation is not in
  // it.
  std::uint32_t width = 0;
  // Which line of the paragraph: 0 for the first.
  std::uint32_t number = 0;
  // How many places between words the line has: the places where it can be
  // stretched to make it as wide as the others. A run of spaces counts as one.
  std::uint16_t spaces = 0;
  // A hyphen is shown after the last character: the line ends where the
  // hyphenator, or a soft hyphen, allowed the word to be broken.
  bool hyphen = false;
  // It ends with the paragraph or at a forced line end.
  // Such a line is not justified to the full width when the others are.
  bool last = false;
  // It is wider than the line allows.
  bool overfull = false;
  // It ends inside a word, with no hyphen shown, because the word was too wide
  // for the paragraph's narrowest line and had no better place to end a line
  // there: the reader sees a word or a number in two pieces. A line that ends
  // beside a picture, or beside a character of a script whose lines may end
  // between any two characters, such as Chinese or Thai, cuts no word.
  bool cut = false;
  // How far in from the line's start its text begins: the width of the spaces
  // before its first word, in a paragraph that keeps its indentation
  // (ParagraphSettings::keepsIndent), and 0 in any other.
  std::uint16_t indent = 0;
};

// Receives a paragraph's lines as the setter emits them.
class TextLineSink {
 public:
  // Called for each line, in order. It must not call the setter.
  virtual void OnLine(const TextLine& line) noexcept = 0;

 protected:
  ~TextLineSink() = default;  // Never destroyed through the interface.
};

// The state of laying out a paragraph.
enum class ParagraphStatus : std::uint8_t {
  kOk = 0,
  kNotStarted,  // Begin() has not been called, or the paragraph is finished.
  kNoMemory,    // Fewer nodes than the breaker works with, or fewer records than kMinRecords.
  kBadWidths,   // The breaker rejected the lines' widths.
};

// The name of a status, for diagnostics: "ok", "not started", ...
const char* ParagraphStatusName(ParagraphStatus status) noexcept;

// The settings that a paragraph is laid out with.
struct ParagraphSettings {
  // How wide its lines may be.
  LineWidths widths;
  // What it costs to end a line inside a word with a hyphen, or inside an
  // address. A line costs the square of the space left on it, so this is the
  // square of the gap at the end of a line that is as bad as a hyphen. With
  // 0, the breaker breaks a word wherever that leaves the lines more even.
  // The larger the penalty, the wider a gap the breaker leaves rather than
  // break a word.
  std::uint32_t hyphenPenalty = 0;
  // What lines cost more where they end with hyphens in a row, or where the
  // line before a last line ends with a hyphen. Only a break where the setter
  // shows a hyphen counts: one that the hyphenator allows, or a soft hyphen.
  HyphenCosts hyphenCosts;
  // The spaces that begin the paragraph, or follow a line feed, are the line's
  // indentation.
  bool keepsIndent = false;
};

// Lays out one paragraph after another.
//
// Used by one task.
class ParagraphSetter final : private LineSink {
 public:
  // What the setter stores about an item until it emits the line that the
  // item is on. Only the setter uses it: the caller only provides an
  // array of them.
  struct Record {
    std::uint32_t value = 0;
  };

  // kMinRecords is the fewest records the setter works with, and
  // kUsualRecords a sensible number to use with LineBreaker::kUsualNodes:
  // each place where a line could end uses two items or more, the place
  // itself and what lies between it and the place before.
  static constexpr std::size_t kMinRecords = 64;
  static constexpr std::size_t kUsualRecords = 768;
  // The most bytes of a word that the setter handles as one word. It splits
  // a longer run of bytes with no space in it into parts of this many bytes.
  // It passes none of the parts to the hyphenator, and a line may end
  // between any two of their characters as a last resort. (The setter first
  // finishes a character that is in progress at this many bytes.) It equals
  // the most bytes that the hyphenator's longest word can have.
  static constexpr std::size_t kMaxWordBytes = 4 * Hyphenator::kMaxLetters;
  // The most styles one word may be in. The setter splits a word in more
  // styles into parts, as it splits a word that is too long.
  static constexpr std::size_t kMaxStyles = 8;
  // The most text a paragraph may have, in bytes. The setter drops any text
  // after that.
  static constexpr std::uint32_t kMaxText = (1U << 29U) - 1U;
  // The cost of ending a line at a place made as a last resort: more than
  // the square of any gap on a line 4,000 wide.
  static constexpr std::uint32_t kLastResortPenalty = 1U << 24U;
  // How many spaces apart the tab stops are in a line's indentation, as CSS's
  // `tab-size` has them at first.
  static constexpr std::uint32_t kTabStop = 8;
  // An indentation takes at most this part of the narrowest line: half. So a
  // deeply indented line keeps room for a word or two on the X4 at the largest
  // text size, where a line has about 20 characters of a monospace face.
  static constexpr std::uint32_t kIndentShare = 2;

  // Whether the setter treats `ch` as a space between words: a space, a tab
  // or a carriage return. No line begins with one. Code that passes a line's
  // text to something else, such as LinePlacer, uses this to agree with the
  // setter.
  static constexpr bool IsSpace(char ch) noexcept { return ch == ' ' || ch == '\t' || ch == '\r'; }

  // The most work one call does with `records` records, whatever the text.
  // Work is counted in bytes of text looked at, bytes passed to the measure,
  // and records visited for the lines that the setter emits. A call
  // looks at a word's worth of bytes twice at most and has the measure read
  // as many bytes once. It visits no more records than there are.
  //
  // This does not count the work of the hyphenator and the breaker, which
  // bound their own work: a call passes the hyphenator one word at most,
  // and either passes the breaker one item at most or has it settle lines once.
  static constexpr std::uint32_t MostWorkFor(std::size_t records) noexcept {
    return static_cast<std::uint32_t>((3 * kWordBufferBytes) + records);
  }

  // `nodes` is the breaker's working memory and `records` is the setter's.
  // The caller provides both.
  ParagraphSetter(std::span<LineBreaker::Node> nodes, std::span<Record> records) noexcept;

  ParagraphSetter(const ParagraphSetter&) = delete;
  ParagraphSetter& operator=(const ParagraphSetter&) = delete;
  ~ParagraphSetter() = default;

  // Starts a paragraph. The setter measures its text with `measure` and
  // passes its lines to `sink`. Both must stay alive until Finish() has
  // returned true. The setter abandons a paragraph that was in progress. The
  // hyphenator in use stays in use.
  [[nodiscard]] ParagraphStatus Begin(const ParagraphSettings& settings, TextMeasure& measure,
                                      TextLineSink& sink) noexcept;

  // The hyphenator for the words that end from now on: null for none. It
  // may be changed in the middle of a paragraph, where the text changes
  // language. It must stay alive while it is in use.
  void UseHyphenator(Hyphenator* hyphenator) noexcept { hyphenator_ = hyphenator; }

  // Passes the paragraph more text, in the style `style`. Returns how many
  // bytes of it the setter accepted, from its start. The caller must offer
  // the rest again. The setter may accept none, when it has work left over
  // from text it accepted before. It has accepted everything after a number
  // of calls that depends only on how much text there is. With no paragraph
  // begun, it accepts everything it is offered and does nothing with it.
  [[nodiscard]] std::size_t AddText(std::string_view text, std::uint16_t style) noexcept;

  // Ends the line at the current point in the text, as a line feed in the
  // text does, but without adding a byte to the text. Returns true when the
  // line is ended, and false if the caller must call again. At the start of a
  // line, it ends an empty line, as a second line feed in a row does.
  [[nodiscard]] bool EndLine() noexcept;
  // Whether nothing but spaces has come since the paragraph began or a line
  // was ended, so that EndLine() would end an empty line. True with no
  // paragraph begun.
  bool AtLineStart() const noexcept { return status_ != ParagraphStatus::kOk || (lineStart_ && wordSize_ == 0); }

  // Leading spaces leave the first line free. A line feed counts even
  // before the breaker has returned the line it ends.
  bool AtParagraphStart() const noexcept { return AtLineStart() && breaker_.Items() == 0; }

  // Ends the paragraph and emits every line not yet emitted. Returns true
  // when the paragraph is finished, and false if the caller must call again.
  // Pass `goesOn` when the paragraph continues after this text, to be laid
  // out separately (LineBreaker::Finish()): the breaker then chooses its last
  // line and emits it as it does any other line, and does not mark it last.
  [[nodiscard]] bool Finish(bool goesOn = false) noexcept;

  ParagraphStatus Status() const noexcept { return status_; }
  // How many bytes of the paragraph's text the setter has accepted so far.
  std::uint32_t Text() const noexcept { return at_; }
  // How many lines of this paragraph the setter has emitted.
  std::uint32_t Lines() const noexcept { return breaker_.Lines(); }
  // How many of them the setter ended at the current point in the text
  // because the records ran out.
  std::uint32_t LinesCutShort() const noexcept { return linesCutShort_; }
  // How many places to end a line the setter made as a last resort, whether
  // or not a line ended at them.
  std::uint32_t LastResortCuts() const noexcept { return lastResortCuts_; }
  // How many words the setter passed to the hyphenator.
  std::uint32_t WordsAsked() const noexcept { return wordsAsked_; }
  // The most work one call has done on this paragraph, counted as
  // MostWorkFor() counts it, and never more than MostWorkFor() returns.
  std::uint32_t MostWork() const noexcept { return mostWork_; }
  // The breaker, for what it reports about the paragraph: how many nodes it
  // used, and how many lines it emitted early or found too wide.
  const LineBreaker& Breaker() const noexcept { return breaker_; }

 private:
  // Room for a word, plus the rest of the character that was in progress
  // when the word reached kMaxWordBytes.
  static constexpr std::size_t kWordBufferBytes = kMaxWordBytes + 3;
  // The most pieces of a word that the setter measures and holds at once. It
  // processes a word with more pieces this many at a time.
  static constexpr std::size_t kMaxPieces = 64;

  // What follows a piece of a word.
  enum class After : std::uint8_t {
    kNothing,     // The next piece, or the end of the word: no line ends here.
    kHyphen,      // A line may end here, at a penalty, and shows a hyphen if it does.
    kFree,        // A line may end here with no penalty and nothing extra shown.
    kAddress,     // A line may end here at a hyphen's penalty, with nothing extra shown.
    kLastResort,  // A line may end here if there is no other choice.
  };

  // What kind of item a record is for.
  // An indentation is a box too, whose record is its width, not a place. The
  // box of the line's first word always follows it.
  enum class Kind : std::uint8_t { kBox = 0, kSpace = 1, kHyphen = 2, kOther = 3, kCut = 4, kIndent = 5 };

  // What the setter does when the records have run out, one step per call.
  enum class Room : std::uint8_t { kSettle, kEndLine, kGiveOut };

  // One piece of a word: bytes `begin` up to `end` of it.
  struct Piece {
    std::uint8_t begin = 0;
    std::uint8_t end = 0;
    After after = After::kNothing;
    std::uint16_t width = 0;
    std::uint16_t hyphen = 0;   // How much a hyphen shown after it adds.
    std::uint16_t lineEnd = 0;  // How much ending a line after it, with nothing shown, adds.
  };

  void OnLine(const Line& line) noexcept override;

  // Does one step of the work left over from text already accepted. Returns
  // false if there was none.
  bool Step() noexcept;
  // Called when a call that did work ends: records its work if it is the
  // most so far.
  void CallDone() noexcept;
  // Accepts bytes from the front of `text` until a word is complete or a
  // line has ended, and returns how many.
  std::size_t Gather(std::string_view text, std::uint16_t style) noexcept;
  // Marks the current word complete: nothing more is added to it. `cut` is
  // true if that is because it could hold no more, and not because it ended.
  void WordIsWhole(bool cut) noexcept;
  // Scans the current word to find whether it is an address, and passes it
  // to the hyphenator if it is a word to hyphenate.
  void AskHyphenator() noexcept;
  // Finds and measures the next pieces of the current word.
  void PreparePieces() noexcept;
  // Where the piece that begins at byte `from` of the word ends, where the
  // next begins, and what comes between.
  void NextCut(std::size_t from, std::size_t& end, std::size_t& next, After& after) noexcept;
  // Whether the current word is an address in which a line may end before
  // its byte `at`, by the Chicago Manual of Style's rule (see above).
  bool AddressBreakAt(std::size_t at) const noexcept;
  // Has the measure write the widths of pieces `first` up to `end`, which
  // form one stretch of the word in one style.
  void MeasurePieces(std::size_t first, std::size_t end) noexcept;
  // Passes the breaker the next item of the current word, if there is one.
  void FeedWord() noexcept;
  // Passes the breaker the first character of `piece`, or a place to end a
  // line before it if it is wider than `room` and anything has come since
  // the latest such place.
  void FeedCharacterOf(Piece& piece, std::uint32_t room) noexcept;
  // Where the first character of `piece` ends, with a mark drawn over it; and
  // has the measure write how wide it is into `width`.
  std::size_t MeasureCharacterOf(const Piece& piece, std::uint16_t& width) noexcept;
  // How much of the narrowest line the current word, a line's first, needs
  // after the line's indentation: all of the word, as far as the first place
  // where a line may end freely, where that fits on a line; otherwise what
  // comes before the first place where a line may end; or else its first
  // piece, or its first character. Of a word that the setter processes in
  // parts, it counts the first part.
  std::uint32_t FirstWordNeeds() noexcept;
  // The style of byte `at` of the current word.
  std::uint16_t StyleAt(std::size_t at) const noexcept;
  // Whether a line that ends before byte `at` of the current word cuts a word
  // (TextLine::cut).
  bool CutsWordAt(std::size_t at) const noexcept;
  // Whether the character that begins at byte `at` of the current word, and
  // whether the one that ends before it, is a picture or belongs to a script
  // whose lines may end between any two characters: a line that ends on either
  // side of such a character cuts no word.
  bool LinesEndFreelyAt(std::size_t at) const noexcept;
  bool LinesEndFreelyBefore(std::size_t at) const noexcept;
  // Whether there is a record free for one more item, with one to spare. If
  // not, does one step of making room and returns false.
  bool Ready() noexcept;

  void GiveBox(std::uint16_t width, std::uint32_t at, std::uint32_t endAt) noexcept;
  void GiveSpace() noexcept;
  // Passes the breaker the line's indentation, no wider than leaves room for
  // the current word.
  void GiveIndent() noexcept;
  // `hyphen` is how much a hyphen shown there adds, for a place that shows one,
  // and `lineEnd` how much ending a line there adds, for a place that shows
  // nothing.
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
  std::uint32_t linesCutShort_ = 0;
  std::uint32_t lastResortCuts_ = 0;
  std::uint32_t wordsAsked_ = 0;

  // The state of the paragraph, as far as the setter has passed it to the
  // breaker.
  std::uint32_t run_ = 0;      // The width of what has come since the latest place a line could end.
  std::uint32_t boxEnd_ = 0;   // Where in the text the latest box ends.
  bool afterBox_ = false;      // The latest item was a box.
  bool lineStart_ = true;      // Nothing has come since the paragraph began or a line was ended.
  bool boxOnLine_ = false;     // A box has come since then.
  bool keepsIndent_ = false;   // ParagraphSettings::keepsIndent.
  bool indenting_ = false;     // The spaces at this line's start are its indentation,
  std::uint32_t indent_ = 0;   // which is this wide so far, until the breaker has it.
  Room room_ = Room::kSettle;  // The next step, if the records run out.

  // Spaces that the setter has accepted and not yet passed to the breaker.
  // They form one item, which the setter passes only once a word follows them.
  bool spaceWaiting_ = false;
  std::uint32_t spaceWidth_ = 0;

  // The current word.
  std::array<char, kWordBufferBytes> word_{};
  std::size_t wordSize_ = 0;
  std::uint32_t wordAt_ = 0;  // Where in the text it begins.
  bool wordWhole_ = false;    // It is complete: nothing more will be added to it.
  bool wordCut_ = false;      // It is complete only because it could hold no more.
  bool wordGoesOn_ = false;   // It is what follows such a cut: part of a longer run.
  bool wordAsked_ = false;    // AskHyphenator() has run on it.
  bool letterSeen_ = false;   // It has had a character that is neither a hyphen nor a dash.
  bool address_ = false;      // It is an address, or the rest of one that was cut.
  bool breakFirst_ = false;   // It is the rest of an address, and a line may end before it.
  // Where the address begins and ends in the word: after what opens the
  // word, and before the punctuation that ends a sentence after it. The end
  // is past the word's end if more of the run follows.
  std::size_t addressStart_ = 0;
  std::size_t addressEnd_ = 0;
  // The last two bytes of the part before, if the word is the rest of a run
  // cut into parts.
  char partLast_ = 0;
  char partBeforeLast_ = 0;
  bool partEndsFreely_ = false;  // LinesEndFreelyBefore() the end of that part.
  // Where its styles change: the first byte in each, and which style.
  std::array<std::uint8_t, kMaxStyles> styleFrom_{};
  std::array<std::uint16_t, kMaxStyles> styles_{};
  std::size_t styleCount_ = 0;
  // The style that the last byte of a word was accepted in. A byte that
  // continues that byte's character is in the same style.
  std::uint16_t styleBefore_ = 0;
  // Where the hyphenator would break it, as bytes before each break.
  std::array<std::uint8_t, Hyphenator::kMaxLetters> breaks_{};
  std::size_t breakCount_ = 0;
  std::size_t breakNext_ = 0;
  // The pieces that the setter has measured and not yet passed to the breaker.
  std::array<Piece, kMaxPieces> pieces_{};
  std::size_t pieceCount_ = 0;
  std::size_t pieceNext_ = 0;
  std::size_t piecesEnd_ = 0;     // The byte of the word the pieces after these begin at.
  bool pieceBoxed_ = false;       // The next piece has gone to the breaker, and what follows it has not.
  bool byCharacters_ = false;     // It is going to the breaker a character at a time.
  bool breakBeforeRest_ = false;  // One of its characters has gone, and a break comes before the next.
};

}  // namespace bn::layout

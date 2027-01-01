#include "layout/paragraph_setter.h"

#include <algorithm>
#include <array>
#include <utility>

#include "core/metrics.h"
#include "core/text.h"
#include "core/utf8.h"

namespace bn::layout {

namespace {

// Places to end a line made as a last resort, and lines ended at the current
// point in the text because the records ran out.
core::Counter wordsCut{"words_cut"};
core::Counter linesCutShort{"lines_cut_short"};

// A record is where in the text its item begins, with the kind of item in
// the three bits above.
constexpr std::uint32_t kKindShift = 29;
constexpr std::uint32_t kPlaceMask = (1U << kKindShift) - 1U;
static_assert(ParagraphSetter::kMaxText <= kPlaceMask);

constexpr std::uint32_t kWidestItem = 0xFFFF;

// The Unicode blocks of the scripts whose lines may end between any two
// characters, or that are written without spaces between words, so that no
// character shows where a line may end.
struct Block {
  std::uint32_t first = 0;
  std::uint32_t last = 0;
};
constexpr std::array<Block, 12> kBlocksWithoutSpaces = {{
    {.first = 0x0E00, .last = 0x109F},    // Thai, Lao, Tibetan and Burmese
    {.first = 0x1100, .last = 0x11FF},    // Korean letters
    {.first = 0x1780, .last = 0x17FF},    // Khmer
    {.first = 0x2E80, .last = 0xA4CF},    // Chinese, Japanese, Korean letters, and Yi
    {.first = 0xA960, .last = 0xA97F},    // More Korean letters
    {.first = 0xA980, .last = 0xA9FF},    // Javanese, and more Burmese
    {.first = 0xAA60, .last = 0xAA7F},    // More Burmese
    {.first = 0xAC00, .last = 0xD7FF},    // Korean syllables
    {.first = 0xF900, .last = 0xFAFF},    // More Chinese
    {.first = 0xFE30, .last = 0xFE4F},    // Forms for vertical Chinese and Japanese
    {.first = 0xFF00, .last = 0xFFEF},    // Full-width and half-width forms
    {.first = 0x20000, .last = 0x3FFFF},  // More Chinese
}};

constexpr bool WrittenWithoutSpaces(std::uint32_t character) noexcept {
  return character >= kBlocksWithoutSpaces.front().first &&
         std::ranges::any_of(kBlocksWithoutSpaces, [character](const Block& block) {
           return character >= block.first && character <= block.last;
         });
}

constexpr std::uint8_t Byte(char ch) noexcept { return static_cast<std::uint8_t>(ch); }

// The third byte of U+2010, U+2012, U+2013 or U+2014, whose first two are
// E2 80: a hyphen or a dash that a line may end after.
constexpr bool IsDashByte(std::uint8_t third) noexcept {
  return third == 0x90 || third == 0x92 || third == 0x93 || third == 0x94;
}

// How many bytes the hyphen or dash that begins `text` has: 0 if it begins
// with neither.
std::size_t DashAt(std::string_view text) noexcept {
  if (text.empty()) {
    return 0;
  }
  if (text[0] == '-') {
    return 1;
  }
  if (text.size() >= 3 && Byte(text[0]) == 0xE2 && Byte(text[1]) == 0x80 && IsDashByte(Byte(text[2]))) {
    return 3;
  }
  return 0;
}

// Whether `text` begins with a word joiner (U+2060) or U+FEFF, which a book
// puts where no line may end.
bool JoinerAt(std::string_view text) noexcept {
  if (text.size() < 3) {
    return false;
  }
  const std::uint8_t first = Byte(text[0]);
  const std::uint8_t second = Byte(text[1]);
  const std::uint8_t third = Byte(text[2]);
  return (first == 0xE2 && second == 0x81 && third == 0xA0) || (first == 0xEF && second == 0xBB && third == 0xBF);
}

// Whether `text` begins with a mark that is drawn over or under the letter
// before it (U+0300 to U+036F), which no cut should separate from that letter.
bool MarkAt(std::string_view text) noexcept {
  if (text.size() < 2) {
    return false;
  }
  const std::uint8_t first = Byte(text[0]);
  const std::uint8_t second = Byte(text[1]);
  return (first == 0xCC && second >= 0x80 && second <= 0xBF) || (first == 0xCD && second >= 0x80 && second <= 0xAF);
}

// How many bytes of punctuation that ends a sentence, or closes a bracket or
// a quotation, begin `text`: . , ; : ! ? ) ] } > " ' or U+2019, U+201D,
// U+00BB. 0 if none does. No line may begin with one, so no line ends after
// a dash that one follows. When a word that is an address ends with these,
// they are not part of the address.
std::size_t ClosingAt(std::string_view text) noexcept {
  if (text.empty()) {
    return 0;
  }
  const char ch = text[0];
  if (ch == '.' || ch == ',' || ch == ';' || ch == ':' || ch == '!' || ch == '?' || ch == ')' || ch == ']' ||
      ch == '}' || ch == '>' || ch == '"' || ch == '\'') {
    return 1;
  }
  if (text.size() >= 2 && Byte(text[0]) == 0xC2 && Byte(text[1]) == 0xBB) {
    return 2;
  }
  if (text.size() >= 3 && Byte(text[0]) == 0xE2 && Byte(text[1]) == 0x80 &&
      (Byte(text[2]) == 0x99 || Byte(text[2]) == 0x9D)) {
    return 3;
  }
  return 0;
}

// ---- Addresses ----

// Letters and figures are those of ASCII.
constexpr bool IsLetterOrFigure(char ch) noexcept { return core::IsAsciiLetter(ch) || core::IsAsciiDigit(ch); }

// How many bytes of a bracket or a quotation mark that opens a word begin
// `text`: ( [ < " ' or U+2018, U+201C, U+00AB. 0 if none does.
std::size_t OpeningAt(std::string_view text) noexcept {
  if (text.empty()) {
    return 0;
  }
  const char ch = text[0];
  if (ch == '(' || ch == '[' || ch == '<' || ch == '"' || ch == '\'') {
    return 1;
  }
  if (text.size() >= 2 && Byte(text[0]) == 0xC2 && Byte(text[1]) == 0xAB) {
    return 2;
  }
  if (text.size() >= 3 && Byte(text[0]) == 0xE2 && Byte(text[1]) == 0x80 &&
      (Byte(text[2]) == 0x98 || Byte(text[2]) == 0x9C)) {
    return 3;
  }
  return 0;
}

// One label of a domain name, as far as the scan has read it.
struct Label {
  std::size_t bytes = 0;
  bool small = true;     // All its bytes are lowercase letters.
  bool capitals = true;  // All its bytes are uppercase letters.

  void Take(char ch) noexcept {
    ++bytes;
    small = small && core::IsAsciiSmall(ch);
    capitals = capitals && core::IsAsciiCapital(ch);
  }
  // Whether it can be the last label of a name: two to six letters, all
  // lowercase or all uppercase.
  bool CanBeLast() const noexcept { return bytes >= 2 && bytes <= 6 && (small || capitals); }
};

// What one scan of a word finds.
struct WordLook {
  bool softHyphen = false;
  bool address = false;
  // Where an address in it would begin and end: after the brackets and
  // quotation marks that open the word, and before the punctuation that
  // ends it.
  std::size_t start = 0;
  std::size_t end = 0;
};

// Scans `word` once, a byte at a time, for a soft hyphen and for whether it
// is an address (see the header). `begins` is false when the word is a part,
// other than the first, of a run of bytes too long to be one word. The scan
// then does not look for what has to be at the start of a word.
WordLook LookAt(std::string_view word, bool begins) noexcept {
  WordLook look;
  const std::size_t size = word.size();
  std::size_t from = 0;
  if (begins) {
    for (std::size_t opening = OpeningAt(word); opening != 0; opening = OpeningAt(core::Part(word, from, size))) {
      from += opening;
    }
  }
  look.start = from;
  look.end = from;
  std::size_t closingLeft = 0;  // Bytes of a closing character still to come.
  const std::string_view rest = core::Part(word, from, size);
  look.address = begins && rest.size() > 4 && core::AsciiLower(rest[0]) == 'w' && core::AsciiLower(rest[1]) == 'w' &&
                 core::AsciiLower(rest[2]) == 'w' && rest[3] == '.' && IsLetterOrFigure(rest[4]);

  // The domain name that the word begins with, if it begins with one: the
  // labels continue until a byte that is not a letter, figure, hyphen or
  // dot, and do not change after that.
  bool inName = begins;
  bool slashAfter = false;    // A slash follows the name.
  bool moreAfter = false;     // A letter or a figure follows the name, and no slash comes straight after it.
  bool labelMissing = false;  // A dot has come with no label before it.
  std::size_t dots = 0;
  Label label;
  Label previous;              // The label before the current one.
  std::size_t beforeThat = 0;  // The bytes of the one before that.

  bool atSeen = false;  // An @ with a letter or a figure on either side.
  for (std::size_t i = from; i < size; ++i) {
    const char ch = word[i];
    if (closingLeft != 0) {
      --closingLeft;
    } else if (const std::size_t closing = ClosingAt(core::Part(word, i, size)); closing != 0) {
      closingLeft = closing - 1;
    } else {
      look.end = i + 1;
    }
    if (inName) {
      if (IsLetterOrFigure(ch) || ch == '-') {
        label.Take(ch);
        continue;
      }
      if (ch == '.') {
        labelMissing = labelMissing || label.bytes == 0;
        beforeThat = previous.bytes;
        previous = label;
        label = {};
        ++dots;
        continue;
      }
      inName = false;
      slashAfter = ch == '/';
    } else {
      moreAfter = moreAfter || (!slashAfter && IsLetterOrFigure(ch));
    }
    const char before = i > 0 ? word[i - 1] : ' ';
    const char after = i + 1 < size ? word[i + 1] : ' ';
    look.softHyphen = look.softHyphen || (Byte(ch) == 0xC2 && Byte(after) == 0xAD);
    atSeen = atSeen || (ch == '@' && IsLetterOrFigure(before) && IsLetterOrFigure(after));
    // "://" after a letter, or a dot that a letter follows after such an @.
    const bool scheme = ch == ':' && core::IsAsciiLetter(before) && after == '/' && i + 2 < size && word[i + 2] == '/';
    look.address = look.address || scheme || (ch == '.' && atSeen && core::IsAsciiLetter(after));
  }
  // A dot that the name ends with belongs to a sentence, not to the name.
  const bool endsWithDot = label.bytes == 0;
  const Label& last = endsWithDot ? previous : label;
  const std::size_t lastButOne = endsWithDot ? beforeThat : previous.bytes;
  const bool named =
      !labelMissing && !moreAfter && dots >= (endsWithDot ? 2U : 1U) && last.CanBeLast() && lastButOne >= 2;
  look.address = look.address || named;
  return look;
}

}  // namespace

const char* ParagraphStatusName(ParagraphStatus status) noexcept {
  switch (status) {
    case ParagraphStatus::kOk:
      return "ok";
    case ParagraphStatus::kNotStarted:
      return "not started";
    case ParagraphStatus::kNoMemory:
      return "no memory";
    case ParagraphStatus::kBadWidths:
      return "bad widths";
  }
  return "unknown";
}

ParagraphSetter::ParagraphSetter(std::span<LineBreaker::Node> nodes, std::span<Record> records) noexcept
    : breaker_(nodes), records_(records) {}

ParagraphStatus ParagraphSetter::Begin(const ParagraphSettings& settings, TextMeasure& measure,
                                       TextLineSink& sink) noexcept {
  status_ = ParagraphStatus::kNoMemory;
  if (records_.size() < kMinRecords) {
    return status_;
  }
  const BreakStatus begun = breaker_.Begin(settings.widths, *this, settings.hyphenCosts);
  if (begun != BreakStatus::kOk) {
    status_ = begun == BreakStatus::kNoMemory ? ParagraphStatus::kNoMemory : ParagraphStatus::kBadWidths;
    return status_;
  }
  measure_ = &measure;
  sink_ = &sink;
  hyphenPenalty_ = settings.hyphenPenalty;
  narrowest_ = settings.widths.rest;
  for (const std::uint16_t width : settings.widths.first) {
    narrowest_ = std::min<std::uint32_t>(narrowest_, width);
  }

  at_ = 0;
  work_ = 0;
  mostWork_ = 0;
  linesCutShort_ = 0;
  lastResortCuts_ = 0;
  wordsAsked_ = 0;
  run_ = 0;
  boxEnd_ = 0;
  afterBox_ = false;
  lineStart_ = true;
  boxOnLine_ = false;
  keepsIndent_ = settings.keepsIndent;
  indenting_ = keepsIndent_;
  indent_ = 0;
  room_ = Room::kSettle;
  spaceWaiting_ = false;
  wordSize_ = 0;
  wordWhole_ = false;
  wordCut_ = false;
  wordGoesOn_ = false;
  address_ = false;
  breakFirst_ = false;
  status_ = ParagraphStatus::kOk;
  return status_;
}

void ParagraphSetter::CallDone() noexcept { mostWork_ = std::max(mostWork_, work_); }

std::size_t ParagraphSetter::AddText(std::string_view text, std::uint16_t style) noexcept {
  if (status_ != ParagraphStatus::kOk) {
    return text.size();
  }
  work_ = 0;
  std::size_t taken = 0;
  if (!Step()) {
    taken = Gather(text, style);
  }
  CallDone();
  return taken;
}

bool ParagraphSetter::EndLine() noexcept {
  if (status_ != ParagraphStatus::kOk) {
    return true;
  }
  work_ = 0;
  if (wordSize_ != 0 && !wordWhole_) {
    WordIsWhole(false);
  }
  bool done = false;
  if (!Step() && Ready()) {
    GiveLineEnd(at_);
    // The text writes no line end here, so spaces that come now begin no line
    // of the text.
    indenting_ = false;
    wordGoesOn_ = false;
    done = true;
  }
  CallDone();
  return done;
}

bool ParagraphSetter::Finish(bool goesOn) noexcept {
  if (status_ != ParagraphStatus::kOk) {
    return true;
  }
  work_ = 0;
  if (wordSize_ != 0 && !wordWhole_) {
    WordIsWhole(false);
  }
  bool done = false;
  if (!Step()) {
    // Spaces that nothing followed are on no line.
    (void)breaker_.Finish(goesOn);
    status_ = ParagraphStatus::kNotStarted;
    done = true;
  }
  CallDone();
  return done;
}

// ---- Accepting text ----

std::size_t ParagraphSetter::Gather(std::string_view text, std::uint16_t style) noexcept {
  std::size_t taken = 0;
  while (taken < text.size() && taken < kWordBufferBytes) {
    if (at_ >= kMaxText) {
      // The setter accepts no more text. A word in progress ends here.
      if (wordSize_ != 0) {
        WordIsWhole(false);
        return taken;
      }
      return text.size();
    }
    const char ch = text[taken];
    ++work_;
    if (IsSpace(ch) || ch == '\n') {
      if (wordSize_ != 0) {
        // The word has ended. It goes to the breaker before the setter
        // accepts the byte that ended it.
        WordIsWhole(false);
        break;
      }
      wordGoesOn_ = false;
      if (ch == '\n') {
        if (Ready()) {
          GiveLineEnd(at_);
          ++taken;
          ++at_;
        }
        break;
      }
      if (!lineStart_) {
        if (!spaceWaiting_) {
          spaceWaiting_ = true;
          spaceWidth_ = 0;
        }
        spaceWidth_ = std::min<std::uint32_t>(spaceWidth_ + measure_->SpaceWidth(style), kWidestItem);
      } else if (indenting_) {
        const std::uint32_t space = measure_->SpaceWidth(style);
        const std::uint32_t stop = kTabStop * space;
        indent_ = ch == '\t' && stop != 0 ? ((indent_ / stop) + 1) * stop : indent_ + space;
        indent_ = std::min(indent_, kWidestItem);
      }
      ++taken;
      ++at_;
      continue;
    }

    // A byte that continues a character is in the style of the byte before
    // it. So a word changes style only where a character begins, and the
    // setter never cuts a word in too many styles inside a character.
    const std::uint16_t styleHere =
        core::ContinuesCharacter(ch) && (wordSize_ != 0 || wordGoesOn_) ? styleBefore_ : style;
    if (wordSize_ == 0) {
      wordAt_ = at_;
      styleCount_ = 1;
      styleFrom_[0] = 0;
      styles_[0] = styleHere;
    } else if (styles_[styleCount_ - 1] != styleHere) {
      if (styleCount_ == kMaxStyles) {
        WordIsWhole(true);
        break;
      }
      styleFrom_[styleCount_] = static_cast<std::uint8_t>(wordSize_);
      styles_[styleCount_] = styleHere;
      ++styleCount_;
    }
    if (wordSize_ >= kMaxWordBytes && (!core::ContinuesCharacter(ch) || wordSize_ == kWordBufferBytes)) {
      WordIsWhole(true);
      break;
    }
    word_[wordSize_] = ch;
    ++wordSize_;
    styleBefore_ = styleHere;
    ++taken;
    ++at_;
  }
  return taken;
}

void ParagraphSetter::WordIsWhole(bool cut) noexcept {
  wordWhole_ = true;
  wordCut_ = cut;
  wordAsked_ = false;
  // In the part after a cut, the word's first character came long before.
  letterSeen_ = wordGoesOn_;
  breakCount_ = 0;
  breakNext_ = 0;
  pieceCount_ = 0;
  pieceNext_ = 0;
  piecesEnd_ = 0;
  pieceBoxed_ = false;
  breakBeforeRest_ = false;
  byCharacters_ = false;
  breakFirst_ = false;
}

// ---- The current word ----

bool ParagraphSetter::Step() noexcept {
  if (wordSize_ == 0 || !wordWhole_) {
    return false;
  }
  if (!wordAsked_) {
    AskHyphenator();
    PreparePieces();
    return true;
  }
  if (pieceNext_ < pieceCount_) {
    FeedWord();
    return true;
  }
  if (piecesEnd_ < wordSize_) {
    PreparePieces();
    return true;
  }
  // All of the word has gone to the breaker. If it was cut, the setter keeps
  // its last bytes, which the next part continues from.
  if (wordCut_) {
    partLast_ = word_[wordSize_ - 1];
    partBeforeLast_ = wordSize_ >= 2 ? word_[wordSize_ - 2] : '\0';
    partEndsFreely_ = LinesEndFreelyBefore(wordSize_);
  }
  wordGoesOn_ = wordCut_;
  wordSize_ = 0;
  wordWhole_ = false;
  wordCut_ = false;
  return false;
}

void ParagraphSetter::AskHyphenator() noexcept {
  wordAsked_ = true;
  const std::string_view word(word_.data(), wordSize_);
  work_ += static_cast<std::uint32_t>(wordSize_);
  const WordLook look = LookAt(word, !wordGoesOn_);
  const bool wasAddress = wordGoesOn_ && address_;
  address_ = look.address || wasAddress;
  addressStart_ = look.start;
  // In a part that more of the run follows, the address continues to the
  // part's end and past it.
  addressEnd_ = wordCut_ ? wordSize_ + 1 : look.end;
  // Whether a line may end where the rest of an address begins, judged by
  // its first bytes and the last bytes of the part before.
  breakFirst_ = wasAddress && AddressBreakAt(0);
  // Pass the hyphenator no part of a run longer than a word, no address, and
  // no word whose breaks the book marks with soft hyphens.
  if (hyphenator_ == nullptr || wordCut_ || wordGoesOn_ || address_ || look.softHyphen) {
    return;
  }
  breakCount_ = hyphenator_->Find(word, breaks_);
  ++wordsAsked_;
}

std::uint16_t ParagraphSetter::StyleAt(std::size_t at) const noexcept {
  std::size_t which = 0;
  while (which + 1 < styleCount_ && styleFrom_[which + 1] <= at) {
    ++which;
  }
  return styles_[which];
}

bool ParagraphSetter::CutsWordAt(std::size_t at) const noexcept {
  // Before the first byte of the rest of a run comes the part before.
  const bool freelyBefore = at == 0 ? wordGoesOn_ && partEndsFreely_ : LinesEndFreelyBefore(at);
  return !freelyBefore && !LinesEndFreelyAt(at);
}

bool ParagraphSetter::LinesEndFreelyAt(std::size_t at) const noexcept {
  return at < wordSize_ && (IsPictureStyle(StyleAt(at)) ||
                            WrittenWithoutSpaces(core::CharacterAt({word_.data(), wordSize_}, at).codePoint));
}

bool ParagraphSetter::LinesEndFreelyBefore(std::size_t at) const noexcept {
  // A character has four bytes at most.
  for (std::size_t back = 1; back <= 4 && back <= at; ++back) {
    if (!core::ContinuesCharacter(word_[at - back])) {
      return LinesEndFreelyAt(at - back);
    }
  }
  return false;
}

void ParagraphSetter::NextCut(std::size_t from, std::size_t& end, std::size_t& next, After& after) noexcept {
  const std::string_view word(word_.data(), wordSize_);
  // The nearest break the hyphenator gave, and the nearest change of style:
  // the piece goes no further than either.
  while (breakNext_ < breakCount_ && breaks_[breakNext_] <= from) {
    ++breakNext_;
  }
  std::size_t stop = wordSize_;
  bool stopIsBreak = false;
  if (breakNext_ < breakCount_ && breaks_[breakNext_] < stop) {
    stop = breaks_[breakNext_];
    stopIsBreak = true;
  }
  for (std::size_t style = 1; style < styleCount_; ++style) {
    if (styleFrom_[style] > from) {
      if (styleFrom_[style] < stop) {
        stop = styleFrom_[style];
        stopIsBreak = false;
      }
      break;
    }
  }

  // Before that, a mark in the text itself may end the piece.
  std::size_t i = from;
  while (i < stop) {
    ++work_;
    if (i > from && AddressBreakAt(i)) {
      // Inside an address, where a line may end before this byte.
      end = i;
      next = i;
      after = After::kAddress;
      return;
    }
    const std::uint8_t byte = Byte(word[i]);
    if (byte == 0xC2 && i + 1 < wordSize_ && Byte(word[i + 1]) == 0xAD) {
      // A soft hyphen: the piece ends before it and the next begins after.
      end = i;
      next = i + 2;
      after = After::kHyphen;
      return;
    }
    if (byte == 0xE2 && i + 2 < wordSize_ && Byte(word[i + 1]) == 0x80 && Byte(word[i + 2]) == 0x8B) {
      // A zero width space, likewise.
      end = i;
      next = i + 3;
      after = After::kFree;
      return;
    }
    const std::size_t dash = DashAt(core::Part(word, i, wordSize_));
    if (dash == 0) {
      letterSeen_ = true;
      ++i;
      continue;
    }
    const std::size_t past = i + dash;
    if (past > stop) {
      break;
    }
    // A line may end after the dash only if the word has begun, something
    // follows that is neither another dash, nor a joiner, nor punctuation
    // that no line begins with (a question mark after a dash, or the
    // quotation mark that closes interrupted speech), the dash is not a
    // minus before a figure, and it is not a hyphen-minus in an address.
    const bool minusBeforeFigure = dash == 1 && past < wordSize_ && word[past] >= '0' && word[past] <= '9';
    const std::string_view rest = core::Part(word, past, wordSize_);
    const bool follows = past < wordSize_ && DashAt(rest) == 0 && !JoinerAt(rest) && ClosingAt(rest) == 0;
    if (letterSeen_ && follows && !minusBeforeFigure && (!address_ || dash != 1)) {
      end = past;
      next = past;
      after = After::kFree;
      return;
    }
    i = past;
  }
  end = stop;
  next = stop;
  if (stopIsBreak) {
    after = After::kHyphen;
  } else {
    // Where the style changes, an address may have a place to end a line.
    after = AddressBreakAt(stop) ? After::kAddress : After::kNothing;
  }
}

bool ParagraphSetter::AddressBreakAt(std::size_t at) const noexcept {
  // The place must have address on both sides. Only the rest of an address
  // that was cut is ever checked at its first byte.
  if (!address_ || at >= wordSize_ || at >= addressEnd_ || (at != 0 && at <= addressStart_)) {
    return false;
  }
  const char ch = word_[at];
  const char next = at + 1 < wordSize_ ? word_[at + 1] : '\0';
  // Before the first bytes of the rest of a run come the last bytes of the
  // part before.
  const char last = wordGoesOn_ ? partLast_ : '\0';
  const char lastButOne = wordGoesOn_ ? partBeforeLast_ : '\0';
  const char before = at >= 1 ? word_[at - 1] : last;
  const char beforeThat = at >= 2 ? word_[at - 2] : (at == 1 ? last : lastButOne);
  // Before a single slash, a dot, a hyphen-minus, an underscore, a tilde, a
  // question mark, a number sign, a percent sign, a comma, an at sign, an
  // equals sign or an ampersand, where more of the address follows it.
  const bool single = ch == '/' && before != '/' && next != '/';
  const bool beforeIt = single || ch == '.' || ch == '-' || ch == '_' || ch == '~' || ch == '?' || ch == '#' ||
                        ch == '%' || ch == ',' || ch == '@' || ch == '=' || ch == '&';
  if (beforeIt && at + 1 < addressEnd_) {
    return true;
  }
  // After a colon that is not of "://", after a double slash, and after an
  // equals sign or an ampersand.
  const bool slashes = before == '/' && beforeThat == '/' && ch != '/';
  return (before == ':' && (ch != '/' || next != '/')) || slashes || before == '=' || before == '&';
}

void ParagraphSetter::PreparePieces() noexcept {
  pieceCount_ = 0;
  pieceNext_ = 0;
  pieceBoxed_ = false;
  breakBeforeRest_ = false;
  byCharacters_ = false;
  std::size_t from = piecesEnd_;
  while (from < wordSize_ && pieceCount_ < kMaxPieces) {
    std::size_t end = from;
    std::size_t next = from;
    After after = After::kNothing;
    NextCut(from, end, next, after);
    if (end > from) {
      Piece& piece = pieces_[pieceCount_];
      piece.begin = static_cast<std::uint8_t>(from);
      piece.end = static_cast<std::uint8_t>(end);
      piece.after = after;
      piece.width = 0;
      piece.hyphen = 0;
      piece.lineEnd = 0;
      ++pieceCount_;
    } else if (pieceCount_ != 0 && pieces_[pieceCount_ - 1].after == After::kNothing) {
      // A mark straight after a change of style: it follows the piece
      // before.
      pieces_[pieceCount_ - 1].after = after;
    }
    // A cut always moves on, but nothing here depends on that.
    from = std::max(next, from + 1);
  }
  piecesEnd_ = std::min(from, wordSize_);

  // The setter measures each stretch of pieces that lie end to end in one
  // style as one stretch.
  for (std::size_t first = 0; first < pieceCount_;) {
    const std::uint16_t style = StyleAt(pieces_[first].begin);
    std::size_t end = first + 1;
    while (end < pieceCount_ && pieces_[end].begin == pieces_[end - 1].end && StyleAt(pieces_[end].begin) == style) {
      ++end;
    }
    MeasurePieces(first, end);
    first = end;
  }
}

void ParagraphSetter::MeasurePieces(std::size_t first, std::size_t end) noexcept {
  std::array<std::uint8_t, kMaxPieces> ends{};
  std::array<std::uint16_t, kMaxPieces> widths{};
  std::array<std::uint16_t, kMaxPieces> hyphens{};
  std::array<std::uint16_t, kMaxPieces> lineEnds{};
  const std::size_t count = end - first;
  const std::size_t base = pieces_[first].begin;
  for (std::size_t i = 0; i < count; ++i) {
    ends[i] = static_cast<std::uint8_t>(pieces_[first + i].end - base);
  }
  const std::string_view text = core::Part({word_.data(), wordSize_}, base, pieces_[end - 1].end);
  work_ += static_cast<std::uint32_t>(text.size());
  measure_->Measure(text, StyleAt(base), std::span<const std::uint8_t>(ends).first(count),
                    std::span<std::uint16_t>(widths).first(count), std::span<std::uint16_t>(hyphens).first(count),
                    std::span<std::uint16_t>(lineEnds).first(count));
  for (std::size_t i = 0; i < count; ++i) {
    pieces_[first + i].width = widths[i];
    pieces_[first + i].hyphen = hyphens[i];
    pieces_[first + i].lineEnd = lineEnds[i];
  }
}

void ParagraphSetter::FeedWord() noexcept {
  // Pass the breaker one item, or make room in the records. A piece that
  // nothing follows needs no item after it, and the loop moves on to the
  // next piece.
  while (pieceNext_ < pieceCount_) {
    Piece& piece = pieces_[pieceNext_];
    const std::uint32_t begins = wordAt_ + piece.begin;

    if (breakFirst_) {
      // The rest of an address may begin a line.
      if (Ready()) {
        GiveBreak(After::kAddress, 0, 0, begins);
        breakFirst_ = false;
      }
      return;
    }

    if (breakBeforeRest_) {
      // The piece is going a character at a time. A line may end before its
      // next character.
      if (Ready()) {
        GiveBreak(After::kLastResort, 0, 0, begins);
        breakBeforeRest_ = false;
      }
      return;
    }

    if (pieceBoxed_) {
      // The piece has gone to the breaker. Next comes what follows it.
      if (piece.after != After::kNothing) {
        if (!Ready()) {
          return;
        }
        GiveBreak(piece.after, piece.hyphen, piece.lineEnd, wordAt_ + piece.end);
      }
      const bool gave = piece.after != After::kNothing;
      pieceBoxed_ = false;
      ++pieceNext_;
      if (gave) {
        return;
      }
      continue;
    }

    if (!Ready()) {
      return;
    }
    if (spaceWaiting_) {
      GiveSpace();
      return;
    }
    if (indent_ != 0) {
      GiveIndent();
      return;
    }
    // The setter keeps a stretch with nowhere to end a line no wider than
    // the narrowest line.
    const std::uint32_t room = narrowest_ > run_ ? narrowest_ - run_ : 0;
    const bool whole = !byCharacters_ && !wordCut_ && !wordGoesOn_;
    if (whole && piece.width <= room) {
      GiveBox(piece.width, begins, wordAt_ + piece.end);
      pieceBoxed_ = true;
      return;
    }
    if (whole && afterBox_ && piece.width <= narrowest_) {
      // It would fit on a line of its own, but does not fit after what has
      // come since the latest place a line could end. That place is not
      // straight before it, so what is straight before it ends a stretch
      // that was measured by itself (a piece ends with no place to end a line
      // only where the style changes), and its width is already that of a
      // line that ends after it.
      GiveBreak(After::kLastResort, 0, 0, begins);
      return;
    }
    // It is wider than a line, or part of a run of bytes too long to be a
    // word. It goes to the breaker a character at a time, and a line may end
    // after any of its characters.
    byCharacters_ = true;
    FeedCharacterOf(piece, room);
    return;
  }
}

std::size_t ParagraphSetter::MeasureCharacterOf(const Piece& piece, std::uint16_t& width) noexcept {
  const std::string_view word(word_.data(), wordSize_);
  // The piece's first character: the bytes that continue it are part of it,
  // and so is a mark drawn over it.
  std::size_t to = piece.begin + 1U;
  while (to < piece.end) {
    if (core::ContinuesCharacter(word[to])) {
      ++to;
    } else if (MarkAt(core::Part(word, to, piece.end))) {
      to += 2;
    } else {
      break;
    }
  }
  const std::array<std::uint8_t, 1> ends = {static_cast<std::uint8_t>(to - piece.begin)};
  std::array<std::uint16_t, 1> widths{};
  std::array<std::uint16_t, 1> hyphens{};  // No hyphen is shown between characters.
  work_ += static_cast<std::uint32_t>(2 * (to - piece.begin));
  measure_->Measure(core::Part(word, piece.begin, to), StyleAt(piece.begin), ends, widths, hyphens);
  width = widths[0];
  return to;
}

void ParagraphSetter::FeedCharacterOf(Piece& piece, std::uint32_t room) noexcept {
  std::uint16_t width = 0;
  const std::size_t to = MeasureCharacterOf(piece, width);
  const std::uint32_t begins = wordAt_ + piece.begin;
  if (run_ != 0 && afterBox_ && width > room) {
    // It does not fit after what has come since the latest place a line
    // could end. Whatever comes straight before it, a character or a piece
    // that ends its stretch, was measured with nothing after it.
    GiveBreak(After::kLastResort, 0, 0, begins);
    return;
  }
  // With nothing before it but an indentation, after which no line may end, it
  // goes on a line however wide it is.
  GiveBox(width, begins, wordAt_ + static_cast<std::uint32_t>(to));
  if (to == piece.end) {
    pieceBoxed_ = true;
    byCharacters_ = false;
    return;
  }
  piece.begin = static_cast<std::uint8_t>(to);
  breakBeforeRest_ = true;
}

std::uint32_t ParagraphSetter::FirstWordNeeds() noexcept {
  const std::span<const Piece> pieces = std::span<const Piece>(pieces_).first(pieceCount_);
  std::uint32_t width = 0;
  std::uint32_t toFirstBreak = 0;
  for (const Piece& piece : pieces) {
    ++work_;
    width += piece.width;
    const std::uint32_t ended = width + (piece.after == After::kHyphen ? piece.hyphen : piece.lineEnd);
    if (piece.after != After::kNothing && toFirstBreak == 0) {
      toFirstBreak = ended;
    }
    if (piece.after == After::kFree) {
      width = ended;
      break;
    }
  }
  if (toFirstBreak == 0) {
    toFirstBreak = width;  // A line may end only after the word.
  }
  std::uint32_t needs = 0;
  for (const std::uint32_t part : {width, toFirstBreak, std::uint32_t{pieces.front().width}}) {
    if (part <= narrowest_) {
      needs = part;
      break;
    }
  }
  if (wordCut_ || wordGoesOn_ || needs == 0) {
    // The word goes to the breaker a character at a time, and the first
    // character by itself can be wider than it is among the others.
    std::uint16_t character = 0;
    static_cast<void>(MeasureCharacterOf(pieces.front(), character));
    needs = std::max<std::uint32_t>(needs, character);
  }
  return needs;
}

// ---- Items for the breaker ----

bool ParagraphSetter::Ready() noexcept {
  const std::uint32_t held = breaker_.Items() - breaker_.Pending();
  if (held + 1U < records_.size()) {
    room_ = Room::kSettle;
    return true;
  }
  // Every record but one is in use, and the setter keeps that one for a line
  // end.
  switch (room_) {
    case Room::kSettle: {
      const std::uint32_t pending = breaker_.Pending();
      breaker_.Settle(breaker_.Items());
      if (breaker_.Pending() == pending) {
        // Everything held would go on one line, so that line has to end here.
        room_ = Room::kEndLine;
      }
      break;
    }
    case Room::kEndLine:
      Remember(Kind::kOther, boxEnd_);
      breaker_.AddForcedBreak();
      ++linesCutShort_;
      linesCutShort.Add();
      spaceWaiting_ = false;
      run_ = 0;
      afterBox_ = false;
      lineStart_ = true;
      boxOnLine_ = false;
      room_ = Room::kGiveOut;
      break;
    case Room::kGiveOut:
      breaker_.Settle(breaker_.Items());
      room_ = Room::kSettle;
      break;
  }
  return false;
}

void ParagraphSetter::Remember(Kind kind, std::uint32_t at) noexcept {
  records_[breaker_.Items() % records_.size()].value =
      (std::min(at, kPlaceMask)) | (std::uint32_t{std::to_underlying(kind)} << kKindShift);
}

std::uint32_t ParagraphSetter::PlaceOf(std::uint32_t item) const noexcept {
  return records_[item % records_.size()].value & kPlaceMask;
}

ParagraphSetter::Kind ParagraphSetter::KindOf(std::uint32_t item) const noexcept {
  return static_cast<Kind>(records_[item % records_.size()].value >> kKindShift);
}

void ParagraphSetter::GiveBox(std::uint16_t width, std::uint32_t at, std::uint32_t endAt) noexcept {
  Remember(Kind::kBox, at);
  breaker_.AddBox(width);
  run_ += width;
  boxEnd_ = endAt;
  afterBox_ = true;
  lineStart_ = false;
  boxOnLine_ = true;
}

void ParagraphSetter::GiveSpace() noexcept {
  // A line that ends at it ends with the word before it.
  Remember(Kind::kSpace, boxEnd_);
  breaker_.AddSpace(static_cast<std::uint16_t>(spaceWidth_));
  spaceWaiting_ = false;
  run_ = 0;
  afterBox_ = false;
}

void ParagraphSetter::GiveIndent() noexcept {
  const std::uint32_t needs = FirstWordNeeds();
  const std::uint32_t room = narrowest_ > needs ? narrowest_ - needs : 0;
  const std::uint32_t width = std::min({indent_, narrowest_ / kIndentShare, room});
  indent_ = 0;
  if (width == 0) {
    return;
  }
  // No line may end between the indentation and the word, so the setter does
  // not count it as a box that a place to end a line may follow.
  Remember(Kind::kIndent, width);
  breaker_.AddBox(static_cast<std::uint16_t>(width));
  run_ += width;
}

void ParagraphSetter::GiveBreak(After after, std::uint16_t hyphen, std::uint16_t lineEnd, std::uint32_t at) noexcept {
  // The breaker gets no place to end a line unless a box comes before it.
  if (!afterBox_) {
    return;
  }
  if (after == After::kHyphen && run_ + hyphen > narrowest_) {
    // With the hyphen after it, what has come since the latest place to end
    // a line is too wide for the narrowest line. A line may end here without
    // a hyphen, as a last resort.
    after = After::kLastResort;
  }
  switch (after) {
    case After::kNothing:
      return;
    case After::kHyphen:
      Remember(Kind::kHyphen, at);
      breaker_.AddBreak(hyphen, hyphenPenalty_, true);
      break;
    // With nothing shown, a line that ends here is as wide as its pieces plus
    // what its last glyph gains by having nothing after it.
    case After::kFree:
      Remember(Kind::kOther, at);
      breaker_.AddBreak(lineEnd, 0);
      break;
    case After::kAddress:
      Remember(Kind::kOther, at);
      breaker_.AddBreak(lineEnd, hyphenPenalty_);
      break;
    case After::kLastResort:
      Remember(CutsWordAt(at - wordAt_) ? Kind::kCut : Kind::kOther, at);
      breaker_.AddBreak(lineEnd, kLastResortPenalty);
      ++lastResortCuts_;
      wordsCut.Add();
      break;
  }
  // A line that ends here holds no more than the narrowest line does.
  run_ = 0;
  afterBox_ = false;
}

void ParagraphSetter::GiveLineEnd(std::uint32_t at) noexcept {
  // The line ends with its last word: spaces before the line end are not on
  // it. An empty line is placed where the line end itself is.
  Remember(Kind::kOther, boxOnLine_ ? boxEnd_ : at);
  breaker_.AddForcedBreak();
  spaceWaiting_ = false;
  run_ = 0;
  afterBox_ = false;
  lineStart_ = true;
  boxOnLine_ = false;
  indenting_ = keepsIndent_;
  indent_ = 0;
}

// ---- Lines from the breaker ----

void ParagraphSetter::OnLine(const Line& line) noexcept {
  TextLine text;
  const bool atEnd = line.endItem >= breaker_.Items();
  const bool indented = line.firstItem < line.endItem && KindOf(line.firstItem) == Kind::kIndent;
  text.indent = indented ? static_cast<std::uint16_t>(PlaceOf(line.firstItem)) : std::uint16_t{0};
  text.begin = PlaceOf(line.firstItem + (indented ? 1U : 0U));
  // A line that ends with the paragraph ends with its last word.
  text.end = atEnd ? boxEnd_ : PlaceOf(line.endItem);
  text.width = line.width - text.indent;
  text.number = line.number;
  text.hyphen = !atEnd && KindOf(line.endItem) == Kind::kHyphen;
  text.last = line.last;
  text.overfull = line.overfull;
  text.cut = !atEnd && KindOf(line.endItem) == Kind::kCut;
  std::uint32_t spaces = 0;
  for (std::uint32_t item = line.firstItem; item < line.endItem; ++item) {
    spaces += KindOf(item) == Kind::kSpace ? 1U : 0U;
  }
  work_ += line.endItem - line.firstItem;
  text.spaces = static_cast<std::uint16_t>(std::min(spaces, kWidestItem));
  sink_->OnLine(text);
}

}  // namespace bn::layout

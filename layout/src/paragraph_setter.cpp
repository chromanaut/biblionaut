#include "layout/paragraph_setter.h"

#include <algorithm>
#include <array>
#include <utility>

#include "core/metrics.h"
#include "core/text.h"
#include "core/utf8.h"

namespace bn::layout {

namespace {

// The totals of LastResortCuts() and LinesCutShort() for all paragraphs.
core::Counter wordsCut{"words_cut"};
core::Counter linesCutShort{"lines_cut_short"};

// A record contains the item's offset in the text, or its width for
// Kind::kIndent, and the kind of item in the three bits above.
constexpr std::uint32_t kKindShift = 29;
constexpr std::uint32_t kPlaceMask = (1U << kKindShift) - 1U;
static_assert(ParagraphSetter::kMaxText <= kPlaceMask);

constexpr std::uint32_t kWidestItem = 0xFFFF;

// The Unicode blocks of scripts in which a line may end between any two
// characters, or that have no spaces between words.
struct Block {
  std::uint32_t first = 0;
  std::uint32_t last = 0;
};
constexpr std::array<Block, 12> kBlocksWithoutSpaces = {{
    {.first = 0x0E00, .last = 0x109F},    // Thai, Lao, Tibetan, and Burmese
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

// Returns whether `third` is the third byte of a hyphen or a dash after which a
// line may end: U+2010, U+2012, U+2013, or U+2014. The first two bytes are E2
// 80.
constexpr bool IsDashByte(std::uint8_t third) noexcept {
  return third == 0x90 || third == 0x92 || third == 0x93 || third == 0x94;
}

// Returns the size of the hyphen or dash at the start of `text`, or 0 if there
// is none.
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

// Returns whether `text` begins with a word joiner (U+2060) or U+FEFF, which
// books use to prevent a line break.
bool JoinerAt(std::string_view text) noexcept {
  if (text.size() < 3) {
    return false;
  }
  const std::uint8_t first = Byte(text[0]);
  const std::uint8_t second = Byte(text[1]);
  const std::uint8_t third = Byte(text[2]);
  return (first == 0xE2 && second == 0x81 && third == 0xA0) || (first == 0xEF && second == 0xBB && third == 0xBF);
}

// Returns whether `text` begins with a combining mark (U+0300 to U+036F), which
// must stay with the letter before it.
bool MarkAt(std::string_view text) noexcept {
  if (text.size() < 2) {
    return false;
  }
  const std::uint8_t first = Byte(text[0]);
  const std::uint8_t second = Byte(text[1]);
  return (first == 0xCC && second >= 0x80 && second <= 0xBF) || (first == 0xCD && second >= 0x80 && second <= 0xAF);
}

// Returns the size of the closing punctuation at the start of `text`, or 0 if
// there is none. The marks are . , ; : ! ? ) ] } > " ' and U+2019, U+201D, and
// U+00BB. No line may begin with one of them, and an address does not include
// them at its end.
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

constexpr bool IsLetterOrFigure(char ch) noexcept { return core::IsAsciiLetter(ch) || core::IsAsciiDigit(ch); }

// Returns the size of the opening bracket or quotation mark at the start of
// `text`, or 0 if there is none. The marks are ( [ < " ' and U+2018, U+201C,
// and U+00AB.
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

// The properties of a label of a domain name, which LookAt() updates for each
// of its bytes.
struct Label {
  std::size_t bytes = 0;
  bool small = true;     // Whether all bytes are lowercase letters.
  bool capitals = true;  // Whether all bytes are uppercase letters.

  void Take(char ch) noexcept {
    ++bytes;
    small = small && core::IsAsciiSmall(ch);
    capitals = capitals && core::IsAsciiCapital(ch);
  }
  // Returns whether it can be the last label of a name: two to six letters, all
  // lowercase or all uppercase.
  bool CanBeLast() const noexcept { return bytes >= 2 && bytes <= 6 && (small || capitals); }
};

// The results of LookAt().
struct WordLook {
  bool softHyphen = false;
  bool address = false;
  // The range of the word without the opening marks at its start and the
  // closing punctuation at its end. If the word is an address, this is the
  // address.
  std::size_t start = 0;
  std::size_t end = 0;
};

// Scans `word` once for a soft hyphen, and determines whether it is an address
// (docs/paragraph-setter.md, Addresses). `begins` is false for a later part of
// a split word. The scan then does not look for what only the start of a word
// can have: opening marks, "www.", and a domain name.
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
  std::size_t closingLeft = 0;  // The remaining bytes of a closing mark.
  const std::string_view rest = core::Part(word, from, size);
  look.address = begins && rest.size() > 4 && core::AsciiLower(rest[0]) == 'w' && core::AsciiLower(rest[1]) == 'w' &&
                 core::AsciiLower(rest[2]) == 'w' && rest[3] == '.' && IsLetterOrFigure(rest[4]);

  // The state of a domain name at the start of the word. The name ends at the
  // first byte that is not a letter, a digit, a hyphen, or a dot.
  bool inName = begins;
  bool slashAfter = false;    // Whether a slash directly follows the name.
  bool moreAfter = false;     // Whether there is a letter or a digit after the name, and not slashAfter.
  bool labelMissing = false;  // Whether there is a dot without a label before it.
  std::size_t dots = 0;
  Label label;
  Label previous;              // The label before `label`.
  std::size_t beforeThat = 0;  // The size of the label before `previous`.

  bool atSeen = false;  // Whether there is an @ between two letters or digits.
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
    // Whether this is the colon of a "://" after a letter.
    const bool scheme = ch == ':' && core::IsAsciiLetter(before) && after == '/' && i + 2 < size && word[i + 2] == '/';
    look.address = look.address || scheme || (ch == '.' && atSeen && core::IsAsciiLetter(after));
  }
  // A dot at the end of the name is the end of a sentence.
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
  ++uses_;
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
    // Spaces indent a line after a line feed, but not after EndLine().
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
    // The setter drops the spaces at the end of the paragraph.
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
      // The setter completes the word in progress, and then drops all text.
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
        // The word ends here. The setter adds it to the breaker before it
        // accepts this byte.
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

    // A continuation byte has the style of the byte before it, so neither a
    // change of style nor a split at kMaxStyles can be inside a character.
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
  // A later part of a split word is not at the start of the word, so a line may
  // end after a hyphen there.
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
  // The breaker has the whole word. If it is a part of a split word, the next
  // part needs the last bytes of this part.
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
  // If another part follows, the address continues after the end of this one.
  addressEnd_ = wordCut_ ? wordSize_ + 1 : look.end;
  breakFirst_ = wasAddress && AddressBreakAt(0);
  // The setter does not hyphenate a part of a split word, an address, or a word
  // in which the book marks the breaks with soft hyphens.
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
  // The character before the first byte is in the previous part of a split
  // word.
  const bool freelyBefore = at == 0 ? wordGoesOn_ && partEndsFreely_ : LinesEndFreelyBefore(at);
  return !freelyBefore && !LinesEndFreelyAt(at);
}

bool ParagraphSetter::LinesEndFreelyAt(std::size_t at) const noexcept {
  return at < wordSize_ && (IsPictureStyle(StyleAt(at)) ||
                            WrittenWithoutSpaces(core::CharacterAt({word_.data(), wordSize_}, at).codePoint));
}

bool ParagraphSetter::LinesEndFreelyBefore(std::size_t at) const noexcept {
  // A character has at most four bytes.
  for (std::size_t back = 1; back <= 4 && back <= at; ++back) {
    if (!core::ContinuesCharacter(word_[at - back])) {
      return LinesEndFreelyAt(at - back);
    }
  }
  return false;
}

void ParagraphSetter::NextCut(std::size_t from, std::size_t& end, std::size_t& next, After& after) noexcept {
  const std::string_view word(word_.data(), wordSize_);
  // The piece ends at the latest at the next hyphenation point or the next
  // change of style.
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

  // A break in the text itself can end the piece earlier.
  std::size_t i = from;
  while (i < stop) {
    ++work_;
    if (i > from && AddressBreakAt(i)) {
      end = i;
      next = i;
      after = After::kAddress;
      return;
    }
    const std::uint8_t byte = Byte(word[i]);
    if (byte == 0xC2 && i + 1 < wordSize_ && Byte(word[i + 1]) == 0xAD) {
      // A soft hyphen, which belongs to neither piece.
      end = i;
      next = i + 2;
      after = After::kHyphen;
      return;
    }
    if (byte == 0xE2 && i + 2 < wordSize_ && Byte(word[i + 1]) == 0x80 && Byte(word[i + 2]) == 0x8B) {
      // A zero width space, which belongs to neither piece.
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
    // docs/paragraph-setter.md (Line breaks inside a word) gives the reasons
    // for these conditions.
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
    // A change of style can be at a break of an address.
    after = AddressBreakAt(stop) ? After::kAddress : After::kNothing;
  }
}

bool ParagraphSetter::AddressBreakAt(std::size_t at) const noexcept {
  // Both sides of the break must contain a part of the address. `at` is 0 only
  // for a later part of a split address.
  if (!address_ || at >= wordSize_ || at >= addressEnd_ || (at != 0 && at <= addressStart_)) {
    return false;
  }
  const char ch = word_[at];
  const char next = at + 1 < wordSize_ ? word_[at + 1] : '\0';
  // The bytes before a later part of a split word are in the previous part.
  const char last = wordGoesOn_ ? partLast_ : '\0';
  const char lastButOne = wordGoesOn_ ? partBeforeLast_ : '\0';
  const char before = at >= 1 ? word_[at - 1] : last;
  const char beforeThat = at >= 2 ? word_[at - 2] : (at == 1 ? last : lastButOne);
  // A line may end before one of these characters if more of the address
  // follows the character.
  const bool single = ch == '/' && before != '/' && next != '/';
  const bool beforeIt = single || ch == '.' || ch == '-' || ch == '_' || ch == '~' || ch == '?' || ch == '#' ||
                        ch == '%' || ch == ',' || ch == '@' || ch == '=' || ch == '&';
  if (beforeIt && at + 1 < addressEnd_) {
    return true;
  }
  // A line may end after a colon that is not in "://", after a double slash,
  // and after an equals sign or an ampersand.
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
      // There is a soft hyphen or a zero width space directly after a change of
      // style, so the break belongs to the previous piece.
      pieces_[pieceCount_ - 1].after = after;
    }
    // NextCut() always advances, but this loop ends even if it does not.
    from = std::max(next, from + 1);
  }
  piecesEnd_ = std::min(from, wordSize_);

  // Measure adjacent pieces in one style together.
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
  // Each call adds at most one item, or does one step of Ready(). The loop
  // repeats only after a piece without a break, which needs no item after its
  // box.
  while (pieceNext_ < pieceCount_) {
    Piece& piece = pieces_[pieceNext_];
    const std::uint32_t begins = wordAt_ + piece.begin;

    if (breakFirst_) {
      // A line may end between the previous part of the address and this one.
      if (Ready()) {
        GiveBreak(After::kAddress, 0, 0, begins);
        breakFirst_ = false;
      }
      return;
    }

    if (breakBeforeRest_) {
      // The setter adds this piece one character at a time, and a line may end
      // before the next one.
      if (Ready()) {
        GiveBreak(After::kLastResort, 0, 0, begins);
        breakBeforeRest_ = false;
      }
      return;
    }

    if (pieceBoxed_) {
      // The breaker has the piece, and needs the break after it.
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
    // A stretch without a break must not be wider than the narrowest line.
    const std::uint32_t room = narrowest_ > run_ ? narrowest_ - run_ : 0;
    const bool whole = !byCharacters_ && !wordCut_ && !wordGoesOn_;
    if (whole && piece.width <= room) {
      GiveBox(piece.width, begins, wordAt_ + piece.end);
      pieceBoxed_ = true;
      return;
    }
    if (whole && afterBox_ && piece.width <= narrowest_) {
      // The piece fits on a line, but not together with the boxes since the
      // latest break. No break is directly before it, so the style changes
      // there. The text before it was therefore measured by itself, and a line
      // that ends there has no additional width.
      GiveBreak(After::kLastResort, 0, 0, begins);
      return;
    }
    // The piece is wider than a line, or is in a split word. Add it one
    // character at a time, with breaks between the characters.
    byCharacters_ = true;
    FeedCharacterOf(piece, room);
    return;
  }
}

std::size_t ParagraphSetter::MeasureCharacterOf(const Piece& piece, std::uint16_t& width) noexcept {
  const std::string_view word(word_.data(), wordSize_);
  // Include the continuation bytes of the character and its combining marks.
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
  std::array<std::uint16_t, 1> hyphens{};  // Unused: a break between characters shows no hyphen.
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
    // The character does not fit after the boxes since the latest break. The
    // text directly before it was measured by itself, so a line that ends there
    // has no additional width.
    GiveBreak(After::kLastResort, 0, 0, begins);
    return;
  }
  // If only an indentation is before the character, no line may end there, so
  // the character stays on this line even if it is too wide.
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
    toFirstBreak = width;  // The word has no breaks.
  }
  std::uint32_t needs = 0;
  for (const std::uint32_t part : {width, toFirstBreak, std::uint32_t{pieces.front().width}}) {
    if (part <= narrowest_) {
      needs = part;
      break;
    }
  }
  if (wordCut_ || wordGoesOn_ || needs == 0) {
    // The setter adds the word one character at a time, and the first character
    // can be wider by itself than beside the next one.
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
  // Only one record is free, which the setter reserves for a line end.
  switch (room_) {
    case Room::kSettle: {
      const std::uint32_t pending = breaker_.Pending();
      breaker_.Settle(breaker_.Items());
      if (breaker_.Pending() == pending) {
        // All the items are on one line, so the line must end here.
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
  // A line that ends at this space ends after the previous word.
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
  // afterBox_ stays false, because no line may end between the indentation and
  // the word.
  Remember(Kind::kIndent, width);
  breaker_.AddBox(static_cast<std::uint16_t>(width));
  run_ += width;
}

void ParagraphSetter::GiveBreak(After after, std::uint16_t hyphen, std::uint16_t lineEnd, std::uint32_t at) noexcept {
  // A break without a box before it would allow an empty line.
  if (!afterBox_) {
    return;
  }
  if (after == After::kHyphen && run_ + hyphen > narrowest_) {
    // The narrowest line has no room for the hyphen, so a line may end here
    // only without it.
    after = After::kLastResort;
  }
  switch (after) {
    case After::kNothing:
      return;
    case After::kHyphen:
      Remember(Kind::kHyphen, at);
      breaker_.AddBreak(hyphen, hyphenPenalty_, true);
      break;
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
  run_ = 0;
  afterBox_ = false;
}

void ParagraphSetter::GiveLineEnd(std::uint32_t at) noexcept {
  // The line ends after its last word, without the spaces that follow. An empty
  // line is at the offset of the line end.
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

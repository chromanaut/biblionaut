// The fuzz target for the paragraph setter (layout/paragraph_setter.h),
// which receives a book's text one paragraph at a time.
//
// The input:
//
//   byte 0   bits 0 to 2:  how wide the lines may be: one of eight widths,
//                          from 1 to 30,000
//            bit 3:        the paragraph's first two lines are narrower
//            bits 4 and 5: how much text the target offers in one call: all
//                          of it, or 1, 7 or 61 bytes
//            bit 6:        the setter has the least memory it works with,
//                          not the usual amount
//            bit 7:        there is a hyphenator
//   byte 1   bits 0 and 1: what a hyphen costs
//            bits 2 and 3: how the target measures text: every character 10
//                          wide; a made-up face; that face with each style
//                          wider than the one before; or with nothing
//                          having any width at all
//            bits 4 and 5: what lines that end with hyphens cost more, in a
//                          row and before a last line (HyphenCosts): one of
//                          four pairs of costs, from nothing to the most 32
//                          bits hold
//            bit 6:        a hyphen shown at a line's end, and a line that
//                          ends inside a word with nothing shown, are wider
//                          the further into the measured text they come
//            bit 7:        the styles 5, 6 and 7 stand for pictures of three
//                          widths, the last wider than any line. Each byte of
//                          a word in them is then the byte that the chapter
//                          pager passes for a picture
//
//   then the paragraph's text. A byte of 0 in it is not text: it requests a
//   line end there. Nor is a byte from 1 to 7: the target passes what
//   follows it in the style of that number.
//
// What must hold for any input:
//
//   - the setter finishes the paragraph in a number of calls that depends
//     only on the paragraph's length, and no call does more than
//     MostWorkFor() allows, passes the line breaker more than one item,
//     queries the hyphenator about more than one word, or has the measure
//     read more than a word's worth of bytes; nor does the breaker do more in a
//     call than LineBreaker::MostWorkFor() allows;
//   - the lines come in order, each a stretch of the text after the one
//     before, and the text that is on no line is spaces, line feeds, soft
//     hyphens and zero width spaces;
//   - a line begins and ends with part of a word, is as wide as its text
//     adds up to, has the number of places between words that it reports,
//     and reports that it is too wide exactly when it is. That width includes
//     what the measure adds at the place where the line ends. Where the setter
//     takes every word whole and in one go, and ends no line at a place where
//     nothing allows a break, the target knows which stretch of text the
//     setter had measured there, and expects exactly that. Elsewhere it
//     expects no more than the longest stretch can add;
//   - a line is too wide only when it holds one character that is wider
//     than a line, with nothing else on it that has any width, or where
//     its text fits and what ending it with nothing shown adds does not;
//   - the measure never receives a soft hyphen or a zero width space, or
//     pieces out of order. Where the text between the requested line ends
//     is whole characters, the measure never receives a piece that begins
//     inside a character, however many styles a character's bytes are split
//     across;
//   - a character takes the style of its first byte;
//   - no line ends after a hyphen or a dash that a word joiner or U+FEFF
//     follows, or that punctuation follows that ends a sentence or closes a
//     bracket or a quotation, unless the text requests a line end there or
//     an address allows a line to end before that punctuation. This holds
//     where the setter takes every word whole and ends no line at a place
//     where nothing allows a break (a stretch too wide for a line, or too
//     little memory). A joiner or a mark with a requested line end among its
//     bytes does not count: its word ends there;
//   - no line that ends inside an address shows a hyphen, except at a soft
//     hyphen. Where the setter takes every word whole and ends no line at a
//     place where nothing allows a break, a line ends inside an address only
//     where the Chicago Manual of Style allows an address to break, after a
//     dash that is not a hyphen-minus, or at a soft hyphen or a zero width
//     space. In the same case, a line that ends inside a word that is not
//     an address, and shows no hyphen, ends at one of those two or after a
//     hyphen or a dash. The target's own reading
//     (tests/support/address_reading.h) decides which words are addresses
//     and where they may break, with the words split where a line end is
//     requested;
//   - the lines are the same when the target offers all the text at once;
//   - laid out again with its indentation kept, the paragraph's lines hold to
//     all of the above but the last, with the indentation counted in how full
//     a line is and not in its width. A line has an indentation only where
//     nothing but spaces and marks comes before it since the text's start or a
//     line feed, and no line end is requested. It is no wider than those spaces, with
//     a tab stop every eight of them, or than half the paragraph's narrowest
//     line, and it is exactly the narrower of the two where the first word
//     fits after it.

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "address_reading.h"
#include "fuzz_support.h"
#include "hyphen_patterns.h"
#include "layout/chapter_pager.h"
#include "layout/hyphenator.h"
#include "layout/line_breaker.h"
#include "layout/paragraph_setter.h"
#include "text_measure.h"

namespace {

using bn::layout::Hyphenator;
using bn::layout::LineBreaker;
using bn::layout::ParagraphSetter;
using bn::layout::ParagraphSettings;
using bn::layout::ParagraphStatus;
using bn::layout::TextLine;
using bn::test::TestMeasure;

constexpr std::array<std::uint16_t, 8> kWidths = {1, 7, 40, 200, 480, 1760, 30000, 65};
constexpr std::array<std::size_t, 4> kAtATime = {0, 1, 7, 61};
constexpr std::array<std::uint32_t, 4> kPenalties = {0, 400, 12100, 0xFFFFFFFF};
constexpr std::array<bn::layout::HyphenCosts, 4> kHyphenCosts = {
    bn::layout::HyphenCosts{}, bn::layout::HyphenCosts{.inARow = 900, .beforeLastLine = 0},
    bn::layout::HyphenCosts{.inARow = 129600, .beforeLastLine = 129600},
    bn::layout::HyphenCosts{.inARow = 0xFFFFFFFF, .beforeLastLine = 0xFFFFFFFF}};

// How wide the pictures are that the last three styles stand for.
constexpr std::array<std::uint16_t, 3> kPictureWidths = {12, 90, bn::layout::kWidestPicture};
constexpr std::uint16_t kFirstPictureStyle = 5;
// The setter divides a word with fewer bytes than this in one go, however
// many places to end a line it has.
constexpr std::size_t kDividedInOneGo = 64;

constexpr std::string_view kSoftHyphen = "\xC2\xAD";
constexpr std::string_view kZeroWidthSpace = "\xE2\x80\x8B";
// The two joiners: U+2060, and U+FEFF, the zero width no-break space.
constexpr std::string_view kWordJoiner = "\xE2\x81\xA0";
constexpr std::string_view kNoBreakNothing = "\xEF\xBB\xBF";
// Punctuation that ends a sentence or closes a bracket or a quotation, which
// no line may begin with after a dash.
constexpr std::array<std::string_view, 15> kClosing = {
    ".", ",", ";", ":", "!", "?", ")", "]", "}", ">", "\"", "'", "\xE2\x80\x99", "\xE2\x80\x9D", "\xC2\xBB"};

// One part of a paragraph: some text in a style, or a requested line end,
// which is not a byte of the text.
struct Part {
  std::string text;
  std::uint16_t style = 0;
  bool endsLine = false;
};

// How the setter lays out a paragraph.
struct How {
  std::uint16_t width = 0;
  std::vector<std::uint16_t> first;
  std::uint32_t penalty = 0;
  bn::layout::HyphenCosts costs;
  std::size_t nodes = 0;
  std::size_t records = 0;
  Hyphenator* hyphenator = nullptr;
  bool keepsIndent = false;
};

class Kept final : public bn::layout::TextLineSink {
 public:
  void OnLine(const TextLine& line) noexcept override { lines.push_back(line); }

  std::vector<TextLine> lines;
};

// A language for the hyphenator, built once.
Hyphenator* Language() {
  static const std::vector<std::uint8_t> kTable =
      bn::test::PlainHyphenTable({"1a", "1e", "1i", "1o", "1u", "hy3ph", ".un1", "4m1p", "n2at", "a1b", "2bb"}, 2, 2);
  static Hyphenator hyphenator;
  static const bool kOpened = hyphenator.Open(kTable) == bn::layout::HyphenStatus::kOk;
  BN_FUZZ_CHECK(kOpened, "the table the target made was refused");
  return &hyphenator;
}

// Lays out the paragraph, offering `atATime` bytes of text in a call (0 for
// all of it), and checks every call against what one call may do. Sets
// `forced` to whether the setter ended a line where nothing allows a break:
// it cut a stretch too wide for a line between its characters, or it ended a
// line because it ran out of memory.
std::vector<TextLine> Set(const std::vector<Part>& parts, const How& how, std::size_t atATime, TestMeasure& measure,
                          std::size_t textBytes, bool& forced) {
  std::vector<LineBreaker::Node> nodes(how.nodes);
  std::vector<ParagraphSetter::Record> records(how.records);
  ParagraphSetter setter(nodes, records);
  Kept kept;
  setter.UseHyphenator(how.hyphenator);
  const ParagraphSettings settings{.widths = {.first = how.first, .rest = how.width},
                                   .hyphenPenalty = how.penalty,
                                   .hyphenCosts = how.costs,
                                   .keepsIndent = how.keepsIndent};
  BN_FUZZ_CHECK(setter.Begin(settings, measure, kept) == ParagraphStatus::kOk, "a paragraph could not be begun");

  // A few calls for every byte and every line end, and no more.
  const std::size_t callsAllowed = 64 + (16 * (textBytes + parts.size()));
  std::size_t calls = 0;
  std::uint32_t items = 0;
  std::uint32_t asked = 0;
  std::size_t measured = 0;
  const auto before = [&] {
    items = setter.Breaker().Items();
    asked = setter.WordsAsked();
    measured = measure.bytes;
  };
  const auto after = [&] {
    ++calls;
    BN_FUZZ_CHECK(calls <= callsAllowed, "a paragraph takes more calls than its length accounts for");
    BN_FUZZ_CHECK(setter.Breaker().Items() - items <= 1, "one call gave the breaker more than one item");
    BN_FUZZ_CHECK(setter.WordsAsked() - asked <= 1, "one call asked the hyphenator about more than one word");
    BN_FUZZ_CHECK(measure.bytes - measured <= ParagraphSetter::kMaxWordBytes + 3,
                  "one call had more than a word's worth of bytes measured");
  };

  for (const Part& part : parts) {
    if (part.endsLine) {
      bool ended = false;
      while (!ended) {
        before();
        ended = setter.EndLine();
        after();
      }
      continue;
    }
    std::string_view rest = part.text;
    while (!rest.empty()) {
      const std::string_view offered = atATime == 0 ? rest : rest.substr(0, atATime);
      before();
      const std::size_t taken = setter.AddText(offered, part.style);
      after();
      BN_FUZZ_CHECK(taken <= offered.size(), "more text was taken than was offered");
      rest.remove_prefix(taken);
    }
  }
  bool finished = false;
  while (!finished) {
    before();
    finished = setter.Finish();
    after();
  }

  BN_FUZZ_CHECK(setter.Text() == textBytes, "the setter's count of the text it took is not the text");
  BN_FUZZ_CHECK(setter.Lines() == kept.lines.size(), "the setter's count of its lines is not the lines it gave");
  BN_FUZZ_CHECK(setter.MostWork() <= ParagraphSetter::MostWorkFor(how.records),
                "one call did more work than a call may");
  BN_FUZZ_CHECK(setter.Breaker().MostWork() <= LineBreaker::MostWorkFor(how.nodes),
                "one call to the breaker did more work than a call may");
  forced = setter.LastResortCuts() != 0 || setter.LinesCutShort() != 0;
  return kept.lines;
}

bool IsBetweenWords(char ch) noexcept { return ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n'; }

// Returns `text` without the marks that are on no line and have no width.
std::string WithoutMarks(std::string text) {
  for (const std::string_view mark : {kSoftHyphen, kZeroWidthSpace}) {
    for (std::size_t at = text.find(mark); at != std::string::npos; at = text.find(mark, at)) {
      text.erase(at, mark.size());
    }
  }
  return text;
}

// Whether the text that is on no line may correctly be on none: spaces,
// line feeds and marks.
bool IsOnNoLine(const std::string& text, std::size_t from, std::size_t end) {
  const std::string left = WithoutMarks(text.substr(from, end - from));
  return std::ranges::all_of(left, IsBetweenWords);
}

// A word of the text, as the setter divides the text when it takes every
// word whole: the bytes between spaces and line feeds, split where a line
// end is requested.
struct WordOf {
  std::size_t begin = 0;
  std::size_t end = 0;
  bool address = false;
};

// What the measure adds to the width of a line that ends where this one does,
// inside the word `word`: for the hyphen, if one is shown, or for ending with
// nothing shown. The setter has each stretch of the word measured by itself
// that is in one style and has no soft hyphen or zero width space in it. It
// takes the bytes on the two sides of a requested line end as two words, so
// such a mark counts only where all its bytes are in this word.
std::uint32_t AddedAtTheEnd(const TextLine& line, const WordOf& word, const std::string& text,
                            const std::vector<std::uint16_t>& styles, const TestMeasure& measure) {
  const std::string_view wordText = std::string_view(text).substr(word.begin, word.end - word.begin);
  const std::uint16_t style = styles[line.end - 1U];
  std::size_t from = line.end - 1U;
  while (from > word.begin && styles[from - 1] == style &&
         !wordText.substr(0, from - word.begin).ends_with(kSoftHyphen) &&
         !wordText.substr(0, from - word.begin).ends_with(kZeroWidthSpace)) {
    --from;
  }
  const std::size_t before = line.end - from;
  if (line.hyphen) {
    return measure.HyphenAfter(before, style);
  }
  const std::string_view after = wordText.substr(line.end - word.begin);
  const bool stretchEnds = line.end >= word.end || styles[line.end] != style || after.starts_with(kSoftHyphen) ||
                           after.starts_with(kZeroWidthSpace);
  return stretchEnds ? 0 : measure.LineEndAfter(before, style);
}

// Checks the lines against what holds for the lines of any paragraph.
// `styles` holds the style of each byte of `text`, and `words` the word that
// each is in. `takenWhole` is whether the setter takes every word whole and
// ends lines only where something allows a break.
void CheckLines(const std::vector<TextLine>& lines, const std::string& text, const std::vector<std::uint16_t>& styles,
                const std::vector<WordOf>& words, bool takenWhole, const How& how, TestMeasure& measure) {
  std::size_t before = 0;
  for (std::size_t i = 0; i < lines.size(); ++i) {
    const TextLine& line = lines[i];
    BN_FUZZ_CHECK(line.number == i, "the lines are not numbered as they come");
    BN_FUZZ_CHECK(line.begin <= line.end && line.end <= text.size() && line.begin >= before,
                  "a line is not a stretch of the text after the line before");
    BN_FUZZ_CHECK(IsOnNoLine(text, before, line.begin), "text that is on no line should be on one");
    before = line.end;
    const std::string_view on(text.data() + line.begin, line.end - line.begin);
    if (on.empty()) {
      BN_FUZZ_CHECK(line.width == 0 && line.indent == 0 && line.spaces == 0 && !line.hyphen && line.last && !line.cut,
                    "an empty line is said to have something on it, or not to be a last line");
      continue;
    }
    BN_FUZZ_CHECK(!IsBetweenWords(on.front()) && !IsBetweenWords(on.back()), "a line begins or ends with a space");
    BN_FUZZ_CHECK(on.find('\n') == std::string_view::npos, "a line has a line feed on it");
    // A line that cuts a word has more of the word after it, shows no hyphen,
    // and does not end what the text ends.
    BN_FUZZ_CHECK(
        !line.cut || (!line.hyphen && !line.last && line.end < text.size() && !IsBetweenWords(text[line.end])),
        "a line that ends outside a word is said to cut one");

    // The line's width, added up from its bytes. A run of spaces is one
    // space as wide as all of them together, and no wider than an item can
    // be. A mark has no width, and does not separate the spaces on either
    // side of it.
    std::uint32_t width = 0;
    std::uint32_t spaces = 0;
    std::uint32_t run = 0;
    std::uint32_t withWidth = 0;  // How many of its characters have any width.
    bool inSpaces = false;
    for (std::size_t at = line.begin; at < line.end;) {
      const std::string_view rest(text.data() + at, line.end - at);
      if (rest.starts_with(kSoftHyphen) || rest.starts_with(kZeroWidthSpace)) {
        at += rest.starts_with(kSoftHyphen) ? kSoftHyphen.size() : kZeroWidthSpace.size();
        continue;
      }
      if (IsBetweenWords(text[at])) {
        spaces += inSpaces ? 0U : 1U;
        inSpaces = true;
        run = std::min<std::uint32_t>(run + measure.SpaceWidth(styles[at]), 0xFFFF);
      } else {
        const std::uint16_t character = measure.CharacterWidth(text[at], styles[at]);
        width += run + character;
        withWidth += character != 0 ? 1U : 0U;
        run = 0;
        inSpaces = false;
      }
      ++at;
    }
    const std::uint32_t textWidth = width;  // Without what ending the line adds.
    const WordOf& last = words[line.end - 1U];
    if (takenWhole && last.end - last.begin < kDividedInOneGo) {
      width += AddedAtTheEnd(line, last, text, styles, measure);
      BN_FUZZ_CHECK(line.width == width, "a line is not as wide as its text adds up to");
    } else {
      width += line.hyphen ? measure.HyphenWidth(styles[line.end - 1U]) : 0U;
      const std::uint32_t most = std::max(measure.hyphenWiderByPlace, measure.lineEndWiderByPlace) *
                                 static_cast<std::uint32_t>(ParagraphSetter::kMaxWordBytes + 3);
      BN_FUZZ_CHECK(line.width >= width && line.width - width <= most, "a line is not as wide as its text adds up to");
    }
    BN_FUZZ_CHECK(line.spaces == spaces, "a line has not the places between words it is said to have");
    const std::uint32_t allowed = i < how.first.size() ? how.first[i] : how.width;
    BN_FUZZ_CHECK(line.overfull == (line.width + line.indent > allowed), "a line is wrong about being too wide");
    // One character can be wider than a line, and then the line is too
    // wide, with nothing else on it but things that have no width. A line
    // whose text fits can also be too wide by what ending it with nothing
    // shown adds: the setter does not look for an earlier place to end it.
    BN_FUZZ_CHECK(
        !line.overfull || (withWidth == 1 && spaces == 0) || (!line.hyphen && textWidth + line.indent <= allowed),
        "a line is too wide with more on it than one character");
  }
  BN_FUZZ_CHECK(IsOnNoLine(text, before, text.size()), "text after the last line should be on a line");
}

// How wide the spaces are between the character at `at` and the text's start or
// the nearest line feed before it, with a tab stop every eight spaces, and no
// wider than an item can be. 0 where something comes between that is neither a
// space nor a mark that is on no line, or where a line end is requested there
// (`asked`).
std::uint32_t WrittenIndentAt(const std::string& text, const std::vector<std::uint16_t>& styles,
                              const std::vector<std::size_t>& asked, std::size_t at, TestMeasure& measure) {
  std::size_t from = at == 0 ? 0 : text.rfind('\n', at - 1) + 1;  // 0 after no line feed.
  if (std::ranges::any_of(asked, [from, at](std::size_t end) { return end >= from && end <= at; })) {
    return 0;
  }
  std::uint32_t width = 0;
  while (from < at) {
    const std::string_view rest(text.data() + from, at - from);
    if (rest.starts_with(kSoftHyphen) || rest.starts_with(kZeroWidthSpace)) {
      from += rest.starts_with(kSoftHyphen) ? kSoftHyphen.size() : kZeroWidthSpace.size();
      continue;
    }
    if (!IsBetweenWords(text[from])) {
      return 0;
    }
    const std::uint32_t space = measure.SpaceWidth(styles[from]);
    const std::uint32_t stop = 8 * space;
    width = text[from] == '\t' && stop != 0 ? ((width / stop) + 1) * stop : width + space;
    width = std::min<std::uint32_t>(width, 0xFFFF);
    ++from;
  }
  return width;
}

// Checks each line's indentation, of a paragraph that keeps it.
void CheckIndents(const std::vector<TextLine>& lines, const std::string& text, const std::vector<std::uint16_t>& styles,
                  const std::vector<std::size_t>& asked, const std::vector<WordOf>& words, const How& how,
                  TestMeasure& measure) {
  std::uint32_t narrowest = how.width;
  for (const std::uint16_t width : how.first) {
    narrowest = std::min<std::uint32_t>(narrowest, width);
  }
  for (const TextLine& line : lines) {
    if (line.end == line.begin) {
      continue;
    }
    const std::uint32_t written = WrittenIndentAt(text, styles, asked, line.begin, measure);
    const std::uint32_t most = std::min(written, narrowest / 2);
    BN_FUZZ_CHECK(line.indent <= most, "a line has a wider indentation than its text writes, or than it may have");
    // The first word, with as much as the measure can add where a line ends
    // inside it.
    std::uint32_t word = measure.lineEndWiderByPlace * static_cast<std::uint32_t>(ParagraphSetter::kMaxWordBytes + 3);
    for (std::size_t at = line.begin; at < words[line.begin].end; ++at) {
      word += measure.CharacterWidth(text[at], styles[at]);
    }
    BN_FUZZ_CHECK(most + word > narrowest || line.indent == most,
                  "a line has less of an indentation than its first word leaves room for");
  }
}

// Whether the setter takes every word of `text` whole: no word is longer
// than a word may be, or in more styles than a word may have. (The function
// ignores a requested line end inside a word, so it may report two words as
// one word that is too long.)
bool WordsAreTakenWhole(const std::string& text, const std::vector<std::uint16_t>& styles) {
  std::size_t bytes = 0;
  std::size_t inStyles = 0;
  for (std::size_t at = 0; at < text.size(); ++at) {
    if (IsBetweenWords(text[at])) {
      bytes = 0;
      continue;
    }
    inStyles = bytes == 0 ? 1 : inStyles + (styles[at] != styles[at - 1] ? 1U : 0U);
    ++bytes;
    if (bytes > ParagraphSetter::kMaxWordBytes || inStyles > ParagraphSetter::kMaxStyles) {
      return false;
    }
  }
  return true;
}

// Checks that no line ends after a hyphen or a dash that a word joiner or
// U+FEFF follows, or that punctuation follows that no line may begin with.
// The exceptions are where the text requests a line end, and, before such
// punctuation, where the reading of addresses allows a line to end before it
// (`breaks`, as WordsOf() fills it in). `asked` holds the positions where the
// text requests a line end: before the byte with that index. A joiner or a
// mark with a requested line end among its bytes does not count, since the
// word ends there.
void CheckAfterDashes(const std::vector<TextLine>& lines, const std::string& text,
                      const std::vector<std::size_t>& asked, const std::vector<bool>& breaks) {
  for (const TextLine& line : lines) {
    if (line.last || line.end > text.size() || line.end <= line.begin) {
      continue;
    }
    const auto parted = [&asked, &line](std::size_t bytes) {
      return std::ranges::any_of(asked,
                                 [&line, bytes](std::size_t at) { return at > line.end && at < line.end + bytes; });
    };
    const std::string_view on(text.data() + line.begin, line.end - line.begin);
    const std::string_view after(text.data() + line.end, text.size() - line.end);
    const bool dash = on.ends_with('-') || on.ends_with("\xE2\x80\x90") || on.ends_with("\xE2\x80\x92") ||
                      on.ends_with("\xE2\x80\x93") || on.ends_with("\xE2\x80\x94");
    if (!dash) {
      continue;
    }
    const bool joiner =
        (after.starts_with(kWordJoiner) || after.starts_with(kNoBreakNothing)) && !parted(kWordJoiner.size());
    BN_FUZZ_CHECK(!joiner, "a line ends after a dash that a joiner follows");
    const auto mark =
        std::ranges::find_if(kClosing, [&after](std::string_view closing) { return after.starts_with(closing); });
    const bool closing = mark != kClosing.end() && !parted(mark->size()) && !breaks[line.end];
    BN_FUZZ_CHECK(!closing, "a line ends after a dash that punctuation no line begins with follows");
  }
}

// Returns the word that each byte of `text` is in. A byte between words is
// in no word, which the function records as a word that begins and ends at
// that byte. Fills in `breaks` with whether a line may end before each byte
// inside an address.
std::vector<WordOf> WordsOf(const std::string& text, const std::vector<std::size_t>& asked, std::vector<bool>& breaks) {
  breaks.assign(text.size() + 1, false);
  std::vector<bool> parted(text.size() + 1, false);
  for (const std::size_t at : asked) {
    parted[at] = true;
  }
  std::vector<WordOf> words(text.size());
  std::size_t at = 0;
  while (at < text.size()) {
    if (IsBetweenWords(text[at])) {
      words[at] = {.begin = at, .end = at, .address = false};
      ++at;
      continue;
    }
    std::size_t end = at + 1;
    while (end < text.size() && !IsBetweenWords(text[end]) && !parted[end]) {
      ++end;
    }
    const std::string_view word = std::string_view(text).substr(at, end - at);
    const bool address = bn::test::IsAddress(word);
    for (std::size_t i = at; i < end; ++i) {
      words[i] = {.begin = at, .end = end, .address = address};
    }
    if (address) {
      for (const std::size_t place : bn::test::AddressBreaks(word)) {
        breaks[at + place] = true;
      }
    }
    at = end;
  }
  return words;
}

// Checks the lines that end inside a word against the rules for addresses.
// `where` is whether to also check where such a line ends, which the target
// checks only where the setter takes every word whole and ends lines only
// where something allows a break.
void CheckAddresses(const std::vector<TextLine>& lines, const std::string& text, const std::vector<WordOf>& words,
                    const std::vector<bool>& breaks, bool where) {
  for (const TextLine& line : lines) {
    if (line.last || line.end <= line.begin || line.end >= text.size()) {
      continue;
    }
    const WordOf& word = words[line.end - 1U];
    if (word.end <= line.end) {
      continue;  // The line ends with its word.
    }
    const std::string_view on(text.data() + line.begin, line.end - line.begin);
    const std::string_view after(text.data() + line.end, text.size() - line.end);
    const bool atMark = after.starts_with(kSoftHyphen) || after.starts_with(kZeroWidthSpace);
    BN_FUZZ_CHECK(!word.address || !line.hyphen || after.starts_with(kSoftHyphen),
                  "a line that ends inside an address shows a hyphen");
    if (!where) {
      continue;
    }
    const bool dash = on.ends_with("\xE2\x80\x90") || on.ends_with("\xE2\x80\x92") || on.ends_with("\xE2\x80\x93") ||
                      on.ends_with("\xE2\x80\x94");
    if (word.address) {
      BN_FUZZ_CHECK(atMark || dash || breaks[line.end], "a line ends inside an address where no line may end in one");
    } else {
      BN_FUZZ_CHECK(line.hyphen || atMark || dash || on.ends_with('-'),
                    "a line ends inside a word that is no address where no line may end in one");
    }
  }
}

}  // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  bn::fuzz::Input input(data, size);
  const unsigned choices = input.Byte();
  const unsigned moreChoices = input.Byte();

  How how;
  how.width = kWidths[choices & 7U];
  if ((choices & 0x08U) != 0) {
    how.first = {static_cast<std::uint16_t>(std::max(how.width / 3, 1)),
                 static_cast<std::uint16_t>(std::max(how.width / 2, 1))};
  }
  const std::size_t atATime = kAtATime[(choices >> 4U) & 3U];
  const bool least = (choices & 0x40U) != 0;
  how.nodes = least ? LineBreaker::kMinNodes : LineBreaker::kUsualNodes;
  how.records = least ? ParagraphSetter::kMinRecords : ParagraphSetter::kUsualRecords;
  how.hyphenator = (choices & 0x80U) != 0 ? Language() : nullptr;
  how.penalty = kPenalties[moreChoices & 3U];
  how.costs = kHyphenCosts.at((moreChoices >> 4U) & 3U);
  const unsigned face = (moreChoices >> 2U) & 3U;

  // The paragraph: its parts as the target will pass them, and its whole
  // text, with the style of every byte.
  std::vector<Part> parts(1);
  std::string text;
  std::vector<std::uint16_t> styles;
  bool wholeCharacters = true;
  std::string sinceLineEnd;        // The text since the last line end requested.
  bool inWord = false;             // The previous byte was part of a word, and no line end was requested after it.
  std::vector<std::size_t> asked;  // Where a line end was requested: before the byte of the text with that index.
  const bool pictures = (moreChoices & 0x80U) != 0;
  for (const std::uint8_t given : input.Rest()) {
    const bool picture =
        pictures && given > 7 && parts.back().style >= kFirstPictureStyle && !IsBetweenWords(static_cast<char>(given));
    const std::uint8_t byte = picture ? std::uint8_t{bn::layout::ChapterPager::kPictureByte} : given;
    if (byte > 7) {
      const char ch = static_cast<char>(byte);
      parts.back().text += ch;
      text += ch;
      sinceLineEnd += ch;
      // A byte that continues a character takes the style of the byte before
      // it, whatever style the target passes it in.
      const bool goesOn = (byte & 0xC0U) == 0x80U;
      styles.push_back(goesOn && inWord ? styles.back() : parts.back().style);
      inWord = !IsBetweenWords(ch);
      continue;
    }
    const std::uint16_t style = byte == 0 ? parts.back().style : static_cast<std::uint16_t>(byte);
    if (byte == 0) {
      asked.push_back(text.size());
      wholeCharacters = wholeCharacters && bn::fuzz::IsWholeCharacters(sinceLineEnd);
      sinceLineEnd.clear();
      inWord = false;
      parts.push_back({.text = "", .style = style, .endsLine = true});
    }
    parts.push_back({.text = "", .style = style, .endsLine = false});
  }
  if (pictures) {
    const auto standIn = [](std::uint16_t& style) {
      if (style >= kFirstPictureStyle) {
        style = bn::layout::PictureStyle(kPictureWidths.at(style - std::size_t{kFirstPictureStyle}));
      }
    };
    std::ranges::for_each(styles, standIn);
    std::ranges::for_each(parts, standIn, &Part::style);
  }
  wholeCharacters = wholeCharacters && bn::fuzz::IsWholeCharacters(sinceLineEnd);

  const auto byPlace = static_cast<std::uint16_t>((moreChoices >> 6U) & 1U);
  const auto measureOf = [face, byPlace] {
    TestMeasure measure(face == 0 ? 10 : 0);
    measure.widerByStyle = face == 2 ? 3 : 0;
    measure.nothingHasWidth = face == 3;
    measure.hyphenWiderByPlace = byPlace;
    measure.lineEndWiderByPlace = byPlace;
    return measure;
  };
  TestMeasure measure = measureOf();
  bool forced = false;
  const std::vector<TextLine> lines = Set(parts, how, atATime, measure, text.size(), forced);
  BN_FUZZ_CHECK(!measure.measuredAMark, "the measure was given a mark that is on no line");
  BN_FUZZ_CHECK(!measure.badPieces, "the measure was given pieces that do not end in order, where the text does");
  BN_FUZZ_CHECK(!wholeCharacters || !measure.cutInsideACharacter,
                "the measure was given a piece that begins inside a character");
  BN_FUZZ_CHECK(forced || std::ranges::none_of(lines, [](const TextLine& line) { return line.cut; }),
                "a line cuts a word where the setter ended none as a last resort");
  const bool takenWhole = !forced && WordsAreTakenWhole(text, styles);
  std::vector<bool> breaks;
  const std::vector<WordOf> words = WordsOf(text, asked, breaks);
  CheckLines(lines, text, styles, words, takenWhole, how, measure);
  if (takenWhole) {
    CheckAfterDashes(lines, text, asked, breaks);
  }
  CheckAddresses(lines, text, words, breaks, takenWhole);

  // And again with all the text of each part offered at once, if the first
  // run did not offer it that way.
  if (atATime != 0) {
    TestMeasure again = measureOf();
    bool forcedAgain = false;
    const std::vector<TextLine> whole = Set(parts, how, 0, again, text.size(), forcedAgain);
    BN_FUZZ_CHECK(whole.size() == lines.size(), "a paragraph has other lines when its text is offered at once");
    for (std::size_t i = 0; i < lines.size(); ++i) {
      BN_FUZZ_CHECK(whole[i].begin == lines[i].begin && whole[i].end == lines[i].end &&
                        whole[i].width == lines[i].width && whole[i].hyphen == lines[i].hyphen &&
                        whole[i].last == lines[i].last && whole[i].cut == lines[i].cut,
                    "a paragraph has other lines when its text is offered at once");
    }
  }

  // And once more with its indentation kept.
  how.keepsIndent = true;
  TestMeasure indented = measureOf();
  bool forcedIndented = false;
  const std::vector<TextLine> kept = Set(parts, how, atATime, indented, text.size(), forcedIndented);
  BN_FUZZ_CHECK(!indented.measuredAMark && !indented.badPieces && (!wholeCharacters || !indented.cutInsideACharacter),
                "the measure was given what it may not be, with the indentation kept");
  const bool keptWhole = !forcedIndented && WordsAreTakenWhole(text, styles);
  CheckLines(kept, text, styles, words, keptWhole, how, indented);
  CheckIndents(kept, text, styles, asked, words, how, indented);
  if (keptWhole) {
    CheckAfterDashes(kept, text, asked, breaks);
  }
  CheckAddresses(kept, text, words, breaks, keptWhole);
  return 0;
}

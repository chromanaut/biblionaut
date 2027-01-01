// The fuzz target for layout::ParagraphSetter (layout/paragraph_setter.h),
// which breaks the text of a book's paragraph into lines.
//
// The input:
//
//   byte 0   bits 0 to 2:  the width of the lines (kWidths)
//            bit 3:        the paragraph's first two lines are narrower
//            bits 4 and 5: the number of bytes of text that the target offers
//                          in a call (kAtATime), or 0 for all of the text
//            bit 6:        the setter has the least memory that it works with,
//                          instead of the usual amount
//            bit 7:        the setter has a hyphenator
//   byte 1   bits 0 and 1: the cost of a hyphen (kPenalties)
//            bits 2 and 3: how the target measures text: every character 10
//                          wide, a made-up face, that face with each style
//                          wider than the previous one, or no width for
//                          anything
//            bits 4 and 5: the added costs of hyphens in a row, and of a hyphen
//                          before the last line (kHyphenCosts)
//            bit 6:        the width that the measure adds at a line's end, for
//                          a hyphen or for a line that ends inside a word
//                          without one, grows with the number of bytes of
//                          measured text before it
//            bit 7:        the styles 5, 6, and 7 represent pictures of three
//                          widths (kPictureWidths), the last wider than any
//                          line. The target replaces each byte of a word in
//                          these styles with ChapterPager::kPictureByte
//
//   then the paragraph's text. Two kinds of bytes in it are not text: a zero
//   byte requests a line end, and a byte from 1 to 7 sets the style of the text
//   that follows.
//
// Some checks apply only to *ordinary* text. For such text, the setter
// processes every word whole (WordsAreTakenWhole()), and never has to end a
// line as a last resort, where nothing allows a break. The setter does that if
// a stretch of text is too wide for a line, or if it runs out of memory.
//
// The target checks, for any input:
//
//   - The length of the paragraph bounds the number of calls. A call does at
//     most the work that MostWorkFor() allows. It passes the line breaker at
//     most one item, passes the hyphenator at most one word, and measures at
//     most about the bytes of the longest word. A call to the line breaker does
//     at most the work that LineBreaker::MostWorkFor() allows.
//   - The lines have all of the text in order, except spaces, line feeds, soft
//     hyphens, and zero width spaces between them.
//   - A line begins and ends with part of a word. It reports the number of its
//     word spaces, and whether it is too wide. Its width is the width of its
//     text, plus the width that the measure adds at the line's end. For
//     ordinary text, the target computes that addition exactly if the last word
//     is short enough (kDividedInOneGo). Otherwise it only checks a lower and an
//     upper limit.
//   - A line is too wide only in two cases. In the first, a single character is
//     too wide, and nothing else on the line has a width. In the second, the
//     text fits, but not with the width that the measure adds for a line end
//     without a hyphen.
//   - A line that reports that it cuts a word (TextLine::cut) ends inside that
//     word without a hyphen. Ordinary text has no such line.
//   - The measure never receives a soft hyphen, a zero width space, or pieces
//     out of order. If the text between the requested line ends consists of
//     whole characters, no piece begins inside a character. This is so even if
//     the bytes of a character have different styles, because a character has
//     the style of its first byte.
//   - A line that ends inside an address (such as a URL) shows a hyphen only at
//     a soft hyphen.
//   - The lines are the same if the target offers all of the text at once.
//   - If the paragraph keeps its indentation (ParagraphSettings::keepsIndent),
//     its lines pass all of these checks except the comparison with the text
//     offered at once. The indentation is not part of a line's width, but it
//     counts when the target checks whether the line is too wide. Only the
//     first line of the text, or the first after a line feed, can have an
//     indentation. Only spaces, soft hyphens, and zero width spaces may come
//     before its first word, and the text must request no line end there. The
//     indentation is as wide as those spaces, with a tab stop at every eighth
//     space, but at most half of the narrowest line. It may be narrower only if
//     the first word would not fit after it.
//
// And for ordinary text:
//
//   - No line ends after a hyphen or a dash if a word joiner, U+FEFF, or a mark
//     in kClosing follows. The exceptions are a line end that the text
//     requests, and a break that an address allows before the mark. The check
//     skips a joiner or a mark that has a requested line end among its bytes,
//     because the word ends there.
//   - A line ends inside an address only where the Chicago Manual of Style
//     allows a break, after a dash other than a hyphen-minus, or at a soft
//     hyphen or a zero width space.
//   - A line that ends inside any other word shows a hyphen, or ends at a soft
//     hyphen, at a zero width space, or after a hyphen or a dash.
//
//   A second implementation (tests/support/address_reading.h) decides which
//   words are addresses, and where they may break. A requested line end splits
//   a word into two.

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

// The widths of the pictures that the last three styles represent.
constexpr std::array<std::uint16_t, 3> kPictureWidths = {12, 90, bn::layout::kWidestPicture};
constexpr std::uint16_t kFirstPictureStyle = 5;
// The setter divides a word with fewer bytes than this in one step, even if it
// has many places for a line to end.
constexpr std::size_t kDividedInOneGo = 64;

constexpr std::string_view kSoftHyphen = "\xC2\xAD";
constexpr std::string_view kZeroWidthSpace = "\xE2\x80\x8B";
// The two joiners: U+2060, and U+FEFF, the zero width no-break space.
constexpr std::string_view kWordJoiner = "\xE2\x81\xA0";
constexpr std::string_view kNoBreakNothing = "\xEF\xBB\xBF";
// Punctuation that ends a sentence, or closes a bracket or a quotation. After a
// dash, no line may begin with it.
constexpr std::array<std::string_view, 15> kClosing = {
    ".", ",", ";", ":", "!", "?", ")", "]", "}", ">", "\"", "'", "\xE2\x80\x99", "\xE2\x80\x9D", "\xC2\xBB"};

// A part of a paragraph: text in one style, or a requested line end.
struct Part {
  std::string text;
  std::uint16_t style = 0;
  bool endsLine = false;
};

// The settings and the memory for a paragraph.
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

// Returns a hyphenator with a small table of patterns.
Hyphenator* Language() {
  static const std::vector<std::uint8_t> kTable =
      bn::test::PlainHyphenTable({"1a", "1e", "1i", "1o", "1u", "hy3ph", ".un1", "4m1p", "n2at", "a1b", "2bb"}, 2, 2);
  static Hyphenator hyphenator;
  static const bool kOpened = hyphenator.Open(kTable) == bn::layout::HyphenStatus::kOk;
  BN_FUZZ_CHECK(kOpened, "the table the target made was refused");
  return &hyphenator;
}

// Lays out the paragraph, and checks the limits of each call. Offers `atATime`
// bytes of text in a call, or all of it if that is 0. Sets `forced` to whether
// the setter ended a line as a last resort, because a stretch of text was too
// wide for a line or because the setter ran out of memory.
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

  // A generous limit: a few calls for each byte and each part.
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

// Returns `text` without soft hyphens and zero width spaces.
std::string WithoutMarks(std::string text) {
  for (const std::string_view mark : {kSoftHyphen, kZeroWidthSpace}) {
    for (std::size_t at = text.find(mark); at != std::string::npos; at = text.find(mark, at)) {
      text.erase(at, mark.size());
    }
  }
  return text;
}

// Returns whether the lines may leave out the text from `from` up to `end`,
// because it has only spaces, line feeds, soft hyphens, and zero width spaces.
bool IsOnNoLine(const std::string& text, std::size_t from, std::size_t end) {
  const std::string left = WithoutMarks(text.substr(from, end - from));
  return std::ranges::all_of(left, IsBetweenWords);
}

// A word of ordinary text: the bytes between spaces or line feeds. A requested
// line end splits a word.
struct WordOf {
  std::size_t begin = 0;
  std::size_t end = 0;
  bool address = false;
};

// Returns the width that the measure adds to `line`, whose last byte is in
// `word`, for a hyphen or for a line end without one. The setter measures each
// stretch of the word separately. A stretch is in one style, and ends at a soft
// hyphen or a zero width space. Such a mark ends a stretch only if all of its
// bytes are in `word`, because a requested line end can split the mark.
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

// Checks the text, the width, and the flags of each line. `styles` has the
// style of each byte of `text`, and `words` has the word that the byte is in.
// `takenWhole` is whether the text is ordinary, as the comment at the top of
// this file defines the term.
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
    BN_FUZZ_CHECK(
        !line.cut || (!line.hyphen && !line.last && line.end < text.size() && !IsBetweenWords(text[line.end])),
        "a line that ends outside a word is said to cut one");

    // Adds up the width of the line from its bytes. A run of spaces counts as
    // one word space, as wide as all of them together, up to the width of the
    // widest item. A soft hyphen or a zero width space has no width, and does
    // not end a run.
    std::uint32_t width = 0;
    std::uint32_t spaces = 0;
    std::uint32_t run = 0;
    std::uint32_t withWidth = 0;  // The number of characters that have a width.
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
    const std::uint32_t textWidth = width;  // Without what the measure adds at the line's end.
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
    // If the width that the measure adds for a line end without a hyphen makes
    // a line too wide, the setter does not look for an earlier place to end the
    // line.
    BN_FUZZ_CHECK(
        !line.overfull || (withWidth == 1 && spaces == 0) || (!line.hyphen && textWidth + line.indent <= allowed),
        "a line is too wide with more on it than one character");
  }
  BN_FUZZ_CHECK(IsOnNoLine(text, before, text.size()), "text after the last line should be on a line");
}

// Returns the width of the spaces between `at` and the nearest line feed before
// it, or the start of the text. A tab moves to the next multiple of eight
// spaces, and the width is at most that of the widest item. Returns 0 if that
// text has anything besides spaces, soft hyphens, and zero width spaces, or if
// `asked` has a requested line end in it.
std::uint32_t WrittenIndentAt(const std::string& text, const std::vector<std::uint16_t>& styles,
                              const std::vector<std::size_t>& asked, std::size_t at, TestMeasure& measure) {
  std::size_t from = at == 0 ? 0 : text.rfind('\n', at - 1) + 1;  // 0 if there is no line feed.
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

// Checks the indentation of each line in a paragraph that keeps it.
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
    // The width of the first word, plus the most that the measure can add if the
    // line ends inside it.
    std::uint32_t word = measure.lineEndWiderByPlace * static_cast<std::uint32_t>(ParagraphSetter::kMaxWordBytes + 3);
    for (std::size_t at = line.begin; at < words[line.begin].end; ++at) {
      word += measure.CharacterWidth(text[at], styles[at]);
    }
    BN_FUZZ_CHECK(most + word > narrowest || line.indent == most,
                  "a line has less of an indentation than its first word leaves room for");
  }
}

// Returns whether the setter processes every word of `text` whole, because no
// word has too many bytes or too many styles. Ignores the requested line ends,
// so it can return false for two words that are each short enough.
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

// Checks the lines of ordinary text that end after a hyphen or a dash, by the
// rule at the top of this file. `asked` has the index of the byte after each
// requested line end, and `breaks` is from WordsOf().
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

// Returns the word that each byte of `text` is in, or an empty word for a byte
// between words. Sets `breaks` to whether an address allows a line to end before
// each byte.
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

// Checks the lines that end inside a word. `where` is whether the text is
// ordinary. If it is, the function also checks the places where the lines end.
void CheckAddresses(const std::vector<TextLine>& lines, const std::string& text, const std::vector<WordOf>& words,
                    const std::vector<bool>& breaks, bool where) {
  for (const TextLine& line : lines) {
    if (line.last || line.end <= line.begin || line.end >= text.size()) {
      continue;
    }
    const WordOf& word = words[line.end - 1U];
    if (word.end <= line.end) {
      continue;  // The line ends at the end of a word.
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

  // The parts that the target passes, and the whole text with the style of each
  // byte.
  std::vector<Part> parts(1);
  std::string text;
  std::vector<std::uint16_t> styles;
  bool wholeCharacters = true;
  std::string sinceLineEnd;        // The text after the last requested line end.
  bool inWord = false;             // Whether the previous byte is in a word that has not ended.
  std::vector<std::size_t> asked;  // The index of the byte after each requested line end.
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
      // A byte that continues a character has the style of the previous byte,
      // even if the target passes it in another style.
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

  // Lays out the paragraph again, this time with all the text of each part in
  // one call.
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

  // Lays out the paragraph again with its indentation.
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

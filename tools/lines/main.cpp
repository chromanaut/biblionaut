// bn-lines: lays out paragraphs of text in lines with the code that the
// firmware uses, and prints what is on each line or what the layout cost.
//
// The tool has no fonts to measure text with. A made-up face stands in for
// one (layout/made_up_face.h): every character has a width that depends
// only on its first byte, so that anyone who reads the output can add up a
// line's width. The device's layout check lays out text in the same face,
// and reports these same figures.

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <iterator>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "layout/hyphenator.h"
#include "layout/line_breaker.h"
#include "layout/line_digest.h"
#include "layout/made_up_face.h"
#include "layout/paragraph_setter.h"
#include "support/read_file.h"

namespace {

using bn::layout::Hyphenator;
using bn::layout::HyphenStatus;
using bn::layout::LineBreaker;
using bn::layout::LineDigest;
using bn::layout::MadeUpFace;
using bn::layout::ParagraphSetter;
using bn::layout::ParagraphSettings;
using bn::layout::ParagraphStatus;
using bn::layout::TextLine;
using bn::tools::ReadFile;

void PrintUsage(const char* program) {
  std::fprintf(stderr,
               "usage: %s [FILE] [--width N] [--first N,N,...] [--penalty N] [--table TABLE]\n"
               "                [--nodes N] [--records N] [--figures]\n"
               "\n"
               "Lays out text in lines, as the firmware does.\n"
               "\n"
               "The program reads the text from FILE or, without one, from standard input.\n"
               "The text is UTF-8. An empty line ends a paragraph, and a line end inside a\n"
               "paragraph ends a line there. Text between two asterisks is in a second style,\n"
               "and the asterisks are not part of the text.\n"
               "\n"
               "For each line of each paragraph, it prints these fields, separated by tabs:\n"
               "\n"
               "  the byte offsets in the paragraph's text where the line begins and ends\n"
               "  its width\n"
               "  its number of places between words\n"
               "  h if it ends with a hyphen shown, l if it ends the paragraph or ends at a\n"
               "    line end in the text, w if it is wider than the line allows, or - for\n"
               "    none of these\n"
               "  its text, with a hyphen after it if one is shown\n"
               "\n"
               "and an empty line after each paragraph.\n"
               "\n"
               "  --width N        the width of a line (default: 1760)\n"
               "  --first N,N,...  the widths of the paragraph's first lines, where they differ\n"
               "                   from --width\n"
               "  --penalty N      the cost of ending a line with a hyphen inside a word, as\n"
               "                   the square of the gap at a line's end that costs the same\n"
               "                   (default: 12100, a gap of 110)\n"
               "  --table TABLE    a language's hyphenation table, as bn-hyphen writes it.\n"
               "                   Without one, the program breaks a word only where the text\n"
               "                   marks a break\n"
               "  --nodes N        how many possible line ends the breaker holds at once\n"
               "                   (default: 256)\n"
               "  --records N      how many of a paragraph's items the setter holds at once\n"
               "                   (default: 768)\n"
               "  --figures        print only what laying out the lines cost, not the lines\n"
               "\n"
               "Widths are in quarter pixels, and come from a made-up face: a lowercase letter\n"
               "is 36 wide; i, l, j, t, f and . , ; : ' ! | are 18; m, w, M and W are 54; any\n"
               "other capital is 44; a hyphen-minus is 22; a character of more than one byte\n"
               "is 40; a space is 18 and the hyphen shown at a line's end 22. In the second\n"
               "style each of these is 4 wider. A combining mark (U+0300 to U+036F) has no\n"
               "width.\n"
               "\n"
               "Exits with 0 if it lays out all the text, and 1 if it cannot read a file, the\n"
               "table is not valid, or it cannot work with the widths or the memory requested.\n",
               program);
}

// Some text in one style.
struct Run {
  std::string text;
  std::uint16_t style = 0;
};

// How the device's layout check divides the text that it gives the setter:
// it reads the file in blocks of this many bytes, and lays out at most this
// much of a block in one step (kChunkBytes and kStepBytes in
// checks/layout_check.h). This tool gives the setter the same pieces, so that
// both count the same calls.
constexpr std::size_t kBlockBytes = 4096;
constexpr std::size_t kStepBytes = 1024;

// A paragraph as it is written in the file, asterisks included.
struct Paragraph {
  std::string written;
  // The offsets in `written` where a step of the layout check begins.
  std::vector<std::size_t> steps;
};

// Splits a paragraph into the runs that the layout check gives the setter:
// it begins a new one at an asterisk, where a step begins, and before and
// after a line end or a carriage return.
std::vector<Run> RunsOf(const Paragraph& paragraph) {
  std::vector<Run> runs(1);
  const auto begin = [&runs](std::uint16_t style) { runs.push_back({.text = "", .style = style}); };
  auto step = paragraph.steps.begin();
  bool afterLineEnd = false;
  for (std::size_t i = 0; i < paragraph.written.size(); ++i) {
    const char ch = paragraph.written[i];
    const std::uint16_t style = runs.back().style;
    const bool lineEnd = ch == '\n' || ch == '\r';
    const bool stepBegins = step != paragraph.steps.end() && *step == i;
    if (stepBegins) {
      ++step;
    }
    if (ch == '*') {
      begin(style == 0 ? 1 : 0);
    } else {
      if (lineEnd || afterLineEnd || stepBegins) {
        begin(style);
      }
      runs.back().text += ch;
    }
    afterLineEnd = lineEnd;
  }
  return runs;
}

// What laying out all the paragraphs cost: totals, and the largest values
// for one paragraph or call.
struct Figures {
  std::uint64_t paragraphs = 0;
  std::uint64_t bytes = 0;
  std::uint64_t lines = 0;
  std::uint64_t hyphens = 0;
  std::uint64_t tooWide = 0;
  std::uint64_t lastResortCuts = 0;
  std::uint64_t wordsAsked = 0;
  std::uint64_t calls = 0;
  std::uint64_t settledEarly = 0;
  std::uint64_t paragraphsSettledEarly = 0;
  std::uint64_t linesCutShort = 0;
  std::size_t mostNodes = 0;
  std::uint32_t mostBreakerWork = 0;
  std::uint32_t mostWork = 0;
  std::uint32_t mostLines = 0;
};

class Printer final : public bn::layout::TextLineSink {
 public:
  Printer(bool print, Figures& figures) noexcept : print_(print), figures_(figures) {}

  // Sets the text that the following lines come from.
  void Of(const std::string* text) noexcept { text_ = text; }

  const LineDigest& Digest() const noexcept { return digest_; }

  void OnLine(const TextLine& line) noexcept override {
    digest_.Add(line);
    ++figures_.lines;
    figures_.hyphens += line.hyphen ? 1U : 0U;
    figures_.tooWide += line.overfull ? 1U : 0U;
    if (!print_) {
      return;
    }
    std::string flags;
    flags += line.hyphen ? "h" : "";
    flags += line.last ? "l" : "";
    flags += line.overfull ? "w" : "";
    const std::string_view on = line.begin <= line.end && line.end <= text_->size()
                                    ? std::string_view(*text_).substr(line.begin, line.end - line.begin)
                                    : std::string_view("(not in the text)");
    std::printf("%u\t%u\t%u\t%u\t%s\t%.*s%s\n", line.begin, line.end, line.width, static_cast<unsigned>(line.spaces),
                flags.empty() ? "-" : flags.c_str(), static_cast<int>(on.size()), on.data(), line.hyphen ? "-" : "");
  }

 private:
  bool print_;
  Figures& figures_;
  const std::string* text_ = nullptr;
  LineDigest digest_;
};

// Reads the number given to an option, from 0 to `most`. Returns false if
// the text is not such a number.
bool Number(const std::string& text, unsigned long most, unsigned long& number) {
  char* end = nullptr;
  number = std::strtoul(text.c_str(), &end, 10);
  return !text.empty() && text[0] >= '0' && text[0] <= '9' && *end == '\0' && number <= most;
}

struct Options {
  std::string path;
  std::string tablePath;
  std::uint16_t width = 1760;
  std::vector<std::uint16_t> first;
  std::uint32_t penalty = 12100;
  std::size_t nodes = LineBreaker::kUsualNodes;
  std::size_t records = ParagraphSetter::kUsualRecords;
  bool figures = false;
};

bool Parse(const std::vector<std::string>& arguments, Options& options) {
  for (std::size_t i = 0; i < arguments.size(); ++i) {
    const std::string& argument = arguments[i];
    const bool hasValue = i + 1 < arguments.size();
    unsigned long number = 0;
    if (argument == "--figures") {
      options.figures = true;
    } else if (argument == "--table" && hasValue) {
      options.tablePath = arguments[++i];
    } else if (argument == "--width" && hasValue && Number(arguments[++i], 0xFFFF, number)) {
      options.width = static_cast<std::uint16_t>(number);
    } else if (argument == "--penalty" && hasValue && Number(arguments[++i], 0xFFFFFFFFUL, number)) {
      options.penalty = static_cast<std::uint32_t>(number);
    } else if (argument == "--nodes" && hasValue && Number(arguments[++i], 65535, number)) {
      options.nodes = number;
    } else if (argument == "--records" && hasValue && Number(arguments[++i], 1UL << 24U, number)) {
      options.records = number;
    } else if (argument == "--first" && hasValue) {
      std::string rest = arguments[++i];
      while (!rest.empty()) {
        const std::size_t comma = rest.find(',');
        if (!Number(rest.substr(0, comma), 0xFFFF, number)) {
          return false;
        }
        options.first.push_back(static_cast<std::uint16_t>(number));
        rest = comma == std::string::npos ? "" : rest.substr(comma + 1);
      }
    } else if (!argument.starts_with("--") && options.path.empty()) {
      options.path = argument;
    } else {
      return false;
    }
  }
  return true;
}

// The paragraphs of a file: what is between its empty lines.
std::vector<Paragraph> ParagraphsOf(const std::string& contents) {
  std::vector<Paragraph> paragraphs;
  Paragraph paragraph;
  std::size_t from = 0;
  // Where the text after the last paragraph begins. The layout check ends a
  // step at the end of a paragraph, and begins the next one there.
  std::size_t resumed = 0;
  while (from <= contents.size()) {
    std::size_t end = contents.find('\n', from);
    end = end == std::string::npos ? contents.size() : end;
    std::string line = contents.substr(from, end - from);
    if (!line.empty() && line.back() == '\r') {
      line.pop_back();
    }
    if (line.empty()) {
      if (!paragraph.written.empty()) {
        paragraphs.push_back(paragraph);
        resumed = end + 1;
      }
      paragraph = {};
    } else {
      paragraph.written += paragraph.written.empty() ? "" : "\n";
      for (std::size_t i = 0; i < line.size(); ++i) {
        const std::size_t block = (from + i) / kBlockBytes * kBlockBytes;
        if ((from + i - std::max(block, resumed)) % kStepBytes == 0) {
          paragraph.steps.push_back(paragraph.written.size() + i);
        }
      }
      paragraph.written += line;
    }
    from = end + 1;
  }
  if (!paragraph.written.empty()) {
    paragraphs.push_back(paragraph);
  }
  return paragraphs;
}

int SetFile(const Options& options) {
  std::string contents;
  if (options.path.empty()) {
    contents.assign(std::istreambuf_iterator<char>(std::cin), std::istreambuf_iterator<char>());
  } else if (!ReadFile("bn-lines", options.path, contents)) {
    return 1;
  }
  std::string tableBytes;
  Hyphenator hyphenator;
  if (!options.tablePath.empty()) {
    if (!ReadFile("bn-lines", options.tablePath, tableBytes)) {
      return 1;
    }
    const std::span<const std::uint8_t> table(
        reinterpret_cast<const std::uint8_t*>(
            tableBytes.data()),  // NOLINT(cppcoreguidelines-pro-type-reinterpret-cast)
        tableBytes.size());
    const HyphenStatus status = hyphenator.Open(table);
    if (status != HyphenStatus::kOk) {
      std::fprintf(stderr, "bn-lines: %s: %s\n", options.tablePath.c_str(), bn::layout::HyphenStatusName(status));
      return 1;
    }
  }

  std::vector<LineBreaker::Node> nodes(options.nodes);
  std::vector<ParagraphSetter::Record> records(options.records);
  ParagraphSetter setter(nodes, records);
  setter.UseHyphenator(options.tablePath.empty() ? nullptr : &hyphenator);
  MadeUpFace face;
  Figures figures;
  Printer printer(!options.figures, figures);
  const ParagraphSettings settings{
      .widths = {.first = options.first, .rest = options.width}, .hyphenPenalty = options.penalty, .hyphenCosts = {}};

  for (const Paragraph& paragraph : ParagraphsOf(contents)) {
    const std::vector<Run> runs = RunsOf(paragraph);
    std::string text;
    for (const Run& run : runs) {
      text += run.text;
    }
    printer.Of(&text);
    const ParagraphStatus begun = setter.Begin(settings, face, printer);
    if (begun != ParagraphStatus::kOk) {
      std::fprintf(stderr, "bn-lines: %s\n", bn::layout::ParagraphStatusName(begun));
      return 1;
    }
    const std::uint64_t linesBefore = figures.lines;
    for (const Run& run : runs) {
      std::string_view rest = run.text;
      while (!rest.empty()) {
        rest.remove_prefix(setter.AddText(rest, run.style));
        ++figures.calls;
      }
    }
    ++figures.calls;
    while (!setter.Finish()) {
      ++figures.calls;
    }
    ++figures.paragraphs;
    figures.bytes += text.size();
    figures.lastResortCuts += setter.LastResortCuts();
    figures.wordsAsked += setter.WordsAsked();
    figures.linesCutShort += setter.LinesCutShort();
    figures.settledEarly += setter.Breaker().SettledEarly();
    figures.paragraphsSettledEarly += setter.Breaker().SettledEarly() != 0 ? 1U : 0U;
    figures.mostNodes = std::max(figures.mostNodes, setter.Breaker().MostNodes());
    figures.mostBreakerWork = std::max(figures.mostBreakerWork, setter.Breaker().MostWork());
    figures.mostWork = std::max(figures.mostWork, setter.MostWork());
    figures.mostLines = std::max(figures.mostLines, static_cast<std::uint32_t>(figures.lines - linesBefore));
    if (!options.figures) {
      std::printf("\n");
    }
  }

  if (options.figures) {
    const auto count = [](std::uint64_t number) { return static_cast<unsigned long long>(number); };
    std::printf("paragraphs %llu, bytes of text %llu, lines %llu, the most in one paragraph %u\n",
                count(figures.paragraphs), count(figures.bytes), count(figures.lines), figures.mostLines);
    std::printf("lines with a hyphen shown %llu, too wide %llu\n", count(figures.hyphens), count(figures.tooWide));
    std::printf("words the hyphenator was asked about %llu, last-resort breaks %llu\n", count(figures.wordsAsked),
                count(figures.lastResortCuts));
    std::printf("lines settled early %llu, in %llu paragraphs; lines cut short when the records ran out %llu\n",
                count(figures.settledEarly), count(figures.paragraphsSettledEarly), count(figures.linesCutShort));
    std::printf("most nodes in use at once %zu of %zu\n", figures.mostNodes, options.nodes);
    std::printf("calls %llu; the most work in a call: setter %u of %u, breaker %u of %u\n", count(figures.calls),
                figures.mostWork, ParagraphSetter::MostWorkFor(options.records), figures.mostBreakerWork,
                LineBreaker::MostWorkFor(options.nodes));
    std::printf("bytes measured %llu; checksum of the lines %08x\n", count(face.BytesMeasured()),
                static_cast<unsigned>(printer.Digest().Checksum()));
  }
  return 0;
}

}  // namespace

int main(int argc, char** argv) {
  const std::vector<std::string> all(argv, argv + argc);
  Options options;
  if (!Parse({all.begin() + (all.empty() ? 0 : 1), all.end()}, options)) {
    PrintUsage(all.empty() ? "bn-lines" : all[0].c_str());
    return 1;
  }
  return SetFile(options);
}

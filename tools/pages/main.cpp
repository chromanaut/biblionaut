// bn-pages: lays out a chapter of a bundle in pages, with the segment reader
// and the firmware's layout, in the made-up face or in the faces of a fonts
// image, and prints pages as text. It prints the page shown when a chapter
// is entered at some place, the page after a line and the page before one,
// every page of a chapter or of a book with each way of reaching a page
// tested against the others, and the page that an entry of the table of
// contents leads to. It also draws a page, and the reader's screens, as
// images.

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <expected>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include "books/page_finder.h"
#include "core/block_file.h"
#include "core/checksum.h"
#include "core/endian.h"
#include "core/nor_flash.h"
#include "core/storage.h"
#include "desktop/device_profile.h"
#include "draw/font.h"
#include "draw/glyph_store.h"
#include "epub/bundle.h"
#include "epub/segment.h"
#include "hw/read_file.h"
#include "image_panel.h"
#include "layout/block_setting.h"
#include "layout/chapter_hyphenators.h"
#include "layout/face_measure.h"
#include "layout/face_setting.h"
#include "layout/hyphenator.h"
#include "layout/list_marker.h"
#include "layout/made_up_face.h"
#include "layout/made_up_setting.h"
#include "layout/page_digest.h"
#include "layout/paragraph_setter.h"
#include "page_image.h"
#include "pager.h"
#include "reader/text_choices.h"
#include "screen_image.h"
#include "support/one_file.h"
#include "support/text.h"

namespace {

// The margin, in pixels, that the application leaves around a book's text
// unless told otherwise (app/src/app.cpp).
constexpr std::uint16_t kReaderMargin = 8;

using bn::core::StorageStatus;
using bn::epub::Bundle;
using bn::epub::BundleChapter;
using bn::epub::BundleStatus;
using bn::epub::BundleTable;
using bn::epub::SegmentPlace;
using bn::epub::SegmentReader;
using bn::epub::SegmentStatus;
using bn::layout::Hyphenator;
using bn::tools::ChapterLine;
using bn::tools::LineRef;
using bn::tools::Page;
using bn::tools::PageGeometry;
using bn::tools::Pager;
using bn::tools::Printable;
using bn::tools::SetBlock;

void PrintUsage(const char* program) {
  std::fprintf(stderr,
               "usage: %s lines BUNDLE CHAPTER [FIRST [COUNT]] [OPTIONS]\n"
               "       %s page BUNDLE CHAPTER PLACE [OPTIONS]\n"
               "       %s forward BUNDLE CHAPTER BLOCK INTO [OPTIONS]\n"
               "       %s back BUNDLE CHAPTER BLOCK INTO [OPTIONS]\n"
               "       %s back BUNDLE CHAPTER end [OPTIONS]\n"
               "       %s walk BUNDLE [CHAPTER] [--pages] [OPTIONS]\n"
               "       %s figures BUNDLE [OPTIONS]\n"
               "       %s glyphs BUNDLE --fonts IMAGE [--store FILE [--store-kb N]] [OPTIONS]\n"
               "       %s contents BUNDLE ENTRY [OPTIONS]\n"
               "       %s screen NAME --fonts IMAGE --image FILE [OPTIONS]\n"
               "\n"
               "Lays out a chapter of a bundle in pages. The tool reads the chapter as the\n"
               "firmware does, and lays it out with the firmware's own paragraph setter and page\n"
               "chooser: in the made-up face that bn-lines uses, or with --fonts in the faces of\n"
               "a fonts image, as the reader lays out a book. CHAPTER is a document of the\n"
               "book's spine, from 0.\n"
               "\n"
               "lines prints the lines of COUNT blocks, starting at block FIRST (every block, if\n"
               "neither is given). For each block it prints a line with the block's number, its\n"
               "kind, its level, how many characters it has, how many characters come before it\n"
               "and how many lines it has, and, for the first block of a list item, the marker\n"
               "before it; then the block's lines.\n"
               "\n"
               "page prints the page shown when the chapter is entered at PLACE: the page that\n"
               "begins with the line that holds the place, or a little above it where that line\n"
               "is kept with the lines before it. PLACE is one of\n"
               "\n"
               "  start               the chapter's first line\n"
               "  block B [INTO]      INTO characters into block B\n"
               "  characters N        character N of the chapter\n"
               "  source S [INTO]     INTO characters into the last block that begins at or\n"
               "                      before place S in the source document, which is the form\n"
               "                      of a saved position\n"
               "  id NAME             the id NAME in the document\n"
               "\n"
               "forward prints the page that begins with the line that holds character INTO of\n"
               "BLOCK. back prints the page that ends with the line above that line; with end in\n"
               "place of BLOCK and INTO, it prints the chapter's last page, filled upward from\n"
               "the chapter's end. Where filling upward reaches a line that starts a page, back\n"
               "prints the page filled down from that line. Above a chapter's first line, it\n"
               "prints the last page of the nearest earlier chapter that has been imported.\n"
               "\n"
               "walk lays out every page of CHAPTER, or of every imported chapter, from its\n"
               "first line to its last. Then it checks the other ways of reaching a page against\n"
               "those pages: the page above each page, and the page shown at each place where a\n"
               "reader might enter the chapter. With --pages it prints where each page begins.\n"
               "walk exits with 1 if any of them disagrees.\n"
               "\n"
               "figures lays out every imported chapter in three ways, as the pages check does\n"
               "on a device, and prints for each way the number of pages and of lines and the\n"
               "checksum of the pages, which the pages check logs for the same bundle. Down\n"
               "begins each page where the page before it ended. Up begins at the chapter's end,\n"
               "and each page is the page above the page before. Entered lays out again each\n"
               "page that down reached, as the page shown when the chapter is entered at that\n"
               "page's first line.\n"
               "\n"
               "glyphs draws every page of every imported chapter as a device draws it, from\n"
               "the book's first page to its last, and prints a line for each page: its chapter\n"
               "and its number in the chapter, its lines, the glyphs placed on it, how many of\n"
               "them are different glyphs, and each glyph that no earlier page placed, as its\n"
               "face in the image, its number in the face, the bytes of its picture and its\n"
               "character. It first prints a line for each face of the image. With --store, it\n"
               "also looks up every glyph placed in a glyph store, stores each one the store\n"
               "lacks, and prints what that cost. The store is FILE, which holds a flash's\n"
               "bytes: the tool makes it, erased, if there is no such file (--store-kb N for\n"
               "its size in KiB, 2048 unless given), and writes it back at the end, so that the\n"
               "next book finds this book's glyphs. Existing files must be glyph stores.\n"
               "\n"
               "contents prints the page that entry ENTRY of the table of contents, from 0,\n"
               "leads to.\n"
               "\n"
               "screen draws one of the reader's own screens, such as a list of its menu, with\n"
               "the reader's code and made-up contents. Given a NAME that it does not know, it\n"
               "lists the screens.\n"
               "\n"
               "  --width N           the width of the page's text, in quarters of a pixel\n"
               "                      (default: 1760)\n"
               "  --height N          the height of the page's text, in pixels (default: 760)\n"
               "  --most-lines N      the most lines that a page holds, with each line of each cell\n"
               "                      of a table counted, 8 at the least (default: as many as a\n"
               "                      page of the book viewer, 128; for figures, as many as fit)\n"
               "  --table TABLE       the hyphenation table to break words with, the output of\n"
               "                      bn-hyphen pack; the tool breaks only words in the language\n"
               "                      that the table declares (default: no hyphenation)\n"
               "  --default-language TAG\n"
               "                      the language to assume for a book that names none\n"
               "                      (default: the language of TABLE)\n"
               "  --fonts IMAGE       the fonts image to lay out the text in, the output of\n"
               "                      bn-font build (default: the made-up face)\n"
               "  --face KIND         serif or sans: the kind of face for the book's own text,\n"
               "                      with --fonts (default: serif)\n"
               "  --size N            the text size in pixels, with --fonts; the tool uses the\n"
               "                      nearest size that the image has (default: 30)\n"
               "  --body-after N      how many characters of imported text settle the body\n"
               "                      class of a book with a chapter that has not been\n"
               "                      imported, with --fonts (default: the reader's,\n"
               "                      layout::kBodyClassCharacters)\n"
               "  --spacing M,I,S,L,X,W,T\n"
               "                      the limits on a book's spacing, each in thousandths or\n"
               "                      none: a margin, of the page's width; an indent, of the\n"
               "                      page's width; the space above or below a block, of the\n"
               "                      page's height; the least and the most line height, of\n"
               "                      the text's size; and the most space that letter spacing\n"
               "                      adds after a character, and the most that it takes away,\n"
               "                      of the text's size, with --fonts (default: the reader's\n"
               "                      limits, layout::SpacingLimits)\n"
               "  --justify HOW       ragged, book or justified: how to align the lines that the\n"
               "                      book aligns to the start or justifies, with --fonts\n"
               "                      (default: book; the reader's default is ragged)\n"
               "  --hyphens H,R,L     what ending lines that are not justified with hyphens\n"
               "                      costs, with --fonts, each as the gap at a line's end\n"
               "                      that costs as much, in thousandths of the text's size:\n"
               "                      a hyphen; a hyphen on the line after one, in addition;\n"
               "                      and a hyphen on the line before a paragraph's last\n"
               "                      line, in addition (default: the reader's,\n"
               "                      layout::kRaggedHyphens)\n"
               "  --justified-hyphens H,R,L\n"
               "                      the same, for justified lines (default: the reader's,\n"
               "                      layout::kJustifiedHyphens)\n"
               "\n"
               "With --image FILE, page, forward, back and contents also draw the page as the\n"
               "book viewer draws it on a device, and write it to FILE as a PNG. --image needs\n"
               "--fonts, and the page is the device's panel less the margin, in place of --width\n"
               "and --height. The tool makes the book's pictures from its EPUB, the file beside\n"
               "the bundle with .epub in place of .bundle, and caches them in\n"
               ".biblionaut/pictures beside the bundle.\n"
               "\n"
               "  --device NAME       the device to draw for, one of those that the desktop\n"
               "                      simulates: x4 (default), x3, t5, a4, a4lite or metalio4\n"
               "  --margin N          the space around the text, in pixels (default: 8, the\n"
               "                      reader's), at most a quarter of the panel's narrower side\n"
               "  --glyphs            print each glyph placed: its position and size, its face\n"
               "                      and its character\n"
               "  --parts             with screen, print each piece of text and each rectangle\n"
               "                      placed, and each area where a tap does something\n"
               "\n"
               "The tool prints a page as a line with the chapter, where the page begins and\n"
               "ends (a block and a character in it, or \"end\"), how many lines the page has, how\n"
               "far down they reach, whether the page was filled down from its first line or up\n"
               "from its last, and \"cut-short\" where it ended early because it had as many lines\n"
               "as a page of the book viewer may hold. Then it prints each of the page's lines:\n"
               "the block, the characters of the block that are on the line (from, and up to),\n"
               "their width, the line's height, the space above it, and letters for what the line\n"
               "is (k kept with the line before, s starts a page, h ends with a hyphen, l the last\n"
               "line of its paragraph, a number the lines beside a drop cap from this one down, r\n"
               "in the same table row as the line before, or - for none of these); for a line of a\n"
               "table row laid out side by side, \"cell\" and where its cell's lines begin and how\n"
               "wide they may be; and after a bar, the line's text. A picture prints as \\x1A,\n"
               "and a backslash or any other byte below a space as \\xNN.\n",
               program, program, program, program, program, program, program, program, program, program);
}

bool Number(const std::string& word, std::uint64_t most, std::uint32_t& value) {
  char* end = nullptr;
  const unsigned long long number = std::strtoull(word.c_str(), &end, 10);
  if (word.empty() || end == nullptr || *end != '\0' || number > most) {
    return false;
  }
  value = static_cast<std::uint32_t>(number);
  return true;
}

struct Options {
  PageGeometry geometry;
  bool geometryGiven = false;            // --width or --height.
  std::optional<std::size_t> mostLines;  // The most lines on a page, or the command's own number.
  bn::layout::SpacingLimits spacing;
  std::string tablePath;
  std::optional<std::string> defaultLanguage;
  std::string fontsPath;
  bn::draw::FaceRole kind = bn::draw::FaceRole::kSerif;
  std::uint16_t size = 30;
  std::uint64_t bodyAfter = bn::layout::kBodyClassCharacters;
  bn::layout::Justification justification = bn::layout::Justification::kAsTheBook;
  bn::layout::HyphenGaps raggedHyphens = bn::layout::kRaggedHyphens;
  bn::layout::HyphenGaps justifiedHyphens = bn::layout::kJustifiedHyphens;
  bool pages = false;
  // A page drawn as an image: where it is written, and the device and the
  // margin it is drawn for.
  std::string imagePath;
  std::string device = "x4";
  std::uint16_t margin = kReaderMargin;
  bool glyphs = false;
  bool parts = false;
  std::string storePath;         // For glyphs: the file of a glyph store's flash,
  std::uint32_t storeKb = 2048;  // and its size if the tool makes it.
  bn::tools::ImagePanel panel;
  bool touch = false;              // Whether the device has a touch panel,
  bool light = false;              // whether it has a front light,
  bool haptics = false;            // whether it has a vibration motor,
  bool wallClock = false;          // whether it keeps local time,
  bool buttonRow = false;          // and whether four buttons stand below its page.
  std::vector<std::string> words;  // The arguments after the command that are not options.
};

// Reads limits as --spacing specifies them: seven values separated by commas,
// each a number of thousandths or "none".
bool Limits(const std::string& word, bn::layout::SpacingLimits& limits) {
  std::array<std::uint16_t, 7> values{};
  std::size_t at = 0;
  for (std::size_t i = 0; i < values.size(); ++i) {
    const std::size_t comma = std::min(word.find(',', at), word.size());
    const std::string value = word.substr(at, comma - at);
    std::uint32_t number = 0;
    // For the least line height, "none" means a least of 0.
    if (value == "none") {
      values.at(i) = i == 3 ? 0 : bn::layout::kNoSpacingLimit;
    } else if (Number(value, bn::layout::kNoSpacingLimit - 1, number)) {
      values.at(i) = static_cast<std::uint16_t>(number);
    } else {
      return false;
    }
    if ((comma == word.size()) != (i + 1 == values.size())) {
      return false;
    }
    at = comma + 1;
  }
  limits = {.mostMargin = values[0],
            .mostIndent = values[1],
            .mostSpace = values[2],
            .leastLineHeight = values[3],
            .mostLineHeight = values[4],
            .mostLetterSpacing = values[5],
            .mostLetterTightening = values[6]};
  return true;
}

// Reads what hyphens cost as --hyphens and --justified-hyphens specify it:
// three numbers of thousandths, separated by commas.
bool Gaps(const std::string& word, bn::layout::HyphenGaps& gaps) {
  std::array<std::uint16_t, 3> values{};
  std::size_t at = 0;
  for (std::size_t i = 0; i < values.size(); ++i) {
    const std::size_t comma = std::min(word.find(',', at), word.size());
    std::uint32_t number = 0;
    if (!Number(word.substr(at, comma - at), 65535, number) || (comma == word.size()) != (i + 1 == values.size())) {
      return false;
    }
    values.at(i) = static_cast<std::uint16_t>(number);
    at = comma + 1;
  }
  gaps = {.hyphen = values[0], .inARow = values[1], .beforeLastLine = values[2]};
  return true;
}

// Reads how lines are aligned, as --justify names it.
bool Justification(const std::string& word, bn::layout::Justification& justification) {
  if (word == "ragged") {
    justification = bn::layout::Justification::kRagged;
  } else if (word == "book") {
    justification = bn::layout::Justification::kAsTheBook;
  } else if (word == "justified") {
    justification = bn::layout::Justification::kJustified;
  } else {
    return false;
  }
  return true;
}

bool Parse(const std::vector<std::string>& arguments, Options& options) {
  for (std::size_t i = 0; i < arguments.size(); ++i) {
    const std::string& argument = arguments[i];
    const bool hasValue = i + 1 < arguments.size();
    std::uint32_t number = 0;
    if (argument == "--pages") {
      options.pages = true;
    } else if (argument == "--width" && hasValue && Number(arguments[++i], 65535, number) && number >= 40) {
      options.geometry.width = static_cast<std::uint16_t>(number);
      options.geometryGiven = true;
    } else if (argument == "--height" && hasValue && Number(arguments[++i], 65535, number) && number >= 1) {
      options.geometry.height = static_cast<std::uint16_t>(number);
      options.geometryGiven = true;
    } else if (argument == "--most-lines" && hasValue && Number(arguments[++i], 65536, number) &&
               number >= bn::layout::ChapterPager::kMinLines) {
      options.mostLines = number;
    } else if (argument == "--justify" && hasValue && Justification(arguments[i + 1], options.justification)) {
      ++i;
    } else if (argument == "--image" && hasValue) {
      options.imagePath = arguments[++i];
    } else if (argument == "--device" && hasValue) {
      options.device = arguments[++i];
    } else if (argument == "--margin" && hasValue && Number(arguments[++i], 65535, number)) {
      options.margin = static_cast<std::uint16_t>(number);
    } else if (argument == "--glyphs") {
      options.glyphs = true;
    } else if (argument == "--parts") {
      options.parts = true;
    } else if (argument == "--store" && hasValue) {
      options.storePath = arguments[++i];
    } else if (argument == "--store-kb" && hasValue && Number(arguments[++i], 16384, number) && number != 0) {
      options.storeKb = number;
    } else if (argument == "--table" && hasValue) {
      options.tablePath = arguments[++i];
    } else if (argument == "--default-language" && hasValue) {
      options.defaultLanguage = arguments[++i];
    } else if (argument == "--fonts" && hasValue) {
      options.fontsPath = arguments[++i];
    } else if (argument == "--face" && hasValue && (arguments[i + 1] == "serif" || arguments[i + 1] == "sans")) {
      options.kind = arguments[++i] == "sans" ? bn::draw::FaceRole::kSans : bn::draw::FaceRole::kSerif;
    } else if (argument == "--size" && hasValue && Number(arguments[++i], 65535, number) && number >= 1) {
      options.size = static_cast<std::uint16_t>(number);
    } else if (argument == "--body-after" && hasValue && Number(arguments[++i], 1000000000, number)) {
      options.bodyAfter = number;
    } else if (argument == "--spacing" && hasValue) {
      if (!Limits(arguments[++i], options.spacing)) {
        return false;
      }
    } else if (argument == "--hyphens" && hasValue) {
      if (!Gaps(arguments[++i], options.raggedHyphens)) {
        return false;
      }
    } else if (argument == "--justified-hyphens" && hasValue) {
      if (!Gaps(arguments[++i], options.justifiedHyphens)) {
        return false;
      }
    } else if (argument.starts_with("--")) {
      return false;
    } else {
      options.words.push_back(argument);
    }
  }
  return true;
}

// A bundle file opened for reading, and the bundle that it holds.
class OpenBundle {
 public:
  explicit OpenBundle(const std::string& path) : storage_(path) {
    if (storage_.Start() != StorageStatus::kOk ||
        file.Open(storage_, "/bundle", bn::core::OpenMode::kRead) != StorageStatus::kOk) {
      std::fprintf(stderr, "error: cannot read %s\n", path.c_str());
      return;
    }
    if (const BundleStatus status = bundle.Open(file); status != BundleStatus::kOk) {
      std::fprintf(stderr, "error: %s: %s\n", path.c_str(), bn::epub::BundleStatusName(status));
      return;
    }
    // The tool treats a language that cannot be read as no language named,
    // as the firmware does.
    language = bundle.ReadString(bn::epub::BundleString::kLanguage, languageRoom_).value_or(std::string_view{});
    ok = true;
  }

 private:
  bn::tools::OneFile storage_;
  std::vector<std::uint8_t> buffer_ = std::vector<std::uint8_t>(bn::epub::kBundlePageBytes);
  std::vector<std::uint8_t> page_ = std::vector<std::uint8_t>(bn::epub::kBundlePageBytes);
  std::array<std::uint8_t, bn::epub::kSegmentMostLanguage> languageRoom_{};

 public:
  bn::core::BlockFile file{buffer_};
  Bundle bundle{page_};
  // The book's own language.
  std::string_view language;
  bool ok = false;
};

// What a book's text is laid out in: the made-up face, with the made-up
// rules for what a block measures (layout/made_up_setting.h), or the faces
// of a fonts image, with the rules that the firmware lays out a book by.
class Setting {
 public:
  Setting(const Options& options, Hyphenator* hyphenator, const bn::epub::BundleTotals& totals)
      : madeUp_(options.geometry, options.spacing),
        inFaces_(!options.fontsPath.empty()),
        hyphenators_(hyphenator, hyphenator != nullptr ? 1 : 0),
        defaultLanguage_(options.defaultLanguage.value_or(
            std::string(hyphenator != nullptr ? hyphenator->Language() : std::string_view()))) {
    if (!inFaces_) {
      ok = true;
      return;
    }
    const auto status = bn::hw::host::ReadWholeFile(options.fontsPath, image_) ? fonts_.Open(ImageBytes())
                                                                               : bn::draw::FontStatus::kBadImage;
    if (status != bn::draw::FontStatus::kOk) {
      std::fprintf(stderr, "error: %s: %s\n", options.fontsPath.c_str(), bn::draw::FontStatusName(status));
      return;
    }
    body_ = bn::layout::BodyClassOf(totals, options.bodyAfter);
    // The page's width is given in the measure's unit, as it is for the
    // made-up face.
    const bn::layout::ReadingChoices choices{
        .kind = options.kind,
        .size = options.size,
        .body = body_,
        .pageWidth = static_cast<std::uint16_t>(options.geometry.width / bn::layout::FaceMeasure::kUnitsToAPixel),
        .pageHeight = options.geometry.height,
        .pageMargin = options.imagePath.empty() ? bn::layout::kAnyMargin : options.margin,
        .justification = options.justification,
        .spacing = options.spacing,
        .raggedHyphens = options.raggedHyphens,
        .justifiedHyphens = options.justifiedHyphens};
    if (!faces_.Choose(choices)) {
      std::fprintf(stderr, "error: %s has no regular %s face\n", options.fontsPath.c_str(),
                   options.kind == bn::draw::FaceRole::kSans ? "sans" : "serif");
      return;
    }
    kind_ = options.kind;
    ok = true;
  }

  bn::layout::BlockSetting& Blocks() { return inFaces_ ? static_cast<bn::layout::BlockSetting&>(faces_) : madeUp_; }
  // Called once the chapter `chapter` of a book whose own language is `book`
  // is open: sets which hyphenator each of the chapter's languages uses.
  void Chapter(std::string_view book, const SegmentReader& chapter) {
    const bn::layout::ChapterHyphenators hyphenators(hyphenators_, defaultLanguage_, book, chapter);
    madeUp_.HyphenateIn(hyphenators);
    faces_.HyphenateIn(hyphenators);
  }
  bn::layout::TextMeasure& Measure() {
    return inFaces_ ? static_cast<bn::layout::TextMeasure&>(measure_) : madeUpFace_;
  }
  // The image's faces, and what lays out and measures text in them.
  const bn::draw::FontImage& Fonts() const { return fonts_; }
  std::span<const std::uint8_t> ImageBytes() const {
    return {
        reinterpret_cast<const std::uint8_t*>(image_.data()),  // NOLINT(cppcoreguidelines-pro-type-reinterpret-cast)
        image_.size()};
  }
  bn::layout::FaceSetting& Faces() { return faces_; }
  bn::layout::FaceMeasure& FaceMeasure() { return measure_; }

  // Prints what the text was laid out in, if that was an image's faces.
  void Print() const {
    if (!inFaces_) {
      return;
    }
    std::printf(
        "set in the %s at %u px, the book's body %s: the setting assigned a number a face %u times,\n"
        "and set %u runs in their block's own face with every number in use, %u with no room to hold their face\n",
        kind_ == bn::draw::FaceRole::kSans ? "sans" : "serif", static_cast<unsigned>(faces_.Size()),
        bn::layout::BodyClassName(body_), static_cast<unsigned>(faces_.FacesSet()),
        static_cast<unsigned>(faces_.RunsGivenUp()), static_cast<unsigned>(faces_.RunsNotHeld()));
  }

  bool ok = false;

 private:
  bn::layout::MadeUpSetting madeUp_;
  bn::layout::MadeUpFace madeUpFace_;
  bool inFaces_;
  std::string image_;
  bn::draw::FontImage fonts_;
  bn::layout::FaceMeasure measure_;
  bn::layout::FaceSetting faces_{fonts_, measure_};
  bn::layout::BodyClass body_ = bn::layout::BodyClass::kUndetermined;
  bn::draw::FaceRole kind_ = bn::draw::FaceRole::kSerif;
  std::span<Hyphenator> hyphenators_;
  std::string defaultLanguage_;
};

// A chapter of a bundle, opened to be laid out in pages. A page holds at most
// as many lines as --most-lines specifies. Without that option it holds
// `mostLines`, which is as many as a page of the book viewer holds unless the
// command specifies another number.
class OpenChapter {
 public:
  OpenChapter(OpenBundle& opened, std::size_t number, const Options& options, Setting& setting,
              std::size_t mostLines = bn::reader::PageFinder::kMostLines)
      : pager(reader, options.geometry, options.mostLines.value_or(mostLines), setting.Blocks(), setting.Measure()) {
    const std::expected<BundleChapter, BundleStatus> read = opened.bundle.ReadChapter(number);
    if (!read) {
      std::fprintf(stderr, "error: the bundle has no chapter %zu\n", number);
      return;
    }
    record = *read;
    if (!bn::epub::HoldsText(record.state) || !bn::epub::IsImported(record.state)) {
      std::fprintf(stderr, "error: chapter %zu is not imported\n", number);
      return;
    }
    if (const SegmentStatus status = reader.Open(opened.file, record); status != SegmentStatus::kOk) {
      std::fprintf(stderr, "error: chapter %zu: %s\n", number, bn::epub::SegmentStatusName(status));
      return;
    }
    setting.Chapter(opened.language, reader);
    ok = true;
  }

 private:
  std::vector<std::uint8_t> page_ = std::vector<std::uint8_t>(bn::epub::kBundlePageBytes);

 public:
  BundleChapter record;
  SegmentReader reader{page_};
  Pager pager;
  bool ok = false;
};

// Whether a chapter has a segment to lay out, which means that it was
// imported. A chapter of which only the start was imported has no last page.
bool IsImported(Bundle& bundle, std::size_t number) {
  const std::expected<BundleChapter, BundleStatus> record = bundle.ReadChapter(number);
  return record && bn::epub::HoldsText(record->state) && bn::epub::IsImported(record->state);
}

std::string Where(const Pager& pager, LineRef line, const std::optional<ChapterLine>& at) {
  if (line == pager.End() || !at) {
    return "end";
  }
  return std::to_string(line.block) + "+" + std::to_string(at->begin);
}

// Returns a copy of the line that a reference points to, since the pager
// keeps only a fixed number of laid-out blocks and drops one to make room
// for another. Returns none for the chapter's end, and where the chapter
// could not be read.
std::optional<ChapterLine> LineAt(Pager& pager, LineRef line) {
  std::shared_ptr<const SetBlock> set;
  if (line == pager.End() || !pager.Block(line.block, set) || line.line >= set->lines.size()) {
    return std::nullopt;
  }
  return set->lines[line.line];
}

void PrintLine(std::uint32_t block, const ChapterLine& line) {
  std::string flags;
  flags += line.keep ? "k" : "";
  flags += line.starts ? "s" : "";
  flags += line.hyphen ? "h" : "";
  flags += line.last ? "l" : "";
  flags += line.beside != 0 ? std::to_string(line.beside) : "";
  flags += line.sameRow ? "r" : "";
  flags += line.picture ? "p" : "";
  // A line in a row of a table laid out side by side also shows its cell.
  const std::string cell =
      line.room != 0 ? " cell " + std::to_string(line.left) + "+" + std::to_string(line.room) : std::string();
  // An indented line in a block that keeps its spaces shows how far in it is.
  const std::string indent = line.indent != 0 ? " indent " + std::to_string(line.indent) : std::string();
  std::printf("%u %u %u %u %u %u %s%s%s |%s\n", static_cast<unsigned>(block), static_cast<unsigned>(line.begin),
              static_cast<unsigned>(line.end), static_cast<unsigned>(line.width), static_cast<unsigned>(line.height),
              static_cast<unsigned>(line.gap), flags.empty() ? "-" : flags.c_str(), cell.c_str(), indent.c_str(),
              Printable(line.text).c_str());
}

int Failed(const Pager& pager) {
  std::fprintf(stderr, "error: %s\n", pager.Error().c_str());
  return 1;
}

int PrintPage(std::size_t chapter, Pager& pager, const Page& page) {
  if (!page.found) {
    std::printf("no page\n");
    return 0;
  }
  const std::optional<ChapterLine> first = LineAt(pager, page.first);
  const std::optional<ChapterLine> next = LineAt(pager, page.next);
  if (!first) {
    return Failed(pager);
  }
  std::printf("page chapter %zu from %s to %s lines %zu height %u %s%s\n", chapter,
              Where(pager, page.first, first).c_str(), Where(pager, page.next, next).c_str(), page.lines.size(),
              static_cast<unsigned>(page.height), page.filledDown ? "down" : "up", page.cutShort ? " cut-short" : "");
  for (const LineRef line : page.lines) {
    const std::optional<ChapterLine> at = LineAt(pager, line);
    if (!at) {
      return Failed(pager);
    }
    PrintLine(line.block, *at);
  }
  return 0;
}

// Writes `image` as the PNG that --image names. Returns false, and prints
// why, if it cannot.
bool WriteImage(const Options& options, const bn::tools::PanelImage& image) {
  const std::vector<std::uint8_t> png = bn::tools::PanelPng(image);
  std::ofstream file(options.imagePath, std::ios::binary);
  file.write(reinterpret_cast<const char*>(png.data()),  // NOLINT(cppcoreguidelines-pro-type-reinterpret-cast)
             static_cast<std::streamsize>(png.size()));
  file.close();
  if (!file) {
    std::fprintf(stderr, "error: cannot write %s\n", options.imagePath.c_str());
    return false;
  }
  return true;
}

// Prints the line that describes `image`, with `pictures`, which says how
// many of the page's pictures were shown, before its checksum.
void PrintImage(const Options& options, const bn::tools::PanelImage& image, const std::string& pictures) {
  std::printf("image %s: %ux%u, %s, margin %u, %u levels: glyphs %zu,%s checksum %08x\n", options.imagePath.c_str(),
              static_cast<unsigned>(image.panel.width), static_cast<unsigned>(image.panel.height),
              options.device.c_str(), static_cast<unsigned>(options.margin), static_cast<unsigned>(image.panel.levels),
              image.glyphs.size(), pictures.c_str(), static_cast<unsigned>(bn::core::Crc32(image.levels)));
}

// With --glyphs, prints a line for each glyph placed.
void PrintGlyphs(const Options& options, const bn::draw::FontImage& fonts, const bn::tools::PanelImage& image) {
  if (!options.glyphs) {
    return;
  }
  const std::vector<std::string> names = bn::tools::GlyphNames(fonts, image.glyphs);
  for (std::size_t i = 0; i < image.glyphs.size(); ++i) {
    const bn::ui::GlyphPanel::Placed& glyph = image.glyphs[i];
    std::printf("glyph %d %d %u %u %s\n", static_cast<int>(glyph.x), static_cast<int>(glyph.y),
                static_cast<unsigned>(glyph.width), static_cast<unsigned>(glyph.height), names[i].c_str());
  }
}

// What the tool needs besides a page's text to draw it for --image: the
// bundle that the page belongs to, and what it is laid out in.
struct Out {
  const Options& options;
  OpenBundle& opened;
  Setting& setting;
};

// Draws `page` of `chapter` as the book viewer would on the device, writes
// it as an image, and prints what was drawn.
int DrawImage(const Out& out, std::size_t number, OpenChapter& chapter, const Page& page) {
  const Options& options = out.options;
  if (!page.found) {
    std::fprintf(stderr, "error: there is no page to draw\n");
    return 1;
  }
  const bn::tools::PageSource source{.reader = chapter.reader,
                                     .chapter = number,
                                     .lines = page.laid,
                                     .fonts = out.setting.Fonts(),
                                     .setting = out.setting.Faces(),
                                     .measure = out.setting.FaceMeasure(),
                                     .bundle = out.opened.bundle,
                                     .bundlePath = options.words[0],
                                     .margin = options.margin,
                                     .height = options.geometry.height};
  bn::tools::DrawnPage drawn;
  std::string error;
  if (!bn::tools::DrawPage(source, options.panel, drawn, error)) {
    std::fprintf(stderr, "error: %s\n", error.c_str());
    return 1;
  }
  if (!WriteImage(options, drawn.image)) {
    return 1;
  }
  std::size_t shown = 0;
  for (const bn::tools::DrawnPicture& picture : drawn.pictures) {
    shown += picture.shown ? 1 : 0;
  }
  PrintImage(options, drawn.image,
             " pictures " + std::to_string(shown) + " of " + std::to_string(drawn.pictures.size()) + ",");
  const bn::reader::PageDrawer::LeftOut& left = drawn.drawerLeftOut;
  if (drawn.image.glyphsLeftOut + left.letters + left.markers + left.pictures != 0) {
    std::printf("left out: glyphs %zu, drop caps' glyphs %zu, markers %zu, pictures %zu\n", drawn.image.glyphsLeftOut,
                left.letters, left.markers, left.pictures);
  }
  for (const bn::tools::DrawnPicture& picture : drawn.pictures) {
    if (!picture.shown) {
      std::printf("picture %u, %ux%u: not shown, %s\n", static_cast<unsigned>(picture.number) + 1,
                  static_cast<unsigned>(picture.width), static_cast<unsigned>(picture.height), picture.note.c_str());
    }
  }
  PrintGlyphs(options, out.setting.Fonts(), drawn.image);
  return 0;
}

// Draws the screen `name` as the device shows it, writes it as an image, and
// prints what was drawn.
int DrawScreen(const std::string& name, const Options& options, Hyphenator* hyphenator) {
  if (options.imagePath.empty()) {
    std::fprintf(stderr, "error: screen draws an image, so it needs --fonts and --image\n");
    return 1;
  }
  Setting setting(options, nullptr, {});
  if (!setting.ok) {
    return 1;
  }
  const bn::tools::ScreenSource source{.fonts = setting.Fonts(),
                                       .setting = setting.Faces(),
                                       .measure = setting.FaceMeasure(),
                                       .justification = options.justification,
                                       .hyphenator = hyphenator,
                                       .margin = options.margin,
                                       .deviceName = bn::hw::FindDevice(options.device)->config.name,
                                       .touch = options.touch,
                                       .light = options.light,
                                       .haptics = options.haptics,
                                       .wallClock = options.wallClock,
                                       .buttonRow = options.buttonRow};
  bn::tools::PanelImage image;
  std::vector<bn::tools::TapArea> taps;
  std::string error;
  if (!bn::tools::DrawScreen(name, source, options.panel, image, taps, error)) {
    std::fprintf(stderr, "error: %s\n", error.c_str());
    return 1;
  }
  if (!WriteImage(options, image)) {
    return 1;
  }
  PrintImage(options, image, "");
  PrintGlyphs(options, setting.Fonts(), image);
  if (options.parts) {
    for (const std::string& part : bn::tools::PlacedParts(setting.Fonts(), image.glyphs)) {
      std::printf("%s\n", part.c_str());
    }
    for (const bn::tools::TapArea& tap : taps) {
      std::printf("tap %d %d %d %d %s\n", static_cast<int>(tap.left), static_cast<int>(tap.top),
                  static_cast<int>(tap.right), static_cast<int>(tap.bottom), tap.does.c_str());
    }
  }
  return 0;
}

// Prints a page, and draws it if --image requests an image of it.
int Give(const Out& out, std::size_t number, OpenChapter& chapter, const Page& page) {
  const int printed = PrintPage(number, chapter.pager, page);
  if (printed != 0 || out.options.imagePath.empty()) {
    return printed;
  }
  return DrawImage(out, number, chapter, page);
}

int Lines(OpenChapter& chapter, std::uint32_t first, std::uint32_t count) {
  const std::uint32_t blocks = chapter.reader.Blocks();
  for (std::uint32_t block = first; block < blocks && block - first < count; ++block) {
    std::shared_ptr<const SetBlock> set;
    if (!chapter.pager.Block(block, set)) {
      return Failed(chapter.pager);
    }
    std::array<char, bn::layout::kMostMarkerBytes> room{};
    const std::string_view marker = bn::layout::MarkerText(set->marker, set->markerNumber, room);
    // The markers of the items around the block's item, each that has text.
    std::string outer;
    for (const auto& [kind, number] : set->outer) {
      std::array<char, bn::layout::kMostMarkerBytes> outerRoom{};
      const std::string_view text = bn::layout::MarkerText(kind, number, outerRoom);
      outer += text.empty() ? std::string() : " outer " + std::string(text);
    }
    std::printf("block %u kind %u level %u characters %u before %u lines %zu%s%.*s%s\n", static_cast<unsigned>(block),
                static_cast<unsigned>(set->kind), static_cast<unsigned>(set->level),
                static_cast<unsigned>(set->characters), static_cast<unsigned>(set->charactersBefore), set->lines.size(),
                marker.empty() ? "" : " marker ", static_cast<int>(marker.size()), marker.data(), outer.c_str());
    for (const ChapterLine& line : set->lines) {
      PrintLine(block, line);
    }
  }
  return 0;
}

// Finds the place given by the words that follow a command's name, as a
// block and how far into it. Sets `atEnd` if the place is the chapter's end.
int FindPlace(OpenChapter& chapter, const std::vector<std::string>& words, std::size_t from, std::uint32_t& block,
              std::uint32_t& into, bool& atEnd) {
  SegmentReader& reader = chapter.reader;
  const std::string what = from < words.size() ? words[from] : "";
  const std::size_t given = words.size() - std::min(words.size(), from + 1);
  std::uint32_t number = 0;
  std::uint32_t further = 0;
  SegmentStatus status = SegmentStatus::kMisused;
  into = 0;
  atEnd = false;
  if (what == "start" && given == 0) {
    block = 0;
    atEnd = reader.Blocks() == 0;
    return 0;
  }
  if (what == "id" && given == 1) {
    status = reader.FindAnchor(words[from + 1]);
  } else if ((given == 1 || (given == 2 && what != "characters")) && Number(words[from + 1], 0xFFFFFFFFULL, number) &&
             (given == 1 || Number(words[from + 2], 0xFFFFFFFFULL, further))) {
    status = what == "block"        ? reader.FindBlock(number)
             : what == "characters" ? reader.FindCharacters(number)
             : what == "source"     ? reader.FindSource(number)
                                    : SegmentStatus::kMisused;
  }
  if (status == SegmentStatus::kMisused) {
    std::fprintf(stderr, "error: a place is start, block B [INTO], characters N, source S [INTO] or id NAME\n");
    return 2;
  }
  if (status != SegmentStatus::kOk) {
    std::fprintf(stderr, "error: looking for the place: %s\n", bn::epub::SegmentStatusName(status));
    return 1;
  }
  const SegmentPlace& place = reader.Place();
  if (!place.found) {
    std::fprintf(stderr, "error: the chapter has no such place\n");
    return 1;
  }
  block = place.block;
  into = place.into + further;
  atEnd = place.atEnd;
  return 0;
}

// Prints the page shown when a chapter is entered at a place, or, at the
// chapter's end, its last page, filled upward.
int Enter(const Out& out, std::size_t number, OpenChapter& chapter, std::uint32_t block, std::uint32_t into,
          bool atEnd) {
  Page page;
  if (atEnd ? !chapter.pager.Back(chapter.pager.End(), page) : !chapter.pager.Entering(block, into, page)) {
    return Failed(chapter.pager);
  }
  return Give(out, number, chapter, page);
}

Hyphenator* OpenTable(const Options& options, std::string& bytes, Hyphenator& hyphenator, bool& failed) {
  failed = false;
  if (options.tablePath.empty()) {
    return nullptr;
  }
  const bool read = bn::hw::host::ReadWholeFile(options.tablePath, bytes);
  const std::span<const std::uint8_t> table(
      reinterpret_cast<const std::uint8_t*>(bytes.data()),  // NOLINT(cppcoreguidelines-pro-type-reinterpret-cast)
      bytes.size());
  const bn::layout::HyphenStatus status = read ? hyphenator.Open(table) : bn::layout::HyphenStatus::kBadTable;
  if (status != bn::layout::HyphenStatus::kOk) {
    std::fprintf(stderr, "error: %s: %s\n", options.tablePath.c_str(), bn::layout::HyphenStatusName(status));
    failed = true;
    return nullptr;
  }
  return &hyphenator;
}

// The results of a walk through a chapter.
struct Walked {
  std::uint64_t pages = 0;
  std::uint64_t lines = 0;
  std::uint64_t blocks = 0;
  std::uint64_t characters = 0;
  std::uint64_t backs = 0;
  std::uint64_t entered = 0;
  // Blocks whose records state that they begin with a drop cap, and those of
  // them for which the setting laid out the drop cap.
  std::uint64_t capitals = 0;
  std::uint64_t dropped = 0;
  std::uint32_t checksum = 0;
};

// Walks every page of a chapter, and tests the other ways of reaching a page
// against those pages. Returns false, and prints what was wrong, if any of them
// disagrees or the chapter cannot be read.
bool Walk(std::size_t number, OpenChapter& chapter, bool printPages, Walked& walked) {
  Pager& pager = chapter.pager;
  const auto wrong = [number](const std::string& what) {
    std::fprintf(stderr, "error: chapter %zu: %s\n", number, what.c_str());
    return false;
  };
  const auto name = [&pager](LineRef line) { return Where(pager, line, LineAt(pager, line)); };

  // Down from the first line: each page begins where the one before ends.
  std::vector<Page> pages;
  for (LineRef first{}; first != pager.End();) {
    Page page;
    if (!pager.Forward(first, page)) {
      return wrong(pager.Error());
    }
    if (!page.found || page.lines.empty() || page.lines.front() != first || !(page.next > first)) {
      return wrong("the page from " + name(first) + " does not begin there, or is empty");
    }
    first = page.next;
    pages.push_back(page);
  }
  std::uint64_t lines = 0;
  std::set<LineRef> firsts;
  for (const Page& page : pages) {
    lines += page.lines.size();
    firsts.insert(page.first);
    const std::string where = name(page.first) + "\n";
    walked.checksum = bn::core::Crc32(
        {reinterpret_cast<const std::uint8_t*>(where.data()),  // NOLINT(cppcoreguidelines-pro-type-reinterpret-cast)
         where.size()},
        walked.checksum);
    if (printPages) {
      std::printf("page chapter %zu from %s lines %zu height %u\n", number, name(page.first).c_str(), page.lines.size(),
                  static_cast<unsigned>(page.height));
    }
  }
  std::uint64_t all = 0;
  for (std::uint32_t block = 0; block < chapter.reader.Blocks(); ++block) {
    std::shared_ptr<const SetBlock> set;
    if (!pager.Block(block, set)) {
      return wrong(pager.Error());
    }
    all += set->lines.size();
    walked.capitals += set->dropped != 0 ? 1 : 0;
    walked.dropped += !set->lines.empty() && set->lines.front().beside != 0 ? 1 : 0;
  }
  if (lines != all) {
    return wrong("its pages hold " + std::to_string(lines) + " lines, but the chapter has " + std::to_string(all));
  }

  // The page above each page: either it ends where that page begins, and
  // holds the lines of the page before unless that page began with a line
  // that is kept with the line above it, or it is the page filled down from
  // a line that starts a page.
  Page above;
  if (!pager.Back(LineRef{}, above)) {
    return wrong(pager.Error());
  }
  if (above.found) {
    return wrong("there is a page above its first line");
  }
  for (std::size_t i = 1; i <= pages.size(); ++i) {
    const LineRef before = i < pages.size() ? pages[i].first : pager.End();
    if (!pager.Back(before, above)) {
      return wrong(pager.Error());
    }
    ++walked.backs;
    const std::optional<ChapterLine> began = LineAt(pager, pages[i - 1].first);
    if (!above.found || !began) {
      return wrong("there is no page above " + name(before));
    }
    if (above.filledDown) {
      const std::optional<ChapterLine> first = LineAt(pager, above.first);
      if (!first || !first->starts || !firsts.contains(above.first)) {
        return wrong("the page above " + name(before) + " was filled down from " + name(above.first) +
                     ", which does not start a page");
      }
      continue;
    }
    if (above.next != before || above.lines.empty() || above.lines.front() != above.first) {
      return wrong("the page above " + name(before) + " does not end there");
    }
    const bool mayBegin = began->starts || !began->keep;
    if (mayBegin ? above.first > pages[i - 1].first : !(above.first < before)) {
      return wrong("the page above " + name(before) + " begins at " + name(above.first) + ", below " +
                   name(pages[i - 1].first) + " where the page before began");
    }
  }

  // The page shown at each place where a reader might enter: it holds the
  // line that the place is on, and begins with that line if a page may
  // begin there. For a line in a row of a table laid out side by side, the
  // page begins with the row's first line if a page may begin there.
  LineRef rowFirst;
  ChapterLine rowLine;
  for (std::uint32_t block = 0; block < chapter.reader.Blocks(); ++block) {
    std::shared_ptr<const SetBlock> set;
    if (!pager.Block(block, set)) {
      return wrong(pager.Error());
    }
    for (std::uint32_t line = 0; line < set->lines.size(); ++line) {
      const LineRef asked{.block = block, .line = line};
      const ChapterLine at = set->lines[line];
      if (!at.sameRow) {
        rowFirst = asked;
        rowLine = at;
      }
      if (line % (1 + (block % 3)) != 0) {
        continue;
      }
      Page shown;
      if (!pager.Entering(block, at.begin, shown)) {
        return wrong(pager.Error());
      }
      ++walked.entered;
      const bool holds = std::ranges::contains(shown.lines, asked);
      if (!shown.found || !holds || shown.first > rowFirst ||
          ((rowLine.starts || !rowLine.keep) && shown.first != rowFirst)) {
        return wrong("entered at " + name(asked) + ", the page shown begins at " + name(shown.first));
      }
    }
  }
  walked.pages += pages.size();
  walked.lines += lines;
  walked.blocks += chapter.reader.Blocks();
  walked.characters += chapter.reader.Characters();
  return true;
}

// The results of walking chapters in each way, as the pages check reports them
// (checks/pages_check.h): down, up and entered.
struct Figured {
  std::size_t chapters = 0;
  std::uint64_t blocks = 0;
  std::uint64_t characters = 0;
  std::array<bn::layout::PageDigest, 3> ways;
};

// Adds a page to the checksum of a way, in the form in which the pager
// itself returns a page: its lines by their blocks and characters. Returns
// false if the chapter could not be read.
bool AddPage(std::size_t number, Pager& pager, const Page& page, bn::layout::PageDigest& digest) {
  const auto place = [&pager](LineRef line, bn::layout::ChapterPlace& at) {
    if (line == pager.End()) {
      at = {.block = line.block, .into = 0};
      return true;
    }
    const std::optional<ChapterLine> found = LineAt(pager, line);
    if (!found) {
      return false;
    }
    at = {.block = line.block, .into = found->begin};
    return true;
  };
  bn::layout::ChapterPage made;
  made.found = true;
  made.filledDown = page.filledDown;
  made.cutShort = page.cutShort;
  made.height = page.height;
  made.lines = static_cast<std::uint32_t>(page.lines.size());
  if (!place(page.first, made.first) || !place(page.next, made.next)) {
    return false;
  }
  std::vector<bn::layout::ChapterLine> lines;
  for (std::size_t i = 0; i < page.lines.size(); ++i) {
    const std::optional<ChapterLine> found = LineAt(pager, page.lines[i]);
    if (!found) {
      return false;
    }
    bn::layout::ChapterLine on;
    on.block = page.lines[i].block;
    on.begin = found->begin;
    on.end = static_cast<std::uint16_t>(found->end);
    on.width = found->width;
    on.indent = found->indent;
    on.top = page.tops[i];
    on.height = found->height;
    on.gap = found->gap;
    on.spaces = found->spaces;
    on.flags = static_cast<std::uint8_t>(
        (found->keep ? bn::layout::kLineKept : 0U) | (found->starts ? bn::layout::kLineStarts : 0U) |
        (found->hyphen ? bn::layout::kLineHyphen : 0U) | (found->last ? bn::layout::kLineLast : 0U) |
        (found->overfull ? bn::layout::kLineOverfull : 0U) | (found->first ? bn::layout::kLineFirst : 0U) |
        (found->sameRow ? bn::layout::kLineSameRow : 0U) | (found->picture ? bn::layout::kLinePicture : 0U));
    on.beside = found->beside;
    on.left = found->left;
    on.room = found->room;
    lines.push_back(on);
  }
  digest.Add(static_cast<std::uint32_t>(number), made, lines);
  return true;
}

// Walks a chapter in the three ways that the pages check does: down from its
// first line, each page starting where the one before ended; up from its end,
// each page being the one above the page before; and again through the pages
// found going down, each as the page shown when the chapter is entered at that
// page's first line.
bool Figure(std::size_t number, OpenChapter& chapter, Figured& figured) {
  Pager& pager = chapter.pager;
  const auto wrong = [number](const std::string& what) {
    std::fprintf(stderr, "error: chapter %zu: %s\n", number, what.c_str());
    return false;
  };
  ++figured.chapters;
  figured.blocks += chapter.reader.Blocks();
  figured.characters += chapter.reader.Characters();
  if (chapter.reader.Blocks() == 0) {
    return true;
  }
  Page page;
  for (LineRef at{}; at != pager.End(); at = page.next) {
    if (!pager.Forward(at, page) || !page.found || !(page.next > at) ||
        !AddPage(number, pager, page, figured.ways[0])) {
      return wrong(pager.Error().empty() ? "there is no page going down" : pager.Error());
    }
  }
  for (LineRef at = pager.End(); at != LineRef{}; at = page.first) {
    if (!pager.Back(at, page) || !page.found || !(page.first < at) || !AddPage(number, pager, page, figured.ways[1])) {
      return wrong(pager.Error().empty() ? "there is no page going up" : pager.Error());
    }
  }
  for (LineRef at{}; at != pager.End(); at = page.next) {
    const std::optional<ChapterLine> line = LineAt(pager, at);
    if (!line || !pager.Entering(at.block, line->begin, page) || !page.found || !(page.next > at) ||
        !AddPage(number, pager, page, figured.ways[2])) {
      return wrong(pager.Error().empty() ? "there is no page entered at a page's first line" : pager.Error());
    }
  }
  return true;
}

// Reads an entry of the table of contents: the chapter it leads to, and
// the name of the place there.
int ReadContents(Bundle& bundle, std::uint32_t entry, std::uint32_t& chapter, std::string& fragment) {
  if (entry >= bundle.Book().contents) {
    std::fprintf(stderr, "error: the table of contents has no entry %u\n", static_cast<unsigned>(entry));
    return 1;
  }
  const std::uint32_t bytes = bundle.Table(BundleTable::kContents).bytes;
  std::vector<std::uint8_t> table(bytes);
  if (bundle.ReadTable(BundleTable::kContents, 0, table) != BundleStatus::kOk) {
    std::fprintf(stderr, "error: cannot read the table of contents\n");
    return 1;
  }
  std::size_t at = 0;
  for (std::uint32_t i = 0;; ++i) {
    if (at + 6 > table.size()) {
      std::fprintf(stderr, "error: the table of contents is truncated\n");
      return 1;
    }
    const std::size_t fragmentBytes = table[at + 1];
    const std::size_t labelBytes = table[at + 4] | (std::size_t{table[at + 5]} << 8U);
    if (at + 6 + fragmentBytes + labelBytes > table.size()) {
      std::fprintf(stderr, "error: the table of contents is truncated\n");
      return 1;
    }
    if (i == entry) {
      chapter = table[at + 2] | (std::uint32_t{table[at + 3]} << 8U);
      fragment.assign(table.begin() + static_cast<std::ptrdiff_t>(at + 6),
                      table.begin() + static_cast<std::ptrdiff_t>(at + 6 + fragmentBytes));
      return 0;
    }
    at += 6 + fragmentBytes + labelBytes;
  }
}

// A glyph store in a file that holds a flash's bytes, for glyphs --store:
// what looking up every glyph that a book places costs, and what storing the
// ones it lacks does.
struct StoreTrial {
  std::vector<std::uint8_t> bytes;
  bn::core::MemoryNorFlash flash;
  bn::draw::GlyphStore store;
  std::uint64_t lookups = 0;
  std::uint64_t steps = 0;
  std::uint32_t mostSteps = 0;
  std::uint64_t stored = 0;
  std::uint64_t aside = 0;
  std::uint64_t groupsErased = 0;
  std::uint64_t differ = 0;
  bool ok = false;

  StoreTrial(const std::string& path, std::uint32_t kb) {
    constexpr std::uint8_t kErased = 0xFF;
    std::error_code error;
    const bool existing = std::filesystem::exists(path, error);
    if (existing) {
      const auto size = std::filesystem::file_size(path, error);
      if (error || size > std::uintmax_t{16384} * 1024) {
        std::fprintf(stderr, "error: %s: cannot read glyph store or file exceeds 16 MiB\n", path.c_str());
        return;
      }
      bytes.resize(static_cast<std::size_t>(size));
      std::ifstream in(path, std::ios::binary);
      if (!in.read(reinterpret_cast<char*>(bytes.data()),  // NOLINT(cppcoreguidelines-pro-type-reinterpret-cast)
                   static_cast<std::streamsize>(bytes.size()))) {
        std::fprintf(stderr, "error: cannot read %s\n", path.c_str());
        return;
      }
    } else if (error) {
      std::fprintf(stderr, "error: cannot inspect %s\n", path.c_str());
      return;
    } else {
      bytes.assign(std::size_t{kb} * 1024, kErased);
    }
    flash = bn::core::MemoryNorFlash(bytes);
    const bn::draw::GlyphStoreStatus status = store.Open(flash);
    if (status != bn::draw::GlyphStoreStatus::kOk) {
      std::fprintf(stderr, "error: %s: a glyph store needs at least %zu bytes of flash\n", path.c_str(),
                   std::size_t{bn::draw::GlyphStoreShape{}.groupSectors} * bn::core::NorFlash::kSectorBytes);
      return;
    }
    if (existing && !Recognized()) {
      std::fprintf(stderr, "error: %s: not a recognized glyph store, leaving it unchanged\n", path.c_str());
      return;
    }
    ok = true;
  }

  // The store can reclaim arbitrary flash. A file supplied on the command
  // line must already contain this layout before the trial may erase it.
  bool Recognized() const {
    using State = bn::draw::GlyphStoreGroup::State;
    bool opened = false;
    for (std::size_t group = 0; group < store.Groups(); ++group) {
      const auto state = store.Describe(group).state;
      if (state == State::kUnusable) {
        return false;
      }
      opened = opened || state == State::kOpen;
    }
    const auto unused = std::span(bytes).subspan(store.Groups() * store.GroupBytes());
    return opened && std::ranges::all_of(unused, [](std::uint8_t byte) { return byte == 0xFF; });
  }

  // Looks `glyph` of `face` up, as drawing a page would, and stores it if
  // the store lacks it, after erasing the glyph's group if nothing else
  // makes room. False if the store fails.
  bool Place(std::uint32_t font, const bn::draw::Face& face, const bn::draw::Glyph& glyph) {
    const bn::draw::GlyphKey key{.font = font, .glyph = glyph.index, .size = face.Size(), .rules = 1};
    ++lookups;
    std::span<const std::uint8_t> found = store.Find(key);
    steps += store.LastSteps();
    mostSteps = std::max(mostSteps, store.LastSteps());
    const bn::draw::StoredGlyph drawn{.advance = glyph.advance,
                                      .width = glyph.width,
                                      .height = glyph.height,
                                      .left = glyph.left,
                                      .top = glyph.top,
                                      .leftMoved = glyph.leftMoved,
                                      .rightMoved = glyph.rightMoved,
                                      .picture = glyph.picture};
    const std::array<std::uint8_t, bn::draw::StoredGlyph::kHeadBytes> head = drawn.Head();
    if (found.empty()) {
      bn::draw::GlyphStoreStatus status = store.Put(key, head, glyph.picture);
      if (status == bn::draw::GlyphStoreStatus::kFull) {
        ++groupsErased;
        for (status = bn::draw::GlyphStoreStatus::kMore; status == bn::draw::GlyphStoreStatus::kMore;) {
          status = store.EraseStep(store.GroupOf(key));
        }
        status = status == bn::draw::GlyphStoreStatus::kOk ? store.Put(key, head, glyph.picture) : status;
      }
      if (status != bn::draw::GlyphStoreStatus::kOk && status != bn::draw::GlyphStoreStatus::kAside) {
        std::fprintf(stderr, "error: the glyph store: %s\n", bn::draw::GlyphStoreStatusName(status));
        return false;
      }
      ++stored;
      aside += status == bn::draw::GlyphStoreStatus::kAside ? 1 : 0;
      found = store.Find(key);
    }
    bn::draw::StoredGlyph read;
    if (!bn::draw::StoredGlyph::Read(found, read) || read.Head() != head ||
        !std::ranges::equal(read.picture, glyph.picture)) {
      ++differ;
    }
    return true;
  }

  // Prints what the trial cost and what the store holds, and writes the
  // flash's bytes back to `path`.
  bool Finish(const std::string& path) {
    const auto count = [](std::uint64_t value) { return static_cast<unsigned long long>(value); };
    std::uint64_t values = 0;
    std::uint64_t used = 0;
    std::size_t open = 0;
    for (std::size_t group = 0; group < store.Groups(); ++group) {
      const bn::draw::GlyphStoreGroup described = store.Describe(group);
      values += described.values;
      used += described.state == bn::draw::GlyphStoreGroup::State::kOpen ? described.bytesUsed : 0;
      open += described.state == bn::draw::GlyphStoreGroup::State::kOpen ? 1 : 0;
    }
    std::printf("store: lookups %llu, slots examined %llu, at most %u for a lookup\n", count(lookups), count(steps),
                static_cast<unsigned>(mostSteps));
    std::printf("store: stored %llu, %llu of them in the group after their own; groups erased %llu, in %zu erases\n",
                count(stored), count(aside), count(groupsErased), flash.Erases());
    std::printf("store: wrote %zu bytes in %zu writes; glyphs that differ from the image's %llu\n",
                flash.BytesWritten(), flash.Writes(), count(differ));
    // A group's header and its slots come before its records.
    const std::size_t table = 16 + std::size_t{bn::draw::GlyphStoreShape{}.slots} * 8;
    std::printf("store: holds %llu glyphs in %zu of %zu groups; their records fill %llu of %zu bytes\n", count(values),
                open, store.Groups(), count(used - open * table), store.Groups() * (store.GroupBytes() - table));
    if (differ != 0 || stored == 0) {
      return differ == 0;
    }
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(bytes.data()),  // NOLINT(cppcoreguidelines-pro-type-reinterpret-cast)
              static_cast<std::streamsize>(bytes.size()));
    out.close();
    if (!out) {
      std::fprintf(stderr, "error: cannot write %s\n", path.c_str());
      return false;
    }
    return true;
  }
};

// glyphs: draws every page of every imported chapter as the book viewer
// draws it, from the book's first page to its last, and prints for each page
// how many glyphs it places, how many of them are different glyphs, and each
// glyph that no earlier page of the book placed: its face, its number in the
// face, the bytes of its picture, and its character (0 for a glyph that no
// character of the face has).
int CountGlyphs(const Out& out) {
  const Options& options = out.options;
  OpenBundle& opened = out.opened;
  Setting& setting = out.setting;
  const bn::draw::FontImage& fonts = setting.Fonts();
  // A glyph index belongs to one face of this exact image. The layout
  // checksum skips bitmap pixels, so include the entire image here.
  const std::uint32_t imageCrc = options.storePath.empty() ? 0 : bn::core::Crc32(setting.ImageBytes());
  struct Known {
    std::size_t face = 0;
    std::uint32_t font = 0;
    std::uint32_t index = 0;
    std::size_t bytes = 0;
  };
  std::map<std::uint32_t, Known> byPicture;
  for (std::size_t face = 0; face < fonts.Faces(); ++face) {
    const bn::draw::Face one = fonts.FaceAt(face);
    std::array<std::uint8_t, 4> number{};
    bn::core::StoreLe32(number, static_cast<std::uint32_t>(face));
    const std::uint32_t font = bn::core::Crc32(number, imageCrc);
    std::printf("face %zu: role %u style %u size %u glyphs %u\n", face,
                static_cast<unsigned>(std::to_underlying(one.Role())), static_cast<unsigned>(one.Style()),
                static_cast<unsigned>(one.Size()), static_cast<unsigned>(one.Glyphs()));
    for (std::uint32_t index = 0; index < one.Glyphs(); ++index) {
      bn::draw::Glyph glyph;
      if (one.GlyphAt(index, glyph) && !glyph.picture.empty()) {
        byPicture.try_emplace(glyph.pictureAt,
                              Known{.face = face, .font = font, .index = index, .bytes = glyph.picture.size()});
      }
    }
  }
  std::optional<StoreTrial> trial;
  if (!options.storePath.empty()) {
    trial.emplace(options.storePath, options.storeKb);
    if (!trial->ok) {
      return 1;
    }
  }
  std::set<std::uint32_t> seen;
  // The character of each glyph of a face, found when a page first uses
  // the face.
  std::map<std::size_t, std::map<std::uint32_t, std::uint32_t>> characters;
  const auto characterOf = [&characters, &fonts](std::size_t face, std::uint32_t index) -> std::uint32_t {
    auto [found, added] = characters.try_emplace(face);
    if (added) {
      const bn::draw::Face one = fonts.FaceAt(face);
      for (std::uint32_t character = 0; character <= 0xFFFF; ++character) {
        bn::draw::Glyph glyph;
        if (one.Find(character, glyph)) {
          found->second.try_emplace(glyph.index, character);
        }
      }
    }
    const auto at = found->second.find(index);
    return at == found->second.end() ? 0 : at->second;
  };
  for (std::size_t chapter = 0; chapter < opened.bundle.Book().documents; ++chapter) {
    if (!IsImported(opened.bundle, chapter)) {
      continue;
    }
    OpenChapter open(opened, chapter, options, setting);
    if (!open.ok) {
      return 1;
    }
    Pager& pager = open.pager;
    std::size_t pageNumber = 0;
    for (LineRef first{}; first != pager.End(); ++pageNumber) {
      Page page;
      if (!pager.Forward(first, page) || !page.found || !(page.next > first)) {
        std::fprintf(stderr, "error: chapter %zu: %s\n", chapter, pager.Error().c_str());
        return 1;
      }
      first = page.next;
      const bn::tools::PageSource source{.reader = open.reader,
                                         .chapter = chapter,
                                         .lines = page.laid,
                                         .fonts = fonts,
                                         .setting = setting.Faces(),
                                         .measure = setting.FaceMeasure(),
                                         .bundle = opened.bundle,
                                         .bundlePath = options.words[0],
                                         .margin = options.margin,
                                         .height = options.geometry.height};
      bn::tools::DrawnPage drawn;
      std::string error;
      if (!bn::tools::DrawPage(source, options.panel, drawn, error)) {
        std::fprintf(stderr, "error: %s\n", error.c_str());
        return 1;
      }
      std::size_t placed = 0;
      std::size_t own = 0;
      std::set<std::uint32_t> onPage;
      std::string fresh;
      for (const bn::ui::GlyphPanel::Placed& glyph : drawn.image.glyphs) {
        if (glyph.kind == bn::ui::GlyphPanel::Placed::Kind::kOwn) {
          ++own;
        }
        if (glyph.kind != bn::ui::GlyphPanel::Placed::Kind::kGlyph) {
          continue;
        }
        ++placed;
        onPage.insert(glyph.picture);
        if (const auto known = byPicture.find(glyph.picture); trial && known != byPicture.end()) {
          const bn::draw::Face face = fonts.FaceAt(known->second.face);
          bn::draw::Glyph image;
          if (!face.GlyphAt(known->second.index, image) || !trial->Place(known->second.font, face, image)) {
            return 1;
          }
        }
        if (seen.insert(glyph.picture).second) {
          const auto found = byPicture.find(glyph.picture);
          fresh += found == byPicture.end()
                       ? " ?"
                       : " " + std::to_string(found->second.face) + "." + std::to_string(found->second.index) + "." +
                             std::to_string(found->second.bytes) + "." +
                             std::to_string(characterOf(found->second.face, found->second.index));
        }
      }
      std::printf("page %zu %zu: lines %zu placed %zu distinct %zu own %zu left-out %zu new:%s\n", chapter, pageNumber,
                  page.lines.size(), placed, onPage.size(), own, drawn.image.glyphsLeftOut, fresh.c_str());
    }
  }
  return trial && !trial->Finish(options.storePath) ? 1 : 0;
}

int Run(const std::string& command, const Options& options) {
  const std::vector<std::string>& words = options.words;
  if (words.empty()) {
    return 2;
  }
  std::string tableBytes;
  Hyphenator table;
  bool failed = false;
  Hyphenator* hyphenator = OpenTable(options, tableBytes, table, failed);
  if (failed) {
    return 1;
  }
  if (command == "screen") {
    return words.size() == 1 ? DrawScreen(words[0], options, hyphenator) : 2;
  }
  OpenBundle opened(words[0]);
  if (!opened.ok) {
    return 1;
  }
  Setting setting(options, hyphenator, opened.bundle.Totals());
  if (!setting.ok) {
    return 1;
  }
  const Out out{.options = options, .opened = opened, .setting = setting};
  std::uint32_t number = 0;

  if (command == "walk" && words.size() <= 2) {
    if (words.size() == 2 && !Number(words[1], 65535, number)) {
      return 2;
    }
    Walked walked;
    std::size_t chapters = 0;
    for (std::size_t chapter = 0; chapter < opened.bundle.Book().documents; ++chapter) {
      if (words.size() == 2 ? chapter != number : !IsImported(opened.bundle, chapter)) {
        continue;
      }
      OpenChapter open(opened, chapter, options, setting);
      if (!open.ok || !Walk(chapter, open, options.pages, walked)) {
        return 1;
      }
      ++chapters;
    }
    if (words.size() == 2 && chapters == 0) {
      std::fprintf(stderr, "error: the bundle has no chapter %u\n", static_cast<unsigned>(number));
      return 1;
    }
    const auto count = [](std::uint64_t value) { return static_cast<unsigned long long>(value); };
    setting.Print();
    std::printf("drop caps laid out %llu, of %llu blocks whose records state that they begin with one\n",
                count(walked.dropped), count(walked.capitals));
    std::printf("chapters %zu, pages %llu, lines %llu, blocks %llu, characters %llu\n", chapters, count(walked.pages),
                count(walked.lines), count(walked.blocks), count(walked.characters));
    std::printf("pages above a page %llu, and places entered at %llu: all agree with the pages\n", count(walked.backs),
                count(walked.entered));
    std::printf("checksum of where the pages begin %08x\n", static_cast<unsigned>(walked.checksum));
    return 0;
  }

  if (command == "glyphs" && words.size() == 1) {
    return CountGlyphs(out);
  }

  if (command == "figures" && words.size() == 1) {
    // The pages check has room for every line that a page could hold, since
    // a line is at least a pixel high (checks/pages_check.h), and these are
    // its figures.
    const std::size_t mostLines = std::size_t{options.geometry.height} + 1;
    Figured figured;
    for (std::size_t chapter = 0; chapter < opened.bundle.Book().documents; ++chapter) {
      if (!IsImported(opened.bundle, chapter)) {
        continue;
      }
      OpenChapter open(opened, chapter, options, setting, mostLines);
      if (!open.ok || !Figure(chapter, open, figured)) {
        return 1;
      }
    }
    const auto count = [](std::uint64_t value) { return static_cast<unsigned long long>(value); };
    setting.Print();
    std::printf("chapters %zu of %u, blocks %llu, characters %llu\n", figured.chapters,
                static_cast<unsigned>(opened.bundle.Book().documents), count(figured.blocks),
                count(figured.characters));
    const std::array<const char*, 3> names = {"down", "up", "entered"};
    for (std::size_t way = 0; way < names.size(); ++way) {
      std::printf("%s: pages %llu, lines %llu, checksum %08x\n", names[way], count(figured.ways[way].Pages()),
                  count(figured.ways[way].Lines()), static_cast<unsigned>(figured.ways[way].Checksum()));
    }
    return 0;
  }

  if (command == "contents" && words.size() == 2) {
    std::uint32_t chapterNumber = 0;
    std::string fragment;
    if (!Number(words[1], 65535, number)) {
      return 2;
    }
    if (const int read = ReadContents(opened.bundle, number, chapterNumber, fragment); read != 0) {
      return read;
    }
    if (chapterNumber == 0xFFFF) {
      std::fprintf(stderr, "error: the entry leads to no document of the book\n");
      return 1;
    }
    OpenChapter chapter(opened, chapterNumber, options, setting);
    if (!chapter.ok) {
      return 1;
    }
    // The place that the entry names, or the chapter's start if it names
    // none or the chapter has no place of that name.
    std::uint32_t block = 0;
    std::uint32_t into = 0;
    bool atEnd = chapter.reader.Blocks() == 0;
    if (!fragment.empty()) {
      if (const SegmentStatus status = chapter.reader.FindAnchor(fragment); status != SegmentStatus::kOk) {
        std::fprintf(stderr, "error: looking for the place: %s\n", bn::epub::SegmentStatusName(status));
        return 1;
      }
      if (chapter.reader.Place().found) {
        block = chapter.reader.Place().block;
        into = chapter.reader.Place().into;
        atEnd = chapter.reader.Place().atEnd;
      } else {
        std::printf("# the chapter has no place of that name, so the tool enters it at its start\n");
      }
    }
    return Enter(out, chapterNumber, chapter, block, into, atEnd);
  }

  if (words.size() < 2 || !Number(words[1], 65535, number)) {
    return 2;
  }
  OpenChapter chapter(opened, number, options, setting);
  if (!chapter.ok) {
    return 1;
  }
  if (command == "lines" && words.size() <= 4) {
    std::uint32_t first = 0;
    std::uint32_t count = 0xFFFFFFFFU;
    if ((words.size() >= 3 && !Number(words[2], 0xFFFFFFFFULL, first)) ||
        (words.size() == 4 && !Number(words[3], 0xFFFFFFFFULL, count))) {
      return 2;
    }
    return Lines(chapter, first, count);
  }
  if (command == "page") {
    std::uint32_t block = 0;
    std::uint32_t into = 0;
    bool atEnd = false;
    if (const int found = FindPlace(chapter, words, 2, block, into, atEnd); found != 0) {
      return found;
    }
    return Enter(out, number, chapter, block, into, atEnd);
  }
  if (command == "forward" || command == "back") {
    LineRef line = chapter.pager.End();
    std::uint32_t into = 0;
    const bool end = command == "back" && words.size() == 3 && words[2] == "end";
    if (!end &&
        (words.size() != 4 || !Number(words[2], 0xFFFFFFFFULL, line.block) || !Number(words[3], 0xFFFFFFFFULL, into))) {
      return 2;
    }
    if (!end && !chapter.pager.LineHolding(line.block, into, line)) {
      return Failed(chapter.pager);
    }
    Page page;
    if (command == "forward" ? !chapter.pager.Forward(line, page) : !chapter.pager.Back(line, page)) {
      return Failed(chapter.pager);
    }
    if (page.found || command == "forward") {
      return Give(out, number, chapter, page);
    }
    // Above a chapter's first line: the last page of the nearest earlier
    // chapter that has a page.
    for (std::size_t before = number; before-- > 0;) {
      if (!IsImported(opened.bundle, before)) {
        continue;
      }
      OpenChapter earlier(opened, before, options, setting);
      if (!earlier.ok) {
        return 1;
      }
      if (earlier.reader.Blocks() == 0) {
        continue;
      }
      if (!earlier.pager.Back(earlier.pager.End(), page)) {
        return Failed(earlier.pager);
      }
      return Give(out, before, earlier, page);
    }
    return Give(out, number, chapter, page);
  }
  return 2;
}

// For --image: the page is the device's panel, in the orientation for
// reading a book, less the margin, which the tool limits to the widest that
// the book viewer allows (reader/book_viewer.h). Returns false, and prints
// why, if the image cannot be drawn as requested.
bool PlaceOnDevice(const std::string& command, Options& options) {
  if (options.imagePath.empty() && command != "glyphs") {
    return true;
  }
  if (command != "glyphs" && command != "page" && command != "forward" && command != "back" && command != "contents" &&
      command != "screen") {
    std::fprintf(stderr,
                 "error: --image draws one page, so it works only with page, forward, back, contents or screen\n");
    return false;
  }
  const bool counting = command == "glyphs";
  if (options.fontsPath.empty()) {
    std::fprintf(stderr, "error: %s in the faces of a fonts image, so it needs --fonts\n",
                 counting ? "glyphs draws every page" : "--image draws the page");
    return false;
  }
  if (options.geometryGiven || options.mostLines.has_value()) {
    std::fprintf(stderr,
                 "error: with %s the page is the device's panel less the margin, and holds the lines that a page of "
                 "the book viewer holds, so --width, --height and --most-lines are not allowed\n",
                 counting ? "glyphs" : "--image");
    return false;
  }
  const bn::hw::DeviceProfile* device = bn::hw::FindDevice(options.device);
  if (device == nullptr) {
    std::string names;
    for (const bn::hw::DeviceProfile& known : bn::hw::Devices()) {
      names += names.empty() ? "" : ", ";
      names += known.name;
    }
    std::fprintf(stderr, "error: there is no device named %s; the devices are %s\n", options.device.c_str(),
                 names.c_str());
    return false;
  }
  const bool quarter = bn::core::IsQuarterTurn(device->turn);
  const std::uint16_t width = quarter ? device->panel.height : device->panel.width;
  const std::uint16_t height = quarter ? device->panel.width : device->panel.height;
  options.margin = std::min(options.margin, bn::reader::TextChoices::MostMargin(width, height));
  options.panel = {
      .width = width, .height = height, .levels = device->levels, .cornerRadius = device->panel.cornerRadius};
  options.touch = device->touch;
  options.light = device->light;
  options.haptics = device->haptics;
  options.wallClock = device->wallClock;
  options.buttonRow = device->config.traits.buttonRow;
  options.geometry.width =
      static_cast<std::uint16_t>((width - (2 * options.margin)) * bn::layout::FaceMeasure::kUnitsToAPixel);
  options.geometry.height = static_cast<std::uint16_t>(height - (2 * options.margin));
  return true;
}

}  // namespace

int main(int argc, char** argv) {
  const std::vector<std::string> all(argv, argv + argc);
  Options options;
  if (all.size() < 2 || !Parse({all.begin() + 2, all.end()}, options)) {
    PrintUsage(all.empty() ? "bn-pages" : all[0].c_str());
    return 2;
  }
  if (!PlaceOnDevice(all[1], options)) {
    return 1;
  }
  const int result = Run(all[1], options);
  if (result == 2) {
    PrintUsage(all[0].c_str());
  }
  return result;
}

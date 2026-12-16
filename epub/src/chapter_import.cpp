#include "epub/chapter_import.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <utility>

#include "core/block_file.h"
#include "core/byte_source.h"
#include "core/text.h"
#include "core/utf8.h"
#include "epub/book_bundle.h"
#include "epub/bundle.h"
#include "epub/css_rules.h"
#include "epub/document_blocks.h"
#include "epub/document_sheets.h"
#include "epub/html_entities.h"
#include "epub/package.h"
#include "epub/quote_marks.h"
#include "epub/segment.h"
#include "epub/style_stack.h"
#include "epub/text_caser.h"
#include "epub/trace_ids.h"
#include "epub/xml.h"
#include "names.h"
#include "segment_format.h"

namespace bn::epub {

namespace {

// The most pages a step may write (ChapterImporter::kMostPagesPerStep),
// computed from the sizes of the segment's records, so that the build, and not
// a book, catches a record that grows.
namespace step_pages {

using segment_format::kColumnBytes;
using segment_format::kEndBytes;
using segment_format::kHead;
using segment_format::kIndexRecord;
using segment_format::kMarkerBytes;
using segment_format::kOuterMarkerBytes;
using segment_format::kPage;
using segment_format::kPictureBytes;
using segment_format::kStyleBytes;

// A rule and a one-character block after it (`<hr/>a`, six bytes of the
// document). The rule is a head with the style, and the end; the character's
// block also has a style item and the text item before the end. Each has the
// longest style record it may have without outer markers (below), and a rule
// has no marker at all.
constexpr std::size_t kPlainStyleBytes = kBlockStyleMostBytes - (kMostOuterMarkers * kOuterMarkerBytes);
constexpr std::size_t kRuleBytes = kHead + (kPlainStyleBytes - kMarkerBytes) + kHead + kEndBytes;
constexpr std::size_t kCharacterBytes = kHead + kPlainStyleBytes + kHead + kStyleBytes + kHead + 1 + kHead + kEndBytes;
// As many pairs as a piece holds, one more for the tag that the piece finishes,
// and one more for what is left at the piece's end.
constexpr std::size_t kMostPairs = (XmlParser::kChunkBytes / 6) + 2;
// The quotation marks that elements generate, three bytes each at most, one
// at each tag, so at most one for every two bytes of the document. An empty
// quotation (`<q/>`, four bytes of the document) adds two of them, each in its
// own text item, and a style item before them. That comes to fewer bytes of
// the segment for each byte of the document than a pair, so the pairs are
// still the most that a piece can write.
constexpr std::size_t kMostMarkBytes = 3;
constexpr std::size_t kMostMarksBytes = ((XmlParser::kChunkBytes / 2) + 2) * kMostMarkBytes;
constexpr std::size_t kQuotationBytes = kHead + kStyleBytes + (2 * (kHead + kMostMarkBytes));
static_assert(kQuotationBytes * 6 < (kRuleBytes + kCharacterBytes) * 4,
              "an empty quotation adds more to the segment for each byte than a rule and a character do");
// A picture alone on its line writes at most two blocks, each a head with the
// longest style record it may have without outer markers, and an end: its own,
// with its picture item, and the block after it that its element goes on in.
// That takes at least seven bytes of the document, `<img/>` and a line end
// that `pre-line` keeps. Its alternative text adds a byte of the segment for
// each byte of the document, far fewer than a pair adds. Only the first block
// can have outer markers, and the bounds below count those for the items they
// come from.
constexpr std::size_t kPictureAloneBytes = (2 * (kHead + kPlainStyleBytes + kHead + kEndBytes)) + kHead + kPictureBytes;
static_assert(kPictureAloneBytes * 6 < (kRuleBytes + kCharacterBytes) * 7,
              "a picture alone on its line adds more to the segment for each byte than a rule and a character do");
// An empty item is a block of one line end: a head with the style, a text item
// of one byte, and the end. A style sheet can make any element a list item, so
// the shortest empty item is four bytes of the document (`<b/>`, where the
// sheet makes `b` one). That too comes to fewer bytes for each byte of the
// document than a pair.
constexpr std::size_t kEmptyItemBytes = kHead + kPlainStyleBytes + kHead + 1 + kEndBytes;
static_assert(kEmptyItemBytes * 6 < (kRuleBytes + kCharacterBytes) * 4,
              "an empty item adds more to the segment for each byte than a rule and a character do");
// A block whose letters the book spaces takes a second style item where its
// first word begins after an ornament (ChapterImporter::Write()). The
// ornament is at least one byte of the document and adds that style item, and
// a text item of its own.
constexpr std::size_t kOrnamentBytes = kHead + kStyleBytes + kHead + 1;
static_assert(kOrnamentBytes * 6 < kRuleBytes + kCharacterBytes,
              "an ornament before a word adds more to the segment for each byte than a rule and a character do");
// A block's outer markers are the markers of items around its own item, and
// an item gives its marker to one block, the first that begins inside it. An
// item that opens in the step takes at least three bytes of the document
// (`<b>`, where a style sheet makes `b` a list item) for an outer marker,
// which comes to fewer bytes of the segment for each byte than a pair. The
// items that opened before the step give their markers to the step's first
// block only, kMostOuterMarkers of them at most.
static_assert(kOuterMarkerBytes * 6 < (kRuleBytes + kCharacterBytes) * 3,
              "an outer marker adds more to the segment for each byte than a rule and a character do");
constexpr std::size_t kOuterBytes = kMostOuterMarkers * kOuterMarkerBytes;
// A paragraph continued in another block, which a step does at most once,
// because a step writes less text than a block holds before the importer
// continues it: a piece's own text, the marks its tags generate, and what was
// held of a block's start. Continuing writes the block's end, a link's end,
// and the next block's head with the longest record it may have, which has no
// marker, and a style item.
static_assert(XmlParser::kChunkBytes + kMostMarksBytes + ChapterImporter::kMostHeld + ChapterImporter::kMostFirst <
                  kSegmentMostBlockCharacters - ChapterImporter::kCarryNear,
              "a step can carry a paragraph on more than once");
constexpr std::size_t kCarryBytes = kHead + kEndBytes + kHead + kHead + kPlainStyleBytes + kHead + kStyleBytes;
// The pairs' records in the index, a page at a time; and a page of ids.
constexpr std::size_t kIndexPageBytes = kHead + (kSegmentBlocksInPage * kIndexRecord);
constexpr std::size_t kMostIndexPages = (kSegmentBlocksInPage + (2 * kMostPairs)) / kSegmentBlocksInPage;
constexpr std::size_t kAnchorPageBytes = kHead + kPage;
// A table's columns page, which the writer writes when the block after the
// table's last block begins, or when the blocks end. It has the most columns a
// page can have, for the table that was open when the step began. Any other
// table whose page the step writes has its first block among the step's blocks,
// and after that block the end of its cell, `</td>`, where no block begins. So
// such a table's block and page occupy at least eight bytes of the document,
// where a pair occupies six.
constexpr std::size_t kColumnsPageBytes = kHead + (kSegmentTableColumns * kColumnBytes);
static_assert(kCharacterBytes + kColumnsPageBytes <= kRuleBytes + kCharacterBytes,
              "a table's block and its columns page can come to more than a pair");
constexpr std::size_t kMostBytes = (kMostPairs * (kRuleBytes + kCharacterBytes)) + kCarryBytes +
                                   (kMostIndexPages * kIndexPageBytes) + kAnchorPageBytes + kColumnsPageBytes +
                                   kOuterBytes;
// The writer writes a page when the page is full, and the first page includes
// what the step before left of it.
static_assert((kPage - 1 + kMostBytes) / kPage <= ChapterImporter::kMostPagesPerStep,
              "a step can write more pages than ChapterImporter::kMostPagesPerStep");
// And the bound that chapter_import.h and docs/chapter-import.md state for it.
static_assert(kMostBytes < 49'152, "a step can add 48 KB or more, which chapter_import.h and the documents say not");

}  // namespace step_pages

// Whether an element may generate text before and after its content: not a
// picture, whose file replaces its content, and not a line end, as in a
// browser.
bool Generates(std::string_view name) noexcept { return !IsPicture(name) && !SameButForCase(name, "br"); }

// A part of the caller's memory, or none if the memory is too small.
std::span<std::uint8_t> Part(std::span<std::uint8_t> work, std::size_t at, std::size_t bytes) noexcept {
  return work.size() < ChapterImporter::kWorkBytes ? std::span<std::uint8_t>{} : work.subspan(at, bytes);
}

// The room for one of the two paths at the end of the memory: the first, or the
// second.
std::span<char> PathPart(std::span<std::uint8_t> work, std::size_t which) noexcept {
  const std::span<std::uint8_t> part =
      Part(work, ChapterImporter::kWorkBytes - ((2 - which) * kMaxBookPath), kMaxBookPath);
  // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): bytes, as the characters of a path.
  return {reinterpret_cast<char*>(part.data()), part.size()};
}

// The character that begins `text`; for bytes that are not a character, the
// replacement character, which is neither a letter nor a mark.
std::uint32_t CharacterOf(std::string_view text) noexcept {
  const core::Character character = core::CharacterAt(text, 0);
  return character.good ? character.codePoint : core::kReplacementCharacter;
}

// A quotation mark, or one of the marks that open a Spanish sentence: what may
// stand before the letter of a drop cap.
bool IsMark(std::uint32_t character) noexcept {
  constexpr std::array<std::uint32_t, 14> kMarks = {0x22,   0x27,   0xA1,   0xAB,   0xBB,   0xBF,   0x2018,
                                                    0x2019, 0x201A, 0x201C, 0x201D, 0x201E, 0x2039, 0x203A};
  return std::ranges::contains(kMarks, character);
}

// A blank, or a sign that books set in a row as an ornament between two
// scenes: an asterisk, a dash, a bullet, a dagger, or a sign from the blocks of
// arrows, operators, shapes and dingbats. The characters with no width that may
// stand among them count as blanks. A number sign and a full stop are not
// ornaments, because a title may begin with one (`#1`), and its first letters
// would then stand closer together than the rest.
bool IsOrnament(std::uint32_t character) noexcept {
  struct Run {
    std::uint16_t first;
    std::uint16_t last;
  };
  constexpr std::array<Run, 18> kOrnaments = {{
      {0x0000, 0x0020},  // The control characters and the space
      {0x002A, 0x002B},  // * +
      {0x002D, 0x002D},  // -
      {0x003D, 0x003D},  // =
      {0x005F, 0x005F},  // _
      {0x007E, 0x007E},  // ~
      {0x00A0, 0x00A0},  // The no-break space
      {0x00AD, 0x00AD},  // The soft hyphen
      {0x00B7, 0x00B7},  // The middle dot
      {0x2000, 0x2015},  // The spaces of fixed widths, the marks of direction, and the hyphens and dashes
      {0x2020, 0x202F},  // Daggers, bullets, the dot leaders and the ellipsis, the line separators and the narrow space
      {0x2042, 0x2043},  // The asterism and the hyphen bullet
      {0x204E, 0x2053},  // The low asterisk, two asterisks, and the swung dash
      {0x2055, 0x206F},  // The flower, the marks of four and five dots, and what is never drawn
      {0x2190, 0x2BFF},  // Arrows, operators, boxes, shapes, symbols and dingbats
      {0x3000, 0x3000},  // The ideographic space
      {0xFE00, 0xFE0F},  // The variation selectors
      {0xFEFF, 0xFEFF},  // The zero width no-break space
  }};
  return std::ranges::any_of(kOrnaments,
                             [character](Run run) { return character >= run.first && character <= run.last; });
}

// How many bytes of `text` come before its first character that is neither a
// blank nor an ornament: all of them if it has no such character.
std::size_t OrnamentBytes(std::string_view text) noexcept {
  std::string_view rest = text;
  while (!rest.empty() && IsOrnament(CharacterOf(rest))) {
    rest.remove_prefix(std::min(core::CharacterBytes(rest.front()), rest.size()));
  }
  return text.size() - rest.size();
}

// A mark that closes after the end of a sentence: a quotation mark or a
// bracket, of the Latin alphabets or of Chinese and Japanese.
bool IsCloser(std::uint32_t character) noexcept {
  constexpr std::array<std::uint32_t, 14> kClosers = {0x22,   0x27,   0x29,   0x5D,   0xBB,   0x2019, 0x201D,
                                                      0x203A, 0x3009, 0x300B, 0x300D, 0x300F, 0xFF09, 0xFF63};
  return std::find(kClosers.begin(), kClosers.end(), character) != kClosers.end();
}

// A full stop, a question mark, an exclamation mark or an ellipsis; and the
// Chinese and Japanese full stop, question mark and exclamation mark, which
// take no space after them.
bool IsStop(std::uint32_t character) noexcept {
  return character == '.' || character == '!' || character == '?' || character == 0x2026;
}

bool IsWideStop(std::uint32_t character) noexcept {
  return character == 0x3002 || character == 0xFF01 || character == 0xFF1F || character == 0xFF61;
}

bool IsDigit(std::uint32_t character) noexcept { return character >= '0' && character <= '9'; }

// A letter of the Latin, Greek or Cyrillic alphabets, approximately: the
// Unicode blocks of those alphabets, excluding the signs and marks in them that
// books use.
bool IsLetter(std::uint32_t character) noexcept {
  if (character < 0x80) {
    return (character >= 'A' && character <= 'Z') || (character >= 'a' && character <= 'z');
  }
  if (character >= 0xC0 && character <= 0x24F) {
    return character != 0xD7 && character != 0xF7;  // The multiplication and division signs.
  }
  return (character >= 0x370 && character <= 0x3FF && character != 0x37E && character != 0x387) ||
         (character >= 0x400 && character <= 0x52F && (character < 0x482 || character > 0x489)) ||
         (character >= 0x1E00 && character <= 0x1FFF);
}

// Whether `alt` is one letter, with or without one or two quotation marks
// before it, and nothing else: the alternative text of a picture that stands
// for a paragraph's first letter.
bool IsOneLetter(std::string_view alt) noexcept {
  for (unsigned marks = 0; !alt.empty(); ++marks) {
    const std::uint32_t character = CharacterOf(alt);
    alt.remove_prefix(std::min(core::CharacterBytes(alt.front()), alt.size()));
    if (IsLetter(character)) {
      return alt.empty();
    }
    if (!IsMark(character) || marks == 2) {
      return false;
    }
  }
  return false;
}

// Finds the value of an `href`, with or without a prefix (`xlink:href`).
// Returns false if the element has none.
bool FindHref(const XmlAttributes& attributes, std::string_view& value) noexcept {
  if (attributes.Find("href", value)) {
    return true;
  }
  for (std::size_t i = 0; i < attributes.Count(); ++i) {
    if (XmlLocalName(attributes.Name(i)) == "href") {
      value = attributes.Value(i);
      return true;
    }
  }
  return false;
}

// Reads a picture's `width` or `height`: a number of CSS pixels, with or
// without `px` after it, or a percentage, either with or without a fraction,
// and with white space around it. Returns false for anything else. Keeps as
// much of a number as a length holds. A unit with no number before it is a zero
// length, the same as a length that nothing declared.
bool AttributeLength(std::string_view value, StyleLength& length) noexcept {
  while (!value.empty() && core::IsXmlSpace(value.front())) {
    value.remove_prefix(1);
  }
  while (!value.empty() && core::IsXmlSpace(value.back())) {
    value.remove_suffix(1);
  }
  constexpr std::uint32_t kMost = 1'000'000;  // Far more than a length holds, with room to multiply.
  std::uint32_t whole = 0;
  std::uint32_t thousandths = 0;  // Of the fraction.
  std::size_t at = 0;
  for (; at < value.size() && IsDigit(static_cast<std::uint8_t>(value[at])); ++at) {
    whole = std::min(kMost, (whole * 10U) + static_cast<std::uint32_t>(value[at] - '0'));
  }
  if (at < value.size() && value[at] == '.') {
    std::uint32_t scale = 100;
    for (++at; at < value.size() && IsDigit(static_cast<std::uint8_t>(value[at])); ++at) {
      thousandths += static_cast<std::uint32_t>(value[at] - '0') * scale;
      scale /= 10U;
    }
  }
  const std::string_view unit = core::Part(value, at, value.size());
  const bool percent = unit == "%";
  if (!(unit.empty() || percent || SameButForCase(unit, "px"))) {
    return false;
  }
  // Eighths of a pixel, or 64ths of a percent.
  const std::uint32_t parts = percent ? 64U : 8U;
  const std::uint32_t amount = std::min<std::uint32_t>((whole * parts) + ((thousandths * parts) / 1000U), 32767);
  length = {};
  (percent ? length.percent : length.px) = static_cast<std::int16_t>(amount);
  return true;
}

SegmentBlockKind KindOf(BlockKind kind) noexcept {
  switch (kind) {
    case BlockKind::kHeading:
      return SegmentBlockKind::kHeading;
    case BlockKind::kListItem:
      return SegmentBlockKind::kListItem;
    case BlockKind::kRule:
      return SegmentBlockKind::kRule;
    case BlockKind::kTableCell:
      return SegmentBlockKind::kTableCell;
    case BlockKind::kParagraph:
      break;
  }
  return SegmentBlockKind::kParagraph;
}

}  // namespace

const char* ImportStatusName(ImportStatus status) noexcept {
  switch (status) {
    case ImportStatus::kOk:
      return "ok";
    case ImportStatus::kStoreFailed:
      return "store failed";
    case ImportStatus::kTooBig:
      return "too big";
    case ImportStatus::kMisused:
      return "misused";
  }
  return "?";
}

bool ChapterWithoutDocument(const BundleFile& file, BundleChapter& chapter) noexcept {
  chapter = {};
  if ((file.flags & kBundleFilePresent) == 0) {
    chapter.state = ChapterState::kRefused;
    chapter.reason = std::to_underlying(ImportReason::kNoFile);
    return true;
  }
  if (file.kind != std::to_underlying(MediaType::kXhtml)) {
    chapter.state = ChapterState::kNotDocument;
    return true;
  }
  return false;
}

// The caller's memory holds the writer's part, then the cascade's, then the
// blocks', then the document's path and a picture's path.
ChapterImporter::ChapterImporter(const CssRules& rules, std::span<std::uint8_t> work,
                                 std::span<std::uint8_t> characters) noexcept
    : path_(PathPart(work, 0)),
      picturePath_(PathPart(work, 1)),
      cascade_(rules, Part(work, kSegmentWriterBytes, kCascadeBytes)),
      blocks_(Part(work, kSegmentWriterBytes + kCascadeBytes, kBlocksBytes)),
      writer_(Part(work, 0, kSegmentWriterBytes), characters) {}

ImportStatus ChapterImporter::Begin(ChapterDocument& document, DocumentSheets& sheets, XmlParser& parser,
                                    core::BlockFile& file, std::uint32_t offset, std::string_view language,
                                    BookPictures* pictures, core::PictureSizer* sizer,
                                    const BookChapters* chapters) noexcept {
  stage_ = Stage::kIdle;
  if (path_.empty()) {
    status_ = ImportStatus::kMisused;
    return status_;
  }
  began_ = BN_TRACE_NOW();
  document_ = &document;
  sheets_ = &sheets;
  parser_ = &parser;
  file_ = &file;
  offset_ = offset;
  pictures_ = pictures;
  sizer_ = sizer;
  chapters_ = chapters;
  sizing_ = 0;
  sizerBegun_ = false;
  picturesSized_ = 0;
  // A tag too long to be a language tag counts as none.
  bookLanguageLength_ = language.size() <= bookLanguage_.size() ? language.size() : 0;
  std::copy_n(language.begin(), bookLanguageLength_, bookLanguage_.begin());
  pathLength_ = 0;
  status_ = ImportStatus::kOk;
  reason_ = ImportReason::kNone;
  state_ = ChapterState::kWhole;
  chapter_ = {};
  hand_ = {};
  composer_.Reset();
  caser_.Reset();
  sheetsBegun_ = false;
  readAgain_ = false;
  stage_ = Stage::kSheets;
  return status_;
}

bool ChapterImporter::End(ImportStatus status) noexcept {
  status_ = status;
  stage_ = Stage::kDone;
  return false;
}

bool ChapterImporter::StepSizes() noexcept {
  // Opens one picture's file, or does one step of reading its size.
  if (pictures_ != nullptr && sizer_ != nullptr && sizing_ < writer_.Pictures()) {
    if (!sizerBegun_) {
      core::PictureKind kind = core::PictureKind::kOther;
      core::ByteSource* const source = pictures_->OpenPicture(writer_.PictureNumber(sizing_), kind);
      if (source == nullptr) {
        ++sizing_;
      } else {
        sizer_->Begin(*source, kind);
        sizerBegun_ = true;
      }
      return true;
    }
    if (sizer_->Step()) {
      return true;
    }
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    if (sizer_->Size(width, height) && width <= 65535 && height <= 65535) {
      if (!Wrote(
              writer_.SetPictureSize(sizing_, static_cast<std::uint16_t>(width), static_cast<std::uint16_t>(height)))) {
        return End(status_);
      }
      ++picturesSized_;
    }
    sizerBegun_ = false;
    ++sizing_;
    return true;
  }
  if (!Wrote(writer_.BeginFinish(state_, std::to_underlying(reason_), parser_->ByteOffset()))) {
    return End(status_);
  }
  stage_ = Stage::kFinish;
  return true;
}

void ChapterImporter::Refuse(ImportReason reason) noexcept {
  reason_ = reason;
  state_ = ChapterState::kRefused;
  chapter_ = {};
  chapter_.state = ChapterState::kRefused;
  chapter_.reason = std::to_underlying(reason);
  stage_ = Stage::kDone;
}

bool ChapterImporter::Wrote(SegmentStatus status) noexcept {
  if (status == SegmentStatus::kOk) {
    return true;
  }
  if (status_ == ImportStatus::kOk) {
    // The importer stops work on the document: every handler checks this.
    status_ = status == SegmentStatus::kStoreFailed ? ImportStatus::kStoreFailed
              : status == SegmentStatus::kTooBig    ? ImportStatus::kTooBig
                                                    : ImportStatus::kMisused;
  }
  return false;
}

bool ChapterImporter::Step() noexcept {
  // Each step is a span in the trace, named for what it did, and the last step
  // ends the chapter's span.
  const std::uint32_t began = BN_TRACE_NOW();
  bool more = false;
  switch (stage_) {
    case Stage::kSheets:
      more = StepSheets();
      BN_TRACE_SPAN_SINCE(kSpanImportSheets, began, 0);
      break;
    case Stage::kOpen:
      more = StepOpen();
      BN_TRACE_SPAN_SINCE(kSpanImportOpen, began, 0);
      break;
    case Stage::kDocument: {
      const std::uint32_t blocks = writer_.Blocks();
      more = StepDocument();
      BN_TRACE_SPAN_SINCE(kSpanImportPiece, began, writer_.Blocks() - blocks);
      break;
    }
    case Stage::kEndBlocks:
      more = StepEndBlocks();
      BN_TRACE_SPAN_SINCE(kSpanImportEndBlocks, began, 0);
      break;
    case Stage::kSizes:
      more = StepSizes();
      BN_TRACE_SPAN_SINCE(kSpanImportSizes, began, 0);
      break;
    case Stage::kFinish:
      more = StepFinish();
      BN_TRACE_SPAN_SINCE(kSpanImportFinish, began, 0);
      break;
    case Stage::kIdle:
    case Stage::kDone:
      return false;
  }
  if (!more) {
    BN_TRACE_TOP_SPAN_SINCE(kSpanImportChapter, began_, chapter_.blocks);
  }
  return more;
}

bool ChapterImporter::StepEndBlocks() noexcept {
  if (writer_.Step()) {
    return true;
  }
  if (!Wrote(writer_.Status())) {
    return End(status_);
  }
  stage_ = Stage::kSizes;
  return true;
}

bool ChapterImporter::StepFinish() noexcept {
  if (writer_.Step()) {
    return true;
  }
  if (!Wrote(writer_.Status())) {
    return End(status_);
  }
  chapter_ = writer_.Chapter();
  return End(ImportStatus::kOk);
}

bool ChapterImporter::StepSheets() noexcept {
  if (!sheetsBegun_) {
    core::ByteSource* const source = document_->Open(path_, pathLength_);
    if (source == nullptr) {
      Refuse(ImportReason::kNoFile);
      return false;
    }
    sheets_->Begin(Path(), *source);
    sheetsBegun_ = true;
    return true;
  }
  if (sheets_->Step()) {
    return true;
  }
  if (sheets_->Status() != SheetsStatus::kOk) {
    Refuse(ImportReason::kNoFile);
    return false;
  }
  stage_ = Stage::kOpen;
  return true;
}

bool ChapterImporter::StepOpen() noexcept {
  core::ByteSource* const source = document_->Open(path_, pathLength_);
  if (source == nullptr) {
    Refuse(ImportReason::kNoFile);
    return false;
  }
  cascade_.Begin(sheets_->Sheets());
  if (readAgain_) {
    blocks_.BeginAgain();
  } else {
    blocks_.Begin();
  }
  if (!Wrote(writer_.Begin(*file_, offset_))) {
    return End(status_);
  }
  if (parser_->Begin(*source, *this, kMostTagsPerStep) != XmlStatus::kOk) {
    return End(ImportStatus::kMisused);
  }
  stage_ = Stage::kDocument;
  return true;
}

bool ChapterImporter::StepDocument() noexcept {
  const bool more = parser_->Step();
  if (status_ != ImportStatus::kOk) {
    return End(status_);
  }
  if (more) {
    return true;
  }
  if (blocks_.NeedsAgain() && !readAgain_) {
    // A reversed list numbers its items down from their count, which
    // DocumentBlocks has now counted: the importer reads the document again,
    // and the writer writes the segment again from its start. DocumentBlocks
    // never needs a third walk, and the importer never reads a document a
    // third time whatever it reports.
    readAgain_ = true;
    hand_ = {};
    composer_.Reset();
    caser_.Reset();
    stage_ = Stage::kOpen;
    return true;
  }
  if (!parser_->Finished()) {
    switch (parser_->Status()) {
      case XmlStatus::kNoMemory:
        reason_ = ImportReason::kNoMemory;
        break;
      case XmlStatus::kSourceFailed:
        reason_ = ImportReason::kUnreadable;
        break;
      default:
        reason_ = ImportReason::kNotXml;
        break;
    }
  }
  // Whatever was open when the document ended or failed ends there, with the
  // text that the composer held back.
  if (status_ == ImportStatus::kOk) {
    LetGo();
  }
  if (blocks_.HasBlock()) {
    Ended();
  }
  if (hand_.waiting == Waiting::kNextBlock) {
    WriteAlone();  // No block follows the picture.
  }
  if (status_ != ImportStatus::kOk) {
    return End(status_);
  }
  if (reason_ != ImportReason::kNone && writer_.Blocks() == 0) {
    Refuse(reason_);
    return false;
  }
  state_ = reason_ == ImportReason::kNone ? ChapterState::kWhole : ChapterState::kCutShort;
  // Counts what limits other than the writer's left out, and the drawings
  // that nothing draws, whose text, line ends or rules were left out, or that
  // had no picture.
  writer_.CountLeftOut(blocks_.Styles().LeftOut(StyleLeftOut::kTooDeep) +
                       blocks_.Styles().LeftOut(StyleLeftOut::kLanguage) + cascade_.TooDeep() +
                       blocks_.DrawingsLeftOut());
  if (!Wrote(writer_.BeginEndBlocks())) {
    return End(status_);
  }
  stage_ = Stage::kEndBlocks;
  return true;
}

bool ChapterImporter::Emit(const RunStyle& run) noexcept {
  RunStyle item = run;
  if (run.language != 0) {
    // The writer numbers the languages in the order in which the importer
    // requests them. The importer keeps one more than the writer's number, or 0
    // for a language it has not requested yet.
    std::uint8_t& asked = hand_.languages[run.language];
    if (asked == 0) {
      asked = static_cast<std::uint8_t>(writer_.Language(blocks_.Styles().Language(run.language)) + 1U);
    }
    item.language = static_cast<std::uint8_t>(asked - 1U);
  }
  hand_.run = run;
  return Wrote(writer_.Style(item));
}

RunStyle ChapterImporter::RunOf(const TextStyle& text) const noexcept {
  RunStyle run;
  run.bits = text.bits;
  // A bit counts as the book's only where it is set. Otherwise, where a sheet
  // states of every paragraph that its text is not bold, each block would begin
  // with a style item that changes nothing.
  run.fromBook = static_cast<std::uint16_t>(text.fromBook & text.bits);
  run.familyClass = std::to_underlying(text.family);
  run.familyFromBook = text.familyFromBook;
  run.letterSpacing = text.letterSpacing;
  // The StyleStack's number for the language, until the importer writes a style
  // item; and 0 for the book's own language.
  if (text.language != 0) {
    const std::string_view tag = blocks_.Styles().Language(text.language);
    const std::string_view book(bookLanguage_.data(), bookLanguageLength_);
    const bool own = SameButForCase(tag, book);
    run.language = own ? std::uint8_t{0} : text.language;
  }
  // As a fraction of the block's size, to the nearest thousandth.
  if (hand_.size != 0) {
    const std::uint32_t of = ((std::uint32_t{text.size} * 1000U) + (hand_.size / 2U)) / hand_.size;
    run.size = static_cast<std::uint16_t>(std::min<std::uint32_t>(of, 65535));
  }
  return run;
}

BlockStyle ChapterImporter::StyleOf(const BlockRecord& record, unsigned dropped) const noexcept {
  BlockStyle style;
  std::uint32_t has = 0;
  std::uint32_t fromBook = 0;
  const auto field = [&](std::uint16_t bit, bool there, bool book) {
    has |= there ? bit : 0U;
    fromBook |= there && book ? bit : 0U;
  };
  field(kBlockAlign, record.align != StyleAlign::kUnset || record.alignFromBook, record.alignFromBook);
  // An alignment that is not declared, even one recorded as the book's, maps to
  // start, the side that lines start from.
  style.align = AlignNumber(record.align);
  field(kBlockDirection, record.rightToLeft, false);
  style.direction = record.rightToLeft ? 1 : 0;
  field(kBlockSize, record.size != 1000 || record.sizeFromBook, record.sizeFromBook);
  style.size = record.size;
  field(kBlockLineHeight, record.lineHeight.kind != StyleLineHeight::Kind::kUnset || record.lineHeightFromBook,
        record.lineHeightFromBook);
  style.lineMultiple = record.lineHeight.multiple;
  style.lineHeight = record.lineHeight.length;
  field(kBlockIndent, record.hasIndent, record.indentFromBook);
  style.indent = record.indent;
  field(kBlockMarginLeft, !record.marginLeft.IsZero() || record.marginLeftFromBook, record.marginLeftFromBook);
  style.marginLeft = record.marginLeft;
  field(kBlockMarginRight, !record.marginRight.IsZero() || record.marginRightFromBook, record.marginRightFromBook);
  style.marginRight = record.marginRight;
  field(kBlockSpaceBefore, !record.spaceBefore.IsZero() || record.spaceBeforeFromBook, record.spaceBeforeFromBook);
  style.spaceBefore = record.spaceBefore;

  // The breaking bits count as the book's as a whole, so the importer records
  // them as the book's only if none of them is the element's own: a heading
  // kept with what follows, or white space as written.
  std::uint32_t breaking = 0;
  breaking |= record.breakBefore ? kBreakPageBefore : 0U;
  breaking |= record.keepWithNext ? kBreakKeepWithNext : 0U;
  breaking |= record.keepTogether ? kBreakKeepTogether : 0U;
  breaking |= record.spacesAsWritten ? kBreakSpaceAsWritten : 0U;
  breaking |= record.floated ? kBreakFloated : 0U;
  breaking |= record.note ? kBreakNote : 0U;
  breaking |= record.centred ? kBreakCentred : 0U;
  breaking |= std::min(dropped, 3U) << kBreakDroppedShift;
  breaking |= record.kind == BlockKind::kRule && record.ruleLine ? kBreakRuleLine : 0U;
  // A rule's line that the book did not declare is the `hr`'s own.
  const bool ownBit = (record.keepWithNext && !record.keepWithNextFromBook) || record.spacesAsWritten ||
                      (record.kind == BlockKind::kRule && record.ruleLine && !record.ruleLineFromBook);
  field(kBlockBreaking, breaking != 0 || record.keepWithNextFromBook, !ownBit);
  style.breaking = static_cast<std::uint16_t>(breaking);

  field(kBlockDepths, record.quoteDepth != 0 || record.listDepth != 0, false);
  style.quoteDepth = record.quoteDepth;
  style.listDepth = record.listDepth;
  field(kBlockMarker, record.hasMarker, record.markerFromBook);
  style.marker = std::to_underlying(record.marker);
  style.markerNumber = static_cast<std::uint32_t>(record.number);
  style.outerMarkers = record.hasMarker ? record.outerMarkers : std::uint8_t{0};
  for (std::size_t i = 0; i < style.outerMarkers; ++i) {
    const BlockOuterMarker& outer = record.outer[i];
    style.outer[i] = {.marker = std::to_underlying(outer.marker),
                      .number = static_cast<std::uint32_t>(outer.number),
                      .offset = outer.offset};
  }
  field(kBlockWidth, record.centred, true);
  style.width = record.width;
  // Where its cell is, which the document determines and none of the book's
  // sheets do.
  field(kBlockTable, record.inCell, false);
  style.table = record.table;
  style.row = record.row;
  style.column = record.column;
  style.rowSpan = record.rowSpan;
  style.columnSpan = record.columnSpan;
  style.tableBits = record.headerCell ? 1 : 0;
  style.tableDepth = record.tableDepth;
  // How far back its row and its table begin, counted from this block's number.
  field(kBlockTableStart, record.inCell, false);
  const std::uint32_t number = writer_.Blocks();
  style.rowStart = static_cast<std::uint16_t>(std::min<std::uint32_t>(number - hand_.rowFirst, 65535));
  style.tableStart = static_cast<std::uint16_t>(std::min<std::uint32_t>(number - hand_.tableFirst, 65535));
  style.tableColumns = hand_.firstRowOver ? hand_.firstRowColumns : std::uint8_t{0};
  style.has = static_cast<std::uint16_t>(has);
  style.fromBook = static_cast<std::uint16_t>(fromBook);
  return style;
}

void ChapterImporter::Began(bool text) noexcept {
  // The picture that the importer holds between two blocks is the drop cap of a
  // paragraph that text begins, unless the paragraph is floated, is in a cell
  // or has a drop cap of its own. Before any other block, the importer writes
  // the picture as the block it was.
  const BlockRecord& next = blocks_.Record();
  const bool held = hand_.waiting == Waiting::kNextBlock;
  const bool drops = held && text && next.kind == BlockKind::kParagraph && !next.floated && !next.inCell &&
                     !next.beginsFloated && !next.hasFirstLetter;
  if (held && !drops) {
    WriteAlone();
  }
  hand_.record = next;
  hand_.size = hand_.record.size;
  hand_.run = {};
  if (drops) {
    Settle(1, false);  // The paragraph begins where the picture's block began.
    return;
  }
  hand_.began = hand_.tag;
  // DocumentBlocks never reports either for a rule.
  const bool mayBeAlone = hand_.record.kind == BlockKind::kParagraph || hand_.record.kind == BlockKind::kHeading;
  hand_.waiting = hand_.record.beginsFloated    ? Waiting::kFloated
                  : hand_.record.hasFirstLetter ? Waiting::kLetter
                  : mayBeAlone                  ? Waiting::kAlone
                                                : Waiting::kNothing;
  if (hand_.waiting == Waiting::kNothing) {
    Settle(0, false);
  }
}

bool ChapterImporter::BlockWaits() const noexcept {
  return hand_.waiting == Waiting::kLetter || hand_.waiting == Waiting::kFloated || hand_.waiting == Waiting::kAlone;
}

bool ChapterImporter::MayBeDropped() const noexcept {
  return hand_.record.kind == BlockKind::kParagraph && !hand_.split && hand_.record.floated && !hand_.record.inCell &&
         hand_.linkFrom == kNotHeld && IsOneLetter({hand_.picture.alt.data(), hand_.picture.altFill});
}

bool ChapterImporter::SplitsAtPictures() const noexcept {
  return (hand_.record.kind == BlockKind::kParagraph || hand_.record.kind == BlockKind::kHeading) &&
         !hand_.record.inCell;
}

bool ChapterImporter::HoldsLinePicture() const noexcept {
  return SplitsAtPictures() &&
         (hand_.waiting == Waiting::kRestOfLine || (hand_.waiting == Waiting::kAlone && hand_.holdsPicture));
}

void ChapterImporter::EndPiece() noexcept {
  // A link ends with the block it began in, as at any block's end.
  if (hand_.linkWritten) {
    WriteLinkEnd();
    hand_.linkOpen = false;
  }
  if (hand_.inBlock) {
    hand_.inBlock = false;
    static_cast<void>(Wrote(writer_.EndBlock()));
  }
}

void ChapterImporter::WriteAlone() noexcept {
  Settle(0, false, true);
  EndPiece();
}

void ChapterImporter::WriteLinePicture() noexcept {
  if (hand_.waiting == Waiting::kRestOfLine) {
    EndPiece();  // The block before it ends with the line end before the picture.
    hand_.split = true;
  }
  WriteAlone();
  hand_.split = true;
}

void ChapterImporter::WriteHeldInLine() noexcept {
  hand_.waiting = Waiting::kNothing;
  hand_.holdsPicture = false;
  if (CarryBefore(0xFFFC, 1, writer_.BlockCharacters())) {
    Carry();
  }
  // No link was open where the picture stood, so it begins none.
  WritePicture(hand_.picture, kPictureInLine);
}

void ChapterImporter::Settle(unsigned dropped, bool letter, bool alone) noexcept {
  const Waiting was = hand_.waiting;
  hand_.waiting = Waiting::kNothing;
  // A first letter is a drop cap only if its rule floats it.
  const unsigned said = was == Waiting::kLetter && !hand_.record.firstLetterFloated ? 0 : dropped;
  // A block in a cell begins a table where the block before is in no cell or in
  // another table. It begins a row there too, or where the block before is in
  // another row.
  const BlockRecord& record = hand_.record;
  if (record.inCell) {
    const bool sameTable = hand_.inCell && hand_.cellTable == record.outerTable;
    if (!sameTable) {
      hand_.tableFirst = writer_.Blocks();
      hand_.firstRowColumns = 0;
      hand_.firstRowOver = false;
    }
    if (!sameTable || hand_.cellRow != record.outerRow) {
      hand_.rowFirst = writer_.Blocks();
      hand_.firstRowOver = hand_.rowFirst != hand_.tableFirst;
    }
    hand_.cellTable = record.outerTable;
    hand_.cellRow = record.outerRow;
    // The first row's cells in the outermost table: how far across they reach.
    if (!hand_.firstRowOver && record.tableDepth == 1) {
      const std::uint32_t reach = std::uint32_t{record.column} + std::max<std::uint32_t>(record.columnSpan, 1);
      hand_.firstRowColumns = static_cast<std::uint8_t>(
          std::max<std::uint32_t>(hand_.firstRowColumns, std::min<std::uint32_t>(reach, 255)));
    }
  }
  hand_.inCell = record.inCell;
  // The block began at the last tag before whatever began it.
  if (!Wrote(writer_.BeginBlock(alone ? SegmentBlockKind::kPicture : KindOf(hand_.record.kind),
                                alone ? std::uint8_t{0} : hand_.record.headingLevel,
                                hand_.split ? RestStyle(false) : StyleOf(hand_.record, said), hand_.began))) {
    return;
  }
  hand_.inBlock = true;
  // What it waited with, if that is text, is marks and a letter or a digit.
  hand_.hasWords = hand_.firstFill != 0;
  hand_.ending = Ending::kWord;
  hand_.anchored = false;
  hand_.dropped += said != 0 ? 1 : 0;
  // What it waited with: a picture, or its first characters, with the letter in
  // its own style or in theirs. A link may begin and end among them.
  const std::size_t from = hand_.linkFrom;
  const std::size_t to = hand_.linkTo;
  hand_.linkFrom = kNotHeld;
  hand_.linkTo = kNotHeld;
  if (hand_.holdsPicture) {
    if (from != kNotHeld) {
      WriteLinkStart(false);
    }
    WritePicture(hand_.picture, alone ? std::uint16_t{0} : kPictureInLine);
    hand_.picturesAlone += alone ? 1 : 0;
    if (from != kNotHeld && to != kNotHeld) {
      WriteLinkEnd();
    }
  } else if (hand_.firstFill != 0) {
    const RunStyle run = was == Waiting::kLetter && letter ? RunOf(hand_.record.firstLetter) : hand_.firstRun;
    // A link that begins with the first of them begins before their style item,
    // which text always follows.
    if (from == 0) {
      WriteLinkStart(hand_.linkRaised);
    }
    if (!(run == hand_.run)) {
      static_cast<void>(Emit(run));
    }
    const std::string_view first(hand_.first.data(), hand_.firstFill);
    if (from == kNotHeld) {
      static_cast<void>(Wrote(writer_.Text(first)));
    } else {
      const std::size_t end = to == kNotHeld ? first.size() : to;
      if (from != 0) {
        static_cast<void>(Wrote(writer_.Text(core::Part(first, 0, from))));
        WriteLinkStart(hand_.linkRaised);
      }
      static_cast<void>(Wrote(writer_.Text(core::Part(first, from, end))));
      if (to != kNotHeld) {
        WriteLinkEnd();
        if (end != first.size()) {
          static_cast<void>(Wrote(writer_.Text(core::Part(first, end, first.size()))));
        }
      }
    }
  }
  hand_.holdsPicture = false;
  hand_.firstFill = 0;
  hand_.firstCount = 0;
  hand_.firstLetter = false;
}

void ChapterImporter::SettleFloated() noexcept {
  if (hand_.waiting == Waiting::kFloated) {
    Settle(hand_.holdsPicture ? 1 : hand_.firstLetter ? hand_.firstCount : 0, false);
  }
}

void ChapterImporter::Ended() noexcept {
  switch (hand_.waiting) {
    case Waiting::kNothing:
    case Waiting::kNextBlock:
      break;
    case Waiting::kLetter:
    case Waiting::kFloated:
      Settle(0, false);
      break;
    case Waiting::kAlone:
      if (hand_.holdsPicture && MayBeDropped()) {
        hand_.waiting = Waiting::kNextBlock;  // Which may be a paragraph whose drop cap the picture is.
      } else if (hand_.holdsPicture) {
        WriteAlone();
      } else if (hand_.split) {
        hand_.waiting = Waiting::kNothing;  // Nothing follows a picture that the importer wrote as a block.
      } else {
        Settle(0, false);
      }
      break;
    case Waiting::kRestOfLine:
      WriteLinePicture();  // Alone on the block's last line.
      break;
  }
  // White space at a block's end is not part of it. The importer holds none
  // there: a block ends where a block element opens or closes.
  hand_.spaced = false;
  hand_.atStart = true;
  hand_.fresh = true;
  // A link ends with the block it began in, even though its element continues.
  // So the importer writes everything for a link once, from the document's
  // bytes, and a step writes no more for it than those bytes bound.
  EndPiece();
  hand_.split = false;  // The next block is its element's first.
}

BlockStyle ChapterImporter::RestStyle(bool carriesOn) const noexcept {
  // The element's record, except for what only its first block has.
  BlockStyle style = StyleOf(hand_.record, 0);
  constexpr std::uint32_t kFirstOnly = std::uint32_t{kBlockSpaceBefore} | kBlockMarker;
  constexpr std::uint32_t kOwn = std::uint32_t{kBlockIndent} | kBlockBreaking;
  style.has = static_cast<std::uint16_t>((std::uint32_t{style.has} | kOwn) & ~kFirstOnly);
  style.fromBook = static_cast<std::uint16_t>(std::uint32_t{style.fromBook} & ~(kFirstOnly | kOwn));
  style.indent = StyleLength{};
  style.spaceBefore = StyleLength{};
  style.marker = 0;
  style.markerNumber = 0;
  style.outerMarkers = 0;
  style.outer = {};
  style.breaking =
      static_cast<std::uint16_t>((std::uint32_t{style.breaking} & ~(std::uint32_t{kBreakPageBefore} | kBreakDropped)) |
                                 (carriesOn ? std::uint32_t{kBreakCarriesOn} : 0U));
  return style;
}

bool ChapterImporter::CarryBefore(std::uint32_t character, std::size_t bytes, std::uint32_t at) const noexcept {
  if (!hand_.inBlock || InRule()) {
    return false;
  }
  // Whether there is room for it. Only a line end may occupy a block's last
  // character, so that a line end after the text where the importer cuts a
  // block is never at the start of the next block, where it would add a line.
  const std::uint32_t room = kSegmentMostBlockCharacters - (character == '\n' ? 0U : 1U);
  if (at + bytes > room) {
    return true;
  }
  if (hand_.anchored || hand_.linkWritten || character == '\n') {
    return false;
  }
  if (at + kCarryNear >= kSegmentMostBlockCharacters &&
      (hand_.ending == Ending::kLineEnd || (hand_.ending == Ending::kWideStop && !IsCloser(character)))) {
    return true;
  }
  return at + kCarrySoon >= kSegmentMostBlockCharacters && hand_.ending == Ending::kSpace &&
         hand_.record.spacesAsWritten;
}

bool ChapterImporter::CarryAtSpace() const noexcept {
  if (!hand_.inBlock || InRule() || hand_.anchored || hand_.linkWritten) {
    return false;
  }
  const bool stop = hand_.ending == Ending::kStop || hand_.ending == Ending::kWideStop;
  return writer_.BlockCharacters() + (stop ? kCarryNear : kCarrySoon) >= kSegmentMostBlockCharacters;
}

std::size_t ChapterImporter::CarryWithin(std::string_view text) noexcept {
  const std::uint32_t at = writer_.BlockCharacters();
  for (std::size_t i = 0; i < text.size();) {
    const std::string_view rest = core::Part(text, i, text.size());
    const std::size_t bytes = std::min(core::CharacterBytes(rest.front()), rest.size());
    const std::uint32_t character = CharacterOf(rest);
    if (CarryBefore(character, bytes, at + static_cast<std::uint32_t>(i))) {
      return i;
    }
    hand_.anchored = false;
    const bool stopped = hand_.ending == Ending::kStop || hand_.ending == Ending::kWideStop;
    hand_.ending = character == '\n'                       ? Ending::kLineEnd
                   : character == ' ' || character == '\t' ? Ending::kSpace
                   : IsStop(character)                     ? Ending::kStop
                   : IsWideStop(character)                 ? Ending::kWideStop
                   : stopped && IsCloser(character)        ? hand_.ending
                                                           : Ending::kWord;
    i += bytes;
  }
  return text.size();
}

void ChapterImporter::Carry() noexcept {
  // A link ends with the block it began in, as at any block's end.
  if (hand_.linkWritten) {
    WriteLinkEnd();
    hand_.linkOpen = false;
  }
  if (!Wrote(writer_.EndBlock(true))) {
    return;
  }
  // It began at the last tag before its first text.
  if (!Wrote(writer_.BeginBlock(KindOf(hand_.record.kind), hand_.record.headingLevel, RestStyle(true), hand_.tag))) {
    return;
  }
  hand_.run = RunStyle{};
  hand_.ending = Ending::kWord;
  hand_.anchored = false;
  ++hand_.carried;
}

void ChapterImporter::Write(const RunStyle& run, std::string_view text, bool content) noexcept {
  while (BlockWaits() && !text.empty()) {
    if (hand_.waiting == Waiting::kAlone) {
      Settle(0, false);  // Text: the block is not a picture that stands alone.
      break;
    }
    // The block waits for its first characters: marks, and then a letter.
    const std::size_t bytes = std::min(core::CharacterBytes(text.front()), text.size());
    const std::uint32_t character = CharacterOf(text);
    const bool letter = IsLetter(character) || (hand_.waiting == Waiting::kLetter && IsDigit(character));
    // The block holds nothing more after a link that ended among what it holds.
    const bool fits = !hand_.holdsPicture && !hand_.firstLetter && (hand_.firstFill == 0 || run == hand_.firstRun) &&
                      (letter || (IsMark(character) && hand_.firstCount < 2)) && hand_.linkTo == kNotHeld;
    if (!fits) {
      Settle(0, false);
      break;
    }
    if (content && hand_.linkOpen && !hand_.linkWritten && hand_.linkFrom == kNotHeld) {
      hand_.linkFrom = hand_.firstFill;  // The link begins with this character.
      hand_.linkRaised = (run.bits & kTextRaised) != 0;
    }
    hand_.firstRun = run;
    std::copy_n(text.begin(), bytes, hand_.first.begin() + static_cast<std::ptrdiff_t>(hand_.firstFill));
    hand_.firstFill += bytes;
    ++hand_.firstCount;
    hand_.firstLetter = letter;
    text.remove_prefix(bytes);
    if (letter && hand_.waiting == Waiting::kLetter) {
      Settle(hand_.firstCount, true);
    }
  }
  // The ornaments that a block begins with have no letter spacing, so that it
  // does not make a row of them wider than its line.
  if (!hand_.hasWords) {
    const std::size_t bytes = OrnamentBytes(text);
    RunStyle unspaced = run;
    unspaced.letterSpacing = 0;
    WriteRun(unspaced, core::Part(text, 0, bytes), content);
    text.remove_prefix(bytes);
    hand_.hasWords = !text.empty();
  }
  WriteRun(run, text, content);
}

void ChapterImporter::WriteRun(const RunStyle& run, std::string_view text, bool content) noexcept {
  bool begun = false;  // Whether this text's link and style are written in the current block.
  while (!text.empty() && status_ == ImportStatus::kOk) {
    // As much as the writer accepts at a time, ending at a character boundary;
    // and of that, what goes in the current block before the importer continues
    // it in another.
    std::size_t bytes = core::WholeCharacterBytes(text, kSegmentMostText);
    bytes = bytes == 0 ? std::min(text.size(), kSegmentMostText) : bytes;
    const std::size_t before = CarryWithin(core::Part(text, 0, bytes));
    if (before != 0) {
      if (!begun) {
        begun = true;
        if (content) {
          StartLink((run.bits & kTextRaised) != 0);
        }
        if (!(run == hand_.run) && !Emit(run)) {
          return;
        }
      }
      if (!Wrote(writer_.Text(core::Part(text, 0, before)))) {
        return;
      }
      text.remove_prefix(before);
    }
    if (before < bytes) {
      Carry();
      begun = false;
    }
  }
}

void ChapterImporter::Put(const RunStyle& run, std::string_view text) noexcept {
  // Before whatever it writes, the importer writes what waited to be written:
  // the space that white space became, in that white space's style, or held
  // white space, in the style of this text. There is never both. Where a
  // paragraph is long enough, the importer continues it in another block in
  // place of the space. A picture that began the line comes before all of it.
  if (hand_.waiting == Waiting::kRestOfLine) {
    WriteHeldInLine();
  }
  if (hand_.spaced) {
    hand_.spaced = false;
    if (CarryAtSpace() || CarryBefore(' ', 1, writer_.BlockCharacters())) {
      Carry();
    } else {
      Write(hand_.spaceStyle, " ", false);
    }
  }
  if (hand_.heldFill != 0) {
    const std::size_t bytes = hand_.heldFill;
    hand_.heldFill = 0;
    // What did not fit counts as left out, now that the rest is written.
    hand_.leftOut[std::to_underlying(ImportLeftOut::kHeld)] += hand_.heldOver;
    writer_.CountLeftOut(hand_.heldOver);
    hand_.heldOver = 0;
    Write(run, {hand_.held.data(), bytes}, false);
  }
  Write(run, text, true);
  hand_.atStart = false;
  hand_.fresh = false;
}

void ChapterImporter::Collapsed(std::string_view text) noexcept {
  const RunStyle run = RunOf(blocks_.TextNow());
  std::size_t at = 0;
  while (at < text.size() && status_ == ImportStatus::kOk) {
    if (core::IsXmlSpace(text[at])) {
      // It becomes a space if something is written after it on its line, and
      // takes the style of its first character.
      if (!hand_.atStart && !hand_.spaced) {
        hand_.spaced = true;
        hand_.spaceStyle = run;
      }
      ++at;
      continue;
    }
    std::size_t end = at;
    while (end < text.size() && !core::IsXmlSpace(text[end])) {
      ++end;
    }
    Put(run, core::Part(text, at, end));
    at = end;
  }
}

void ChapterImporter::LineEnd() noexcept {
  // No white space stands before a line end, and after it only white space as
  // written.
  if (HoldsLinePicture()) {
    // A picture alone on its line: a block of its own. The line end is not
    // written, and what follows is another block of the element, which waits
    // as the element's first block did.
    WriteLinePicture();
    hand_.waiting = Waiting::kAlone;
    hand_.began = hand_.tag;
    hand_.run = {};
    hand_.spaced = false;
    hand_.heldFill = 0;
    hand_.heldOver = 0;
    hand_.atStart = true;
    hand_.fresh = true;
    return;
  }
  if (BlockWaits()) {
    Settle(0, false);
  }
  hand_.spaced = false;
  hand_.heldFill = 0;
  hand_.heldOver = 0;
  if (CarryBefore('\n', 1, writer_.BlockCharacters())) {
    Carry();  // The block is full to its last character, which is a line end.
  }
  static_cast<void>(Wrote(writer_.Text("\n")));
  hand_.ending = Ending::kLineEnd;
  hand_.anchored = false;
  hand_.atStart = true;
  hand_.fresh = false;
}

void ChapterImporter::LineEnds(std::string_view text) noexcept {
  // Between the line ends, white space collapses. A line end before the
  // block's first text is dropped, as white space as written is there. Expat
  // reports each line end as a text of its own, and no block begins at white
  // space, so only a parser that did otherwise would reach that check.
  std::size_t at = 0;
  while (at < text.size() && status_ == ImportStatus::kOk) {
    const std::size_t found = text.find('\n', at);
    const std::size_t end = found == std::string_view::npos ? text.size() : found;
    Collapsed(core::Part(text, at, end));
    if (end == text.size()) {
      break;
    }
    if (!hand_.fresh && status_ == ImportStatus::kOk) {
      LineEnd();
    }
    at = end + 1;
  }
}

void ChapterImporter::Hold(char blank) noexcept {
  if (blank == '\n') {
    hand_.heldFill = 0;  // Only what follows the last line end is kept.
    hand_.heldOver = 0;
  } else if (hand_.heldFill < hand_.held.size()) {
    hand_.held[hand_.heldFill++] = blank;
  } else {
    ++hand_.heldOver;
  }
}

void ChapterImporter::AsWritten(std::string_view text) noexcept {
  // The importer holds white space before the block's first text; once
  // something has been written, it keeps everything as it is.
  std::size_t at = 0;
  while (hand_.fresh && at < text.size() && core::IsXmlSpace(text[at])) {
    Hold(text[at]);
    ++at;
  }
  if (at < text.size()) {
    Put(RunOf(blocks_.TextNow()), core::Part(text, at, text.size()));
  }
}

void ChapterImporter::Told(std::string_view text) noexcept {
  const BlockChange change = blocks_.Text(text);
  if (change.begins) {
    Began(true);
  }
  const StyleWhiteSpace whiteSpace = blocks_.WhiteSpaceNow();
  if (!change.shown) {
    // White space where no block is open: if it is preserved, and a block
    // begins before any other element does, that block begins with it.
    if (whiteSpace == StyleWhiteSpace::kAsWritten && !blocks_.InNothing()) {
      for (const char blank : text) {
        Hold(blank);
      }
    }
    return;
  }
  if (InRule()) {
    return;  // A rule has nothing in it.
  }
  switch (whiteSpace) {
    case StyleWhiteSpace::kAsWritten:
      AsWritten(text);
      break;
    case StyleWhiteSpace::kLineEnds:
      LineEnds(text);
      break;
    case StyleWhiteSpace::kCollapsed:
      Collapsed(text);
      break;
  }
}

void ChapterImporter::PutPicture(std::string_view name, const XmlAttributes& attributes,
                                 const ElementStyle& said) noexcept {
  HeldPicture picture;
  // Which of the book's pictures: the file that an `img`'s `src` or an
  // `image`'s `href` names, relative to the document's folder.
  std::string_view source;
  if (SameButForCase(name, "img")) {
    static_cast<void>(attributes.Find("src", source));
  } else {
    static_cast<void>(FindHref(attributes, source));
  }
  if (pictures_ != nullptr) {
    const std::size_t length = ResolveBookPath(BookDirectory(Path()), source, picturePath_);
    picture.number = length == 0 ? kSegmentNoPicture : pictures_->PictureNumber({picturePath_.data(), length});
  }
  // Its size as the book's styles declare it, or else as its attributes do.
  std::string_view value;
  if (said.hasWidth) {
    picture.width = said.width;
  } else if (attributes.Find("width", value)) {
    static_cast<void>(AttributeLength(value, picture.width));
  }
  if (said.hasHeight) {
    picture.height = said.height;
  } else if (attributes.Find("height", value)) {
    static_cast<void>(AttributeLength(value, picture.height));
  }
  // Its alternative text, as much as the importer keeps, ending at a character
  // boundary.
  std::string_view alt;
  static_cast<void>(attributes.Find("alt", alt));
  const std::size_t bytes = core::WholeCharacterBytes(alt, kSegmentMostName);
  std::copy_n(alt.begin(), bytes, picture.alt.begin());
  picture.altFill = bytes;
  ++hand_.pictures;
  hand_.picturesUnknown += picture.number == kSegmentNoPicture ? 1 : 0;

  // The importer holds the picture as the first thing of a waiting block. In a
  // block that begins with floated text, the picture is the drop cap if the
  // floated text ends with nothing more in it. In a paragraph, the picture is
  // all of the paragraph if the paragraph ends with nothing more in it.
  const bool first = !hand_.holdsPicture && hand_.heldFill == 0 &&
                     ((hand_.waiting == Waiting::kFloated && hand_.firstFill == 0 && bytes <= kMostFirst) ||
                      hand_.waiting == Waiting::kAlone);
  // The importer also holds a picture that begins a later line of a paragraph
  // or a heading, in no link: it is a block of its own if a line end or the
  // block's end follows it.
  const bool beginsLine = SplitsAtPictures() && hand_.inBlock && hand_.waiting == Waiting::kNothing && hand_.atStart &&
                          hand_.ending == Ending::kLineEnd && !hand_.spaced && hand_.heldFill == 0 && !hand_.linkOpen;
  if (beginsLine) {
    hand_.waiting = Waiting::kRestOfLine;
    hand_.began = hand_.tag;  // Where the picture's block begins, if it becomes one.
  }
  if (first && hand_.linkOpen && !hand_.linkWritten && hand_.linkFrom == kNotHeld) {
    hand_.linkFrom = 0;  // The link begins with the picture.
    hand_.linkRaised = false;
  }
  if (first || beginsLine) {
    hand_.picture = picture;
    hand_.holdsPicture = true;
    hand_.atStart = false;
    hand_.fresh = false;
    return;
  }
  Put(RunOf(blocks_.TextNow()), {});
  if (BlockWaits()) {
    Settle(0, false);
  }
  // A picture counts as one character of its block, as the object replacement
  // character would.
  if (CarryBefore(0xFFFC, 1, writer_.BlockCharacters())) {
    Carry();
  }
  StartLink(false);
  WritePicture(picture, kPictureInLine);
}

void ChapterImporter::WritePicture(const HeldPicture& picture, std::uint16_t bits) noexcept {
  static_cast<void>(Wrote(
      writer_.Picture(picture.number, bits, picture.width, picture.height, {picture.alt.data(), picture.altFill})));
  hand_.ending = Ending::kWord;
  hand_.anchored = false;
}

void ChapterImporter::OpenLink(const XmlAttributes& attributes) noexcept {
  std::string_view href;
  if (!FindHref(attributes, href)) {
    return;
  }
  while (!href.empty() && core::IsXmlSpace(href.front())) {
    href.remove_prefix(1);
  }
  while (!href.empty() && core::IsXmlSpace(href.back())) {
    href.remove_suffix(1);
  }
  if (href.empty()) {
    return;
  }
  // If a waiting block still holds the first things of a link, the importer
  // writes that link before it begins another.
  if (hand_.linkFrom != kNotHeld && BlockWaits()) {
    Settle(0, false);
  }
  hand_.linkOpen = true;
  hand_.linkDepth = 0;
  hand_.linkOutside = true;
  hand_.linkNote = false;
  hand_.linkChapter = 0;
  hand_.linkPlaceFill = 0;
  hand_.linkFrom = kNotHeld;
  hand_.linkTo = kNotHeld;
  for (std::size_t i = 0; i < attributes.Count(); ++i) {
    const std::string_view name = attributes.Name(i);
    if ((IsPrefixedType(name) && HasWord(attributes.Value(i), "noteref")) ||
        (name == "role" && HasWord(attributes.Value(i), "doc-noteref"))) {
      hand_.linkNote = true;
    }
  }
  // Which file: a reference that names no file leads to this document. The
  // document's path is the name of its entry in the book's ZIP file, which may
  // be one that no reference resolves to, such as one that begins with '/'.
  // Then the importer cannot know which chapter the document is, and the link
  // leads out of the book.
  std::string_view path = Path();
  if (href.front() != '#' && href.front() != '?') {
    const std::size_t length = ResolveBookPath(BookDirectory(Path()), href, picturePath_);
    path = {picturePath_.data(), length};
  } else if (!path.empty() && path.front() == '/') {
    path = {};
  }
  bool linear = true;
  const std::uint16_t chapter =
      chapters_ == nullptr || path.empty() ? kNoChapterNumber : chapters_->ChapterNumber(path, linear);
  if (chapter == kNoChapterNumber) {
    return;  // Out of the book.
  }
  hand_.linkOutside = false;
  hand_.linkChapter = chapter;
  hand_.linkNote = hand_.linkNote || !linear;
  hand_.linkPlaceFill = ReferenceFragment(href, hand_.linkPlace);
  // A place whose name is too long to keep: the link leads to the chapter's
  // start, and the importer counts the name as left out.
  const std::size_t hash = href.find('#');
  if (hand_.linkPlaceFill == 0 && hash != std::string_view::npos && hash + 1 < href.size()) {
    writer_.CountLeftOut(1);
  }
}

void ChapterImporter::CloseLink() noexcept {
  hand_.linkOpen = false;
  if (hand_.linkWritten) {
    WriteLinkEnd();
  } else if (hand_.linkFrom != kNotHeld && hand_.linkTo == kNotHeld) {
    hand_.linkTo = hand_.holdsPicture ? 1 : hand_.firstFill;  // It ends among the held characters.
  }
}

void ChapterImporter::StartLink(bool raised) noexcept {
  if (hand_.linkOpen && !hand_.linkWritten && hand_.inBlock) {
    WriteLinkStart(raised);
  }
}

void ChapterImporter::WriteLinkStart(bool raised) noexcept {
  const LinkKind kind = hand_.linkOutside          ? LinkKind::kOutside
                        : hand_.linkNote || raised ? LinkKind::kNote
                                                   : LinkKind::kInside;
  if (!Wrote(writer_.LinkStart(kind, hand_.linkChapter, {hand_.linkPlace.data(), hand_.linkPlaceFill}))) {
    return;
  }
  hand_.linkWritten = true;
  ++hand_.links;
  hand_.linksToNotes += kind == LinkKind::kNote ? 1 : 0;
  hand_.linksOutside += kind == LinkKind::kOutside ? 1 : 0;
}

void ChapterImporter::WriteLinkEnd() noexcept {
  hand_.linkWritten = false;
  static_cast<void>(Wrote(writer_.LinkEnd()));
}

void ChapterImporter::OnStartElement(std::string_view name, const XmlAttributes& attributes) noexcept {
  if (status_ != ImportStatus::kOk) {
    return;
  }
  LetGo();
  hand_.tag = parser_->ByteOffset();
  CssStyle style;
  CssStyle firstLetter;
  cascade_.Open(name, attributes, style, firstLetter);
  ElementStyle said;
  const BlockChange change = blocks_.Open(name, attributes, style, firstLetter, said);
  if (change.ends) {
    Ended();
  }
  if (change.boundary || change.lineEnds) {
    caser_.Reset();  // A word ends with its block, and with its line.
  }
  if (change.boundary) {
    hand_.heldFill = 0;
    hand_.heldOver = 0;
  }
  // An id marks a place in the chapter: here, at the start of the block that
  // follows, or at the start of the waiting block.
  std::string_view id;
  if (attributes.Find("id", id) || (SameButForCase(name, "a") && attributes.Find("name", id))) {
    static_cast<void>(Wrote(writer_.Anchor(id)));
    hand_.anchored = hand_.inBlock && !id.empty();
  }
  if (change.begins) {
    Began();
  }
  // An element inside the current link; or an `a`, which may be a link.
  if (hand_.linkOpen) {
    ++hand_.linkDepth;
  } else if (SameButForCase(name, "a")) {
    OpenLink(attributes);
  }
  if (change.lineEnds && !InRule()) {
    LineEnd();
  }
  if (change.mayEnd && !InRule() && !hand_.fresh) {
    // A zero width space (U+200B), at which the paragraph setter may end a
    // line, and which is on no line.
    Told("\xE2\x80\x8B");
  }
  if (IsPicture(name)) {
    const BlockChange picture = blocks_.Picture();
    if (picture.begins) {
      Began();
    }
    if (picture.shown && !InRule()) {
      PutPicture(name, attributes, said);
    }
  }
  // What the element generates before its content is its first text.
  if (Generates(name)) {
    Quote(said.before, said.noQuotes, said.text.language);
  }
}

void ChapterImporter::OnEndElement(std::string_view name) noexcept {
  if (status_ != ImportStatus::kOk) {
    return;
  }
  LetGo();
  // Where the last tag before this one began, for an empty item (below).
  const std::uint32_t lastTag = hand_.tag;
  hand_.tag = parser_->ByteOffset();
  // What the element generates after its content is its last text.
  const StyleStack& styles = blocks_.Styles();
  if (styles.Depth() != 0 && Generates(name)) {
    ElementStyle passed;
    styles.Passes(styles.Depth() - 1, passed);
    Quote(styles.After(styles.Depth() - 1), passed.noQuotes, passed.text.language);
  }
  cascade_.Close();
  const BlockChange change = blocks_.Close();
  // The close of the link's own element ends the link, before whatever else
  // ends there.
  if (hand_.linkOpen) {
    if (hand_.linkDepth == 0) {
      CloseLink();
    } else {
      --hand_.linkDepth;
    }
  }
  if (change.floatEnds) {
    SettleFloated();
  }
  if (change.ends) {
    Ended();
  }
  if (change.empty) {
    // An item with nothing in it: a block of one empty line, for its marker.
    // The block begins at the last tag before the item's end tag, as a block
    // with text begins at the last tag before its first text. The parser
    // reports the end of an empty-element tag (`<li/>`) where the tag ends,
    // which may be the end of the document. The last tag before it is the
    // same tag, where it begins. A block that begins after the item begins at
    // the item's end tag.
    const std::uint32_t endTag = hand_.tag;
    hand_.tag = lastTag;
    Began();
    hand_.tag = endTag;
    LineEnd();
    Ended();
  }
  if (change.boundary) {
    hand_.heldFill = 0;
    hand_.heldOver = 0;
    caser_.Reset();
  }
}

void ChapterImporter::Quote(StyleQuote quote, bool noMarks, std::uint8_t language) noexcept {
  if (quote == StyleQuote::kNone || status_ != ImportStatus::kOk) {
    return;
  }
  // An open quote shows the marks for the depth before it, and a close quote
  // those for the depth after it. A close quote with no quotation open does
  // nothing.
  const bool opens = quote == StyleQuote::kOpen || quote == StyleQuote::kNoOpen;
  if (!opens && hand_.quotes == 0) {
    return;
  }
  hand_.quotes = opens ? hand_.quotes + (hand_.quotes == UINT32_MAX ? 0U : 1U) : hand_.quotes - 1U;
  const bool inner = hand_.quotes > (opens ? 1U : 0U);
  if (noMarks || quote == StyleQuote::kNoOpen || quote == StyleQuote::kNoClose) {
    return;
  }
  const std::string_view tag =
      language == 0 ? std::string_view(bookLanguage_.data(), bookLanguageLength_) : blocks_.Styles().Language(language);
  const QuoteMarks marks = QuoteMarksOf(tag);
  const char16_t mark = opens ? (inner ? marks.innerOpen : marks.open) : (inner ? marks.innerClose : marks.close);
  std::array<char, core::kMostCharacterBytes> bytes{};
  const std::size_t count = core::EncodeCharacter(mark, bytes);
  caser_.Pass({bytes.data(), count});
  Told({bytes.data(), count});
}

void ChapterImporter::OnText(std::string_view text) noexcept {
  if (status_ == ImportStatus::kOk) {
    Tell(text);
  }
}

void ChapterImporter::Tell(std::string_view text) noexcept {
  // Text that is shown nowhere is not cased, and is part of no word.
  const bool shown = !blocks_.InNothing();
  const StyleTransform transform = shown ? blocks_.TextNow().transform : StyleTransform::kNone;
  if (transform == StyleTransform::kNone) {
    if (shown) {
      caser_.Pass(text);
    }
    Compose(text);
    return;
  }
  // The text in its case, a part at a time: the composer reads each part
  // before the next is written over it.
  std::array<char, 128> cased{};
  static_assert(cased.size() >= TextCaser::kMostCasedBytes, "each call cases at least one character");
  while (!text.empty() && status_ == ImportStatus::kOk) {
    const TextCaser::Cased done = caser_.Case(text, transform, cased);
    Compose({cased.data(), done.written});
    text.remove_prefix(done.read);
  }
}

void ChapterImporter::Compose(std::string_view text) noexcept {
  composer_.Give(text);
  for (std::string_view piece = composer_.Next(); !piece.empty(); piece = composer_.Next()) {
    if (status_ == ImportStatus::kOk) {
      Told(piece);
    }
  }
}

void ChapterImporter::LetGo() noexcept {
  const std::string_view held = composer_.Flush();
  if (!held.empty()) {
    Told(held);
  }
}

void ChapterImporter::OnEntity(std::string_view name) noexcept {
  if (status_ != ImportStatus::kOk) {
    return;
  }
  const std::uint32_t character = HtmlEntity(name);
  if (character == 0) {
    ++hand_.leftOut[std::to_underlying(ImportLeftOut::kEntity)];
    writer_.CountLeftOut(1);
    return;
  }
  std::array<char, core::kMostCharacterBytes> bytes{};
  const std::size_t count = core::EncodeCharacter(character, bytes);
  Tell({bytes.data(), count});
}

}  // namespace bn::epub

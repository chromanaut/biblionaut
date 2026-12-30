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
#include "epub/import_characters.h"
#include "epub/package.h"
#include "epub/quote_marks.h"
#include "epub/segment.h"
#include "epub/style_stack.h"
#include "epub/text_caser.h"
#include "epub/trace_ids.h"
#include "epub/xml.h"
#include "import_links.h"
#include "import_pictures.h"
#include "import_styles.h"
#include "names.h"
#include "segment_format.h"
#include "unicode/composition.h"

namespace bn::epub {

namespace {

// Computes the most pages that a step can write
// (ChapterImporter::kMostPagesPerStep) from the sizes of the segment's records,
// so that the build fails if a record grows too much.
//
// In one step, the parser reports one piece of the document and the one tag
// that an earlier piece began. A *pair* is the content that adds the most bytes
// to the segment for each byte of the document: a rule and a one-character
// block. The assertions check that everything else adds fewer.
namespace step_pages {

using segment_format::kColumnBytes;
using segment_format::kEndBytes;
using segment_format::kHead;
using segment_format::kIndexRecord;
using segment_format::kLinkBytes;
using segment_format::kMarkerBytes;
using segment_format::kNamedStyleBytes;
using segment_format::kOuterMarkerBytes;
using segment_format::kPage;
using segment_format::kPictureBytes;

// A pair (`<hr/>a`, six bytes of the document). Each of its blocks has the
// longest style record that it can have without outer markers, which
// kOuterBytes counts. A rule has no marker at all.
constexpr std::size_t kPlainStyleBytes = kBlockStyleMostBytes - (kMostOuterMarkers * kOuterMarkerBytes);
constexpr std::size_t kRuleBytes = kHead + (kPlainStyleBytes - kMarkerBytes) + kHead + kEndBytes;
constexpr std::size_t kCharacterBytes =
    kHead + kPlainStyleBytes + kHead + kNamedStyleBytes + kHead + 1 + kHead + kEndBytes;
// The pairs that a piece holds, one more for the tag that the piece finishes,
// and one more for what is left at the piece's end.
constexpr std::size_t kMostPairs = (XmlParser::kChunkBytes / 6) + 2;
// The quotation marks that elements generate have at most three bytes each.
// Each tag generates at most one, so there is at most one for every two bytes
// of the document. An empty quotation (`<q/>`, four bytes) adds a style item
// and two marks, each in its own text item.
constexpr std::size_t kMostMarkBytes = 3;
constexpr std::size_t kMostMarksBytes = ((XmlParser::kChunkBytes / 2) + 2) * kMostMarkBytes;
constexpr std::size_t kQuotationBytes = kHead + kNamedStyleBytes + (2 * (kHead + kMostMarkBytes));
static_assert(kQuotationBytes * 6 < (kRuleBytes + kCharacterBytes) * 4,
              "an empty quotation adds more to the segment for each byte than a rule and a character do");
// A picture alone on its line adds at most two blocks: the picture's own, and
// the next block of the same element. It takes at least seven bytes of the
// document: `<img/>`, and a line end that `pre-line` preserves. Alternative
// text adds only one byte to the segment for each of its bytes in the document.
constexpr std::size_t kPictureAloneBytes = (2 * (kHead + kPlainStyleBytes + kHead + kEndBytes)) + kHead + kPictureBytes;
static_assert(kPictureAloneBytes * 6 < (kRuleBytes + kCharacterBytes) * 7,
              "a picture alone on its line adds more to the segment for each byte than a rule and a character do");
// An empty item is a block of one line end. A style sheet can make any element
// a list item, so the shortest empty item is four bytes of the document
// (`<b/>`).
constexpr std::size_t kEmptyItemBytes = kHead + kPlainStyleBytes + kHead + 1 + kEndBytes;
static_assert(kEmptyItemBytes * 6 < (kRuleBytes + kCharacterBytes) * 4,
              "an empty item adds more to the segment for each byte than a rule and a character do");
// An ornament before the first word of a block with letter spacing adds a style
// item and a text item (ChapterImporter::Write()). It takes at least one byte
// of the document.
constexpr std::size_t kOrnamentBytes = kHead + kNamedStyleBytes + kHead + 1;
static_assert(kOrnamentBytes * 6 < kRuleBytes + kCharacterBytes,
              "an ornament before a word adds more to the segment for each byte than a rule and a character do");
// An outer marker belongs to an item around the block's own item. Each item
// gives its marker to one block, the first inside it. An item that opens in the
// step takes at least three bytes of the document (`<b>`, if a style sheet
// makes `b` a list item). The items that opened before the step give their
// markers to the step's first block only, which has at most kMostOuterMarkers.
static_assert(kOuterMarkerBytes * 6 < (kRuleBytes + kCharacterBytes) * 3,
              "an outer marker adds more to the segment for each byte than a rule and a character do");
constexpr std::size_t kOuterBytes = kMostOuterMarkers * kOuterMarkerBytes;
// A step continues a paragraph in another block at most once, because the text
// that one step can add is shorter than a block: a piece's text, the marks that
// its tags generate, and the characters that the importer held from earlier
// steps. Continuing adds the block's end, a link's end, the next block's head
// with the longest record that it can have, which has no marker, the link's start
// with the longest name of a place, and a style item.
static_assert(XmlParser::kChunkBytes + kMostMarksBytes + ChapterImporter::kMostHeld + ChapterImporter::kMostFirst <
                  kSegmentMostBlockCharacters - ChapterImporter::kCarryNear,
              "a step can carry a paragraph on more than once");
constexpr std::size_t kCarryBytes = kHead + kEndBytes + kHead + kHead + kPlainStyleBytes + kHead + kLinkBytes +
                                    kSegmentMostName + kHead + kNamedStyleBytes;
// The index pages that the step's blocks complete, and a page of ids.
constexpr std::size_t kIndexPageBytes = kHead + (kSegmentBlocksInPage * kIndexRecord);
constexpr std::size_t kMostIndexPages = (kSegmentBlocksInPage + (2 * kMostPairs)) / kSegmentBlocksInPage;
constexpr std::size_t kAnchorPageBytes = kHead + kPage;
// A table's columns page, which the writer writes after the table's last block.
// The table that was open when the step began can have the most columns
// possible. Any other table that ends in the step also began in it. The first
// block of such a table and the end of its cell (`</td>`) take at least eight
// bytes of the document, and a pair takes six.
constexpr std::size_t kColumnsPageBytes = kHead + (kSegmentTableColumns * kColumnBytes);
static_assert(kCharacterBytes + kColumnsPageBytes <= kRuleBytes + kCharacterBytes,
              "a table's block and its columns page can come to more than a pair");
constexpr std::size_t kMostBytes = (kMostPairs * (kRuleBytes + kCharacterBytes)) + kCarryBytes +
                                   (kMostIndexPages * kIndexPageBytes) + kAnchorPageBytes + kColumnsPageBytes +
                                   kOuterBytes;
// The writer writes a page when the page is full, so the first page can hold
// bytes from earlier steps.
static_assert((kPage - 1 + kMostBytes) / kPage <= ChapterImporter::kMostPagesPerStep,
              "a step can write more pages than ChapterImporter::kMostPagesPerStep");
// The limit that chapter_import.h states.
static_assert(kMostBytes < 50'176, "a step can add 49 KB or more, which chapter_import.h says not");

}  // namespace step_pages

// Returns whether an element can generate text before and after its content. As
// in a browser, a picture and a `br` cannot.
bool Generates(std::string_view name) noexcept { return !IsPicture(name) && !SameButForCase(name, "br"); }

// Returns a part of the caller's memory, or an empty span if the memory is too
// small.
std::span<std::uint8_t> Part(std::span<std::uint8_t> work, std::size_t at, std::size_t bytes) noexcept {
  return work.size() < ChapterImporter::kWorkBytes ? std::span<std::uint8_t>{} : work.subspan(at, bytes);
}

// Returns the room for one of the two paths at the end of the memory: 0 for the
// document's path, and 1 for the path of a picture or a link.
std::span<char> PathPart(std::span<std::uint8_t> work, std::size_t which) noexcept {
  const std::span<std::uint8_t> part =
      Part(work, ChapterImporter::kWorkBytes - ((2 - which) * kMaxBookPath), kMaxBookPath);
  // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): bytes, as the characters of a path.
  return {reinterpret_cast<char*>(part.data()), part.size()};
}

// Returns how many bytes of `text`, at most `most`, are words that each follow
// a single space: " two three" of " two three  four". Returns 0 if `text` does
// not begin with such a word.
std::size_t WordsBytes(std::string_view text, std::size_t most) noexcept {
  std::size_t words = 0;
  while (words + 1 < text.size() && text[words] == ' ' && !core::IsXmlSpace(text[words + 1])) {
    std::size_t end = words + 1;
    while (end < text.size() && !core::IsXmlSpace(text[end])) {
      ++end;
    }
    if (end > most) {
      break;
    }
    words = end;
  }
  return words;
}

// Returns the offset in `text` of its last character that is not a closing
// mark, or 0 if all of its characters are closing marks. The characters from
// that offset decide what the text ends with (Ending).
std::size_t EndingFrom(std::string_view text) noexcept {
  std::size_t from = text.size();
  while (from > 0) {
    from = core::WholeCharacterBytes(text, from - 1);
    if (!IsCloser(CharacterOf(core::Part(text, from, text.size())))) {
      break;
    }
  }
  return from;
}

bool IsDigit(std::uint32_t character) noexcept { return character >= '0' && character <= '9'; }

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

// `work` holds the segment writer's part, which the names use first, and then
// the parts for the cascade, the blocks, the document's path, and the path of a
// picture or a link.
ChapterImporter::ChapterImporter(const CssRules& rules, std::span<std::uint8_t> work,
                                 std::span<std::uint8_t> characters) noexcept
    : path_(PathPart(work, 0)),
      resolvedPath_(PathPart(work, 1)),
      cascade_(rules, Part(work, kSegmentWriterBytes, kCascadeBytes)),
      blocks_(Part(work, kSegmentWriterBytes + kCascadeBytes, kBlocksBytes)),
      writer_(Part(work, 0, kSegmentWriterBytes), characters),
      names_(Part(work, 0, DocumentNames::kBytes)) {
  static_assert(DocumentNames::kBytes <= kSegmentWriterBytes, "the names fit in the writer's memory");
}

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
  // Ignores a tag that is too long to be a language tag.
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
  namesBegun_ = false;
  namesRead_ = false;
  namesFailed_ = false;
  rulesLeftOut_ = 0;
  readAgain_ = false;
  start_ = {};
  placeMet_ = false;
  stopped_ = false;
  placeAt_ = 0;
  stage_ = Stage::kSheets;
  return status_;
}

void ChapterImporter::StopAfter(const ChapterStart& start) noexcept {
  start_ = start;
  placeMet_ = start.id.empty();
  placeAt_ = 0;
}

bool ChapterImporter::StopsHere() noexcept {
  // While the importer holds a picture, it does not know whether the picture
  // belongs to this block or to the next.
  if (start_.characters == 0 || !placeMet_ || writer_.Characters() - placeAt_ < start_.characters ||
      hand_.waiting != Waiting::kNothing || hand_.record.inCell || blocks_.NeedsAgain() || readAgain_ || namesFailed_ ||
      status_ != ImportStatus::kOk) {
    return false;
  }
  const std::uint32_t read = hand_.tag;
  const std::uint32_t left = start_.documentBytes - std::min(start_.documentBytes, read);
  if (left < kStartLeavesBytes || left < read) {
    return false;
  }
  stopped_ = true;
#ifdef BN_IMPORT_JOBS
  if (jobs_) {
    jobs_->Pause();
    return true;
  }
#endif
  parser_->Stop();
  return true;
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
  // If the importer stopped after the start of the chapter, the parser has read
  // past the end of the last block.
  const std::uint32_t read = stopped_ ? hand_.tag : parser_->ByteOffset();
  if (!Wrote(writer_.BeginFinish(state_, std::to_underlying(reason_), read))) {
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
    // Every handler checks status_, and does nothing after a failure.
    status_ = status == SegmentStatus::kStoreFailed ? ImportStatus::kStoreFailed
              : status == SegmentStatus::kTooBig    ? ImportStatus::kTooBig
                                                    : ImportStatus::kMisused;
  }
  return false;
}

bool ChapterImporter::Step(const core::Deadline* deadline) noexcept {
  // Each step is a span in the trace, named for what it did. The last step also
  // ends the chapter's span.
  const std::uint32_t began = BN_TRACE_NOW();
  stepWork_ = 0;
  bool more = false;
  switch (stage_) {
    case Stage::kSheets:
      more = StepSheets();
      BN_TRACE_SPAN_SINCE(kSpanImportSheets, began, 0);
      break;
    case Stage::kNames:
      more = StepNames();
      BN_TRACE_SPAN_SINCE(kSpanImportNames, began, 0);
      break;
    case Stage::kOpen:
      more = StepOpen();
      BN_TRACE_SPAN_SINCE(kSpanImportOpen, began, 0);
      break;
    case Stage::kDocument: {
      const std::uint32_t blocks = writer_.Blocks();
      more = StepDocument(deadline);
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
  if (sheets_->Overflowed() && !namesRead_) {
    // The table had no room for the book's rules, in an earlier chapter or in
    // an earlier step of this one. The importer needs the document's names
    // before it finds the sheets.
    return StepNames();
  }
  if (!sheetsBegun_) {
    core::ByteSource* const source = document_->Open(path_, pathLength_);
    if (source == nullptr) {
      Refuse(ImportReason::kNoFile);
      return false;
    }
    if (namesRead_) {
      sheets_->Begin(Path(), *source, names_);
    } else {
      sheets_->Begin(Path(), *source);
    }
    sheetsBegun_ = true;
    return true;
  }
  if (sheets_->Step()) {
    return true;
  }
  if (sheets_->Overflowed() && !namesRead_) {
    return true;  // The next step begins to read the names.
  }
  if (sheets_->Status() != SheetsStatus::kOk) {
    Refuse(ImportReason::kNoFile);
    return false;
  }
  rulesLeftOut_ = sheets_->RulesLeftOut();
  stage_ = Stage::kOpen;
  return true;
}

bool ChapterImporter::StepNames() noexcept {
  stage_ = Stage::kNames;
  if (!namesBegun_) {
    core::ByteSource* const source = document_->Open(path_, pathLength_);
    if (source == nullptr) {
      Refuse(ImportReason::kNoFile);
      return false;
    }
    names_.Clear();
    // Uses the same limit and the same batches as the pass over the content, so
    // that the parser reports the same elements in both passes, even if the
    // document fails.
    if (parser_->Begin(*source, names_, kMostTagsPerStep, XmlRepairs::kHtml, sheets_->SpareMemory()) !=
        XmlStatus::kOk) {
      return End(ImportStatus::kMisused);
    }
    namesBegun_ = true;
    return true;
  }
  if (parser_->Step()) {
    return true;
  }
  // A damaged entry fails at the same place in each pass. A failed read of the
  // card may succeed in the next pass, which would then find names that this
  // pass did not collect.
  if (parser_->Status() == XmlStatus::kSourceFailed) {
    namesFailed_ = true;
    namesEnd_ = parser_->ByteOffset();
  }
  namesRead_ = true;
  sheetsBegun_ = false;
  stage_ = Stage::kSheets;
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
  // With batches, the parser's code and the importer's do not push each other
  // out of the cache at every tag (docs/xml.md). The sheet finder no longer
  // needs its memory for `<style>` text.
  if (parser_->Begin(*source, *this, kMostTagsPerStep, XmlRepairs::kHtml, sheets_->SpareMemory()) != XmlStatus::kOk) {
    return End(ImportStatus::kMisused);
  }
  stage_ = Stage::kDocument;
  return true;
}

bool ChapterImporter::StepDocument(const core::Deadline* deadline) noexcept {
#ifdef BN_IMPORT_JOBS
  const bool more = jobs_ ? jobs_->Report(*this, splitBatches_, deadline) : parser_->Step(splitBatches_, deadline);
#else
  const bool more = parser_->Step(splitBatches_, deadline);
#endif
  if (status_ != ImportStatus::kOk) {
    return End(status_);
  }
  if (stopped_) {
    state_ = ChapterState::kStarted;
    return EndText();
  }
  if (more) {
    return true;
  }
  if (namesFailed_ && (parser_->Status() != XmlStatus::kSourceFailed || parser_->ByteOffset() != namesEnd_)) {
    Refuse(ImportReason::kUnreadable);
    return false;
  }
  if (blocks_.NeedsAgain() && !readAgain_) {
    // DocumentBlocks has counted the items of a reversed list, and numbers them
    // in a second pass. The writer writes the segment again from its start.
    // BeginAgain() never requests a third pass.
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
  // Ends what was open when the document ended or failed, after the text that
  // the composer holds.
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
  return EndText();
}

bool ChapterImporter::EndText() noexcept {
  // Adds what the limits of the other classes left out, the rules that the
  // document can use and that had no room, and the drawings that had text, a
  // line end, or a rule, or had no picture.
  writer_.CountLeftOut(blocks_.Styles().LeftOut(StyleLeftOut::kTooDeep) +
                       blocks_.Styles().LeftOut(StyleLeftOut::kLanguage) + cascade_.TooDeep() +
                       cascade_.TooManyTests() + blocks_.DrawingsLeftOut() + rulesLeftOut_);
  if (!Wrote(writer_.BeginEndBlocks())) {
    return End(status_);
  }
  stage_ = Stage::kEndBlocks;
  return true;
}

bool ChapterImporter::Emit(const RunStyle& run) noexcept {
  RunStyle item = run;
  if (run.language != 0) {
    // The writer numbers the languages in the order of these requests.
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
  const bool bookLanguage =
      text.language != 0 && SameButForCase(blocks_.Styles().Language(text.language),
                                           std::string_view(bookLanguage_.data(), bookLanguageLength_));
  return RunStyleOf(text, hand_.size, bookLanguage);
}

BlockStyle ChapterImporter::StyleOf(const BlockRecord& record, unsigned dropped) const noexcept {
  BlockStyle style = BlockStyleOf(record, dropped);
  hand_.tables.Fill(style, writer_.Blocks());
  return style;
}

void ChapterImporter::Began(bool text) noexcept {
  // If text begins a paragraph, the picture that the importer holds between two
  // blocks becomes the paragraph's drop cap, unless the paragraph is floated,
  // is in a cell, begins with floated text, or has a first-letter rule. Before
  // any other block, the importer writes the picture as a separate block.
  const BlockRecord& next = blocks_.Record();
  const bool held = hand_.waiting == Waiting::kNextBlock;
  const bool drops = held && text && next.kind == BlockKind::kParagraph && !next.floated && !next.inCell &&
                     !next.beginsFloated && !next.hasFirstLetter;
  if (held && !drops) {
    WriteAlone();
  }
  // The paragraph begins where the picture's block began, so it is kept with
  // the previous block if the picture's block was.
  const bool keep = drops ? hand_.record.keepWithPrevious : next.keepWithPrevious;
  const bool keepFromBook = drops ? hand_.record.keepWithPreviousFromBook : next.keepWithPreviousFromBook;
  const bool noteStart = next.noteStart || (drops && next.note && hand_.record.noteStart);
  hand_.record = next;
  hand_.record.noteStart = noteStart;
  hand_.record.keepWithPrevious = keep;
  hand_.record.keepWithPreviousFromBook = keepFromBook;
  hand_.size = hand_.record.size;
  hand_.run = {};
  if (drops) {
    Settle(1);  // hand_.began is still where the picture's block began.
    return;
  }
  hand_.began = hand_.tag;
  // DocumentBlocks reports neither floated text nor a first letter for a rule.
  const bool mayBeAlone = hand_.record.kind == BlockKind::kParagraph || hand_.record.kind == BlockKind::kHeading;
  hand_.waiting = hand_.record.beginsFloated    ? Waiting::kFloated
                  : hand_.record.hasFirstLetter ? Waiting::kLetter
                  : mayBeAlone                  ? Waiting::kAlone
                                                : Waiting::kNothing;
  if (hand_.waiting == Waiting::kNothing) {
    Settle(0);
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
  // A link ends with the paragraph in which it began, even if the paragraph has no
  // text of the link after the last cut.
  if (hand_.linkWritten || hand_.linkCarried) {
    hand_.linkOpen = false;
  }
  if (hand_.linkWritten) {
    WriteLinkEnd();
  }
  if (hand_.inBlock) {
    hand_.inBlock = false;
    static_cast<void>(Wrote(writer_.EndBlock()));
  }
}

void ChapterImporter::WriteAlone() noexcept {
  Settle(0, true);
  EndPiece();
}

void ChapterImporter::WriteLinePicture() noexcept {
  if (hand_.waiting == Waiting::kRestOfLine) {
    EndPiece();  // The previous block ends with the line end before the picture.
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
  // The importer holds such a picture only outside a link, so no link begins
  // with it.
  WritePicture(hand_.picture, kPictureInLine);
}

void ChapterImporter::Settle(unsigned dropped, bool alone) noexcept {
  // A first letter is a drop cap only if its rule floats it.
  const bool letter = HoldsFirstLetter();
  const unsigned said = letter && hand_.record.firstLetterFloated ? DroppedLetters() : dropped;
  hand_.waiting = Waiting::kNothing;
  hand_.tables.Enter(hand_.record, writer_.Blocks());
  if (!Wrote(writer_.BeginBlock(alone ? SegmentBlockKind::kPicture : KindOf(hand_.record.kind),
                                alone ? std::uint8_t{0} : hand_.record.headingLevel,
                                hand_.split ? RestStyle(false) : StyleOf(hand_.record, said), hand_.began))) {
    return;
  }
  hand_.inBlock = true;
  // The characters that a block holds are marks, letters, digits, and combining
  // marks, and none of those is an ornament.
  hand_.hasWords = hand_.firstFill != 0;
  hand_.ending = Ending::kWord;
  hand_.anchored = false;
  hand_.dropped += said != 0 ? 1 : 0;
  // Writes what the block held: a picture, or its first characters. A link may
  // begin and end among them.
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
    const RunStyle run = letter ? RunOf(hand_.record.firstLetter) : hand_.firstRun;
    // If the link begins with the first character, its start comes before the
    // style item, because text must follow a style item directly.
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
    Settle(hand_.holdsPicture ? 1 : DroppedLetters());
  }
}

bool ChapterImporter::HoldsFirstLetter() const noexcept {
  return hand_.waiting == Waiting::kLetter && hand_.firstLetter;
}

unsigned ChapterImporter::DroppedLetters() const noexcept {
  // A letter without its combining marks would be a different letter, so the block
  // has no drop cap if it cannot record all of the characters.
  return hand_.firstLetter && hand_.firstCount <= kMostDropped ? hand_.firstCount : 0;
}

void ChapterImporter::Ended() noexcept {
  switch (hand_.waiting) {
    case Waiting::kNothing:
    case Waiting::kNextBlock:
      break;
    case Waiting::kLetter:
    case Waiting::kFloated:
      Settle(0);
      break;
    case Waiting::kAlone:
      if (hand_.holdsPicture && MayBeDropped()) {
        hand_.waiting = Waiting::kNextBlock;  // The next block may be a paragraph that has the picture as its drop cap.
      } else if (hand_.holdsPicture) {
        WriteAlone();
      } else if (hand_.split) {
        hand_.waiting = Waiting::kNothing;  // Nothing follows the picture's separate block.
      } else {
        Settle(0);
      }
      break;
    case Waiting::kRestOfLine:
      WriteLinePicture();  // The picture is alone on the block's last line.
      break;
  }
  // Drops the white space at the block's end. The handlers drop held white
  // space where a block element opens or closes.
  hand_.spaced = false;
  hand_.atStart = true;
  hand_.fresh = true;
  // EndPiece() ends a link even if its element continues. A step therefore
  // writes each link once for the link's own bytes in the document, and at most
  // one link again, in a block that continues the paragraph.
  EndPiece();
  hand_.split = false;  // The next block is its element's first.
}

BlockStyle ChapterImporter::RestStyle(bool carriesOn) const noexcept {
  return RestOf(StyleOf(hand_.record, 0), carriesOn);
}

bool ChapterImporter::CarryBefore(std::uint32_t character, std::size_t bytes, std::uint32_t at) const noexcept {
  if (!hand_.inBlock || InRule()) {
    return false;
  }
  // The last character of a full block is reserved for a line end. If a line
  // end follows the text at a cut, it therefore stays in this block. At the
  // start of the next block, it would add a line.
  const std::uint32_t room = kSegmentMostBlockCharacters - (character == '\n' ? 0U : 1U);
  if (at + bytes > room) {
    return true;
  }
  if (character == '\n' || unicode::IsCombiningMark(character)) {
    return false;  // A combining mark stays with its letter.
  }
  if ((hand_.ending == Ending::kLineEnd || (hand_.ending == Ending::kWideStop && !IsCloser(character))) &&
      CarriesFrom(at, kCarryNear)) {
    return true;
  }
  if (hand_.ending == Ending::kSpace && hand_.record.spacesAsWritten && CarriesFrom(at, kCarrySoon)) {
    return true;
  }
  // Cut between any two characters, but keep preserved white space at the end of
  // its line.
  return at + kCarryLast >= kSegmentMostBlockCharacters && character != ' ' && character != '\t';
}

bool ChapterImporter::CarriesFrom(std::uint32_t at, std::uint32_t most) const noexcept {
  return at + (hand_.anchored || hand_.linkWritten ? kCarryLate : most) >= kSegmentMostBlockCharacters;
}

bool ChapterImporter::CarryAtSpace() const noexcept {
  if (!hand_.inBlock || InRule()) {
    return false;
  }
  const bool stop = hand_.ending == Ending::kStop || hand_.ending == Ending::kWideStop;
  return CarriesFrom(writer_.BlockCharacters(), stop ? kCarryNear : kCarrySoon);
}

std::size_t ChapterImporter::RoomBeforeCarry() const noexcept {
  const std::uint32_t used = writer_.BlockCharacters() + kCarryNear;
  return used < kSegmentMostBlockCharacters ? kSegmentMostBlockCharacters - used : 0;
}

std::size_t ChapterImporter::CarryWithin(std::string_view text) noexcept {
  const std::uint32_t at = writer_.BlockCharacters();
  // If the block has room for the whole text, no character in it begins another
  // block, and only the text's end decides what the block ends with.
  for (std::size_t i = text.size() <= RoomBeforeCarry() ? EndingFrom(text) : 0; i < text.size();) {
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
  // A link ends with its block. StartLink() begins the link again with the text
  // that follows in the next block.
  if (hand_.linkWritten) {
    WriteLinkEnd();
    hand_.linkCarried = true;
  }
  if (!Wrote(writer_.EndBlock(true))) {
    return;
  }
  // The new block begins at the last tag before its first text.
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
      Settle(0);  // Text follows, so the block is not a picture that stands alone.
      break;
    }
    // The block holds at most two marks, a letter, and the combining marks of the
    // letter, as long as they fit in the buffer.
    const std::size_t bytes = std::min(core::CharacterBytes(text.front()), text.size());
    const std::uint32_t character = CharacterOf(text);
    const bool letter = IsLetter(character) || (hand_.waiting == Waiting::kLetter && IsDigit(character));
    const bool belongs =
        hand_.firstLetter ? unicode::IsCombiningMark(character) : letter || (IsMark(character) && hand_.firstCount < 2);
    // After the end of a link, the block holds nothing more.
    const bool fits = belongs && !hand_.holdsPicture && (hand_.firstFill == 0 || run == hand_.firstRun) &&
                      hand_.linkTo == kNotHeld && bytes <= hand_.first.size() - hand_.firstFill;
    if (!fits) {
      Settle(0);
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
    hand_.firstLetter = hand_.firstLetter || letter;
    text.remove_prefix(bytes);
  }
  // Letter spacing could make a row of ornaments wider than its line, so the
  // importer removes it from the ornaments that begin a block.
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
  bool begun = false;  // Whether this text's link and style are in the current block.
  while (!text.empty() && status_ == ImportStatus::kOk) {
    // `bytes` is as much as the writer accepts in one call, up to the end of a
    // character. `before` is how much of that goes in the current block.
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
  // Writes what waits before the text: a picture that begins the line, and then
  // either a space or held white space. The space has the style of the white
  // space that it replaces, and held white space has the style of this text. If
  // the block is nearly full, the importer cuts the paragraph in place of the
  // space.
  if (hand_.waiting == Waiting::kRestOfLine) {
    WriteHeldInLine();
  }
  if (hand_.spaced) {
    hand_.spaced = false;
    if (CarryAtSpace()) {
      Carry();
    } else {
      Write(hand_.spaceStyle, " ", false);
    }
  }
  if (hand_.heldFill != 0) {
    const std::size_t bytes = hand_.heldFill;
    hand_.heldFill = 0;
    // White space that did not fit counts as left out only if the importer
    // writes the rest.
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
      // White space becomes one space, in the style of its first character, if
      // something follows it on its line.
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
    // Once the writer has begun the block, nothing waits before the next words,
    // and their link has begun. So the importer writes the words that the block
    // has room for, and the spaces between them, in one piece.
    if (hand_.inBlock) {
      const std::size_t words = WordsBytes(core::Part(text, at, text.size()), RoomBeforeCarry());
      if (words != 0) {
        Put(run, core::Part(text, at, at + words));
        at += words;
      }
    }
  }
}

void ChapterImporter::LineEnd() noexcept {
  if (HoldsLinePicture()) {
    // The picture is alone on its line, so it becomes a separate block, and the
    // importer does not write the line end. The rest of the element is another
    // block, which waits as the element's first block did.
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
    Settle(0);
  }
  hand_.spaced = false;
  hand_.heldFill = 0;
  hand_.heldOver = 0;
  if (CarryBefore('\n', 1, writer_.BlockCharacters())) {
    Carry();  // The block is full, and its last character is a line end.
  }
  static_cast<void>(Wrote(writer_.Text("\n")));
  hand_.ending = Ending::kLineEnd;
  hand_.anchored = false;
  hand_.atStart = true;
  hand_.fresh = false;
}

void ChapterImporter::LineEnds(std::string_view text) noexcept {
  // White space between the line ends collapses. The importer drops a line end
  // before the block's first text.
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
    hand_.heldFill = 0;  // Keeps only what follows the last line end.
    hand_.heldOver = 0;
  } else if (hand_.heldFill < hand_.held.size()) {
    hand_.held[hand_.heldFill++] = blank;
  } else {
    ++hand_.heldOver;
  }
}

void ChapterImporter::AsWritten(std::string_view text) noexcept {
  // Holds white space before the block's first text, and writes everything
  // after that as it is.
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
    // No block is open. Preserved white space begins the next block, unless a
    // block element opens or closes before that.
    if (whiteSpace == StyleWhiteSpace::kAsWritten && !blocks_.InNothing()) {
      for (const char blank : text) {
        Hold(blank);
      }
    }
    return;
  }
  if (InRule()) {
    return;  // A rule has no content.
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
  const ElementPicture read = ReadPicture(name, attributes, said, pictures_, Path(), resolvedPath_);
  HeldPicture picture{.number = read.number, .width = read.width, .height = read.height};
  const std::size_t bytes = read.alt.size();
  std::copy_n(read.alt.begin(), bytes, picture.alt.begin());
  picture.altFill = bytes;
  ++hand_.pictures;
  hand_.picturesUnknown += picture.number == kSegmentNoPicture ? 1 : 0;

  // Holds a picture that is the first thing in a waiting block. The picture may
  // be the block's drop cap, or all that a paragraph or a heading has.
  const bool first = !hand_.holdsPicture && hand_.heldFill == 0 &&
                     ((hand_.waiting == Waiting::kFloated && hand_.firstFill == 0 && bytes <= kMostFirst) ||
                      hand_.waiting == Waiting::kAlone);
  // Also holds a picture that begins a later line of a paragraph or a heading,
  // outside a link. It becomes a separate block if nothing follows it on its
  // line.
  const bool beginsLine = SplitsAtPictures() && hand_.inBlock && hand_.waiting == Waiting::kNothing && hand_.atStart &&
                          hand_.ending == Ending::kLineEnd && !hand_.spaced && hand_.heldFill == 0 && !hand_.linkOpen;
  if (beginsLine) {
    hand_.waiting = Waiting::kRestOfLine;
    hand_.began = hand_.tag;  // The picture's block begins here if the picture is alone.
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
    Settle(0);
  }
  // A picture counts as one character of its block. U+FFFC is the object
  // replacement character.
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
  if (!LinkHref(attributes, href)) {
    return;
  }
  // A waiting block may still hold the start of another link. The importer
  // writes that link first.
  if (hand_.linkFrom != kNotHeld && BlockWaits()) {
    Settle(0);
  }
  const LinkTarget target = ResolveLink(attributes, href, Path(), chapters_, resolvedPath_, hand_.linkPlace);
  hand_.linkOpen = true;
  hand_.linkCarried = false;
  hand_.linkDepth = 0;
  hand_.linkKind = target.kind;
  hand_.linkChapter = target.chapter;
  hand_.linkPlaceFill = target.placeFill;
  hand_.linkFrom = kNotHeld;
  hand_.linkTo = kNotHeld;
  // The link leads to the chapter's start instead.
  if (target.placeTooLong) {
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
    // Only the link's first text decides whether the link is a note reference.
    WriteLinkStart(raised && !hand_.linkCarried);
  }
}

void ChapterImporter::WriteLinkStart(bool raised) noexcept {
  const LinkKind kind = hand_.linkKind == LinkKind::kInside && raised ? LinkKind::kInferredNote : hand_.linkKind;
  if (!Wrote(writer_.LinkStart(kind, hand_.linkChapter, {hand_.linkPlace.data(), hand_.linkPlaceFill}))) {
    return;
  }
  hand_.linkWritten = true;
  hand_.linkKind = kind;
  ++hand_.links;
  hand_.linksToNotes += IsNoteLink(kind) ? 1 : 0;
  hand_.linksOutside += kind == LinkKind::kOutside ? 1 : 0;
}

void ChapterImporter::WriteLinkEnd() noexcept {
  hand_.linkWritten = false;
  static_cast<void>(Wrote(writer_.LinkEnd()));
}

std::uint32_t ChapterImporter::TagOffset() const noexcept {
#ifdef BN_IMPORT_JOBS
  if (jobs_) {
    return jobs_->Offset();
  }
#endif
  return parser_->ByteOffset();
}

void ChapterImporter::OnStartElement(std::string_view name, const XmlAttributes& attributes) noexcept {
  if (status_ != ImportStatus::kOk) {
    return;
  }
  LetGo();
  hand_.tag = TagOffset();
  CssStyle style;
  CssStyle firstLetter;
  cascade_.Open(name, attributes, style, firstLetter);
  stepWork_ += cascade_.Work();
  if (stepWork_ >= kCascadeWorkPerStep) {
#ifdef BN_IMPORT_JOBS
    if (jobs_) {
      jobs_->Pause();
    } else
#endif
    {
      parser_->PauseAfterTag();
    }
  }
  ElementStyle said;
  const BlockChange change = blocks_.Open(name, attributes, style, firstLetter, said);
  if (change.ends) {
    Ended();
    if (StopsHere()) {
      return;
    }
  }
  if (change.boundary || change.lineEnds) {
    caser_.Reset();  // A word ends with its block, and with its line.
  }
  if (change.boundary) {
    hand_.heldFill = 0;
    hand_.heldOver = 0;
  }
  // The writer places the id at the current character, or at the start of the
  // block that it begins next. If a block waits, the writer begins that block
  // next.
  std::string_view id;
  if (attributes.Find("id", id) || (SameButForCase(name, "a") && attributes.Find("name", id))) {
    static_cast<void>(Wrote(writer_.Anchor(id)));
    hand_.anchored = hand_.inBlock && !id.empty();
    if (!placeMet_ && id == start_.id) {
      placeMet_ = true;
      placeAt_ = writer_.Characters() + writer_.BlockCharacters();
    }
  }
  if (change.begins) {
    Began();
  }
  // Inside a link, another `a` is not a link.
  if (hand_.linkOpen) {
    ++hand_.linkDepth;
  } else if (SameButForCase(name, "a")) {
    OpenLink(attributes);
  }
  if (change.lineEnds && !InRule()) {
    LineEnd();
  }
  if (change.mayEnd && !InRule() && !hand_.fresh) {
    // U+200B (zero width space), at which the paragraph setter may end a line.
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
  // A quotation mark before the content is the element's first text.
  if (Generates(name)) {
    Quote(said.before, said.noQuotes, said.text.language);
  }
}

void ChapterImporter::OnEndElement(std::string_view name) noexcept {
  if (status_ != ImportStatus::kOk) {
    return;
  }
  LetGo();
  // The last tag before this one, for an empty item (below).
  const std::uint32_t lastTag = hand_.tag;
  hand_.tag = TagOffset();
  // A quotation mark after the content is the element's last text.
  const StyleStack& styles = blocks_.Styles();
  if (styles.Depth() != 0 && Generates(name)) {
    ElementStyle passed;
    styles.Passes(styles.Depth() - 1, passed);
    Quote(styles.After(styles.Depth() - 1), passed.noQuotes, passed.text.language);
  }
  cascade_.Close();
  const BlockChange change = blocks_.Close();
  // The link ends with its own element, before the block that may end here.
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
    if (StopsHere()) {
      return;
    }
  }
  if (change.empty) {
    // An empty item is a block of one empty line, which shows the item's
    // marker. The block begins at the last tag before the item's end tag. The
    // parser reports the end of an empty-element tag (`<li/>`) where the tag
    // ends, which may be the end of the document, so the block of such an item
    // begins where its tag begins. The next block begins at the item's end tag.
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
  // shows the marks for the depth after it. A close quote without an open
  // quotation does nothing.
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
  // Hidden text needs no casing, and is not part of a word.
  const bool shown = !blocks_.InNothing();
  const StyleTransform transform = shown ? blocks_.TextNow().transform : StyleTransform::kNone;
  if (transform == StyleTransform::kNone) {
    if (shown) {
      caser_.Pass(text);
    }
    Compose(text);
    return;
  }
  // Cases the text in parts. The composer finishes with each part before the
  // next part overwrites it.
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
  // A combining mark after a tag does not belong to the first letter.
  if (HoldsFirstLetter()) {
    Settle(0);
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

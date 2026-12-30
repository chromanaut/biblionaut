// The fuzz target for importing a chapter (epub/chapter_import.h): the
// target imports a document of a book into a segment of a bundle, and
// reads it back.
//
// The input:
//
//   byte 0   bits 0 to 1: how many bytes a file returns from one read
//            bits 2 to 3: how much memory the parser has
//            bits 4 to 5: how much memory the rule table has
//            bits 6 to 7: which language is the book's own
//   byte 1   bits 0 to 5: after how many bytes the document fails, in
//                         units of 16, 0 for never
//            bits 6 to 7: at which of its writes storage fails, 0 for none
//   the rest up to four files of a book, separated by zero bytes. A file
//            is its path, a line end, and its contents. The document is
//            the first file whose path ends in ".xhtml", and the second such
//            file is another chapter of the book.
//
// The target imports the document into a bundle made for it, commits the
// chapter, and reads it back with SegmentReader. What has to hold,
// whatever the bytes:
//
//   - the import ends, in a number of steps that the book's size bounds;
//   - a step does at most one step of opening a file, reads at most
//     kMostBytesPerStep bytes of the book, and never does both, and it
//     writes at most kMostPagesPerStep pages. The cascade's work in it is
//     less than kCascadeWorkPerStep and the work of the costliest element;
//   - once the import has ended, a step does nothing;
//   - if storage did not fail, the import ends successfully, with a chapter
//     that is whole, cut short or refused. A chapter is whole only if the
//     importer read the document to its end. A refused chapter has no
//     segment, and a chapter that is cut short or refused has a valid
//     reason;
//   - a chapter that was imported reads back with every checksum valid,
//     and with the blocks and characters that its record counts. Where
//     each block began lies within the document as the parser repaired it
//     (XmlRepairer::MostWrittenFor()), and not before where the previous
//     block began;
//   - a block is of a kind that the importer writes, and a heading, and
//     only a heading, has a level. Its items are text, style items,
//     pictures, and the starts and ends of links. Its characters are those
//     of its items, or one if it has none;
//   - a link starts inside no other link, has text, a style item or a
//     picture after its start, and ends before its block does. A link out
//     of the book records no destination. Any other link leads to one of
//     the numbers that the book's chapters returned for a path that the
//     importer looked up in them, with a name no longer than
//     kSegmentMostName;
//   - every path that the importer looks up in the book's chapters or
//     pictures is a path within the book;
//   - text consists of whole UTF-8 characters, with no byte below a space
//     except a tab, a line feed and a carriage return;
//   - a style item is followed by text, and changes something from the
//     style item before it (or, for the first, from plain text). It names
//     bits, a family and a language that exist, and marks no bit as the
//     book's that is not set;
//   - the blanks and ornaments before a paragraph's first other character
//     have no letter spacing, in each of the blocks that the paragraph is
//     written in;
//   - a picture is either one that the book does not have, or one of the
//     numbers that the book's pictures returned for a path that the
//     importer looked up in them. Its alternative text is no longer than
//     kSegmentMostName bytes. It lies in a line, except in a block that
//     holds a picture standing alone, which holds that one picture and
//     nothing else;
//   - every path that the importer looks up in the book's pictures is a
//     path within the book, as ResolveBookPath() returns one: not empty, no
//     longer than kMaxBookPath, and not beginning with '/';
//   - the importer opens only pictures that the chapter shows, each once. A
//     step opens one picture or does one step of the sizer, and then reads
//     nothing of the book. The chapter's directory has each of those pictures
//     once, or the first kSegmentPictures of them, with its size where the
//     picture opens and has a size that fits the directory, and without one
//     elsewhere;
//   - a block that records that its first characters are a drop cap has at
//     least that many characters, and begins with text or with a picture;
//   - a block that continues another follows a block whose end records
//     that, only such a block does, and the chapter's last block never
//     records it. A block that continues another has nothing that only a
//     paragraph's first block has (no space before, no marker, a zero
//     indent, no page break before, no drop cap). The block it continues
//     is no more than kCarryNear characters short of the most that a block
//     may hold;
//   - an id is in a block that exists, or just after the last block, no
//     further into its block than the block's length, and the ids follow
//     the document's order;
//   - a chapter for which the importer kept only the rules that the document
//     can use, because the table had no room for all of the book's, is the
//     chapter that a table with room for every rule gives, unless even those
//     rules did not fit. (The cascade keeps fewer open elements where the table
//     has more rules, so the target does not compare a document that is nested
//     too deeply for it.);
//   - the start of the chapter, which the target asks for by a number of
//     characters from the chapter's beginning or from one of its ids, is either
//     the whole chapter, or the first blocks and the first ids of it, with at
//     least that many characters after the place;
//   - the document gives the same chapter where the importer, the sheets and
//     the parser have imported the other chapter of the book before it, unless
//     the document has more open elements than the cascade keeps, or no table
//     has room for its rules;
//   - a document that is XML to its end is so whatever pieces the importer
//     reads it in, and produces the same chapter, where the parser had
//     enough memory both times. (For a document that goes wrong, the pieces
//     that the parser received decide how much it reports of the text just
//     before the error, and where and why it reports the error.)

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "book_fakes.h"
#include "book_paths.h"
#include "core/block_file.h"
#include "core/byte_source.h"
#include "core/endian.h"
#include "core/picture_size.h"
#include "core/storage.h"
#include "core/utf8.h"
#include "epub/book_path.h"
#include "epub/bundle.h"
#include "epub/chapter_import.h"
#include "epub/css.h"
#include "epub/css_rules.h"
#include "epub/document_sheets.h"
#include "epub/segment.h"
#include "epub/xml.h"
#include "epub/xml_repair.h"
#include "fuzz_support.h"
#include "storage_fakes.h"

namespace {

using bn::core::BlockFile;
using bn::core::OpenMode;
using bn::core::StorageStatus;
using bn::epub::Bundle;
using bn::epub::BundleChapter;
using bn::epub::BundleStatus;
using bn::epub::ChapterImporter;
using bn::epub::ChapterState;
using bn::epub::ImportReason;
using bn::epub::ImportStatus;
using bn::epub::ItemKind;
using bn::epub::RunStyle;
using bn::epub::SegmentBlock;
using bn::epub::SegmentBlockKind;
using bn::epub::SegmentItem;
using bn::epub::SegmentReader;
using bn::epub::SegmentStatus;
using bn::test::FakeBook;
using bn::test::FakeStorage;

constexpr std::array<std::size_t, 4> kPieceBytes = {FakeBook::kNever, 300, 7, 1};
// The smallest leaves expat 3 KB once the repairer has its memory, which it
// runs out of partway through a document.
constexpr std::array<std::size_t, 4> kParserBytes = {65536, 24576, 8192, 3072 + bn::epub::XmlRepairer::kMemoryBytes};
constexpr std::array<std::size_t, 4> kTableBytes = {16384, 2048, 200, 40};
constexpr std::array<std::string_view, 4> kLanguages = {"", "en", "fr-CA", "a-tag-that-is-too-long-to-be-one"};
constexpr std::size_t kMostFiles = 4;
// More steps than any book of this size can take.
constexpr std::size_t kMostSteps = 400000;
const char* const kPath = "/book.bundle";

// A document of the fake book, by its name.
class Document final : public bn::epub::ChapterDocument {
 public:
  Document(FakeBook& book, std::string_view name) : book_(book), name_(name) {}

  [[nodiscard]] bn::core::ByteSource* Open(std::span<char> path, std::size_t& length) noexcept override {
    if (name_.size() > path.size()) {
      return nullptr;
    }
    std::copy(name_.begin(), name_.end(), path.begin());
    length = name_.size();
    return book_.Open(name_);
  }

 private:
  FakeBook& book_;
  std::string name_;
};

// What the file of the book's picture `number` holds: its width and its
// height, by the number, or nothing for a picture that does not open. Some
// have no size, some a side of the most that a chapter's directory holds, and
// some a longer one.
struct PictureFile {
  bool opens = false;
  std::uint32_t width = 0;
  std::uint32_t height = 0;

  // Whether the directory can hold its size.
  bool IsSized() const { return opens && width != 0 && height != 0 && width <= 65535 && height <= 65535; }
};
PictureFile FileOf(std::uint16_t number) {
  static constexpr std::array<std::uint32_t, 8> kSides = {600, 0, 1, 65535, 65536, 800, 0xFFFFFFFF, 3000};
  return {.opens = number % 5U != 0, .width = kSides.at((number / 5U) % 8U), .height = kSides.at((number / 40U) % 8U)};
}

// The book's pictures: a number for most paths, derived from the path's
// hash, and none for some. It records the numbers it returned, and those of
// the pictures that were opened.
class Pictures final : public bn::epub::BookPictures {
 public:
  [[nodiscard]] std::uint16_t PictureNumber(std::string_view path) const noexcept override {
    BN_FUZZ_CHECK(!path.empty() && path.size() <= bn::epub::kMaxBookPath && path.front() != '/',
                  "the pictures asked of a path that is none within the book");
    const std::uint64_t hash = bn::epub::NameHash(path);
    const auto number = hash % 5 == 0 ? bn::epub::kSegmentNoPicture : static_cast<std::uint16_t>((hash / 5) % 65535);
    given.push_back(number);
    return number;
  }
  [[nodiscard]] bn::core::ByteSource* OpenPicture(std::uint16_t number, bn::core::PictureKind& kind) noexcept override {
    BN_FUZZ_CHECK(std::ranges::find(given, number) != given.end(), "a picture was opened that the chapter has not");
    BN_FUZZ_CHECK(std::ranges::find(opened, number) == opened.end(), "a picture was opened twice");
    opened.push_back(number);
    const PictureFile file = FileOf(number);
    if (!file.opens) {
      return nullptr;
    }
    for (std::size_t i = 0; i < 4; ++i) {
      bytes_.at(i) = static_cast<std::uint8_t>(file.width >> (8U * i));
      bytes_.at(i + 4) = static_cast<std::uint8_t>(file.height >> (8U * i));
    }
    source_ = bn::fuzz::PiecewiseSource(bytes_, 5);
    kind = bn::core::PictureKind::kPng;
    return &source_;
  }

  mutable std::vector<std::uint16_t> given;
  std::vector<std::uint16_t> opened;

 private:
  std::array<std::uint8_t, 8> bytes_{};
  bn::fuzz::PiecewiseSource source_{{}, 1};
};

// Reads the size of a picture of Pictures, a few bytes in each step.
class Sizer final : public bn::core::PictureSizer {
 public:
  void Begin(bn::core::ByteSource& source, bn::core::PictureKind kind) noexcept override {
    BN_FUZZ_CHECK(kind == bn::core::PictureKind::kPng, "a picture is read as another kind than it is");
    source_ = &source;
    bytes_ = {};
    filled_ = 0;
  }
  [[nodiscard]] bool Step() noexcept override {
    ++steps;
    const std::size_t want = std::min(MostBytesPerStep(), bytes_.size() - filled_);
    const std::ptrdiff_t read = source_->Read(std::span<std::uint8_t>(bytes_).subspan(filled_, want));
    BN_FUZZ_CHECK(read > 0, "a picture's file was read before it was opened, or after it was replaced");
    filled_ += static_cast<std::size_t>(read);
    return filled_ < bytes_.size();
  }
  [[nodiscard]] bool Size(std::uint32_t& width, std::uint32_t& height) const noexcept override {
    BN_FUZZ_CHECK(filled_ == bytes_.size(), "a picture's size was asked for before it was read");
    width = bn::core::LoadLe32(bytes_, 0);
    height = bn::core::LoadLe32(bytes_, 4);
    return width != 0 && height != 0;
  }
  std::size_t MostBytesPerStep() const noexcept override { return 3; }

  std::size_t steps = 0;

 private:
  bn::core::ByteSource* source_ = nullptr;
  std::array<std::uint8_t, 8> bytes_{};
  std::size_t filled_ = 0;
};

// The book's chapters: a number for most paths, derived from the path's
// hash, none for some, and some chapters outside the linear reading order.
// It records the numbers it returned.
class Chapters final : public bn::epub::BookChapters {
 public:
  [[nodiscard]] std::uint16_t ChapterNumber(std::string_view path, bool& linear) const noexcept override {
    BN_FUZZ_CHECK(!path.empty() && path.size() <= bn::epub::kMaxBookPath && path.front() != '/',
                  "the chapters asked of a path that is none within the book");
    const std::uint64_t hash = bn::epub::NameHash(path);
    if (hash % 7 == 0) {
      return bn::epub::kNoChapterNumber;
    }
    linear = hash % 3 != 0;
    const auto number = static_cast<std::uint16_t>((hash / 7) % 600);
    given.push_back(number);
    return number;
  }

  mutable std::vector<std::uint16_t> given;
};

// Whether text consists of whole UTF-8 characters, as far as their lengths
// go, with no byte below a space except the three that white space may be.
bool IsText(std::string_view text) {
  std::size_t at = 0;
  while (at < text.size()) {
    const auto first = static_cast<std::uint8_t>(text[at]);
    if (first < 0x20 && first != '\t' && first != '\n' && first != '\r') {
      return false;
    }
    const std::size_t length = first < 0x80 ? 1 : first >= 0xF0 ? 4 : first >= 0xE0 ? 3 : first >= 0xC0 ? 2 : 0;
    if (length == 0 || at + length > text.size()) {
      return false;
    }
    for (std::size_t i = 1; i < length; ++i) {
      if ((static_cast<std::uint8_t>(text[at + i]) & 0xC0U) != 0x80U) {
        return false;
      }
    }
    at += length;
  }
  return true;
}

// Whether the first character of `text`, which is whole characters, is a blank
// or one of the ornaments that the importer writes without letter spacing.
bool BeginsWithOrnament(std::string_view text) {
  const auto byte = [text](std::size_t at) { return std::uint32_t{static_cast<std::uint8_t>(text[at])}; };
  const std::uint32_t first = byte(0);
  if (first < 0x80) {
    return first <= ' ' || std::string_view("*+-=_~").contains(text.front());
  }
  if (first < 0xE0) {
    const std::uint32_t character = ((first & 0x1FU) << 6U) | (byte(1) & 0x3FU);
    return character == 0xA0 || character == 0xAD || character == 0xB7;
  }
  if (first >= 0xF0) {
    return false;
  }
  const std::uint32_t character = ((first & 0x0FU) << 12U) | ((byte(1) & 0x3FU) << 6U) | (byte(2) & 0x3FU);
  if (character >= 0x2000 && character < 0x2070) {
    // Of the general punctuation, all but these.
    const bool quotation = character >= 0x2016 && character <= 0x201F;
    const bool other = (character >= 0x2030 && character <= 0x2041) || (character >= 0x2044 && character <= 0x204D);
    return !quotation && !other && character != 0x2054;
  }
  return (character >= 0x2190 && character < 0x2C00) || character == 0x3000 ||
         (character >= 0xFE00 && character < 0xFE10) || character == 0xFEFF;
}

// A chapter as text, one line for each thing in it, to compare one run with
// another.
struct Told {
  std::string chapter;  // Its state, and how long the document is.
  std::string languages;
  std::string blocks;
  std::string ids;
  // Each id again, and how many of the chapter's characters come before it.
  std::vector<std::pair<std::string, std::uint32_t>> places;

  bool operator==(const Told&) const = default;
};

// The result of importing the document: how the import ended, and the
// chapter as text.
struct Outcome {
  ImportStatus status = ImportStatus::kMisused;
  BundleChapter chapter;
  ImportReason reason = ImportReason::kNone;
  Told told;
  // The importer kept only the rules that the document can use; and no rule
  // that it can use, nor an element's place among the others, was lost.
  bool choseRules = false;
  bool styledWhole = false;
};

// Reads a chapter back, and checks what every chapter must satisfy.
Told ReadBack(BlockFile& file, const BundleChapter& chapter, std::size_t documentBytes, const Pictures& pictures,
              const Chapters& chapters) {
  alignas(4) static std::array<std::uint8_t, 4096> page{};
  SegmentReader reader(page);
  BN_FUZZ_CHECK(reader.Open(file, chapter) == SegmentStatus::kOk, "a chapter that was imported does not open");
  BN_FUZZ_CHECK(reader.Blocks() == chapter.blocks && reader.Characters() == chapter.characters,
                "the chapter's record and its directory do not count the same");
  // The parser counts the bytes of the document as it repaired them.
  const std::size_t repairedBytes = bn::epub::XmlRepairer::MostWrittenFor(documentBytes);
  BN_FUZZ_CHECK(reader.SourceBytes() <= repairedBytes, "the document is said to be longer than it can be repaired to");
  BN_FUZZ_CHECK(reader.Languages() <= bn::epub::kSegmentLanguages, "more languages than a chapter may name");
  Told said;
  said.chapter = "chapter " + std::to_string(unsigned{std::to_underlying(chapter.state)}) + " " +
                 std::to_string(chapter.reason) + " " + std::to_string(reader.SourceBytes()) + "\n";
  for (std::size_t number = 1; number <= reader.Languages(); ++number) {
    said.languages += "language " + std::string(reader.Language(number)) + "\n";
  }
  std::string& told = said.blocks;

  // Where each block began, which only the index records.
  std::vector<std::uint32_t> sources;
  for (std::uint32_t number = 0; number < reader.IndexedBlocks(); ++number) {
    BN_FUZZ_CHECK(reader.FindBlock(number) == SegmentStatus::kOk && reader.Place().found, "a block is not found");
    sources.push_back(reader.Place().source);
    BN_FUZZ_CHECK(sources.back() < repairedBytes, "a block began outside the document");
    BN_FUZZ_CHECK(number == 0 || sources[number - 1] <= sources.back(), "a block began before the one before it");
  }

  std::vector<std::uint32_t> lengths;
  std::vector<std::uint32_t> begins;  // How many characters come before each block, and before the end.
  std::vector<std::uint16_t> shown;   // The book's pictures that the chapter shows.
  std::uint32_t characters = 0;
  bool carriedOn = false;  // The previous block's end records that this one continues it.
  bool hasWords = false;   // The paragraph has a character that is neither a blank nor an ornament.
  BN_FUZZ_CHECK(reader.SeekStart() == SegmentStatus::kOk, "the chapter's start is not found");
  for (;;) {
    SegmentBlock block;
    SegmentStatus status = SegmentStatus::kMore;
    while (status == SegmentStatus::kMore) {
      status = reader.ReadBlock(block);
    }
    if (status == SegmentStatus::kEnd) {
      BN_FUZZ_CHECK(!carriedOn, "the last block says the one after it carries it on");
      break;
    }
    BN_FUZZ_CHECK(status == SegmentStatus::kOk, "a block does not read");
    const std::uint32_t has = block.style.has;
    const std::uint32_t breaking = block.style.breaking;
    const bool carries = (breaking & bn::epub::kBreakCarriesOn) != 0;
    BN_FUZZ_CHECK(carries == carriedOn, "a block that carries on one whose end does not say so, or the reverse");
    BN_FUZZ_CHECK(!carries || ((has & (std::uint32_t{bn::epub::kBlockSpaceBefore} | bn::epub::kBlockMarker)) == 0 &&
                               (has & bn::epub::kBlockIndent) != 0 && block.style.indent.IsZero() &&
                               (breaking & (std::uint32_t{bn::epub::kBreakPageBefore} | bn::epub::kBreakDropped |
                                            bn::epub::kBreakKeepWithPrevious | bn::epub::kBreakNoteStart)) == 0),
                  "a block that carries on another with what only a paragraph's first block has");
    const auto kind = static_cast<SegmentBlockKind>(block.kind);
    BN_FUZZ_CHECK(kind == SegmentBlockKind::kParagraph || kind == SegmentBlockKind::kHeading ||
                      kind == SegmentBlockKind::kListItem || kind == SegmentBlockKind::kRule ||
                      kind == SegmentBlockKind::kTableCell || kind == SegmentBlockKind::kPicture,
                  "a block of a kind importing does not write");
    BN_FUZZ_CHECK(kind == SegmentBlockKind::kHeading ? block.level >= 1 && block.level <= 6 : block.level == 0,
                  "a level that is not a heading's, or a heading with none");
    BN_FUZZ_CHECK(block.charactersBefore == characters, "the characters before a block are not those of the blocks");
    const unsigned dropped =
        (std::uint32_t{block.style.breaking} & bn::epub::kBreakDropped) >> bn::epub::kBreakDroppedShift;
    hasWords = hasWords && carries;
    told += "block " + std::to_string(block.kind) + " " + std::to_string(block.level) + " " +
            std::to_string(lengths.size() < sources.size() ? sources[lengths.size()] : 0) + " " +
            std::to_string(block.style.has) + " " + std::to_string(block.style.fromBook) + " " +
            std::to_string(block.style.breaking) + " " + std::to_string(block.style.size) + " " +
            std::to_string(block.style.markerNumber) + " " + std::to_string(block.style.outerMarkers) + "\n";

    std::uint32_t counted = 0;
    std::uint32_t items = 0;
    RunStyle run;
    bool styled = false;  // The last item was a style item.
    bool linked = false;  // The last item was a link's start.
    bool inLink = false;  // A link has started and not ended.
    bool first = true;
    for (bool ended = false; !ended;) {
      SegmentItem item;
      status = reader.NextItem(item);
      if (status == SegmentStatus::kMore) {
        continue;
      }
      BN_FUZZ_CHECK(status == SegmentStatus::kOk, "an item does not read");
      BN_FUZZ_CHECK(!styled || item.kind == ItemKind::kText, "a style item with no text after it");
      BN_FUZZ_CHECK(
          !linked || item.kind == ItemKind::kText || item.kind == ItemKind::kStyle || item.kind == ItemKind::kPicture,
          "a link that begins with neither text nor a picture");
      BN_FUZZ_CHECK(kind != SegmentBlockKind::kRule || item.kind == ItemKind::kEnd, "a rule with something in it");
      const bool link = item.kind == ItemKind::kLinkStart || item.kind == ItemKind::kLinkEnd;
      BN_FUZZ_CHECK(
          kind != SegmentBlockKind::kPicture || link || item.kind == (items == 0 ? ItemKind::kPicture : ItemKind::kEnd),
          "a picture standing by itself with something else in its block");
      items += link ? 0 : 1;
      styled = false;
      linked = false;
      switch (item.kind) {
        case ItemKind::kText:
          BN_FUZZ_CHECK(!item.text.empty(), "an item of no text");
          BN_FUZZ_CHECK(IsText(item.text), "text that is not whole characters, or has a byte no text has");
          if (!hasWords) {
            BN_FUZZ_CHECK(run.letterSpacing == 0 || !BeginsWithOrnament(item.text),
                          "an ornament before a paragraph's first word with letter spacing");
            for (std::string_view rest = item.text; !rest.empty() && !hasWords;) {
              hasWords = !BeginsWithOrnament(rest);
              rest.remove_prefix(std::min(bn::core::CharacterBytes(rest.front()), rest.size()));
            }
          }
          counted += static_cast<std::uint32_t>(item.text.size());
          told += "text " + std::string(item.text) + "\n";
          break;
        case ItemKind::kStyle:
          BN_FUZZ_CHECK(!(item.style == run), "a style item that says what the one before it said");
          BN_FUZZ_CHECK((item.style.bits & ~std::uint32_t{0x7F}) == 0 &&
                            (std::uint32_t{item.style.fromBook} & ~std::uint32_t{item.style.bits}) == 0,
                        "a style item with a bit there is none of, or the book's where none is set");
          BN_FUZZ_CHECK(item.style.familyClass < bn::epub::kCssFamilyClasses, "a family there is none of");
          BN_FUZZ_CHECK(item.style.language <= reader.Languages(), "a language the chapter does not name");
          run = item.style;
          styled = true;
          told += "style " + std::to_string(run.bits) + " " + std::to_string(run.fromBook) + " " +
                  std::to_string(run.familyClass) + (run.familyFromBook ? "*" : "") + " " +
                  std::to_string(run.language) + " " + std::to_string(run.size) + " " +
                  std::to_string(run.letterSpacing) + "\n";
          break;
        case ItemKind::kPicture:
          BN_FUZZ_CHECK(
              item.picture == bn::epub::kSegmentNoPicture ||
                  std::find(pictures.given.begin(), pictures.given.end(), item.picture) != pictures.given.end(),
              "a picture's number that the book's pictures did not give");
          BN_FUZZ_CHECK(item.pictureBits == (kind == SegmentBlockKind::kPicture ? 0 : bn::epub::kPictureInLine),
                        "a picture in a line that stands by itself, or by itself in a line");
          BN_FUZZ_CHECK(item.text.size() <= bn::epub::kSegmentMostName, "too much text standing for a picture");
          if (item.picture != bn::epub::kSegmentNoPicture && std::ranges::find(shown, item.picture) == shown.end()) {
            shown.push_back(item.picture);
          }
          ++counted;
          told += "picture " + std::to_string(item.picture) + " " + std::to_string(item.pictureBits) + " " +
                  std::to_string(item.width.em) + " " + std::to_string(item.width.px) + " " +
                  std::to_string(item.width.percent) + " " + std::to_string(item.height.em) + " " +
                  std::to_string(item.height.px) + " " + std::to_string(item.height.percent) + " " +
                  std::string(item.text) + "\n";
          break;
        case ItemKind::kLinkStart:
          BN_FUZZ_CHECK(!inLink, "a link begun inside another");
          BN_FUZZ_CHECK(item.text.size() <= bn::epub::kSegmentMostName, "a place's name longer than any kept");
          if (item.link == bn::epub::LinkKind::kOutside) {
            BN_FUZZ_CHECK(item.chapter == 0 && item.text.empty(), "a link out of the book that says where it leads");
          } else {
            BN_FUZZ_CHECK(item.link == bn::epub::LinkKind::kInside || bn::epub::IsNoteLink(item.link) ||
                              item.link == bn::epub::LinkKind::kBacklink,
                          "a link of a kind there is none of");
            BN_FUZZ_CHECK(std::find(chapters.given.begin(), chapters.given.end(), item.chapter) != chapters.given.end(),
                          "a link to a chapter the book's chapters did not give");
          }
          inLink = true;
          linked = true;
          told += "link " + std::to_string(unsigned{std::to_underlying(item.link)}) + " " +
                  std::to_string(item.chapter) + " " + std::string(item.text) + "\n";
          break;
        case ItemKind::kLinkEnd:
          BN_FUZZ_CHECK(inLink, "a link ended that was not begun");
          inLink = false;
          told += "endlink\n";
          break;
        case ItemKind::kEnd:
          BN_FUZZ_CHECK(!inLink, "a block that ends inside a link");
          BN_FUZZ_CHECK(item.characters == std::max<std::uint32_t>(counted, 1),
                        "a block's characters are not those of its items");
          BN_FUZZ_CHECK(
              !item.carriedOn || item.characters + ChapterImporter::kCarryNear >= bn::epub::kSegmentMostBlockCharacters,
              "a block carried on in another short of where one is");
          carriedOn = item.carriedOn;
          BN_FUZZ_CHECK(dropped <= counted, "more characters dropped than the block has");
          ended = true;
          break;
        default:
          BN_FUZZ_CHECK(false, "an item importing does not write");
          break;
      }
      BN_FUZZ_CHECK(dropped == 0 || !first || item.kind == ItemKind::kStyle || item.kind == ItemKind::kPicture ||
                        item.kind == ItemKind::kText || item.kind == ItemKind::kLinkStart,
                    "a block that says it begins with a capital and begins with nothing");
      first = first && (item.kind == ItemKind::kStyle || item.kind == ItemKind::kLinkStart);
    }
    lengths.push_back(std::max<std::uint32_t>(counted, 1));
    begins.push_back(characters);
    characters += lengths.back();
  }
  begins.push_back(characters);
  BN_FUZZ_CHECK(lengths.size() == chapter.blocks && characters == chapter.characters,
                "the chapter's blocks and characters are not those that read back");
  BN_FUZZ_CHECK(reader.UnknownItems() == 0, "an item of no kind known");

  // The pictures' sizes. The directory has the first of the pictures that the
  // chapter shows, where they are more than it holds.
  BN_FUZZ_CHECK(reader.Pictures() == std::min(shown.size(), bn::epub::kSegmentPictures),
                "the chapter's directory has other pictures than the chapter shows");
  shown.resize(reader.Pictures());
  for (const std::uint16_t number : shown) {
    const std::expected<std::optional<bn::epub::SegmentPicture>, SegmentStatus> read = reader.ReadPicture(number);
    const bn::epub::SegmentPicture picture =
        read ? read->value_or(bn::epub::SegmentPicture{}) : bn::epub::SegmentPicture{};
    BN_FUZZ_CHECK(read && read->has_value() && picture.number == number,
                  "a picture that the chapter shows is not in its directory");
    const PictureFile expected = FileOf(number);
    BN_FUZZ_CHECK(picture.sized == expected.IsSized() &&
                      (!picture.sized || (picture.width == expected.width && picture.height == expected.height)),
                  "a picture has another size than its file");
  }

  // The ids, in the document's order.
  std::uint32_t lastBlock = 0;
  std::uint32_t lastInto = 0;
  for (std::size_t anchors = 0; anchors < reader.AnchorPages(); ++anchors) {
    BN_FUZZ_CHECK(reader.BeginReadAnchors(anchors) == SegmentStatus::kOk, "a page of ids does not begin");
    while (reader.Step()) {
    }
    BN_FUZZ_CHECK(reader.Status() == SegmentStatus::kOk, "a page of ids does not read");
    bn::epub::SegmentAnchor anchor;
    while (reader.NextAnchor(anchor)) {
      BN_FUZZ_CHECK(!anchor.name.empty() && anchor.name.size() <= bn::epub::kSegmentMostName,
                    "an id of no length there is");
      BN_FUZZ_CHECK(anchor.block <= lengths.size(), "an id in a block there is not");
      BN_FUZZ_CHECK(anchor.block == lengths.size() ? anchor.into == 0 : anchor.into <= lengths[anchor.block],
                    "an id further into its block than the block is long");
      BN_FUZZ_CHECK(anchor.block > lastBlock || (anchor.block == lastBlock && anchor.into >= lastInto),
                    "an id before the one before it");
      lastBlock = anchor.block;
      lastInto = anchor.into;
      said.ids += "id " + std::string(anchor.name) + " " + std::to_string(anchor.block) + " " +
                  std::to_string(anchor.into) + "\n";
      said.places.emplace_back(anchor.name, begins[anchor.block] + anchor.into);
    }
  }
  return said;
}

// Imports the book's document into a new bundle, and checks that every
// step does only what a step may do. If `earlier` is not empty, it names
// another document, which the same importer imports first. If `start` asks for
// characters, the importer imports only the start of the chapter, wherever in
// the document that ends.
Outcome Import(FakeBook& book, std::string_view name, std::size_t parserBytes, std::size_t tableBytes,
               std::string_view language, std::size_t failingWrite, std::string_view earlier = {},
               const bn::epub::ChapterStart& start = {}) {
  FakeStorage storage;
  BN_FUZZ_CHECK(storage.Start() == StorageStatus::kOk, "the storage did not start");
  alignas(4) static std::array<std::uint8_t, 4096> fileBuffer{};
  alignas(4) static std::array<std::uint8_t, 4096> page{};
  BlockFile file(fileBuffer);
  {
    bn::epub::BundleMaker maker(page);
    bool made = file.Open(storage, kPath, OpenMode::kCreate) == StorageStatus::kOk &&
                maker.Begin(file) == BundleStatus::kOk &&
                maker.BeginTable(bn::epub::BundleTable::kStrings) == BundleStatus::kOk &&
                maker.BeginTable(bn::epub::BundleTable::kSpine) == BundleStatus::kOk &&
                maker.WriteFile(bn::epub::BundleFile{}) == BundleStatus::kOk &&
                maker.WriteFile(bn::epub::BundleFile{}) == BundleStatus::kOk &&
                maker.BeginTable(bn::epub::BundleTable::kPictures) == BundleStatus::kOk &&
                maker.BeginTable(bn::epub::BundleTable::kContents) == BundleStatus::kOk &&
                bn::test::WriteBlankPaths(maker, 2) == BundleStatus::kOk;
    bn::epub::BundleBook madeOf;
    madeOf.documents = 2;
    made = made && maker.Finish(madeOf) == BundleStatus::kOk;
    while (made && maker.Step()) {
    }
    BN_FUZZ_CHECK(made && maker.Status() == BundleStatus::kOk, "the bundle was not made");
    file.Close();
  }
  Bundle bundle(page);
  BN_FUZZ_CHECK(
      file.Open(storage, kPath, OpenMode::kUpdate) == StorageStatus::kOk && bundle.Open(file) == BundleStatus::kOk,
      "the bundle does not open");

  std::vector<std::uint8_t> parserMemory(parserBytes);
  bn::epub::XmlParser parser(parserMemory);
  bn::epub::CssReader reader;
  std::vector<std::uint8_t> tableMemory(tableBytes);
  bn::epub::CssRules rules(tableMemory);
  std::vector<char> names(bn::epub::DocumentSheets::kNamesBytes);
  std::vector<std::uint8_t> style(bn::epub::DocumentSheets::kStyleBytes);
  bn::epub::DocumentSheets sheets(book, parser, reader, rules, names, style);
  sheets.BeginBook();
  // The importer's memory starts full of bytes that it did not write.
  alignas(4) static std::array<std::uint8_t, ChapterImporter::kWorkBytes> work{};
  std::fill(work.begin(), work.end(), std::uint8_t{0xEE});
  // The importer also records the characters that the text uses, which
  // gives it more work to do.
  alignas(4) static std::array<std::uint8_t, bn::epub::kCharacterSetBytes> characters{};
  std::fill(characters.begin(), characters.end(), std::uint8_t{0xEE});
  ChapterImporter importer(rules, work, characters);
  Document document(book, name);
  Pictures pictures;
  Sizer sizer;
  Chapters chapters;
  if (!earlier.empty()) {
    Document before(book, earlier);
    BN_FUZZ_CHECK(importer.Begin(before, sheets, parser, file, bundle.DataEnd(), language, &pictures, &sizer,
                                 &chapters) == ImportStatus::kOk,
                  "importing the earlier chapter did not begin");
    std::size_t steps = 0;
    while (importer.Step()) {
      BN_FUZZ_CHECK(++steps < kMostSteps, "importing the earlier chapter did not end in any number of steps");
    }
    BN_FUZZ_CHECK(importer.Status() == ImportStatus::kOk && bundle.Commit(1, importer.Chapter()) == BundleStatus::kOk,
                  "the earlier chapter was not imported");
    pictures.opened.clear();
  }

  Outcome outcome;
  const std::size_t writesBefore = storage.written.size();
  BN_FUZZ_CHECK(importer.Begin(document, sheets, parser, file, bundle.DataEnd(), language, &pictures, &sizer,
                               &chapters) == ImportStatus::kOk,
                "importing did not begin");
  importer.StopAfter(start);
  bool ended = false;
  for (std::size_t steps = 0; steps < kMostSteps && !ended; ++steps) {
    if (failingWrite != 0 && storage.written.size() - writesBefore + 1 >= failingWrite) {
      storage.failWrites = StorageStatus::kFailed;
    }
    const std::size_t opens = book.openSteps;
    const std::uint64_t bytes = book.bytesRead;
    const std::size_t written = storage.written.size();
    const std::size_t sized = pictures.opened.size() + sizer.steps;
    ended = !importer.Step();
    const std::size_t sizing = pictures.opened.size() + sizer.steps - sized;
    const std::size_t opened = book.openSteps - opens;
    const std::uint64_t read = book.bytesRead - bytes;
    BN_FUZZ_CHECK(opened <= 1, "a step did more than one step of opening a file");
    BN_FUZZ_CHECK(read <= ChapterImporter::kMostBytesPerStep, "a step read more of the book than a step may");
    BN_FUZZ_CHECK(opened == 0 || read == 0, "a step did a step of opening a file and read from one");
    BN_FUZZ_CHECK(sizing == 0 || (sizing == 1 && opened == 0 && read == 0),
                  "a step did more than open a picture or do a step of reading its size");
    BN_FUZZ_CHECK(storage.written.size() - written <= ChapterImporter::kMostPagesPerStep,
                  "a step wrote more pages than a step may");
    BN_FUZZ_CHECK(importer.CascadeWorkOfStep() < ChapterImporter::kCascadeWorkPerStep + importer.MostCascadeWork(),
                  "a step went on after the cascade had done the work of one");
  }
  BN_FUZZ_CHECK(ended, "importing did not end in any number of steps");
  const std::size_t writes = storage.written.size();
  BN_FUZZ_CHECK(!importer.Step() && storage.written.size() == writes, "a step did something after the end");

  outcome.status = importer.Status();
  outcome.chapter = importer.Chapter();
  outcome.reason = importer.Reason();
  outcome.choseRules = importer.ChoseRules();
  // Which tests of an element's attributes the cascade makes, where it does not
  // make them all, depends on the rules in the table, so such a chapter cannot
  // be compared with one from a table of other rules.
  outcome.styledWhole =
      importer.RulesLeftOut() == 0 && importer.CascadeTooDeep() == 0 && importer.CascadeTooManyTests() == 0;
  if (storage.failWrites != StorageStatus::kOk) {
    BN_FUZZ_CHECK(outcome.status == ImportStatus::kStoreFailed || outcome.status == ImportStatus::kOk,
                  "storage failed, and importing ended some other way");
    return outcome;
  }
  BN_FUZZ_CHECK(outcome.status == ImportStatus::kOk, "importing did not end well, with storage that did not fail");
  const BundleChapter& chapter = outcome.chapter;
  const bool started = chapter.state == ChapterState::kStarted;
  BN_FUZZ_CHECK(!started || start.characters != 0, "a chapter's start where the target asked for all of it");
  BN_FUZZ_CHECK(started || chapter.state == ChapterState::kWhole || chapter.state == ChapterState::kCutShort ||
                    chapter.state == ChapterState::kRefused,
                "a chapter that is neither whole, cut short, refused nor started");
  BN_FUZZ_CHECK(chapter.reason < bn::epub::kImportReasons && chapter.reason == std::to_underlying(outcome.reason),
                "a reason there is none of, or not the one the importer gives");
  BN_FUZZ_CHECK((started || chapter.state == ChapterState::kWhole) == (outcome.reason == ImportReason::kNone),
                "a whole chapter with a reason, or one that is not whole with none");
  BN_FUZZ_CHECK(chapter.state != ChapterState::kWhole || parser.Finished(),
                "a whole chapter of a document that was not read to its end");
  BN_FUZZ_CHECK(bundle.Commit(0, chapter) == BundleStatus::kOk, "the chapter was not committed");
  if (chapter.state == ChapterState::kRefused) {
    BN_FUZZ_CHECK(chapter.segmentBytes == 0 && chapter.blocks == 0 && chapter.characters == 0,
                  "a chapter that was refused has a segment");
    outcome.told.chapter = "refused " + std::to_string(chapter.reason) + "\n";
    return outcome;
  }
  BN_FUZZ_CHECK(chapter.state == ChapterState::kWhole || chapter.blocks > 0, "a chapter cut short with nothing in it");
  outcome.told = ReadBack(file, chapter, book.Contents(name).size(), pictures, chapters);
  return outcome;
}

}  // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  bn::fuzz::Input input(data, size);
  const unsigned choices = input.Byte();
  const unsigned failing = input.Byte();
  const std::span<const std::uint8_t> rest = input.Rest();
  // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): bytes, as the characters they are.
  std::string_view text(reinterpret_cast<const char*>(rest.data()), rest.size());

  // Splits the input into files: each a path, a line end, and its contents.
  FakeBook book;
  std::string document;
  std::string other;  // Another chapter.
  std::size_t files = 0;
  while (!text.empty() && files < kMostFiles) {
    const std::size_t zero = std::min(text.find('\0'), text.size());
    std::string_view file = text;
    file.remove_suffix(text.size() - zero);
    text.remove_prefix(std::min(zero + 1, text.size()));
    const std::size_t line = std::min(file.find('\n'), file.size());
    std::string_view path = file;
    path.remove_suffix(file.size() - line);
    file.remove_prefix(std::min(line + 1, file.size()));
    if (path.empty() || book.Has(path)) {
      continue;
    }
    book.Put(path, file);
    ++files;
    if (path.ends_with(".xhtml")) {
      std::string& chapter = document.empty() ? document : other;
      if (chapter.empty()) {
        chapter = path;
      }
    }
  }
  if (document.empty()) {
    return 0;
  }
  if ((failing & 0x3FU) != 0) {
    book.FailAfter(document, std::size_t{failing & 0x3FU} * 16);
  }
  const std::size_t piece = kPieceBytes[choices & 3U];
  const std::size_t parserBytes = kParserBytes[(choices >> 2U) & 3U];
  const std::size_t tableBytes = kTableBytes[(choices >> 4U) & 3U];
  const std::string_view language = kLanguages[(choices >> 6U) & 3U];
  // The first write, the third, or the ninth.
  const std::array<std::size_t, 4> failingWrites = {0, 1, 3, 9};
  const std::size_t failingWrite = failingWrites[(failing >> 6U) & 3U];

  book.pieceBytes = piece;
  const Outcome outcome = Import(book, document, parserBytes, tableBytes, language, failingWrite);

  // A table with room for every rule gives the same chapter.
  if (failingWrite == 0 && outcome.choseRules && outcome.styledWhole) {
    const Outcome every = Import(book, document, parserBytes, bn::epub::CssRules::kMaxBytes, language, 0);
    // Even the largest table can run out of nodes for selectors.
    if (!every.choseRules && every.styledWhole) {
      BN_FUZZ_CHECK(outcome.chapter == every.chapter && outcome.told == every.told,
                    "a chapter with only the rules that it can use is another than with every rule");
    }
  }

  // The start of the chapter is the first blocks of it. What the document
  // holds decides which start the target asks for: so many characters from the
  // chapter's beginning, or from one of its ids. The target says that the
  // document is far longer than it is, so that the importer may stop anywhere
  // in it.
  if (failingWrite == 0 && outcome.chapter.characters != 0) {
    const std::uint64_t hash = bn::epub::NameHash(book.Contents(document));
    bn::epub::ChapterStart start{.characters = 1 + static_cast<std::uint32_t>(hash % outcome.chapter.characters),
                                 .documentBytes = 1U << 30U,
                                 .id = {}};
    std::uint32_t from = 0;
    if (const auto& places = outcome.told.places; (hash >> 32U) % 2 == 0 && !places.empty()) {
      const auto& place = places[(hash >> 33U) % places.size()];
      start.id = place.first;
      // The importer stops after the first of the ids by that name.
      from = std::ranges::find(places, place.first, &std::pair<std::string, std::uint32_t>::first)->second;
    }
    const Outcome first = Import(book, document, parserBytes, tableBytes, language, 0, {}, start);
    if (first.chapter.state == ChapterState::kStarted) {
      BN_FUZZ_CHECK(
          first.chapter.blocks <= outcome.chapter.blocks && outcome.told.languages.starts_with(first.told.languages) &&
              outcome.told.blocks.starts_with(first.told.blocks) && outcome.told.ids.starts_with(first.told.ids),
          "a chapter's start is not the first of the chapter");
      BN_FUZZ_CHECK(first.chapter.characters >= from + start.characters, "a chapter's start ends too early");
    } else {
      BN_FUZZ_CHECK(first.chapter == outcome.chapter && first.told == outcome.told,
                    "a chapter imported past where its start might end is another than the whole");
    }
  }

  // After another chapter of the book, the document gives the same chapter.
  // How many of the book's rules the table holds by then, and how many of the
  // open elements the cascade keeps, depend on the earlier chapter, and so
  // does how much memory the parser has in one piece.
  if (failingWrite == 0 && !other.empty() && parserBytes == kParserBytes[0]) {
    const Outcome after = Import(book, document, parserBytes, tableBytes, language, 0, other);
    if (outcome.styledWhole && after.styledWhole && outcome.reason != ImportReason::kNoMemory &&
        after.reason != ImportReason::kNoMemory) {
      BN_FUZZ_CHECK(outcome.told == after.told, "a chapter imported after another is another than by itself");
    }
  }

  // Read in pieces of another size, a document that is XML to its end
  // produces the same chapter. That holds where the parser had all the
  // memory that a document of this size can need both times, since how much
  // memory the parser needs depends on the pieces it receives. The target
  // does not compare a document that goes wrong with itself. A parser
  // examines its input a piece at a time, so the pieces decide how much it
  // reports of the text just before the error, where it reports the error,
  // and whether it first reaches a place where the document cannot be read
  // or one where the document is not XML.
  if (failingWrite == 0 && (failing & 0x3FU) == 0 && parserBytes == kParserBytes[0]) {
    book.pieceBytes = piece == FakeBook::kNever ? 5 : FakeBook::kNever;
    const Outcome again = Import(book, document, parserBytes, tableBytes, language, 0);
    const bool memory = outcome.reason == ImportReason::kNoMemory || again.reason == ImportReason::kNoMemory;
    const bool whole = outcome.chapter.state == ChapterState::kWhole;
    BN_FUZZ_CHECK(memory || whole == (again.chapter.state == ChapterState::kWhole),
                  "a document is XML to its end read in pieces of one size and not of another");
    BN_FUZZ_CHECK(memory || !whole || outcome.told == again.told,
                  "the book read in pieces of another size comes to another chapter");
  }
  return 0;
}

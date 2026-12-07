#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <utility>

#include "core/block_file.h"
#include "core/byte_source.h"
#include "core/picture_size.h"
#include "epub/book_bundle.h"
#include "epub/book_files.h"
#include "epub/book_path.h"
#include "epub/bundle.h"
#include "epub/css_rules.h"
#include "epub/document_blocks.h"
#include "epub/document_sheets.h"
#include "epub/mark_composer.h"
#include "epub/package.h"
#include "epub/segment.h"
#include "epub/style_stack.h"
#include "epub/xml.h"
#include "epub/zip.h"

// Importing a chapter: a document of a book made into a chapter's segment
// (segment.h) at the end of the book's bundle.
//
// The document is read twice from its start: its head first, by a
// DocumentSheets, for the style sheets it asks for; then all of it, with a
// cascade over those sheets and a DocumentBlocks, which says where each
// block of text begins and ends and with what record. What they say is
// given to a SegmentWriter with the text.
//
// What becomes of the text:
//
//   - White space (a space, a tab, a line end, a return) is combined as
//     CSS has it: any run of it within a block is one space, and none is
//     kept at a block's start, at its end, or to either side of a line's
//     end. The space is written when something is written after it in its
//     line, and set as the first of the white space it stands for was.
//   - Where white space is as written (`pre`), text is kept as it is, but
//     for the white space before a block's first text: of that, only what
//     follows the last line end is kept, kMostHeld bytes of it at the
//     most, set as the text is. White space that is kept is something
//     written, for the rule above: white space beside it that is combined
//     becomes a space.
//   - `br` is a line feed in the text. One that ends a block's text ends
//     its last line and adds none, as CSS has it.
//   - A character written by a name HTML gives it (`&nbsp;`) is that
//     character (html_entities.h); a name that is none is left out and
//     counted.
//   - Nothing else is changed: a soft hyphen stays, and no character is
//     composed with another.
//   - A paragraph longer than a block may be (kSegmentMostBlockCharacters)
//     is carried on in another block, and that in another, for as long as
//     it goes on: each after the first says it carries on the one before
//     (kBreakCarriesOn), with the paragraph's record but for what only its
//     first block has (an indent, the space above, a page break before, a
//     marker, a capital dropped), and the end of the one before says so
//     too. Where it is cut is as near the most as the text lets a reader
//     see it least: after a line end, or a sentence's end, once the block
//     is kCarryNear characters short of the most; at a space once it is
//     kCarrySoon short, where the space is left out; and in text with no
//     such place, between two characters, so that a block always leaves
//     room for a line end after its text. A sentence's end is a full stop,
//     a question or an exclamation mark, the closing quotation marks and
//     brackets after it, and a space; or one of the full stop, question
//     and exclamation marks of Chinese and Japanese and what closes after
//     them, with no space. Text that is as written (`pre`) is cut at a
//     line end or a space. It is cut inside a link, or where an id has
//     been put since the last text, only where nothing else will do: the
//     link ends with the block, as a link does, and the id is left at the
//     end of the block before. A block in a table's cell is carried on in
//     its cell.
//
// What becomes of the rest:
//
//   - How a run of text is set is written where it changes: its size as so
//     much of its block's, and its language as the book's own where its
//     tag is the one the caller gives as the book's, in letters of either
//     case. The chapter's languages are in the order text in them is
//     first written. A bit of a run is the book's where it is set and a
//     sheet of the book set it: of a sheet saying what text is not (a
//     paragraph not bold, a heading not bold) nothing is kept, so text
//     that an element made bold and the book made plain is plain text,
//     and no more is known of it.
//   - An `id` of any element, and the `name` of an `a` that has no `id`,
//     is an anchor where the element opens: before white space that has
//     not yet become a space, or that is held; and at the start of a block
//     whose first characters may yet be a capital that is dropped.
//   - A rule (`hr`) has nothing in it: what a document writes inside one
//     is left out.
//   - A picture is an `img`, by its `src`, or an `image` of SVG, by its
//     `href` with or without a prefix (`xlink:href`). It is written with
//     its number among the book's pictures, which the BookPictures the
//     caller gives says from the file's path in the book (book_path.h);
//     with the text that stands for it (`alt`, kSegmentMostName bytes at
//     the most, ending where a character does); and with the width and
//     height it declares: as the book's sheets or its `style` say them,
//     or else as its `width` and `height` say, a number being CSS
//     pixels, with `px` or `%` after it or not. One that is no file of
//     the book, or no picture by what the book's package says of the
//     file, is written as one the book does not have.
//   - Once the document is done, each picture the chapter shows has its
//     size in pixels read from its file, as the PictureSizer the caller
//     gives says it, the file opened by the BookPictures; a picture whose
//     file cannot be opened, whose size cannot be read, or which is wider
//     or taller than 65,535 pixels, has none in the chapter's directory.
//   - A block that is a paragraph and has nothing in it but one picture
//     is a picture standing by itself: a block of that kind, and its
//     picture not in a line. White space before and after the picture,
//     and ids, change nothing of that; text, a line end or a second
//     picture do. A heading, an item of a list or a cell of a table that
//     has nothing but a picture stays what it is, its picture in a line.
//     An id after the picture in such a block is at the block's start.
//   - A link is an `a` with an `href`, or an `href` with a prefix
//     (`xlink:href`). Its text is between a link's start and its end
//     (segment.h): it begins with the first text or picture in the
//     element, so that white space before that is no part of it, and ends
//     with the element, or with the block it began in if that ends first:
//     so what a link writes is had from the document's bytes once, and no
//     step writes more for it than they bound. A link inside another is
//     none. Where it leads is the chapter the BookChapters the caller
//     gives says the file is, from its path in the book, and the place
//     there its fragment names, kSegmentMostName bytes at the most; a
//     reference that names no file is to the document itself. A link to
//     anywhere that is no chapter of the book is one out of it, and so is
//     one to the document itself where the ZIP file names it as no
//     reference comes to (with a '/' in front). A link is a note's
//     reference if its `type` with a prefix (`epub:type`) has the word
//     `noteref` or its `role` the word `doc-noteref`, if the first of its
//     text is raised, or if the chapter it leads to is one the spine sets
//     aside.
//   - A capital that is dropped. A block whose first letter has a style of
//     its own (document_blocks.h) has that letter, and the one or two
//     quotation marks before it if they are set as it is, written as a run
//     in that style; and if the rule floats the letter the block says how
//     many characters that is (kBreakDropped). A block that begins with
//     floated text says so too, if the floated text is no more than one
//     letter with one or two quotation marks before it, all set alike, or
//     one picture whose `alt` is kMostFirst bytes at the most; a block
//     that has both is taken that way, and not by its first letter's
//     rule. A letter here is one of the Latin, Greek or Cyrillic alphabets
//     (U+0041 to U+024F, U+0370 to U+052F and U+1E00 to U+1FFF, but for
//     the signs among them), or for a first letter's style a digit as
//     well.
//
// Where a block began in the document is where the last tag before its
// first text began, an element's opening or its closing: the tag of the
// `hr`, the `br` or the `img` itself, for a block one of those begins.
//
// A document that goes wrong part way, because it is not XML from there on
// or cannot be read from the book, is a chapter cut short: what came
// before is kept, as far as the parser told of it, which looks at a
// document a piece at a time. One of which nothing could be read is
// refused.
//
// What the chapter's record counts as left out is what the writer could
// not keep, a name that is no character's, white space there was no room
// to hold, and what the StyleStack and the cascade left out for being too
// deep or one language too many.

namespace bn::epub {

// How importing a chapter stands.
enum class ImportStatus : std::uint8_t {
  kOk = 0,       // Nothing wrong so far; at the end, Chapter() is to be committed.
  kStoreFailed,  // Storage did not do what it was asked, in writing the bundle.
  kTooBig,       // The segment would not fit in a file.
  kMisused,      // Memory of the wrong size, or asked out of turn.
};

// "ok", "store failed", "too big", "misused".
const char* ImportStatusName(ImportStatus status) noexcept;

// Why a chapter was cut short or refused: what its record gives as the
// reason.
enum class ImportReason : std::uint8_t {
  kNone = 0,
  kNoFile,      // The book has no such file, or it could not be opened.
  kUnreadable,  // The file could not be read to its end: it is damaged in the book.
  kNotXml,      // It is not XML, from where the chapter ends.
  kNoMemory,    // The parser was given too little memory for it.
};

inline constexpr std::size_t kImportReasons = 5;

// "none", "no file", "unreadable", "not XML", "no memory".
const char* ImportReasonName(ImportReason reason) noexcept;

// What an importer did not take as written, beside what the writer and the
// StyleStack count.
enum class ImportLeftOut : std::uint8_t {
  kEntity,  // A character written by a name that is none of HTML's.
  kHeld,    // White space as written before a block's first text that there was no room to hold.
};

inline constexpr std::size_t kImportLeftOutKinds = 2;

// The document a chapter is imported from.
class ChapterDocument {
 public:
  // Opens the document, to be read from its first byte, and puts the path
  // of the file in the book into `path`, as ZipBookFiles::OpenAt() does:
  // `length` is how much of `path` that is. Null if it cannot be opened.
  // It is asked twice for one chapter. The source is good until it is
  // asked again, or a sheet of the book is opened.
  [[nodiscard]] virtual core::ByteSource* Open(std::span<char> path, std::size_t& length) noexcept = 0;

 protected:
  ~ChapterDocument() = default;  // Never destroyed through the interface.
};

// A document of a book that is a ZIP file, by its place in the file, as a
// bundle's table of the spine has it.
class ZipChapterDocument final : public ChapterDocument {
 public:
  ZipChapterDocument(ZipBookFiles& files, const ZipEntry& entry) noexcept : files_(files), entry_(entry) {}

  [[nodiscard]] core::ByteSource* Open(std::span<char> path, std::size_t& length) noexcept override {
    return files_.OpenAt(entry_, path, length);
  }

 private:
  ZipBookFiles& files_;
  ZipEntry entry_;
};

// Which chapter of the book a file is, for the importer's links.
class BookChapters {
 public:
  // The chapter the file at `path` is, a path within the book as
  // ResolveBookPath() gives one: its place in the book's spine, the first
  // if the spine has it twice; kNoChapterNumber if it is no document of
  // the spine. `linear` is said false of a chapter the spine sets aside.
  [[nodiscard]] virtual std::uint16_t ChapterNumber(std::string_view path, bool& linear) const noexcept = 0;

 protected:
  ~BookChapters() = default;  // Never destroyed through the interface.
};

// What ChapterNumber() says of a file that is no chapter.
inline constexpr std::uint16_t kNoChapterNumber = 0xFFFF;

// A book's chapters as its package has them (Package::SpineIndexOf()): the
// numbers a bundle made from the package has for them.
class PackageChapters final : public BookChapters {
 public:
  explicit PackageChapters(const Package& package) noexcept : package_(package) {}

  [[nodiscard]] std::uint16_t ChapterNumber(std::string_view path, bool& linear) const noexcept override;

 private:
  const Package& package_;
};

// Which of the book's pictures a file is, for the importer.
class BookPictures {
 public:
  // The number among the book's pictures of the file at `path`, a path
  // within the book as ResolveBookPath() gives one; kSegmentNoPicture if
  // the file is no picture of the book's.
  [[nodiscard]] virtual std::uint16_t PictureNumber(std::string_view path) const noexcept = 0;
  // Opens the file of the book's picture `number`, to be read from its
  // first byte, and says what kind of picture it is. Null if it cannot be
  // opened, the book having no such picture or no such file. The source is
  // good until this is asked again.
  [[nodiscard]] virtual core::ByteSource* OpenPicture(std::uint16_t number, core::PictureKind& kind) noexcept = 0;

 protected:
  ~BookPictures() = default;  // Never destroyed through the interface.
};

// A book's pictures as its package has them (Package::PictureOf()): the
// numbers a bundle made from the package has for them. It opens no file.
class PackagePictures final : public BookPictures {
 public:
  explicit PackagePictures(const Package& package) noexcept : package_(package) {}

  [[nodiscard]] std::uint16_t PictureNumber(std::string_view path) const noexcept override;
  [[nodiscard]] core::ByteSource* OpenPicture(std::uint16_t number, core::PictureKind& kind) noexcept override;

 private:
  const Package& package_;
};

// The same, with each picture's file opened from where the bundle made from
// the book says it is (Bundle::ReadPicture()), through the book's files.
// The bundle and the files are the caller's and stay its: the bundle has
// to be open on the bundle being added to, and the files on its book.
class BundlePictures final : public BookPictures {
 public:
  BundlePictures(const Package& package, Bundle& bundle, ZipBookFiles& files) noexcept
      : numbers_(package), bundle_(bundle), files_(files) {}

  [[nodiscard]] std::uint16_t PictureNumber(std::string_view path) const noexcept override {
    return numbers_.PictureNumber(path);
  }
  [[nodiscard]] core::ByteSource* OpenPicture(std::uint16_t number, core::PictureKind& kind) noexcept override;

 private:
  PackagePictures numbers_;
  Bundle& bundle_;
  ZipBookFiles& files_;
  std::array<char, kMaxBookPath> path_{};
};

// The versions of importing's rules, for a bundle's header page
// (BundleBook): the first is raised by a change that can move text within
// a paragraph or change which paragraphs there are, and the second by one
// that makes importing better without moving any. The second was 2 when
// pictures were written with their numbers and their declared sizes, and
// a block of one picture as a picture standing by itself; 3 when a
// picture's size in pixels was read from its file; 4 when a block in a
// table's cell said where the cell is in its table; 5 when a rule said
// whether the book shows it as a line (kBreakRuleLine); 6 when a block
// in a cell said how far back its row and its table begin
// (kBlockTableStart); 7 when links were written; 8 when a block in a cell
// said how many columns its table's first row reaches; and it is 9 since a
// table's columns are measured and written for the pager to share out. The
// first was 2 when a paragraph longer than a block may be was carried on in
// blocks after it, and is 3 since a letter and the marks after it are
// composed (epub/mark_composer.h).
inline constexpr std::uint16_t kImportTextRules = 3;
inline constexpr std::uint16_t kImportVersion = 9;

// What becomes of a document of the spine that is not imported at all, by
// its record in the bundle's table: one whose file the book does not have
// is refused, and one that is not a document of text is said to be none.
// True if that is so of this one, and `chapter` is then its record, to be
// committed; false if it is to be imported.
[[nodiscard]] bool ChapterWithoutDocument(const BundleFile& file, BundleChapter& chapter) noexcept;

// Imports one chapter.
//
//   Begin(document, sheets, parser, file, bundle.DataEnd(), language,
//         pictures, sizer, chapters)
//   Step() until it says there is no more
//   bundle.Commit(chapter, importer.Chapter())
//
// The sheets' finder is the book's: it keeps what it has read of the
// book's sheets from one chapter to the next, so its BeginBook() is the
// caller's to call, once for a book. The parser is the one the finder
// reads heads with. The pictures are the book's too, and may be none
// (null): every picture is then one the book does not have. The sizer
// reads a picture's size from its file, and may be none too: no size is
// then read. The chapters are the book's, and may be none: every link is
// then one out of the book.
//
// Its memory is kWorkBytes the caller gives, and kCharacterSetBytes more if
// the segment's writer is to keep which characters the text uses
// (SegmentWriter). None of it grows with the chapter or with a paragraph.
//
// A Step() opens the document, or has the finder of sheets do a step, or
// has the parser read one piece of the document, and never two of those:
// so it reads kMostBytesPerStep of the book at the most. Once the document
// is done, a step opens one picture's file or has the sizer do one step,
// and reads what the sizer's MostBytesPerStep() says at the most. And it writes
// kMostPagesPerStep pages of the bundle at the most. The parser tells a
// step of one piece of the document, 1,024 bytes, and of the one tag that
// an earlier piece began and it finishes (XmlParser::Step()); a block can
// begin with every three bytes of those (`<hr/>a` is two), which comes to
// about 170 rules and blocks of one character. With the longest records a
// block may have, those are about 210 bytes of the segment a pair. Their
// records in the index go into the segment a page at a time, when a page
// has 256, and the step can finish two such pages, of 4 KB; and an id in
// it can finish a page of the ids that earlier steps filled, 4 KB more.
// A step carries a paragraph on in another block once at the most, since
// it writes far less text than a block has before it is carried on: an
// end, a link's end, a head and a style item. A table that was open when
// the step began can end in it, with a page of its columns, 68 bytes at
// the most; any other table it ends began in it, and its block and page
// write less than a rule and a character, from more of the document. That is
// under 48 KB, and a page is written when it is full: with what
// the step before left of one, twelve pages. (chapter_import.cpp works
// the figures out from the sizes of the segment's records, and the build
// fails if they come to more.)
//
// A step's processor time depends mostly on the number of elements the
// parser reports, and much less on the amount of text. So the importer
// limits each step to kMostTagsPerStep tags, counting each start tag and
// each end tag, and the parser resumes the rest of the piece at the next
// step. A step reports one tag more when it pauses at an empty-element tag
// such as <br/>. Without the limit, one piece could start a few hundred
// elements in a single step.
//
// Used by one task.
class ChapterImporter final : private XmlHandler {
 public:
  // How many open elements are kept.
  static constexpr std::size_t kLevels = 32;
  static constexpr std::size_t kCascadeBytes = 2048;
  static constexpr std::size_t kBlocksBytes = StyleStack::kLanguagesBytes + (kLevels * DocumentBlocks::kLevelBytes);
  // What the caller must give: for the segment's writer, the cascade, the
  // blocks, the document's path, and the path of a picture it shows.
  static constexpr std::size_t kWorkBytes =
      kSegmentWriterBytes + kCascadeBytes + kBlocksBytes + kMaxBookPath + kMaxBookPath;
  // The most white space as written that is held before a block's first
  // text, until that text comes.
  static constexpr std::size_t kMostHeld = 64;
  // What a block that may begin with a dropped capital waits with: its
  // first characters; and the most text that stands for a picture that
  // may be such a capital.
  static constexpr std::size_t kMostFirst = 64;
  static constexpr std::size_t kMostBytesPerStep = DocumentSheets::kMostBytesPerStep;
  static constexpr std::size_t kMostPagesPerStep = 12;
  static constexpr std::size_t kMostTagsPerStep = 16;
  // How near the most characters a block may have (kSegmentMostBlockCharacters)
  // a paragraph is carried on in another block: after a line end or a
  // sentence's end from this many short of it, which in prose is a few
  // sentences, so that a paragraph shorter than the most by more than that
  // is cut only where one is so long that a sentence ends nowhere in it; and
  // at any space from this many short.
  static constexpr std::uint32_t kCarryNear = 512;
  static constexpr std::uint32_t kCarrySoon = 256;

  // `rules` is the table the book's sheets are read into, `work`
  // kWorkBytes that begin at a multiple of four, and `characters`
  // kCharacterSetBytes for the writer to keep the characters the text uses
  // in, or none: all the caller's, alive and left alone for as long as this
  // is in use.
  ChapterImporter(const CssRules& rules, std::span<std::uint8_t> work,
                  std::span<std::uint8_t> characters = {}) noexcept;

  ChapterImporter(const ChapterImporter&) = delete;
  ChapterImporter& operator=(const ChapterImporter&) = delete;
  ~ChapterImporter() = default;

  // Gets ready to import `document` into a segment at `offset` of `file`,
  // which is where the bundle's segments end. `sheets` finds the
  // document's style sheets, into the table this was made with, and
  // `parser` reads the document. All are the caller's, in use until the
  // importing is over. `language` is the tag of the book's own language,
  // as its package gave it, which may be none: it is copied. `pictures`
  // says which of the book's pictures a file is and opens it, and `sizer`
  // reads its size; `chapters` says which chapter of the book a file is,
  // for links. Any of the three may be null. Reads and writes nothing yet.
  [[nodiscard]] ImportStatus Begin(ChapterDocument& document, DocumentSheets& sheets, XmlParser& parser,
                                   core::BlockFile& file, std::uint32_t offset, std::string_view language,
                                   BookPictures* pictures, core::PictureSizer* sizer,
                                   const BookChapters* chapters) noexcept;

  // Does the next piece. Returns true if there is more to do, false once
  // the importing is over: Status() says how it ended, and if that is kOk,
  // Chapter() is the chapter's record.
  [[nodiscard]] bool Step() noexcept;
  ImportStatus Status() const noexcept { return status_; }

  // The chapter's record, to be committed: whole, cut short, or refused,
  // with the reason.
  const BundleChapter& Chapter() const noexcept { return chapter_; }
  ImportReason Reason() const noexcept { return reason_; }

  // The path of the document in the book, once it has been opened.
  std::string_view Path() const noexcept { return {path_.data(), pathLength_}; }
  // What was not taken as written.
  std::uint32_t LeftOut(ImportLeftOut kind) const noexcept { return hand_.leftOut[std::to_underlying(kind)]; }
  // The blocks of the chapter so far, and what finds them: for its counts.
  const DocumentBlocks& Blocks() const noexcept { return blocks_; }
  const SegmentWriter& Writer() const noexcept { return writer_; }
  // Blocks that say they begin with a capital that is dropped.
  std::uint32_t Dropped() const noexcept { return hand_.dropped; }
  // Pictures written: all of them, those that are none of the book's, and
  // those that stand by themselves.
  std::uint32_t PicturesWritten() const noexcept { return hand_.pictures; }
  std::uint32_t PicturesUnknown() const noexcept { return hand_.picturesUnknown; }
  std::uint32_t PicturesAlone() const noexcept { return hand_.picturesAlone; }
  // Of the chapter's pictures, as many as its directory has room for:
  // those whose size was read.
  std::uint32_t PicturesSized() const noexcept { return picturesSized_; }
  // Elements the cascade could not keep, for being too deep.
  std::uint32_t CascadeTooDeep() const noexcept { return cascade_.TooDeep(); }
  // Links written, as many times as each was begun: of them, those that
  // are notes' references, and those out of the book.
  std::uint32_t LinksWritten() const noexcept { return hand_.links; }
  std::uint32_t LinksToNotes() const noexcept { return hand_.linksToNotes; }
  std::uint32_t LinksOutside() const noexcept { return hand_.linksOutside; }
  // Blocks that carry on the one before, a paragraph being too long for one.
  std::uint32_t CarriedOn() const noexcept { return hand_.carried; }

 private:
  enum class Stage : std::uint8_t {
    kIdle,
    kSheets,     // The document's sheets are being found.
    kOpen,       // The document is to be opened again, to be read through.
    kDocument,   // It is being read.
    kEndBlocks,  // The blocks are ended: the writer's last pages.
    kSizes,      // The pictures' sizes are read.
    kFinish,     // The directory.
    kDone,
  };
  // A block that DocumentBlocks has begun and the writer has not: it waits
  // for its first characters, which say whether it begins with a capital
  // that is dropped.
  enum class Waiting : std::uint8_t {
    kNothing,
    kLetter,   // For the first letter, which has a style of its own.
    kFloated,  // For the end of the floated text it begins with.
    kAlone,    // For whether it is nothing but one picture: a paragraph.
  };

  // What a link's place in the first characters of a block that waits is,
  // while it has none there.
  static constexpr std::size_t kNotHeld = static_cast<std::size_t>(-1);

  // What the text of the block in hand ends with, for where it may be
  // carried on in another.
  enum class Ending : std::uint8_t {
    kWord,      // Anything else.
    kSpace,     // A space or a tab, as written.
    kLineEnd,   // A line feed.
    kStop,      // A full stop, a question or an exclamation mark, and what closes after it.
    kWideStop,  // One of Chinese and Japanese, and what closes after it.
  };

  // A picture of the document, as it is written.
  struct HeldPicture {
    std::uint16_t number = kSegmentNoPicture;
    StyleLength width;
    StyleLength height;
    std::array<char, kSegmentMostName> alt{};
    std::size_t altFill = 0;
  };

  // What is in hand of the chapter being imported: begun again, all of
  // it, with each chapter.
  struct Hand {
    std::array<std::uint32_t, kImportLeftOutKinds> leftOut{};
    std::uint32_t dropped = 0;

    // The block in hand, as the writer has it.
    bool inBlock = false;                // The writer has a block begun.
    bool atStart = true;                 // Nothing has been written of the block's line yet.
    bool fresh = true;                   // Nothing has been written of the block yet.
    bool spaced = false;                 // White space has been met that may become a space,
    RunStyle spaceStyle;                 // set as this.
    RunStyle run;                        // How the writer was last told text is set.
    std::uint16_t size = 1000;           // The block's size, which a run's is so much of.
    std::array<char, kMostHeld> held{};  // White space as written, not yet known to be kept.
    std::size_t heldFill = 0;
    std::uint32_t heldOver = 0;  // How much more there was no room to hold.
    // One more than the number the writer gives each of the StyleStack's
    // languages; nothing for one not asked for yet.
    std::array<std::uint8_t, StyleStack::kMaxLanguages + 1> languages{};

    // Where the last tag began, and the last before the block in hand.
    std::uint32_t tag = 0;
    std::uint32_t began = 0;

    // The block that waits.
    Waiting waiting = Waiting::kNothing;
    BlockRecord record;
    std::array<char, kMostFirst> first{};  // Its first characters,
    std::size_t firstFill = 0;
    unsigned firstCount = 0;    // how many they are,
    bool firstLetter = false;   // whether the last of them is a letter,
    RunStyle firstRun;          // and how they are set;
    bool firstPicture = false;  // or a picture is its first, which is this.
    HeldPicture picture;

    std::uint32_t pictures = 0;         // Pictures written,
    std::uint32_t picturesUnknown = 0;  // of them none of the book's,
    std::uint32_t picturesAlone = 0;    // and standing by themselves.

    // The last block written was in a cell, of this row of this outermost
    // table; and the blocks that began that row and that table.
    bool inCell = false;
    std::uint16_t cellTable = 0;
    std::uint16_t cellRow = 0;
    std::uint32_t rowFirst = 0;
    std::uint32_t tableFirst = 0;

    // The link in hand: an `a` with an `href`, open in the document (its
    // fields by their sizes, so that they leave no room between them).
    std::uint32_t linkDepth = 0;  // Elements open inside it.
    // Where it begins and ends among the first characters of the block that
    // waits, held: before so many of their bytes and after so many, or for
    // a picture held, 0 and 1.
    std::size_t linkFrom = kNotHeld;
    std::size_t linkTo = kNotHeld;
    std::size_t linkPlaceFill = 0;   // How long the name of the place it leads to is.
    std::uint32_t links = 0;         // Links begun in the writer,
    std::uint32_t linksToNotes = 0;  // of them notes' references,
    std::uint32_t linksOutside = 0;  // and out of the book.
    std::uint16_t linkChapter = 0;   // The chapter it leads to.
    bool linkOpen = false;
    bool linkOutside = false;                        // It leads out of the book;
    bool linkNote = false;                           // or to a note, whatever its text.
    bool linkWritten = false;                        // The writer has it begun, in the block in hand.
    bool linkRaised = false;                         // Its first text, held, is set raised.
    std::array<char, kSegmentMostName> linkPlace{};  // The name of the place it leads to.
    // How many columns the table's first row reaches so far, and whether
    // that row is over.
    std::uint8_t firstRowColumns = 0;
    bool firstRowOver = false;

    // What the block in hand's text ends with, whether an id has been put
    // at its end since, and how many blocks have carried on another.
    Ending ending = Ending::kWord;
    bool anchored = false;
    std::uint32_t carried = 0;
  };

  void OnStartElement(std::string_view name, const XmlAttributes& attributes) noexcept override;
  void OnEndElement(std::string_view name) noexcept override;
  void OnText(std::string_view text) noexcept override;
  void OnEntity(std::string_view name) noexcept override;

  // What DocumentBlocks said of a call, done to the segment: a block
  // ended; one began.
  void Ended() noexcept;
  void Began() noexcept;
  // Text of the document, as the parser gives it: composed (MarkComposer),
  // and then told.
  void Tell(std::string_view text) noexcept;
  // What the composer holds back, told: before an element begins or ends,
  // and at the document's end, nothing being composed across them.
  void LetGo() noexcept;
  // Text of the document, composed.
  void Told(std::string_view text) noexcept;
  // Text that is part of a block, where white space is combined and where
  // it is as written.
  void Collapsed(std::string_view text) noexcept;
  void AsWritten(std::string_view text) noexcept;
  // White space as written, before a block's first text: held.
  void Hold(char blank) noexcept;
  // Text of the block in hand, set as `run`, with what waited to be
  // written before it; and the text alone, to the writer or to the block
  // that waits.
  void Put(const RunStyle& run, std::string_view text) noexcept;
  // `content` is false for white space that waited to be written, which
  // begins no link.
  void Write(const RunStyle& run, std::string_view text, bool content) noexcept;
  // A picture of the document, with what its element comes to.
  void PutPicture(std::string_view name, const XmlAttributes& attributes, const ElementStyle& said) noexcept;
  // A picture written: in a line, or standing by itself.
  void WritePicture(const HeldPicture& picture, std::uint16_t bits) noexcept;
  // An `a` opened, which is a link if it has an `href`; the link's element
  // closed.
  void OpenLink(const XmlAttributes& attributes) noexcept;
  void CloseLink() noexcept;
  // The link in hand begun in the writer, before what is written next,
  // unless it is already: `raised` if the first of its text is set
  // raised. And begun, or ended, in the writer as it is.
  void StartLink(bool raised) noexcept;
  void WriteLinkStart(bool raised) noexcept;
  void WriteLinkEnd() noexcept;
  // The block in hand is a rule.
  bool InRule() const noexcept { return hand_.inBlock && hand_.record.kind == BlockKind::kRule; }
  // Whether the block in hand is to be carried on in another before a
  // character of so many bytes that would be written `at` so many
  // characters into it, or in place of the space that waits to be
  // written; and how much of `text` is written before it is carried on,
  // which is all of it where it is not, the ending noted as it goes.
  bool CarryBefore(std::uint32_t character, std::size_t bytes, std::uint32_t at) const noexcept;
  bool CarryAtSpace() const noexcept;
  std::size_t CarryWithin(std::string_view text) noexcept;
  // Ends the block in hand as carried on, and begins the one that carries it on.
  void Carry() noexcept;
  // The block that waits is begun in the writer, with so many of its
  // first characters dropped, and what it waited with is written.
  // `alone` is for a block that waited for whether it is nothing but a
  // picture, and is.
  void Settle(unsigned dropped, bool letter, bool alone = false) noexcept;
  void SettleFloated() noexcept;
  BlockStyle StyleOf(const BlockRecord& record, unsigned dropped) const noexcept;
  // How text is set, with the StyleStack's number for its language; and
  // a style item written for it, with the writer's.
  RunStyle RunOf(const TextStyle& text) const noexcept;
  bool Emit(const RunStyle& run) noexcept;
  // The writer said how something went.
  bool Wrote(SegmentStatus status) noexcept;
  bool End(ImportStatus status) noexcept;
  bool StepSheets() noexcept;
  bool StepOpen() noexcept;
  bool StepDocument() noexcept;
  bool StepEndBlocks() noexcept;
  bool StepSizes() noexcept;
  bool StepFinish() noexcept;
  void Refuse(ImportReason reason) noexcept;

  std::span<char> path_;
  std::size_t pathLength_ = 0;
  std::span<char> picturePath_;  // Where the path of a picture is worked out.
  BookPictures* pictures_ = nullptr;
  core::PictureSizer* sizer_ = nullptr;
  const BookChapters* chapters_ = nullptr;
  std::size_t sizing_ = 0;   // Which of the writer's pictures is being sized,
  bool sizerBegun_ = false;  // and whether its file is open.
  std::uint32_t picturesSized_ = 0;
  CssCascade cascade_;
  DocumentBlocks blocks_;
  MarkComposer composer_;
  SegmentWriter writer_;

  ChapterDocument* document_ = nullptr;
  DocumentSheets* sheets_ = nullptr;
  XmlParser* parser_ = nullptr;
  core::BlockFile* file_ = nullptr;
  std::uint32_t offset_ = 0;

  Stage stage_ = Stage::kIdle;
  std::uint32_t began_ = 0;   // When Begin() was, for the trace.
  bool sheetsBegun_ = false;  // The document has been opened for its head.
  ImportStatus status_ = ImportStatus::kMisused;
  ImportReason reason_ = ImportReason::kNone;
  ChapterState state_ = ChapterState::kWhole;
  BundleChapter chapter_;
  std::array<char, kSegmentMostLanguage> bookLanguage_{};
  std::size_t bookLanguageLength_ = 0;
  Hand hand_;
};

}  // namespace bn::epub

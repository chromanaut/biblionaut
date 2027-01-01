#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <utility>

#include "core/block_file.h"
#include "core/picture_size.h"
#include "core/work_slice.h"
#include "epub/book_path.h"
#include "epub/bundle.h"
#include "epub/css_rules.h"
#include "epub/document_blocks.h"
#include "epub/document_names.h"
#include "epub/document_sheets.h"
#include "epub/import_reason.h"
#include "epub/import_sources.h"
#include "epub/mark_composer.h"
#include "epub/segment.h"
#include "epub/style_stack.h"
#include "epub/text_caser.h"
#include "epub/xml.h"
#ifdef BN_IMPORT_JOBS
#include "epub/xml_jobs.h"
#endif

// Importing a chapter: the importer turns a document of a book into a chapter's
// segment (segment.h) at the end of the book's bundle.
//
// The importer normally opens the document twice. First a DocumentSheets
// reads its head, to find the style sheets the document requests. Then the
// importer reads all of it, with a cascade over those sheets and a
// DocumentBlocks, which reports where each block of text begins and ends and
// what record it has. The importer passes what they report, together with the
// text, to a SegmentWriter. Where DocumentBlocks needs a second walk through
// the document, to number the items of a reversed list from their count
// (DocumentBlocks::NeedsAgain()), the importer reads all of the document a
// second time, and the writer writes the segment again from its start.
//
// How the importer handles the text:
//
//   - White space (a space, a tab, a line feed, a carriage return) collapses as
//     CSS specifies: any run of it within a block becomes one space, and the
//     importer keeps none at a block's start, at its end, or on either side of
//     a line end. The importer writes the space only when something follows it
//     on its line, and assigns it the style of the first white-space character
//     in the run it stands for.
//   - Where white space is preserved (`pre`), the importer keeps the text as it
//     is, except for the white space before a block's first text. Of that white
//     space, it keeps only what follows the last line end, at most kMostHeld
//     bytes, and assigns it the style of the text. White space that the
//     importer keeps counts as something written, for the rule above: collapsed
//     white space beside it becomes a space.
//   - `br` becomes a line feed in the text. As in CSS, a line feed that ends a
//     block's text ends the block's last line and does not add another.
//   - A character written by its HTML name (`&nbsp;`) becomes that
//     character (html_entities.h). The importer drops a name that names no
//     character, and counts it.
//   - The importer composes each letter with the marks that follow it, where
//     Unicode has one character for them (MarkComposer).
//   - Nothing else changes: a soft hyphen stays.
//   - The importer continues a paragraph longer than a block may be
//     (kSegmentMostBlockCharacters) in another block, and that block in
//     another, for as long as the paragraph lasts. Each block after the first
//     records that it continues the one before (kBreakCarriesOn), and the end
//     of the block before records that too. Each has the paragraph's record,
//     except for what only its first block has: an indent, the space above, a
//     page break before, a marker and a drop cap. The importer cuts the
//     paragraph as near the limit as the text allows, where someone reading the
//     book is least likely to notice the cut: after a line end or the end of a
//     sentence, once the block is within kCarryNear characters of the limit; at
//     a space, once the block is within kCarrySoon characters, and then it
//     drops the space; and in text with no such place, between two characters.
//     Wherever it cuts, it leaves room in the block for a line end after its
//     text. A sentence ends at a full stop, a question mark or an exclamation
//     mark, followed by any closing quotation marks and brackets, and then a
//     space. A sentence also ends at a Chinese or Japanese full stop, question
//     mark or exclamation mark, followed by any closing marks, with no space.
//     The importer cuts text whose white space is preserved (`pre`) at a line
//     end or a space. It cuts inside a link, or where an id has been placed
//     since the last text, only where nothing else will do: the link ends with
//     the block, as every link does, and the id stays at the end of the block
//     before. A block in a table's cell continues in the same cell.
//
// How the importer handles everything else:
//
//   - The importer writes the style of a run of text wherever it changes. It
//     writes the run's size as a fraction of its block's size. It writes the
//     run's language as the book's own where the run's tag matches the tag that
//     the caller passes for the book, ignoring case. The writer numbers the
//     chapter's languages in the order in which the importer first writes text
//     in each. A bit of a run's style counts as the book's only where the bit
//     is set and one of the book's sheets set it. The importer records nothing
//     where a sheet states what text is not (a paragraph that is not bold, a
//     heading that is not bold). So text that an element made bold and the
//     book made plain is plain text, and nothing records that the book made it
//     plain.
//   - The `id` of any element, and the `name` of an `a` that has no `id`,
//     becomes an anchor where the element opens. The importer places it before
//     white space that has not yet become a space or that the importer holds,
//     and at the start of a block whose first characters may still turn out to
//     be a drop cap.
//   - A rule (`hr`) has no content: the importer drops anything a document
//     writes inside one.
//   - A picture is an `img`, which names its file in `src`, or an SVG `image`,
//     which names it in `href` with or without a prefix (`xlink:href`). The
//     importer writes the picture with its number among the book's pictures,
//     which the caller's BookPictures returns for the file's path in the book
//     (book_path.h). It also writes the picture's alternative text (`alt`, at
//     most kSegmentMostName bytes, ending at a character boundary), and the
//     width and height that the picture declares. It reads those from the
//     book's sheets or the element's `style` where they set them, and otherwise
//     from the `width` and `height` attributes, where a number is CSS pixels,
//     with or without `px` or `%` after it. The importer writes a picture whose
//     file the book does not have, or whose file the book's package does not
//     list as a picture, as one the book does not have.
//   - Once it finishes the document, the importer reads from its file the size
//     in pixels of each picture that the chapter shows: the caller's
//     BookPictures opens the file, and the caller's PictureSizer reads the
//     size. A picture whose file cannot be opened, whose size cannot be read,
//     or which is wider or taller than 65,535 pixels, has no size in the
//     chapter's directory.
//   - A paragraph block that has nothing in it but one picture is a picture
//     that stands alone: the block is of the picture kind, and its picture is
//     not inline. White space and ids before and after the picture do not
//     change that; text or a second picture do. A heading that holds nothing
//     but a picture is such a block too. A list item or a table cell that
//     holds nothing but a picture keeps its kind, and its picture is inline.
//     An id after the picture in such a block is at the block's start.
//   - A picture that is alone on a line of a paragraph or a heading is a
//     picture that stands alone too, in a block of its own: one with the
//     block's start or a line end before it, and a line end or the block's
//     end after it, in no table cell. The text before it ends its block with
//     its line end, and the line end after the picture is not written. What
//     follows is a block of the kind the element has, without what only an
//     element's first block has: the space before it, the page break before
//     it, its marker and its indent. The picture's block is without them too,
//     unless it is the element's first. A picture that a link holds is left
//     in its line, unless it begins its block.
//   - A link is an `a` with an `href`, with or without a prefix (`xlink:href`).
//     The importer writes its text between a link start and a link end
//     (segment.h). The link begins at the first text or picture in the element,
//     so white space before that is outside it. It ends where the element ends,
//     or where the block it began in ends, if that comes first. So the importer
//     writes everything for a link once, from the bytes of the document that
//     define the link, and those bytes bound what any step writes for it. A
//     link inside another link is not a link. A link leads to the chapter that
//     the caller's BookChapters returns for the file's path in the book, and to
//     the place in that chapter that its fragment names, at most
//     kSegmentMostName bytes. A reference that names no file leads to the
//     document itself. A link to anything that is not a chapter of the book
//     leads out of the book. So does a link to the document itself where the
//     ZIP file names the document in a form that no reference resolves to (with
//     a leading '/'). The importer distinguishes explicit note references
//     (`epub:type="noteref"`, `role="doc-noteref"`) from those inferred from
//     raised text or a non-linear target. An explicit backlink (`epub:type`
//     with `backlink` or `role` with `doc-backlink`) takes precedence.
//   - A block inside a note records kBreakNote. The first block of each
//     marked container also records kBreakNoteStart (document_blocks.h).
//   - Drop caps. In a block whose first letter has its own style
//     (document_blocks.h), the importer writes that letter as a run in that
//     style, together with the one or two quotation marks before the letter if
//     they have the same style as the letter. If the rule floats the letter,
//     the block records how many characters that is (kBreakDropped). A block
//     that begins with floated text records the count too, if the floated text
//     is at most one letter with one or two quotation marks before it, all
//     styled alike, or one picture whose `alt` is at most kMostFirst bytes. The
//     importer treats a block that has both in this second way, and not by its
//     first letter's rule. A letter here is one of the Latin, Greek or Cyrillic
//     alphabets (U+0041 to U+024F, U+0370 to U+052F and U+1E00 to U+1FFF,
//     excluding the signs among them), and for a first letter's style, a digit
//     as well.
//   - A drop cap that is a picture in a floated block of its own, before the
//     paragraph (`<div class="figleft"><img alt="A"/></div><p>LICE was`). A
//     picture that stands alone in a block inside a floated block element, and
//     in no table cell and no link, may be one if its `alt` is one letter, with
//     or without one or two quotation marks before it: the letter that the
//     picture stands for. The importer holds such a picture until the next
//     block begins. If text begins that block, and the block is a paragraph
//     that is not floated, is in no cell and has no drop cap of its own (no
//     first-letter style and no floated text at its start), the picture is the
//     paragraph's first character and its drop cap: the paragraph begins where
//     the picture's block began, and nothing else of the picture's block is
//     kept. Otherwise the importer writes the picture as the block it was,
//     before the next block. An id between the two blocks is at the start of
//     whichever block the importer writes next.
//
// A block's place in the document is where the last tag before its first text
// began, whether that tag opens or closes an element. For a block that an `hr`,
// a `br` or an `img` begins, it is that element's own tag.
//
// If a document fails partway through, because it is not XML from there on or
// the importer cannot read it from the book, the chapter is cut short. The
// importer keeps what came before the failure, as far as the parser reported
// it; the parser reads a document a piece at a time. If the importer could read
// none of the document, it refuses the chapter. If the source failed while
// reading the names, the importer can keep only a chapter that ends at the
// same read failure. Names beyond that point may change which rules apply.
//
// The chapter's record counts as left out what the writer could not keep, a
// character name that names no character, white space that there was no room to
// hold, and what the StyleStack and the cascade dropped for being nested too
// deeply or for being one language too many.

namespace bn::epub {

// The state of a chapter's import.
enum class ImportStatus : std::uint8_t {
  kOk = 0,       // Nothing has failed so far; at the end, the caller commits Chapter().
  kStoreFailed,  // Storage failed while the importer wrote the bundle.
  kTooBig,       // The segment would not fit in a file.
  kMisused,      // The memory had the wrong size, or a call came out of turn.
};

// "ok", "store failed", "too big", "misused".
const char* ImportStatusName(ImportStatus status) noexcept;

// What the importer could not import as written, besides what the writer and
// the StyleStack count.
enum class ImportLeftOut : std::uint8_t {
  kEntity,  // A character written as a name that HTML does not define.
  kHeld,    // White space as written before a block's first text that there was no room to hold.
};

inline constexpr std::size_t kImportLeftOutKinds = 2;

// The versions of the import rules, which a bundle's header page records
// (BundleBook). A change that can move text within a paragraph, or change which
// paragraphs there are, raises the first. A change that improves importing
// without moving any text raises the second. The book viewer rebuilds a bundle
// that records another value of either, so that every chapter of a book is
// imported under the same rules. The second was 2 when pictures were written
// with their numbers and their declared sizes, and a block of one picture as a
// picture that stands alone; 3 when a picture's size in pixels was read from
// its file; 4 when a block in a table's cell recorded where the cell is in its
// table; 5 when a rule recorded whether the book shows it as a line
// (kBreakRuleLine); 6 when a block in a cell recorded how far back its row and
// its table begin (kBlockTableStart); 7 when links were written; 8 when a block
// in a cell recorded how many columns its table's first row reaches; 9 when a
// table's columns were measured and written for the pager to share out; 10 when
// a chapter whose media type is written another way, or not at all, was
// imported (epub/package.h, MediaTypeOf()); 11 when a book whose nav gave no
// entry recorded the entries of its NCX (epub/toc.h); 12 when the items of a
// reversed list counted down (`<ol reversed>`); 13 when a block that is a
// note's text recorded so (kBreakNote); 14 when a style item recorded the space
// that CSS `letter-spacing` adds after each character
// (RunStyle::letterSpacing); 15 when the ornaments that a block begins with,
// such as a row of asterisks, had none of that space; 16 when a
// block records that it is kept with the block before it
// (kBreakKeepWithPrevious), and since the style stack and DocumentBlocks
// compute as CSS does the baseline of text inside a raised or lowered element,
// the lines of a header cell, the indent of what is in a table, the height of
// an empty element that has it in percent, and the sides of the blocks inside a
// centered element; 17 when the importer recorded note boundaries and
// distinguished explicit note references and backlinks from inferred notes; 18
// when it kept the names of font families, to select embedded fonts; 19 when the
// package reader found the cover by its path or by its name in a book that names
// it in no other way (epub/package.h, kCoverRules). It is 20 since CssFamilyKey()
// uses core::TextHash() (epub/css.h).
// The first was 2 when a paragraph longer than a block may be
// was continued in blocks after it; 3 when a letter and the marks after it were
// composed (epub/mark_composer.h); 4 when a quotation (`q`) had the quotation
// marks that CSS generates for it (epub/quote_marks.h); 5 when the text, line
// ends and rules inside a drawing (`svg`) were left out
// (epub/document_blocks.h); 6 when CSS `white-space` decided which text keeps
// its white space or its line ends (epub/style_stack.h); 7 when a floated
// picture that stands for a paragraph's first letter became that paragraph's
// drop cap; 8 when a picture that is alone on its line, or alone in a heading,
// became a block of its own; 9 when a `wbr` was a place where a line may end,
// each option of a `select` a block, and an empty item of a list a block
// (epub/document_blocks.h); 10 when `position: relative` raised or lowered
// text, as normalize.css does a `sup` and a `sub` (epub/style_stack.h); 11 when
// the importer wrote text in the case that CSS `text-transform` asks for
// (epub/text_caser.h); 12 when a path named a file whose name differs from it
// only in the case of ASCII letters (epub/book_path.h, PathHash()), so that the
// importer found style sheets it did not find before, and a sheet can hide
// paragraphs and change their text; 13 when a chapter of a book whose rules are
// more than the table holds had the rules that it can use
// (epub/document_names.h), which can do the same; 14 when the parser began
// repairing the mistakes of a chapter's XHTML (epub/xml_repair.h); 15 when the
// importer began leaving out text positioned far off the page; 16 when the
// importer read `:first-child` in a sheet and the declarations after a comment
// in a `style` attribute (epub/css.h), either of which can hide paragraphs and
// change their text. It is 17 since the importer leaves out the text and the
// pictures that a book hides with `visibility`, `opacity`, or a font size of
// zero (epub/style_stack.h).
inline constexpr std::uint16_t kImportTextRules = 17;
inline constexpr std::uint16_t kImportVersion = 20;

// The record of a document of the spine that the importer does not import at
// all, from its entry in the bundle's table. A document whose file the book
// does not have is refused, and one that is not a text document is marked as no
// document. Returns true for such a document, and sets `chapter` to the record
// for the caller to commit. Returns false for a document that the caller is to
// import.
[[nodiscard]] bool ChapterWithoutDocument(const BundleFile& file, BundleChapter& chapter) noexcept;

// How much of a chapter to import where the reader waits for a page of it, and
// not for all of it (ChapterImporter::StopAfter()).
struct ChapterStart {
  // How many characters to import from the place that the reader goes to: enough
  // for the page there. 0 asks for the whole chapter.
  std::uint32_t characters = 0;
  // The document's length, as its entry in the bundle's table records it.
  std::uint32_t documentBytes = 0;
  // The id that marks the place, or nothing for the chapter's beginning.
  std::string_view id;
};

// Imports one chapter.
//
//   Begin(document, sheets, parser, file, bundle.DataEnd(), language,
//         pictures, sizer, chapters)
//   StopAfter(start), where the start of the chapter is enough
//   Step() until it returns false
//   bundle.Commit(chapter, importer.Chapter())
//
// The sheet finder belongs to the book: it keeps what it has read of the book's
// sheets from one chapter to the next, so the caller calls its BeginBook(),
// once for each book. The parser is the one with which the finder reads heads.
// The pictures also belong to the book, and may be null: every picture is then
// one the book does not have. The sizer reads a picture's size from its file,
// and may also be null: the importer then reads no size. The chapters belong to
// the book, and may be null: every link then leads out of the book.
// epub/import_sources.h declares the document, the pictures and the chapters.
//
// The caller provides the importer's memory: kWorkBytes, and kCharacterSetBytes
// more if the segment writer is to keep which characters the text uses
// (SegmentWriter). None of it grows with the chapter or with a paragraph.
//
// Where the table has no room for all of the book's rules, the importer reads
// the document once more, before its sheets, for the names that it uses
// (DocumentNames). It then has the finder read the sheets that the document
// requests again, and keep only the rules that those names can match
// (DocumentSheets::Begin()). So the chapter is the one that a table with room
// for every rule would give, unless even the rules that it can use do not fit.
// The importer does the same from the start for each chapter of the book after
// that one.
//
// One Step() does one of these things, never two: it opens the document, runs
// one step of the sheet finder, or has the parser read one piece of the
// document. So it reads at most kMostBytesPerStep bytes of the book. Once the
// document is finished, a step opens one picture's file or runs one step of the
// sizer, and reads at most what the sizer's MostBytesPerStep() returns. A step
// writes at most kMostPagesPerStep pages of the bundle, for these reasons. In
// one step, the parser reports one piece of the document, 1,024 bytes, and the
// one tag that an earlier piece began and this piece finishes
// (XmlParser::Step()). A block can begin every three bytes of that text
// (`<hr/>a` is two blocks), which makes about 170 pairs of a rule and a
// one-character block. With the longest records that a rule and a block
// without outer markers may have, each pair occupies about 210 bytes of the
// segment. The items that opened before the step can give the step's first
// block three outer markers, 33 bytes. Each other outer marker comes from the
// start tag of an item that opens in the step, at least three bytes of the
// document (`<b>`, where a style sheet makes `b` a list item), and each empty
// item from an empty element of at least four (`<b/>`): both add fewer bytes of
// the segment for each byte of the document than a rule and a character do. The
// writer writes the blocks' records in the index into the segment a page at a
// time, when a page holds 256 of them, and the step can complete two such
// pages, of 4 KB each. An id in the step can complete a page of ids that
// earlier steps filled, 4 KB more. A step continues a paragraph in another
// block at most once, because it writes far less text than a block holds before
// the importer cuts it; continuing it writes a block end, a link end, a block
// head and a style item. A table that was open when the step began can end in
// the step, with a page of its columns of at most 68 bytes. Any other table
// that the step ends also began in the step, and its block and its page use
// fewer bytes of the segment than a rule and a character do, from more bytes of
// the document. In all, the step writes under 49 KB. The writer writes a page
// when the page is full, so, counting what the step before left of a page, a
// step writes at most thirteen pages. (chapter_import.cpp computes these figures
// from the sizes of the segment's records, and the build fails if they exceed
// the bound.)
//
// A step's processor time depends mostly on the number of elements the
// parser reports, and much less on the amount of text. So the importer
// limits each step to kMostTagsPerStep tags, counting each start tag and
// each end tag, and the parser resumes the rest of the piece at the next
// step. A step reports one tag more when it pauses at an empty-element tag
// such as <br/>. Without the limit, one piece could start a few hundred
// elements in a single step.
//
// The parser reports the document in batches (epub/xml.h), which it keeps in the
// sheet finder's memory for `<style>` text (DocumentSheets::SpareMemory()): the
// finder has finished with the document by then.
//
// An element of a book made to be slow can cost the cascade a thousand times
// what one of a real book does: hundreds of rules can each search long
// attributes, which the document type can declare for every element at once. So
// a step also ends after the tag with which the cascade's work in the step, as
// CssCascade::Work() counts it, reaches kCascadeWorkPerStep, and the next step
// goes on with the rest of the batch and reads nothing. The work of a step
// is therefore less than kCascadeWorkPerStep and the CssCascade::MostWorkFor()
// of one element, most of which CssCascade::kMostTestWork limits.
//
// Used by one task.
class ChapterImporter final : private XmlHandler {
 public:
  // How many open elements are kept.
  static constexpr std::size_t kLevels = 32;
  static constexpr std::size_t kCascadeBytes = 2048;
  static constexpr std::size_t kBlocksBytes = StyleStack::kLanguagesBytes + (kLevels * DocumentBlocks::kLevelBytes);
  // The memory the caller must provide: for the segment writer, the cascade,
  // the blocks, the document's path, and the path that a picture or a link in
  // the document names.
  static constexpr std::size_t kWorkBytes =
      kSegmentWriterBytes + kCascadeBytes + kBlocksBytes + kMaxBookPath + kMaxBookPath;
  // The most preserved white space that the importer holds before a block's
  // first text, until that text arrives.
  static constexpr std::size_t kMostHeld = 64;
  // The room for the first characters that a block holds while it waits to
  // learn whether it begins with a drop cap; and the longest alternative text
  // of a picture that may be a drop cap.
  static constexpr std::size_t kMostFirst = 64;
  static constexpr std::size_t kMostBytesPerStep = DocumentSheets::kMostBytesPerStep;
  static constexpr std::size_t kMostPagesPerStep = 13;
  static constexpr std::size_t kMostTagsPerStep = 16;
  // Forty times the most work that a step does for any book in corpus/, so that
  // it ends no step of an ordinary book.
  static constexpr std::uint64_t kCascadeWorkPerStep = 100000;
  // How near the most characters a block may have (kSegmentMostBlockCharacters)
  // a paragraph is carried on in another block: after a line end or a
  // sentence's end from this many short of it, which in prose is a few
  // sentences, so that a paragraph shorter than the most by more than that
  // is cut only where one is so long that a sentence ends nowhere in it; and
  // at any space from this many short.
  static constexpr std::uint32_t kCarryNear = 512;
  static constexpr std::uint32_t kCarrySoon = 256;
  // The importer stops at a chapter's start (StopAfter()) only where it leaves
  // at least this much of the document, which an X4 takes about a quarter of a
  // second to import (calculated: 14 ms for each KB of a typical document).
  // Where less is left, it is not worth importing the start a second time with
  // the whole chapter.
  static constexpr std::uint32_t kStartLeavesBytes = 16384;

  // `rules` is the table that the book's sheets are read into. `work` is
  // kWorkBytes of memory that begin at a multiple of four. `characters` is
  // kCharacterSetBytes in which the writer keeps the characters that the text
  // uses, or is empty. The caller owns all three, and keeps them alive and
  // untouched for as long as the importer is in use.
  ChapterImporter(const CssRules& rules, std::span<std::uint8_t> work,
                  std::span<std::uint8_t> characters = {}) noexcept;

  ChapterImporter(const ChapterImporter&) = delete;
  ChapterImporter& operator=(const ChapterImporter&) = delete;
  ~ChapterImporter() = default;

  // Prepares to import `document` into a segment at `offset` of `file`, which
  // is where the bundle's segments end. `sheets` finds the document's style
  // sheets and reads them into the table that the importer was constructed
  // with, and `parser` reads the document. The caller owns them all, and they
  // stay in use until the import is over. `language` is the tag of the book's
  // own language, as its package gave it, and may be empty; the importer copies
  // it. `pictures` reports which of the book's pictures a file is and opens it,
  // and `sizer` reads its size. `chapters` reports which chapter of the book a
  // file is, for links. Any of these three may be null. Begin() reads and
  // writes nothing.
  [[nodiscard]] ImportStatus Begin(ChapterDocument& document, DocumentSheets& sheets, XmlParser& parser,
                                   core::BlockFile& file, std::uint32_t offset, std::string_view language,
                                   BookPictures* pictures, core::PictureSizer* sizer,
                                   const BookChapters* chapters) noexcept;

  // Asks for the start of the chapter only. The importer then stops at the end
  // of the first block by which it has imported `start.characters` characters
  // from the place that `start` names, and the chapter's record is kStarted.
  // The segment's blocks are the first blocks of the whole chapter, with the
  // same places. The importer goes on to the chapter's end instead where the
  // start would not serve the reader:
  //
  //   - The document does not have the id, or has too little text after the
  //     place.
  //   - The document has less than kStartLeavesBytes left, or less than the
  //     importer has read of it, which it would have to read again.
  //   - The block is in a table's cell, because the pager needs the whole
  //     table. The importer stops after the table.
  //   - The document has a reversed list with no `start` before that block, or
  //     a list of its names that the card or the ZIP file cut short: the start
  //     could differ from the whole chapter.
  //
  // Call it after Begin(), or between two steps of an import that was to be of
  // the whole chapter. The importer looks for the id from there on. It keeps
  // the id as a view, which must stay valid until the import is over.
  void StopAfter(const ChapterStart& start) noexcept;

  // Does the next piece of work. Returns true if there is more to do, and false
  // once the import is over: Status() then reports how it ended, and if that is
  // kOk, Chapter() is the chapter's record.
  [[nodiscard]] bool Step(const core::Deadline* deadline = nullptr) noexcept;
  ImportStatus Status() const noexcept { return status_; }

#ifdef BN_IMPORT_JOBS
  // Only the content pass can read ahead. Other passes share the ZIP window.
  void UseJobs(XmlJobs* jobs) noexcept { jobs_ = jobs; }
  bool ReadingText() const noexcept { return stage_ == Stage::kDocument; }
#endif

  // Yield after parsing a batch, before delivering its events.
  void SplitBatches() noexcept { splitBatches_ = true; }

  // A caller that passed no sizer can supply one once the document has
  // ended, before the next Step() would skip its pictures. The sizer can
  // then use the parser's scratch memory until the next document.
  bool NeedsPictureSizer() const noexcept {
    return stage_ == Stage::kSizes && pictures_ != nullptr && sizer_ == nullptr && writer_.Pictures() != 0;
  }
  void UsePictureSizer(core::PictureSizer& sizer) noexcept {
    if (NeedsPictureSizer()) {
      sizer_ = &sizer;
    }
  }

  // The chapter's record, for the caller to commit: whole, cut short or
  // refused, with the reason, or started (StopAfter()).
  const BundleChapter& Chapter() const noexcept { return chapter_; }
  ImportReason Reason() const noexcept { return reason_; }

  // The path of the document in the book, once it has been opened.
  std::string_view Path() const noexcept { return {path_.data(), pathLength_}; }
  // What the importer could not import as written, by kind.
  std::uint32_t LeftOut(ImportLeftOut kind) const noexcept { return hand_.leftOut[std::to_underlying(kind)]; }
  // What finds the chapter's blocks, and the writer that holds the blocks so
  // far: for their counts.
  const DocumentBlocks& Blocks() const noexcept { return blocks_; }
  const SegmentWriter& Writer() const noexcept { return writer_; }
  // Blocks that record a drop cap at their start.
  std::uint32_t Dropped() const noexcept { return hand_.dropped; }
  // Pictures written: all of them, those that are not the book's, and those
  // that stand alone.
  std::uint32_t PicturesWritten() const noexcept { return hand_.pictures; }
  std::uint32_t PicturesUnknown() const noexcept { return hand_.picturesUnknown; }
  std::uint32_t PicturesAlone() const noexcept { return hand_.picturesAlone; }
  // Of the chapter's pictures, up to as many as its directory has room for,
  // those whose size the importer read.
  std::uint32_t PicturesSized() const noexcept { return picturesSized_; }
  // Elements the cascade could not keep because they were nested too deeply.
  std::uint32_t CascadeTooDeep() const noexcept { return cascade_.TooDeep(); }
  // Elements with more tests of their attributes than CssCascade::kMostTestWork
  // allows.
  std::uint32_t CascadeTooManyTests() const noexcept { return cascade_.TooManyTests(); }
  // The work of the cascade in the last step, and the most for one element since
  // the importer opened the document, as CssCascade::Work() counts it.
  std::uint64_t CascadeWorkOfStep() const noexcept { return stepWork_; }
  std::uint64_t MostCascadeWork() const noexcept { return cascade_.MostWork(); }
  // Links written, counting each link once for each time the importer began it;
  // and of those, the note references and the links out of the book.
  std::uint32_t LinksWritten() const noexcept { return hand_.links; }
  std::uint32_t LinksToNotes() const noexcept { return hand_.linksToNotes; }
  std::uint32_t LinksOutside() const noexcept { return hand_.linksOutside; }
  // Blocks that continue the block before, because a paragraph was too long for
  // one block.
  std::uint32_t CarriedOn() const noexcept { return hand_.carried; }
  // Whether the importer read the document a second time, to number the items
  // of a reversed list from their count.
  bool ReadAgain() const noexcept { return readAgain_; }
  // Whether the importer kept only the rules that the document can use, because
  // the table had no room for all of the book's; and how many rules the table
  // had no room for even so, which count among what was left out of the chapter.
  bool ChoseRules() const noexcept { return namesRead_; }
  std::uint32_t RulesLeftOut() const noexcept { return rulesLeftOut_; }

 private:
  enum class Stage : std::uint8_t {
    kIdle,
    kSheets,     // Finding the document's sheets.
    kNames,      // Reading the document for the names that it uses, before its sheets are found again.
    kOpen,       // Opening the document again, to read all of it.
    kDocument,   // Reading the document.
    kEndBlocks,  // Ending the blocks: the writer's last pages.
    kSizes,      // Reading the pictures' sizes.
    kFinish,     // Writing the directory.
    kDone,
  };
  // What the importer waits for before it writes what it holds. It waits for
  // one thing at a time, and holds either the characters or the one picture
  // that the wait is about.
  enum class Waiting : std::uint8_t {
    // For nothing: it holds neither characters nor a picture.
    kNothing,
    // In a block that DocumentBlocks has begun and the writer has not. The
    // importer holds what it has met of the block so far, and waits for:
    kLetter,   // the first letter, which has its own style;
    kFloated,  // the end of the floated text that the block begins with;
    kAlone,    // anything besides one picture, in a paragraph or a heading.
    // Between two blocks: for the next block to begin. The importer holds the
    // picture that was all of the block before, and that may be the drop cap
    // of the next.
    kNextBlock,
    // In a block that the writer has begun: for what follows a picture that
    // begins a line, after the block's first. The picture is a block of its
    // own if it is alone on the line.
    kRestOfLine,
  };

  // The value of a link's position among the first characters of a waiting
  // block while the link has no position there.
  static constexpr std::size_t kNotHeld = static_cast<std::size_t>(-1);

  // What the text of the current block ends with, which decides where the
  // importer may continue the block in another.
  enum class Ending : std::uint8_t {
    kWord,      // Anything else.
    kSpace,     // A space or a tab, as written.
    kLineEnd,   // A line feed.
    kStop,      // A full stop, a question mark or an exclamation mark, and any closing marks after it.
    kWideStop,  // A Chinese or Japanese stop, and any closing marks after it.
  };

  // A picture of the document, as it is written.
  struct HeldPicture {
    std::uint16_t number = kSegmentNoPicture;
    StyleLength width;
    StyleLength height;
    std::array<char, kSegmentMostName> alt{};
    std::size_t altFill = 0;
  };

  // Where the tables of the chapter's blocks begin (epub/src/import_styles.cpp):
  // the blocks that began the last cell's row and outermost table; that row
  // and that table; how many columns the table's first row reaches so far,
  // and whether that row is over; and whether the last block written was in a
  // cell. Enter() records a block that the writer begins, as block `number`. A
  // block that carries a paragraph on (Carry()) is in the same cell as the
  // block before it, so the importer does not record it. Fill() gives the style
  // of block `number` how far back its row and table begin, and how many
  // columns its table's first row reaches once that row is over.
  struct TableStarts {
    std::uint32_t rowFirst = 0;
    std::uint32_t tableFirst = 0;
    std::uint16_t cellTable = 0;
    std::uint16_t cellRow = 0;
    std::uint8_t firstRowColumns = 0;
    bool firstRowOver = false;
    bool inCell = false;

    void Enter(const BlockRecord& record, std::uint32_t number) noexcept;
    void Fill(BlockStyle& style, std::uint32_t number) const noexcept;
  };

  // The state of the chapter being imported, all of it reset for each chapter.
  struct Hand {
    std::array<std::uint32_t, kImportLeftOutKinds> leftOut{};
    std::uint32_t dropped = 0;

    // The current block, as the writer has it.
    bool inBlock = false;                // The writer has begun a block.
    bool atStart = true;                 // Nothing has been written on the block's current line yet.
    bool fresh = true;                   // Nothing has been written of the block yet.
    bool spaced = false;                 // The importer has met white space that may become a space,
    RunStyle spaceStyle;                 // styled as this.
    RunStyle run;                        // The style the importer last gave the writer for text.
    std::uint16_t size = 1000;           // The block's size, of which a run's size is a fraction.
    std::uint32_t heldOver = 0;          // How much more white space there was than the importer had room to hold.
    std::size_t heldFill = 0;            // The length of what it holds:
    std::array<char, kMostHeld> held{};  // white space as written, which the importer may still drop.
    // For each of the StyleStack's languages, one more than the number that
    // the writer assigns it, or 0 for a language that the importer has not yet
    // requested from the writer.
    std::array<std::uint8_t, StyleStack::kMaxLanguages + 1> languages{};

    // Where the last tag began; and where the block that the writer is to begin
    // next begins, from when the importer meets that block's start until the
    // writer begins it.
    std::uint32_t tag = 0;
    std::uint32_t began = 0;

    // The record of the current block, or of the last one while none is open.
    BlockRecord record;

    // What the importer waits for, and what it holds meanwhile: a block's
    // first characters, or a picture.
    Waiting waiting = Waiting::kNothing;
    std::array<char, kMostFirst> first{};  // The characters,
    std::size_t firstFill = 0;
    unsigned firstCount = 0;    // how many there are,
    bool firstLetter = false;   // whether the last of them is a letter,
    RunStyle firstRun;          // and their style;
    bool holdsPicture = false;  // or whether it holds a picture, which is this.
    HeldPicture picture;
    // The importer has written a block for the current block's element and
    // ended it at a picture, so what it writes next of the element is not the
    // element's first block.
    bool split = false;

    std::uint32_t pictures = 0;         // Pictures written,
    std::uint32_t picturesUnknown = 0;  // of them those that are not the book's,
    std::uint32_t picturesAlone = 0;    // and those that stand alone.

    TableStarts tables;

    // The current link: an `a` with an `href` that is open in the document (its
    // fields are ordered by size, so that they leave no padding between them).
    // Where the link begins and ends among the first characters that the
    // waiting block holds: before and after so many of their bytes, or 0 and 1
    // for a held picture.
    std::size_t linkFrom = kNotHeld;
    std::size_t linkTo = kNotHeld;
    std::size_t linkPlaceFill = 0;   // The length of the name of the place it leads to.
    std::uint32_t linkDepth = 0;     // Elements open inside it.
    std::uint32_t links = 0;         // Links begun in the writer,
    std::uint32_t linksToNotes = 0;  // of them note references,
    std::uint32_t linksOutside = 0;  // and links out of the book.
    std::uint16_t linkChapter = 0;   // The chapter it leads to.
    bool linkOpen = false;
    LinkKind linkKind = LinkKind::kInside;
    bool linkWritten = false;                        // The writer has begun it, in the current block.
    bool linkRaised = false;                         // Its first text, which is held, is raised.
    std::array<char, kSegmentMostName> linkPlace{};  // The name of the place it leads to.

    // Whether the paragraph, as far as it is written, has a character that is
    // neither a blank nor an ornament. The importer writes what comes before
    // the first one without the book's letter spacing.
    bool hasWords = false;

    // What the current block's text ends with, whether an id has been placed at
    // its end since then, and how many blocks have continued another.
    Ending ending = Ending::kWord;
    bool anchored = false;
    std::uint32_t carried = 0;

    // How many quotations are open in the document: the depth that decides
    // which marks the next quote shows (CSS's quote depth).
    std::uint32_t quotes = 0;
  };

  void OnStartElement(std::string_view name, const XmlAttributes& attributes) noexcept override;
  void OnEndElement(std::string_view name) noexcept override;
  void OnText(std::string_view text) noexcept override;
  void OnEntity(std::string_view name) noexcept override;

  // Whether the chapter's start, which StopAfter() asked for, ends with the
  // block that has just ended. If so, stops the parser.
  bool StopsHere() noexcept;
  // Applies to the segment what DocumentBlocks reported for a call: a block
  // ended, or a block began. `text` is true where text begins the block.
  void Ended() noexcept;
  void Began(bool text = false) noexcept;
  // Whether the current block waits for something before the writer begins it.
  bool BlockWaits() const noexcept;
  // Whether the picture of the waiting block, which holds nothing else, may be
  // the drop cap of the paragraph that follows the block.
  bool MayBeDropped() const noexcept;
  // Writes the picture that the importer holds as a block of its own.
  void WriteAlone() noexcept;
  // Whether a picture that is alone on a line of the current block is written
  // as a block of its own: in a paragraph or a heading that is in no cell.
  bool SplitsAtPictures() const noexcept;
  // Whether the importer holds a picture that begins a line of such a block,
  // its first line or a later one.
  bool HoldsLinePicture() const noexcept;
  // Writes the picture that begins a line, which turned out to be alone on
  // it, as a block of its own, after ending what comes before it in the
  // current block.
  void WriteLinePicture() noexcept;
  // Writes the picture that began a line in that line, because something
  // follows it there.
  void WriteHeldInLine() noexcept;
  // Ends the block that the writer has begun, and a link written in it.
  void EndPiece() noexcept;
  // Receives text of the document as the parser reports it, puts it in the
  // case that its element's style asks for (TextCaser), composes it
  // (MarkComposer), and passes it to Told().
  void Tell(std::string_view text) noexcept;
  // Composes text and passes it to Told().
  void Compose(std::string_view text) noexcept;
  // Passes on what the composer holds back: before an element begins or ends,
  // and at the document's end, so that nothing is composed across them.
  void LetGo() noexcept;
  // Handles text of the document after it is composed.
  void Told(std::string_view text) noexcept;
  // Handles what an element generates before or after its content: a quote,
  // which changes how many quotations are open and, unless `noMarks`, shows
  // the mark of the language numbered `language` (0 for the book's own) as
  // the element's text.
  void Quote(StyleQuote quote, bool noMarks, std::uint8_t language) noexcept;
  // Text that is part of a block: where white space collapses, where it is
  // preserved, and where only its line ends are preserved.
  void Collapsed(std::string_view text) noexcept;
  void AsWritten(std::string_view text) noexcept;
  void LineEnds(std::string_view text) noexcept;
  // Ends the block's current line: at a `br`, or at a line end that is
  // preserved where other white space collapses.
  void LineEnd() noexcept;
  // Holds preserved white space before a block's first text.
  void Hold(char blank) noexcept;
  // Writes text of the current block in the style `run`, after what waited to
  // be written before it (Put()); or writes the text alone, to the writer or to
  // the waiting block (Write()).
  void Put(const RunStyle& run, std::string_view text) noexcept;
  // `content` is false for white space that waited to be written, which
  // begins no link. Write() removes the letter spacing from the ornaments that
  // a block begins with, and passes the text to WriteRun(), which writes it in
  // one style, and in more than one block where the paragraph is long.
  void Write(const RunStyle& run, std::string_view text, bool content) noexcept;
  void WriteRun(const RunStyle& run, std::string_view text, bool content) noexcept;
  // Handles a picture of the document, given its element's name and attributes
  // and the style the element resolves to. ReadPicture()
  // (epub/src/import_pictures.h) reads what the element says of the picture.
  void PutPicture(std::string_view name, const XmlAttributes& attributes, const ElementStyle& said) noexcept;
  // Writes a picture: inline, or standing alone.
  void WritePicture(const HeldPicture& picture, std::uint16_t bits) noexcept;
  // Handles an `a` that opens, which is a link if it has an `href`, and works
  // out where the link leads (ResolveLink(), epub/src/import_links.h); and
  // handles the close of the link's element.
  void OpenLink(const XmlAttributes& attributes) noexcept;
  void CloseLink() noexcept;
  // Begins the current link in the writer, before what the importer writes
  // next, unless the writer has already begun it: `raised` is true if the first
  // of its text is raised. WriteLinkStart() and WriteLinkEnd() begin or end the
  // link in the writer without those checks.
  void StartLink(bool raised) noexcept;
  void WriteLinkStart(bool raised) noexcept;
  void WriteLinkEnd() noexcept;
  // Whether the current block is a rule.
  bool InRule() const noexcept { return hand_.inBlock && hand_.record.kind == BlockKind::kRule; }
  // Whether to continue the current block in another before a character of
  // `bytes` bytes that would be written `at` characters into it
  // (CarryBefore()), or in place of the space that waits to be written
  // (CarryAtSpace()). And how much of `text` the importer writes before it
  // continues the block, which is all of it where it does not continue the
  // block; CarryWithin() records the ending as it goes.
  bool CarryBefore(std::uint32_t character, std::size_t bytes, std::uint32_t at) const noexcept;
  bool CarryAtSpace() const noexcept;
  // How many bytes of text the current block takes before the importer looks
  // for a place to continue it in another: none of them needs CarryBefore() or
  // CarryAtSpace().
  std::size_t RoomBeforeCarry() const noexcept;
  std::size_t CarryWithin(std::string_view text) noexcept;
  // Ends the current block as continued, and begins its continuation.
  void Carry() noexcept;
  // Begins the waiting block in the writer, with `dropped` of its first
  // characters recorded as a drop cap, and writes what it waited with. `alone`
  // is true for a block that waited to learn whether it holds nothing but a
  // picture, and does.
  void Settle(unsigned dropped, bool letter, bool alone = false) noexcept;
  void SettleFloated() noexcept;
  // The style of the block that the writer begins next, as BlockStyleOf()
  // (epub/src/import_styles.h) works it out from `record`, with where its row
  // and table begin.
  BlockStyle StyleOf(const BlockRecord& record, unsigned dropped) const noexcept;
  // The style of a block that is not the first of the current block's
  // element (RestOf()): one that carries a paragraph on (`carriesOn`), or one
  // after a picture that the importer wrote as a block of its own.
  BlockStyle RestStyle(bool carriesOn) const noexcept;
  // The style of text in the current block, with the StyleStack's number for
  // its language (RunOf(), RunStyleOf()); and writes a style item for it, with
  // the writer's number (Emit()).
  RunStyle RunOf(const TextStyle& text) const noexcept;
  bool Emit(const RunStyle& run) noexcept;
  // Handles a status that the writer returned.
  bool Wrote(SegmentStatus status) noexcept;
  bool End(ImportStatus status) noexcept;
  bool StepSheets() noexcept;
  bool StepNames() noexcept;
  bool StepOpen() noexcept;
  bool StepDocument(const core::Deadline* deadline) noexcept;
  // Ends the chapter's text, in the state that state_ gives.
  bool EndText() noexcept;
  bool StepEndBlocks() noexcept;
  bool StepSizes() noexcept;
  bool StepFinish() noexcept;
  void Refuse(ImportReason reason) noexcept;

  std::span<char> path_;
  std::size_t pathLength_ = 0;
  std::span<char> resolvedPath_;  // Where the importer resolves the path that a picture or a link names.
  BookPictures* pictures_ = nullptr;
  core::PictureSizer* sizer_ = nullptr;
  const BookChapters* chapters_ = nullptr;
  std::size_t sizing_ = 0;   // Which of the writer's pictures is being sized,
  bool sizerBegun_ = false;  // and whether its file is open.
  std::uint32_t picturesSized_ = 0;
  CssCascade cascade_;
  DocumentBlocks blocks_;
  MarkComposer composer_;
  TextCaser caser_;
  SegmentWriter writer_;
  // The names that the document uses, in the writer's memory, which the writer
  // does not use until the sheets are found.
  DocumentNames names_;

  ChapterDocument* document_ = nullptr;
  DocumentSheets* sheets_ = nullptr;
  XmlParser* parser_ = nullptr;
  bool splitBatches_ = false;
#ifdef BN_IMPORT_JOBS
  XmlJobs* jobs_ = nullptr;
#endif
  std::uint32_t TagOffset() const noexcept;
  core::BlockFile* file_ = nullptr;
  std::uint32_t offset_ = 0;

  Stage stage_ = Stage::kIdle;
  std::uint32_t began_ = 0;   // When Begin() was called, for the trace.
  bool sheetsBegun_ = false;  // The document has been opened for its head,
  bool namesBegun_ = false;   // or for its names,
  bool namesRead_ = false;    // which the importer has read.
  bool namesFailed_ = false;  // If the source failed then, namesEnd_ records where.
  std::uint32_t namesEnd_ = 0;
  std::uint32_t rulesLeftOut_ = 0;
  std::uint64_t stepWork_ = 0;  // The cascade's work since the current step began.
  bool readAgain_ = false;      // The importer reads the document a second time (DocumentBlocks::NeedsAgain()).
  // How much of the chapter to import; whether the importer has come to the
  // place, and how many characters it had written then; and whether it has
  // stopped after the start.
  ChapterStart start_;
  bool placeMet_ = false;
  bool stopped_ = false;
  std::uint32_t placeAt_ = 0;
  ImportStatus status_ = ImportStatus::kMisused;
  ImportReason reason_ = ImportReason::kNone;
  ChapterState state_ = ChapterState::kWhole;
  BundleChapter chapter_;
  std::array<char, kSegmentMostLanguage> bookLanguage_{};
  std::size_t bookLanguageLength_ = 0;
  Hand hand_;
};

}  // namespace bn::epub

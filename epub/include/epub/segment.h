#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <string_view>

#include "core/block_file.h"
#include "epub/bundle.h"
#include "epub/character_set.h"
#include "epub/style_values.h"

// A chapter's segment: the bytes that an imported chapter of a book occupies
// in the book's bundle (epub/bundle.h), with the class that writes a segment
// and the class that reads one.
//
// A chapter is a sequence of blocks in the document's order: a paragraph, a
// heading, an item of a list, a picture that stands by itself, a rule, or a
// cell of a table. No block is inside another, and each block holds
// everything needed to lay it out, so reading can begin at any block without
// reading anything before it.
//
//   blocks ...
//      an index page after every 256 blocks
//      an anchor page whenever one is full
//      a table's columns after the table's last block
//   ... more blocks ...
//   the last index page and the last anchor page, as full as they are
//   the page of the characters the chapter's text uses
//   the directory
//
// Everything before the directory is a sequence of records, and each record
// begins with four bytes: a kind, a byte that the kind may use, and a length
// in two bytes.
//
//   A block's head     the block's kind; a heading's level; the length of
//                      its style record, which follows. Then its items.
//   An item            its kind; a byte for the kind; the length of what
//                      follows, at most kSegmentMostItem. The last item of
//                      a block is its end, which holds the block's length
//                      in characters and the checksum of the block from its
//                      first byte to the byte before that checksum. The
//                      end's byte is kEndCarriedOn where the next block
//                      carries the block on, and 0 otherwise. A block has
//                      at most kSegmentMostBlockCharacters.
//   A page             kSegmentIndexPage, kSegmentAnchorPage,
//                      kSegmentColumnsPage or kSegmentCharactersPage; for
//                      the third, the number of columns, for the fourth the
//                      number of rows, and for the others nothing; the
//                      length of the page, which follows. A page lies
//                      between two blocks, or, if it is an anchor page,
//                      between two items of one block, and is not part of
//                      the block or of its checksum. Code that moves from
//                      block to block skips it.
//
// An index page holds a record of 16 bytes for each of up to 256 blocks:
// where the block begins in the segment, how many characters the chapter has
// before it, the offset in the source document of whatever began the block,
// its kind and its breaking bits, and two zero bytes. The writer indexes the
// first 65,536 blocks. It still writes the blocks after those, and code
// reaches them by reading on from the last indexed block.
//
// An anchor page holds the document's ids in the order the writer met them:
// for each id, the length of its name in a byte, the name, the block it is
// in (two bytes) and how many characters into the block it is (four). An id
// on an element that makes no block is at the start of the next block, and
// an id after the last block is at the chapter's end: the block it names is
// one past the last. A segment has at most 128 anchor pages.
//
// A table's columns page holds, for each column of a table, the measurements
// of its cells (SegmentColumn): the longest word and the longest block, in
// two bytes each. The writer measures them as it writes the table's blocks,
// and writes the page once it has written the table's last block
// (SegmentWriter, "A table's columns").
//
// The page of characters records the characters that the chapter's text
// uses, in rows of 256 (character_set.h): for each row, its number in two
// bytes and a bit for each of its characters, with the rows in the order of
// their numbers, at most kCharacterSetRows rows. A chapter with no text has
// no such page, and neither has a chapter whose writer was given no memory
// to keep the characters in. The writer does not keep a character whose row
// finds no room among those rows, and the directory records that.
//
// The directory, at the end:
//
//   2, 2, 2, 2   how many index pages, anchor pages, pictures, languages
//   4, 4         the chapter's blocks and characters
//   4            the source document's length
//   2, 2         how many tables have a columns page; how many rows the
//                page of characters has, with kSegmentCharactersLeftOut
//                set if some characters had no room in it, or set with
//                no rows if the chapter's characters were not kept
//   12 each      for each index page: where it is, the chapter's
//                characters before its first block, its checksum
//   12 each      for each anchor page: where it is (4), how long (2), how
//                many ids (2), its checksum
//   8 each       for each picture the chapter shows, in the order of their
//                numbers: its number (2), its width and height in pixels
//                (2, 2), whether they could be read (1), unused (1)
//   12 each      for each table with a columns page, in the order of the
//                chapter: its first block, where the page is, its checksum
//   8            if there is a page of characters: where it is, its
//                checksum
//   the rest     the tags of the languages the text names, each a length
//                in a byte and its bytes
//
// The chapter's record in the bundle holds where the directory is and the
// directory's checksum, the directory holds the checksum of each page, and
// each block holds its own checksum. So the segment reader checks everything
// it reads against something it has already checked, with no pass over the
// segment. No checksum covers the four bytes before a page, so the segment
// reader checks the length there before it skips the page. An index page
// that a block follows is full. For a columns page the reader checks the
// count and length against each other, then the position and checksum of
// the columns against the directory. The directory records the position and
// length of each anchor page. A page that fails a check is damaged.
//
// Characters are the unit of a place in a chapter: each byte of text counts
// as one, each picture counts as one, and a block with neither counts as
// one.
//
// Numbers are little-endian. A checksum is a CRC-32 (core/checksum.h).

namespace bn::epub {

// How a request to a segment writer or a segment reader ended.
enum class SegmentStatus : std::uint8_t {
  kOk = 0,
  kEnd,          // Nothing is left: there is no block after the last.
  kMore,         // The segment reader skipped something that is not what was requested: call again.
  kDamaged,      // It fails a checksum, or holds values that cannot be valid.
  kStoreFailed,  // A storage operation failed.
  kTooBig,       // The segment would not fit in a file.
  kMisused,      // The request is impossible, or out of turn.
};

// The name of a status, for diagnostics: "ok", "end", ...
const char* SegmentStatusName(SegmentStatus status) noexcept;

inline constexpr std::size_t kSegmentBlocksInPage = 256;
inline constexpr std::size_t kSegmentIndexPages = 256;
inline constexpr std::size_t kSegmentIndexedBlocks = kSegmentBlocksInPage * kSegmentIndexPages;
inline constexpr std::size_t kSegmentAnchorPages = 128;
// The longest name of an id, and of a link's fragment; and the longest
// text that stands for a picture.
inline constexpr std::size_t kSegmentMostName = 255;
// The most pictures a chapter's directory has sizes for.
inline constexpr std::size_t kSegmentPictures = 512;
// The most languages a chapter's text can name, and the longest tag.
inline constexpr std::size_t kSegmentLanguages = 15;
inline constexpr std::size_t kSegmentMostLanguage = 23;
// The most bytes an item has after its first four.
inline constexpr std::size_t kSegmentMostItem = 4088;
// The most characters a block has. When a page begins partway down a block,
// the pager lays out the block from its start, because a paragraph's lines
// are chosen together. So this limit bounds the work of a page, however long
// a paragraph is. The importer cuts a longer paragraph into blocks of at
// most this many characters, and marks each block after the first as
// carrying on the one before (kBreakCarriesOn). The segment reader treats a
// longer block as damaged. 8,192 keeps whole the paragraphs of ordinary
// prose, the longest of which are about half that (in the books of corpus/,
// 148 blocks of 53,355 are longer, 91 of them in one Chinese novel). The
// most that a page then lays out without showing it is a few such blocks
// (layout/chapter_pager.h), and laying out a block of 8,192 characters takes
// about an eighth of a second on an X4 (calculated from 15 microseconds per
// character, the time measured on the X4 to lay out text).
inline constexpr std::uint32_t kSegmentMostBlockCharacters = 8192;
// The number of a picture the book does not have.
inline constexpr std::uint16_t kSegmentNoPicture = 65535;
// The most tables a chapter's directory has columns for, and the most
// columns a table's page has.
inline constexpr std::size_t kSegmentTables = 64;
inline constexpr std::size_t kSegmentTableColumns = 16;

// The kinds of record that are pages.
inline constexpr std::uint8_t kSegmentIndexPage = 0xF0;
inline constexpr std::uint8_t kSegmentAnchorPage = 0xF1;
inline constexpr std::uint8_t kSegmentColumnsPage = 0xF2;
inline constexpr std::uint8_t kSegmentCharactersPage = 0xF3;
// The bit that the directory sets in its count of rows of characters where
// some of the chapter's characters had no room in its page.
inline constexpr std::uint16_t kSegmentCharactersLeftOut = 0x8000;

// The kinds of block, as the numbers a segment stores for them: the kinds of
// a document's blocks (document_blocks.h) and a picture that stands by
// itself, numbered from 1 so that no record begins with a zero. The segment
// reader returns a block's kind as the number that the segment holds, which
// may be a number that is not listed here.
enum class SegmentBlockKind : std::uint8_t {
  kParagraph = 1,
  kHeading,  // Its level is 1 to 6.
  kListItem,
  kPicture,  // A picture standing by itself.
  kRule,
  kTableCell,
};

// "paragraph", "heading", "list-item", "picture", "rule", "table-cell";
// "?" for a number that is not a kind.
const char* SegmentBlockKindName(std::uint8_t kind) noexcept;

// The fields a block's style record may have, as the bits of its masks.
inline constexpr std::uint16_t kBlockAlign = 1U << 0U;
inline constexpr std::uint16_t kBlockDirection = 1U << 1U;
inline constexpr std::uint16_t kBlockSize = 1U << 2U;
inline constexpr std::uint16_t kBlockLineHeight = 1U << 3U;
inline constexpr std::uint16_t kBlockIndent = 1U << 4U;
inline constexpr std::uint16_t kBlockMarginLeft = 1U << 5U;
inline constexpr std::uint16_t kBlockMarginRight = 1U << 6U;
inline constexpr std::uint16_t kBlockSpaceBefore = 1U << 7U;
inline constexpr std::uint16_t kBlockSpaceAfter = 1U << 8U;
inline constexpr std::uint16_t kBlockBreaking = 1U << 9U;
inline constexpr std::uint16_t kBlockDepths = 1U << 10U;
inline constexpr std::uint16_t kBlockMarker = 1U << 11U;
inline constexpr std::uint16_t kBlockTable = 1U << 12U;
inline constexpr std::uint16_t kBlockWidth = 1U << 13U;
inline constexpr std::uint16_t kBlockHeight = 1U << 14U;
inline constexpr std::uint16_t kBlockTableStart = 1U << 15U;
inline constexpr std::uint16_t kBlockFields = 0xFFFFU;

// The bits of "breaking and the rest". A block's record in the index holds
// these bits so that code can choose a page without reading the block.
inline constexpr std::uint16_t kBreakPageBefore = 1U << 0U;
inline constexpr std::uint16_t kBreakKeepWithNext = 1U << 1U;
inline constexpr std::uint16_t kBreakKeepTogether = 1U << 2U;
// Its white space is kept as written (`pre`): the spaces that begin a line of
// its text are the line's indentation on the page.
inline constexpr std::uint16_t kBreakSpaceAsWritten = 1U << 3U;
inline constexpr std::uint16_t kBreakFloated = 1U << 4U;
// It is a note's text: it began inside an element that the book marks as a
// note (document_blocks.h).
inline constexpr std::uint16_t kBreakNote = 1U << 5U;
inline constexpr std::uint16_t kBreakCentred = 1U << 6U;  // By margins that are `auto`.
// The block carries on the block before it: the two are one paragraph,
// which the importer cut where it was longer than a block may be
// (kSegmentMostBlockCharacters). The block's record is the paragraph's,
// except for what only the paragraph's first block has: it has no indent,
// no space above, no page break before, no marker and no drop cap, and it
// is not kept with the block before.
inline constexpr std::uint16_t kBreakCarriesOn = 1U << 7U;
// How many of the block's first characters are a drop cap, from none to
// three, in two bits. The characters are in the block's text, laid out in
// the style that the style item before them sets; a picture counts as one
// character.
inline constexpr unsigned kBreakDroppedShift = 8;
inline constexpr std::uint16_t kBreakDropped = 3U << kBreakDroppedShift;
// A rule (SegmentBlockKind::kRule) that the book shows as a line: the border
// along its top or its bottom shows. A rule without this bit is space.
inline constexpr std::uint16_t kBreakRuleLine = 1U << 10U;
// No page ends between the block and the block before it. The block before
// can say the same by kBreakKeepWithNext.
inline constexpr std::uint16_t kBreakKeepWithPrevious = 1U << 11U;
// The first block in a marked note, even when the previous block was
// also note text. A paragraph split across blocks sets this only once.
inline constexpr std::uint16_t kBreakNoteStart = 1U << 12U;

// The marker of an item around the item whose marker a block carries, where
// the block is the first block of both (BlockStyle::outer).
struct OuterMarker {
  std::uint8_t marker = 0;  // A StyleMarker, as its number.
  std::uint32_t number = 0;
  // How far the block's start side is in from the item's: the margins and
  // paddings of the block elements between them, added up. The marker stands
  // outside the item's start side, as the block's own marker stands outside
  // the block's.
  StyleLength offset;

  bool operator==(const OuterMarker& other) const noexcept = default;
};

// The contents of a block's style record. The record holds only the fields
// whose bits are in `has`, and the other fields here keep their defaults. A
// bit of `fromBook` records that the field came from the book's own style
// sheets and not from what the element is.
struct BlockStyle {
  std::uint16_t has = 0;
  std::uint16_t fromBook = 0;
  std::uint8_t align = 0;      // An AlignNumber(): 0 left, 1 right, 2 center, 3 justified, 4 start, 5 end.
  std::uint8_t direction = 0;  // 0 left to right, 1 right to left.
  std::uint16_t size = 1000;   // In thousandths of the reader's text size.
  // The height of a line: a multiple of the text's size, in thousandths, or
  // a length where the multiple is 0.
  std::uint16_t lineMultiple = 0;
  StyleLength lineHeight;
  StyleLength indent;  // The indent of the first line.
  // Every enclosing element's margin and padding on that side, added up.
  StyleLength marginLeft;
  StyleLength marginRight;
  StyleLength spaceBefore;
  StyleLength spaceAfter;
  std::uint16_t breaking = 0;  // kBreakPageBefore and the rest.
  std::uint8_t quoteDepth = 0;
  std::uint8_t listDepth = 0;
  // The marker before an item of a list: a StyleMarker, as its number, which
  // is below 64, as the record keeps only its low six bits.
  std::uint8_t marker = 0;
  std::uint32_t markerNumber = 0;
  // With the marker: the markers of the items around that item whose first
  // block this block also is, from the nearest outward, and how many there
  // are. The entries after those keep their defaults.
  std::uint8_t outerMarkers = 0;
  std::array<OuterMarker, kMostOuterMarkers> outer{};
  // Which of the chapter's tables the cell is in, its row and its column,
  // how many rows and columns it spans, whether it is a header cell (1), and
  // how deeply it is nested in tables.
  std::uint16_t table = 0;
  std::uint16_t row = 0;
  std::uint16_t column = 0;
  std::uint8_t rowSpan = 0;
  std::uint8_t columnSpan = 0;
  std::uint8_t tableBits = 0;
  std::uint8_t tableDepth = 0;
  // A picture's width and height, as declared.
  StyleLength width;
  StyleLength height;
  // For a block in a cell: how many blocks back the row of the outermost
  // table that holds it begins, and how many blocks back that table begins,
  // each 0 for a block that begins one. A row is the blocks of its cells one
  // after another, including the blocks of tables inside them, and a table
  // is its rows one after another. A block in no cell ends both the row and
  // the table. 65535 means that far back or further. And, for a block after
  // the table's first row, how many columns the first row's cells of the
  // outermost table reach, counting spans, held at 255. It is 0 in the first
  // row, which is not over when its blocks are written, and where the first
  // row has no such cell.
  std::uint16_t rowStart = 0;
  std::uint16_t tableStart = 0;
  std::uint8_t tableColumns = 0;

  bool operator==(const BlockStyle& other) const noexcept = default;
};

// The most bytes a style record is.
inline constexpr std::size_t kBlockStyleMostBytes = 115;

// Writes a style record and returns its length: no bytes at all for a style
// that has no field. It does not write the fields whose bits are not in
// `has`, and drops a bit of `fromBook` for such a field. It writes at most
// kMostOuterMarkers outer markers.
std::size_t StoreBlockStyle(const BlockStyle& style, std::span<std::uint8_t, kBlockStyleMostBytes> out) noexcept;
// Reads a style record. Returns false if `in` is not a style record from end
// to end: a length that does not match its fields, a field marked as the
// book's that the record does not hold, an alignment or a direction that
// does not exist, or more than kMostOuterMarkers outer markers.
[[nodiscard]] bool LoadBlockStyle(std::span<const std::uint8_t> in, BlockStyle& style) noexcept;

// A style item: how the text after it is laid out, until the next style item
// or the end of the block. A block begins with the style of a RunStyle that
// has its defaults.
//
// It is not the TextStyle that a document's styles resolve to
// (epub/style_stack.h), though it has the same bits: its size is relative to
// the block's size, where TextStyle's is relative to the reader's; its
// language is a number that the chapter assigns; and it does not record
// whether the size is the book's.
struct RunStyle {
  std::uint16_t bits = 0;      // kTextBold and the rest (epub/style_values.h).
  std::uint16_t fromBook = 0;  // The same bits: for each, whether the book set it.
  // The class of the font family, 0 to 7 (CssFamilyClass defines the six that
  // exist), and whether the book named the family.
  std::uint8_t familyClass = 0;
  bool familyFromBook = false;
  std::uint32_t familyKey = 0;  // CssFamilyKey of the first requested face.
  // Which of the chapter's languages, from 1; 0 for the book's own.
  std::uint8_t language = 0;
  std::uint16_t size = 1000;  // In thousandths of the block's size.
  // The space added after each character, in thousandths of the reader's text
  // size; below zero where the book sets characters closer together.
  std::int16_t letterSpacing = 0;

  bool operator==(const RunStyle& other) const noexcept = default;
};

// What a link leads to.
enum class LinkKind : std::uint8_t {
  kInside = 0,    // A place in the book.
  kNote,          // A reference that the book marks as such.
  kOutside,       // A place outside the book. The segment does not record where.
  kInferredNote,  // Raised text or a link to a non-linear chapter.
  kBacklink,      // An explicit return link, even if its text is raised.
};

constexpr bool IsNoteLink(LinkKind kind) noexcept { return kind == LinkKind::kNote || kind == LinkKind::kInferredNote; }

// A picture's bits: the picture stands in a line of text, not as a block.
inline constexpr std::uint16_t kPictureInLine = 1U << 0U;

// What the directory records about a picture that the chapter shows.
struct SegmentPicture {
  std::uint16_t number = 0;
  std::uint16_t width = 0;  // In pixels.
  std::uint16_t height = 0;
  bool sized = false;  // Its size could be read.
};

// The measurements of the cells of a column of a table, in characters, each
// held at 65535: the column's longest word, which is a run of characters
// with no space, tab or line end in it, and its longest block. Here a
// character is a byte that does not continue the one before it, and a
// picture counts as one character.
struct SegmentColumn {
  std::uint16_t word = 0;
  std::uint16_t line = 0;

  bool operator==(const SegmentColumn& other) const noexcept = default;
};

// The memory that the caller must provide for a SegmentWriter to work in;
// and, for the writer to keep which characters the text uses,
// kCharacterSetBytes more.
inline constexpr std::size_t kSegmentWriterBytes = 20072;
// The most text that one call of SegmentWriter::Text() accepts.
inline constexpr std::size_t kSegmentMostText = kSegmentMostItem;

// Writes a chapter's segment at the end of a bundle's segments.
//
//   Begin(file, bundle.DataEnd())
//   for each block:
//     BeginBlock(), then Text(), Style(), LinkStart(), LinkEnd() and
//     Picture() as the block has them, then EndBlock()
//   Anchor() wherever an id is met, in a block or between two
//   BeginEndBlocks(), then Step() until it returns false
//   SetPictureSize() for each of Pictures() whose size could be read
//   BeginFinish(), then Step() until it returns false
//   bundle.Commit(chapter, writer.Chapter())
//
// The file is the bundle's, opened for writing, and nothing else uses it
// from Begin() to the end. Nothing the writer writes is part of the bundle
// until the caller commits it. A segment that the caller abandons, or that a
// power loss cuts off, lies past the end of the segments, and the next
// segment overwrites it.
//
// Its memory is the kSegmentWriterBytes that the caller provides, and
// kCharacterSetBytes more if it is to keep which characters the text uses;
// none of it grows with the chapter or with a paragraph. It writes whole
// pages, in order. A call writes at most two pages, and a Step() at most
// one.
//
// The writer writes text as the caller passes it. It examines the text only
// to count the characters it uses, to keep which characters they are where
// the caller provided the memory for that, and to measure a table's columns.
// Each call must pass whole characters. The writer joins text passed in
// several calls with nothing between them into items of about a kilobyte.
// It writes the characters it keeps as the page of characters once the
// blocks are ended. Where a character's row has no room in that page, the
// writer counts one thing left out for the chapter. Without that memory the
// writer looks up no character, and the directory records that the
// chapter's characters were not kept (a chapter with no text then records
// that it has none).
//
// A table's columns: a table is the run of blocks from a block whose style
// records that it is in a cell and begins its table (kBlockTable and
// kBlockTableStart, a tableStart of 0) to the next block that is in no cell
// or begins another table, or to the end of the blocks. The writer measures
// each column of the run's outermost table (SegmentColumn) over the blocks
// whose styles record that they are in that table's cells (tableDepth 1)
// and span one column, and counts a column past kSegmentTableColumns as the
// last.
// Where the measured columns reach past the first, the writer writes a
// columns page of as many columns as they reach after the table's last
// block, and a column with no block measured holds nothing there. It writes
// pages for at most kSegmentTables tables, and counts a table after those as
// left out.
//
// Once a call has ended in anything but kOk, every later one ends the
// same way, until Begin().
//
// Used by one task.
class SegmentWriter {
 public:
  // `memory` is kSegmentWriterBytes that begin at a multiple of four, and
  // `characters` is kCharacterSetBytes to keep which characters the text
  // uses in, or none (anything shorter counts as none). The caller owns
  // both, and keeps them alive and unchanged while the writer is in use.
  explicit SegmentWriter(std::span<std::uint8_t> memory, std::span<std::uint8_t> characters = {}) noexcept;

  SegmentWriter(const SegmentWriter&) = delete;
  SegmentWriter& operator=(const SegmentWriter&) = delete;
  ~SegmentWriter() = default;

  // Begins a segment at `offset` of `file`, which is a multiple of
  // kBundleSectorBytes and not past the file's end.
  [[nodiscard]] SegmentStatus Begin(core::BlockFile& file, std::uint32_t offset) noexcept;

  // Begins a block. `level` is 1 to 6 for a heading and 0 for the others.
  // `source` is the offset in the document of whatever began the block; the
  // writer treats an offset before the last block's as the last block's.
  [[nodiscard]] SegmentStatus BeginBlock(SegmentBlockKind kind, std::uint8_t level, const BlockStyle& style,
                                         std::uint32_t source) noexcept;
  // Adds text to the current block: at most kSegmentMostText bytes, and no
  // more than would push the block past kSegmentMostBlockCharacters.
  [[nodiscard]] SegmentStatus Text(std::string_view text) noexcept;
  // Sets how the text after this is laid out.
  [[nodiscard]] SegmentStatus Style(const RunStyle& style) noexcept;
  // The text from here to LinkEnd() is a link to `fragment` of `chapter`: a
  // name of at most kSegmentMostName bytes, which may be empty. A link does
  // not begin inside another, and a block does not end with a link open.
  [[nodiscard]] SegmentStatus LinkStart(LinkKind kind, std::uint16_t chapter, std::string_view fragment) noexcept;
  [[nodiscard]] SegmentStatus LinkEnd() noexcept;
  // Adds a picture: its number among the book's pictures (kSegmentNoPicture
  // for one the book does not have), its bits (kPictureInLine or not), its
  // width and height as the document declares them, and the text that
  // stands for it, of at most kSegmentMostName bytes. The picture counts as
  // one character of the block.
  [[nodiscard]] SegmentStatus Picture(std::uint16_t number, std::uint16_t bits, const StyleLength& width,
                                      const StyleLength& height, std::string_view alt) noexcept;
  // Ends the current block. `carriedOn` is true where the next block carries
  // this one on (kBreakCarriesOn), and the block's end records it
  // (SegmentItem::carriedOn).
  [[nodiscard]] SegmentStatus EndBlock(bool carriedOn = false) noexcept;
  // How many characters the current block has so far.
  std::uint32_t BlockCharacters() const noexcept { return inBlock_ ? blockCharacters_ : 0U; }

  // Records an id of the document: here, in the current block; or, between
  // blocks, at the start of the next block. The writer leaves out and counts
  // an id that it cannot keep: a name of more than kSegmentMostName bytes,
  // an id for which no page is left, or an id in a block that is not
  // indexed. A name of no bytes is not an id.
  [[nodiscard]] SegmentStatus Anchor(std::string_view name) noexcept;

  // The number that style items use for the language `tag`, the same number
  // for the same tag. It is 0, the book's own language, for a tag of no
  // bytes, and for a tag that the writer cannot keep (longer than
  // kSegmentMostLanguage, or one more than kSegmentLanguages), which it
  // counts as left out.
  [[nodiscard]] std::uint8_t Language(std::string_view tag) noexcept;

  // Counts `count` more things left out because of a limit, which only the
  // caller knows about.
  void CountLeftOut(std::uint32_t count) noexcept;

  // Ends the blocks, and begins writing the last index page and the last
  // anchor page. Then Step().
  [[nodiscard]] SegmentStatus BeginEndBlocks() noexcept;
  // Once the blocks are ended: how many pictures the chapter shows that the
  // directory has room for, the number of each in rising order, and a call
  // that records the size of each picture whose size could be read.
  std::size_t Pictures() const noexcept { return pictureCount_; }
  std::uint16_t PictureNumber(std::size_t index) const noexcept;
  [[nodiscard]] SegmentStatus SetPictureSize(std::size_t index, std::uint16_t width, std::uint16_t height) noexcept;
  // Begins writing the directory and the rest of the last page. `state` is
  // kWhole, kCutShort or kStarted, `reason` is the reason that the chapter's
  // record is to hold, and `sourceBytes` is the document's length, or how far
  // the importer read it. Then Step().
  [[nodiscard]] SegmentStatus BeginFinish(ChapterState state, std::uint8_t reason, std::uint32_t sourceBytes) noexcept;

  // Does the next piece of the work that was begun. Returns true if there is
  // more to do, and false once the work is over; Status() then returns how
  // it ended.
  [[nodiscard]] bool Step() noexcept;
  SegmentStatus Status() const noexcept { return status_; }

  // How many blocks have been ended, and the characters in them.
  std::uint32_t Blocks() const noexcept { return blocks_; }
  std::uint32_t Characters() const noexcept { return characters_; }
  // How many bytes the segment is so far.
  std::uint32_t Bytes() const noexcept { return flushed_ + static_cast<std::uint32_t>(fill_); }
  // How many things have been left out because of a limit.
  std::uint32_t LeftOut() const noexcept { return leftOut_; }
  // How many tables have had their columns page written.
  std::size_t Tables() const noexcept { return tables_; }

  // The chapter's record, for the caller to commit once BeginFinish() and
  // its steps have ended in kOk.
  const BundleChapter& Chapter() const noexcept { return chapter_; }
  bool HasAnchors() const noexcept { return anchorPages_ != 0; }

 private:
  enum class Stage : std::uint8_t {
    kIdle,
    kBlocks,         // The caller is passing blocks.
    kEndIndex,       // The blocks are ended, and the writer is writing the last index page,
    kEndAnchors,     // the last anchor page,
    kEndCharacters,  // and the page of characters,
    kEndLast,        // and preparing the pictures' records.
    kPictures,       // The caller is passing the pictures' sizes.
    kDirectory,      // The writer is writing the directory,
    kLastPage,       // and the rest of the last page.
    kDone,
  };

  SegmentStatus Fail(SegmentStatus status) noexcept;
  // Append() adds bytes to the segment, writing a page whenever one is full;
  // AppendToBlock() also adds them to the block's checksum.
  bool Append(std::span<const std::uint8_t> bytes) noexcept;
  bool AppendToBlock(std::span<const std::uint8_t> bytes) noexcept;
  bool Flush() noexcept;
  // Writes the text item that is being assembled, if there is one.
  bool EmitText() noexcept;
  bool EmitItem(std::uint8_t kind, std::uint8_t byte, std::span<const std::uint8_t> bytes) noexcept;
  // Begins the record of the page being filled, records the page's entry for
  // the directory, and returns the page, for the caller to add next. Returns
  // an empty span if that failed.
  std::span<const std::uint8_t> BeginIndexPage() noexcept;
  std::span<const std::uint8_t> BeginAnchorPage() noexcept;
  // Adds as much of the waiting bytes as it can, writing at most one page.
  // Returns true once no bytes are waiting.
  bool Drain() noexcept;
  void CountCharacters(std::string_view text) noexcept;
  void NotePicture(std::uint16_t number) noexcept;
  // A table's columns: TableBefore() applies what the block about to begin
  // does to the current table, and MeasureBlock() adds the block that has
  // ended to its column. False if writing a columns page failed.
  bool TableBefore(const BlockStyle& style) noexcept;
  void MeasureBlock() noexcept;
  bool EndTable() noexcept;

  // The parts of the caller's memory.
  std::span<std::uint8_t> out_;                    // The page being filled.
  std::span<std::uint8_t> text_;                   // The text item being assembled.
  std::span<std::uint8_t> index_;                  // The index page being filled; then the pictures' records.
  std::span<std::uint8_t> anchors_;                // The anchor page being filled.
  std::span<std::uint8_t> indexEntries_;           // The directory's entries for the index pages,
  std::span<std::uint8_t> anchorEntries_;          // and for the anchor pages.
  std::span<std::uint8_t> pictures_;               // The numbers of the pictures met, in rising order.
  std::span<std::uint8_t> tags_;                   // The languages' tags, each with its length before it.
  std::span<std::uint8_t> tableEntries_;           // The directory's entries for the tables' columns pages.
  CharacterSet characterSet_;                      // The characters the text uses, where they are kept;
  std::array<std::uint8_t, 8> charactersEntry_{};  // and the directory's entry for their page.

  core::BlockFile* file_ = nullptr;
  SegmentStatus status_ = SegmentStatus::kMisused;
  Stage stage_ = Stage::kIdle;
  std::uint32_t offset_ = 0;   // Where in the file the segment begins.
  std::uint32_t flushed_ = 0;  // How much of it has been written,
  std::size_t fill_ = 0;       // and how much more is in the page.

  // The current block.
  bool inBlock_ = false;
  bool linkOpen_ = false;
  std::uint8_t blockKind_ = 0;
  std::uint16_t blockBreaking_ = 0;
  std::uint8_t runClass_ = 0;
  std::uint32_t blockStart_ = 0;
  std::uint32_t blockSource_ = 0;
  std::uint32_t blockCharacters_ = 0;
  std::uint32_t blockChecksum_ = 0;
  std::size_t textFill_ = 0;
  // For a block measured for its table's column: which column, its
  // characters, the length of the word it is in, and its longest word.
  bool blockMeasured_ = false;
  std::uint8_t blockColumn_ = 0;
  std::uint32_t blockLetters_ = 0;
  std::uint32_t wordRun_ = 0;
  std::uint32_t blockWord_ = 0;

  // The current table: whether there is one, its first block, its columns
  // so far and how many of them have been measured.
  bool tableOpen_ = false;
  std::uint32_t tableFirst_ = 0;
  std::array<SegmentColumn, kSegmentTableColumns> columns_{};
  std::size_t columnsMeasured_ = 0;
  std::size_t tables_ = 0;  // Columns pages written.

  // The chapter so far.
  std::uint32_t blocks_ = 0;
  std::uint32_t characters_ = 0;
  std::uint32_t leftOut_ = 0;
  std::uint32_t lastSource_ = 0;
  std::size_t indexPages_ = 0;    // Index pages written.
  std::size_t indexRecords_ = 0;  // Records in the one being filled.
  std::uint32_t indexFirst_ = 0;  // The chapter's characters before its first block.
  std::size_t anchorPages_ = 0;   // Anchor pages written.
  std::size_t anchorFill_ = 0;    // Bytes in the one being filled,
  std::size_t anchorIds_ = 0;     // and ids.
  std::size_t pictureCount_ = 0;
  std::size_t languages_ = 0;
  std::size_t tagsFill_ = 0;

  // What is waiting to be added to the segment, a piece at a time; and,
  // for the directory, which part of it comes next.
  std::span<const std::uint8_t> waiting_;
  bool waitingInDirectory_ = false;
  // Whether it was given memory to keep the characters the text uses in.
  bool keepCharacters_ = false;
  std::size_t directoryPart_ = 0;
  std::uint32_t directoryOffset_ = 0;
  std::uint32_t directoryChecksum_ = 0;

  BundleChapter chapter_;
};

// The kinds of item.
enum class ItemKind : std::uint8_t {
  kText = 1,
  kStyle,
  kLinkStart,
  kLinkEnd,
  kPicture,
  kEnd,
};

// The byte of a block's end where the next block carries the block on.
inline constexpr std::uint8_t kEndCarriedOn = 1;

// An item of a block, as the segment reader returns it. The fields that do
// not belong to the item's kind keep their defaults.
struct SegmentItem {
  ItemKind kind = ItemKind::kEnd;
  // kText: the text. kLinkStart: the fragment's name. kPicture: the text
  // that stands for the picture. The text lies in the segment reader's page,
  // and becomes invalid at the next request to the segment reader. It is
  // the bytes that the segment holds, which no code here has examined.
  std::string_view text;
  RunStyle style;                     // kStyle.
  LinkKind link = LinkKind::kInside;  // kLinkStart: what it leads to,
  std::uint16_t chapter = 0;          // and the chapter.
  std::uint16_t picture = 0;          // kPicture: its number, its bits,
  std::uint16_t pictureBits = 0;      // and its size as declared.
  StyleLength width;
  StyleLength height;
  std::uint32_t characters = 0;  // kEnd: the block's length in characters,
  bool carriedOn = false;        // and whether the next block carries it on.
};

// A block's head, as the segment reader returns it.
struct SegmentBlock {
  std::uint8_t kind = 0;  // A SegmentBlockKind, or a number that is not one.
  std::uint8_t level = 0;
  BlockStyle style;
  // Which block of the chapter it is, where it begins in the segment, and
  // how many characters the chapter has before it.
  std::uint32_t index = 0;
  std::uint32_t offset = 0;
  std::uint32_t charactersBefore = 0;
};

// The result of a search for a place in a chapter.
struct SegmentPlace {
  bool found = false;
  // The place is the chapter's end, after its last block: there is no block
  // to read, and only `block` and `charactersBefore` are meaningful.
  bool atEnd = false;
  std::uint32_t block = 0;             // Which block,
  std::uint32_t offset = 0;            // where it begins in the segment,
  std::uint32_t charactersBefore = 0;  // the chapter's characters before it,
  std::uint32_t source = 0;            // and where in the document it began.
  std::uint8_t kind = 0;               // What the index records of it: its kind,
  std::uint16_t breaking = 0;          // and its breaking bits.
  // How many characters into the block the place is: for an id, and for a
  // count of characters. It may be past the block's end, where the place is
  // in a block after the last indexed block.
  std::uint32_t into = 0;
};

// An id of the document, as an anchor page has it.
struct SegmentAnchor {
  std::string_view name;
  // The block it is in, which is one past the last for an id after every
  // block; and how many characters into the block.
  std::uint32_t block = 0;
  std::uint32_t into = 0;
};

// Reads a chapter's segment.
//
//   BeginOpen(file, record), then Step() until it returns false
//   to find a place: BeginFindBlock(), BeginFindCharacters(),
//     BeginFindSource() or BeginFindAnchor(), then Step(); then Place()
//   to read: Seek(place) or SeekStart(); then, for each block,
//     ReadBlock() until it is not kMore, and NextItem() until the item
//     is the block's end, calling again whenever it returns kMore
//
// The file is the bundle's, open, and the record is the chapter's, which
// must be the record of a chapter that was imported. Whatever bytes the
// segment holds, every request ends in a status.
//
// The segment reader returns a block's items as it reads them, before it can
// know the block's checksum. It returns the item that is the block's end
// only if the block is what was written; otherwise reading ends there with
// kDamaged.
//
// Its memory is a page that the caller provides. A Step(), a ReadBlock() and
// a NextItem() each request at most a page's worth of bytes from the file,
// which is two reads of storage where those bytes lie across two of the
// file's blocks.
//
// Used by one task.
class SegmentReader {
 public:
  // `page` is kBundlePageBytes that begin at a multiple of four. The caller
  // owns it, and keeps it alive and unchanged while the segment reader is in
  // use.
  explicit SegmentReader(std::span<std::uint8_t> page) noexcept;

  SegmentReader(const SegmentReader&) = delete;
  SegmentReader& operator=(const SegmentReader&) = delete;
  ~SegmentReader() = default;

  // Begins opening the chapter's segment in `file` that `record` describes,
  // by reading and checking its directory. Then Step().
  [[nodiscard]] SegmentStatus BeginOpen(core::BlockFile& file, const BundleChapter& record) noexcept;
  // The same, run to completion in one call, for a tool or a test.
  [[nodiscard]] SegmentStatus Open(core::BlockFile& file, const BundleChapter& record) noexcept;
  void Close() noexcept;
  bool IsOpen() const noexcept { return open_; }

  // Does the next piece of the work that was begun. Returns true if there is
  // more to do, and false once the work is over; Status() then returns how
  // it ended.
  [[nodiscard]] bool Step() noexcept;
  SegmentStatus Status() const noexcept { return status_; }
  // Abandons the piece of work in progress, if there is one, so that the caller
  // can begin another. An opening that is abandoned leaves the segment closed.
  void GiveUp() noexcept;

  // The functions below apply to an open segment, and must not be called
  // while a piece of work is in progress.

  std::uint32_t Blocks() const noexcept { return blocks_; }
  std::uint32_t Characters() const noexcept { return characters_; }
  std::uint32_t SourceBytes() const noexcept { return sourceBytes_; }
  // How many of the blocks are indexed, counted from the first.
  std::uint32_t IndexedBlocks() const noexcept;
  std::size_t IndexPages() const noexcept { return indexPages_; }
  std::size_t AnchorPages() const noexcept { return anchorPages_; }
  std::size_t Pictures() const noexcept { return pictures_; }
  std::size_t Languages() const noexcept { return languages_; }
  // The tag of a language, by the number that style items use for it, from
  // 1. Empty for a number that names none of the chapter's languages.
  std::string_view Language(std::size_t number) const noexcept;

  // Reads what the directory records about the picture `number`. It uses
  // the page, so the text that the last item returned becomes invalid.
  // It returns no picture if the chapter's directory has none of that number.
  [[nodiscard]] std::expected<std::optional<SegmentPicture>, SegmentStatus> ReadPicture(std::uint16_t number) noexcept;
  // The same for the picture at an index among the directory's pictures, in
  // their order, for code that walks them all.
  [[nodiscard]] std::expected<SegmentPicture, SegmentStatus> ReadPictureAt(std::size_t index) noexcept;

  // How many tables have a columns page.
  std::size_t Tables() const noexcept { return tables_; }
  // Whether the table whose first block is `table` may have a cell that spans
  // one column and is past the first column. It has none where the chapter has
  // no page for the table, unless the directory is full, so that the writer may
  // have left the page out. Reads nothing.
  bool MayHaveColumns(std::uint32_t table) const noexcept;
  // Begins reading the columns page of the table whose first block is
  // `table`; then Step(), and Columns(). The segment reader kept the tables'
  // entries when it opened the segment. A step reads the columns page into
  // the page and checks it, and the text that the last item returned
  // becomes invalid. Where the chapter has no page for that table, the
  // segment reader reads nothing.
  [[nodiscard]] SegmentStatus BeginReadColumns(std::uint32_t table) noexcept;
  // What the last reading of a table's columns found, once it has ended in
  // kOk: its columns, in their order; none, if the chapter has no page for
  // that table.
  std::span<const SegmentColumn> Columns() const noexcept { return std::span(columns_).first(columnCount_); }
  // The same, run to completion in one call: puts the columns in `columns`
  // and returns how many there are. For a tool or a test.
  [[nodiscard]] std::expected<std::size_t, SegmentStatus> ReadColumns(
      std::uint32_t table, std::span<SegmentColumn, kSegmentTableColumns> columns) noexcept;
  // The same for the table at an index among the directory's tables, in the
  // chapter's order, also returning its first block, for a tool that goes
  // through them all. It reads the table's page: one read of the file, which
  // may be two reads of storage.
  [[nodiscard]] SegmentStatus ReadColumnsAt(std::size_t index, std::uint32_t& table,
                                            std::span<SegmentColumn, kSegmentTableColumns> columns,
                                            std::size_t& count) noexcept;

  // How many rows the chapter's page of characters has (none for a chapter
  // with no text); whether every character of its text had room there; and
  // whether the writer kept its characters at all, which it did not where
  // the page has no rows and is not whole.
  std::size_t CharacterRows() const noexcept { return characterRows_; }
  bool CharactersWhole() const noexcept { return charactersWhole_; }
  bool CharactersKept() const noexcept { return characterRows_ > 0 || charactersWhole_; }
  // Begins reading the page of characters; then Step(). A step reads the
  // page of characters into the page and checks it, and the text that the
  // last item returned becomes invalid. Once the work has ended in kOk,
  // CharacterRowAt() returns the page's rows until the next request to the
  // segment reader that reads. A page is damaged if its rows are out of the
  // order of their numbers, are past the last row that exists, or have no
  // characters.
  [[nodiscard]] SegmentStatus BeginReadCharacters() noexcept;
  // A row of the page that was read, by its index among the rows: its
  // number, and a bit for each of its characters (character_set.h). False if
  // the segment reader holds no such row.
  [[nodiscard]] bool CharacterRowAt(std::size_t index, std::uint32_t& row,
                                    std::span<const std::uint8_t, kCharacterRowBits>& bits) const noexcept;
  // The same, run to completion in one call: adds the page's characters to
  // `set`, and marks `set` not whole where the writer did not keep all of
  // the chapter's characters. For a tool or a test.
  [[nodiscard]] SegmentStatus ReadCharacters(CharacterSet& set) noexcept;

  // Begins a search for a place; then Step(), and Place().
  //
  // The block of that number: one of the indexed ones.
  [[nodiscard]] SegmentStatus BeginFindBlock(std::uint32_t block) noexcept;
  // The block the chapter's character of that number is in; for a number
  // at or past the chapter's characters, the chapter's end.
  [[nodiscard]] SegmentStatus BeginFindCharacters(std::uint32_t characters) noexcept;
  // The last indexed block that began at or before that place in the
  // source document; the first block, if none did.
  [[nodiscard]] SegmentStatus BeginFindSource(std::uint32_t source) noexcept;
  // The id of that name: the first, where the document has it more than
  // once. `name` must stay unchanged until the search is over.
  [[nodiscard]] SegmentStatus BeginFindAnchor(std::string_view name) noexcept;
  // The same, each run to completion in one call, for a tool or a test.
  [[nodiscard]] SegmentStatus FindBlock(std::uint32_t block) noexcept;
  [[nodiscard]] SegmentStatus FindCharacters(std::uint32_t characters) noexcept;
  [[nodiscard]] SegmentStatus FindSource(std::uint32_t source) noexcept;
  [[nodiscard]] SegmentStatus FindAnchor(std::string_view name) noexcept;
  // What the last search found. `found` is false if there was no such
  // place: a chapter of no blocks, or an id the chapter does not have.
  const SegmentPlace& Place() const noexcept { return place_; }
  // The place of another block, from the index page in which the last
  // search found its block. It serves code that will want the blocks around
  // the one it searched for, and would otherwise search for each. It reads
  // nothing. Returns false if that page has no record of the block, or if
  // the segment reader no longer holds the page: it holds the page from a
  // search that found a block until the next request that reads.
  [[nodiscard]] bool PlaceInHand(std::uint32_t block, SegmentPlace& place) const noexcept;

  // Begins reading the anchor page of that number, one of AnchorPages();
  // then Step(). Once that has ended in kOk, NextAnchor() returns the page's
  // ids one after another, in the document's order, and returns false when
  // there are no more. The ids lie in the page, and become invalid at the
  // next request to the segment reader that is not NextAnchor().
  [[nodiscard]] SegmentStatus BeginReadAnchors(std::size_t page) noexcept;
  [[nodiscard]] bool NextAnchor(SegmentAnchor& anchor) noexcept;

  // Seek() goes to the block at a place that a search found and that is not
  // the chapter's end; SeekStart() goes to the chapter's first block.
  [[nodiscard]] SegmentStatus Seek(const SegmentPlace& place) noexcept;
  [[nodiscard]] SegmentStatus SeekStart() noexcept;
  // Reads the head of the next block. kMore if it found a page there and the
  // block is still to come: it skips an anchor page in two calls, the second of
  // which checks the page's length against the directory, and any other page in
  // one. kEnd if there is no block after the last one read.
  [[nodiscard]] SegmentStatus ReadBlock(SegmentBlock& block) noexcept;
  // Reads the next item of the block whose head it read. kMore if what was
  // there is not an item it returns: an anchor page, which it skips as
  // ReadBlock() does, or an item of a kind it does not know, which it counts.
  // After the item that is the block's end, the caller reads the next block's
  // head.
  [[nodiscard]] SegmentStatus NextItem(SegmentItem& item) noexcept;
  // Peek at the following record without invalidating a text item.
  // Sets ends only for an end that does not carry the block on. The
  // caller must still read the end with NextItem to check the block.
  [[nodiscard]] SegmentStatus PeekEnd(bool& ends) noexcept;
  // Given the text from NextItem, append one adjacent text item in the
  // same page and return kMore. Repeat until kOk. Then ends says whether
  // the whole paragraph fits. The next record stays for NextItem.
  [[nodiscard]] SegmentStatus GatherText(std::string_view& text, bool& ends) noexcept;
  // How many items of unknown kinds the segment reader has skipped since it
  // opened the segment.
  std::uint32_t UnknownItems() const noexcept { return unknownItems_; }

 private:
  enum class Job : std::uint8_t {
    kNone,
    kOpening,
    kFindBlock,
    kFindCharacters,
    kFindSource,
    kFindAnchor,
    kReadAnchors,
    kReadColumns,
    kReadCharacters,
  };
  enum class Stage : std::uint8_t {
    kDirectory,  // Opening: the directory, a page at a time.
    kEntries,    // Searching: the directory's entries for the index pages,
    kEntry,      // the entry of one page,
    kPage,       // and the page.
  };
  // An entry of the directory for an index page or an anchor page.
  struct Entry {
    std::uint32_t offset = 0;
    std::uint32_t first = 0;  // An index page: the characters before its first block.
    std::uint16_t bytes = 0;  // An anchor page: how long,
    std::uint16_t ids = 0;    // and how many ids.
    std::uint32_t checksum = 0;
  };

  SegmentStatus Fail(SegmentStatus status) noexcept;
  SegmentStatus Done(SegmentStatus status) noexcept;
  bool ReadAt(std::uint32_t offset, std::span<std::uint8_t> dst) noexcept;
  SegmentStatus BeginFind(Job job) noexcept;
  void StepOpen() noexcept;
  void StepFind() noexcept;
  void StepColumns() noexcept;
  // Which of the tables' entries is that of the table whose first block is
  // `table`: tables_, where none is.
  std::size_t TableEntryOf(std::uint32_t table) const noexcept;
  void StepCharacters() noexcept;
  // `kept` holds the directory's bytes from `begin` on. Copies into `kept`
  // whichever of those bytes the piece just read holds.
  void KeepPassing(std::span<const std::uint8_t> piece, std::size_t begin, std::span<std::uint8_t> kept) const noexcept;
  bool CheckDirectory() noexcept;
  // Reads a table's columns page from the offset that its entry records, and
  // checks it against the entry's checksum. Returns how many columns it put
  // in `columns`.
  std::expected<std::size_t, SegmentStatus> LoadColumns(
      std::uint32_t offset, std::uint32_t checksum, std::span<SegmentColumn, kSegmentTableColumns> columns) noexcept;
  // The entry of the index page or the anchor page `number`.
  bool LoadEntry(bool anchors, std::size_t number, Entry& entry) noexcept;
  // Reads the index page `number` into the page, checks it, and returns in
  // `records` how many records it has.
  bool LoadIndexPage(const Entry& entry, std::size_t number, std::size_t& records) noexcept;
  bool PlaceFromRecord(std::size_t number, std::size_t record) noexcept;
  // The place that a record of the index page held in the page points to:
  // false if the place is outside the chapter's blocks.
  bool RecordPlace(std::size_t number, std::size_t record, SegmentPlace& place) const noexcept;
  void PlaceAtEnd() noexcept;
  // Skips the page that begins with `head` at position_, where the next record
  // is wanted, once it has checked the page's length. For an anchor page it
  // leaves that to PassAnchorPage(), in the next call. Each returns kMore if the
  // page is as it should be.
  SegmentStatus PassPage(std::span<const std::uint8_t, 4> head) noexcept;
  SegmentStatus PassAnchorPage() noexcept;
  // Append a text record to the prefix held in the page. The caller
  // has checked that both together fit in kSegmentMostText bytes.
  SegmentStatus ReadText(std::span<const std::uint8_t, 4> head, std::string_view& text) noexcept;
  void SearchAnchorPage() noexcept;
  std::size_t RecordsInPage(std::size_t number) const noexcept;

  std::span<std::uint8_t> page_;
  core::BlockFile* file_ = nullptr;
  bool open_ = false;
  SegmentStatus status_ = SegmentStatus::kMisused;
  Job job_ = Job::kNone;
  Stage stage_ = Stage::kDirectory;

  // The chapter's record, and what its directory records.
  std::uint32_t segmentOffset_ = 0;
  std::uint32_t directoryOffset_ = 0;  // In the segment.
  std::uint32_t directoryBytes_ = 0;
  std::uint32_t directoryChecksum_ = 0;
  std::uint32_t recordBlocks_ = 0;
  std::uint32_t recordCharacters_ = 0;
  std::uint32_t blocks_ = 0;
  std::uint32_t characters_ = 0;
  std::uint32_t sourceBytes_ = 0;
  std::size_t indexPages_ = 0;
  std::size_t anchorPages_ = 0;
  std::size_t pictures_ = 0;
  std::size_t languages_ = 0;
  std::size_t tables_ = 0;
  std::size_t characterRows_ = 0;
  bool charactersWhole_ = true;
  std::array<std::uint8_t, 8> charactersEntry_{};  // Where the page of characters is, and its checksum.
  std::array<std::uint8_t, kSegmentLanguages*(kSegmentMostLanguage + 1)> tags_{};
  std::size_t tagsBytes_ = 0;
  // The tables' entries, which the segment reader keeps as it reads the
  // directory: each holds a table's first block, where its page's body
  // begins, and its checksum.
  std::array<std::uint8_t, kSegmentTables * 12> tableEntries_{};

  // The piece of work in progress.
  std::uint32_t done_ = 0;      // Opening: how much of the directory has been read,
  std::uint32_t checksum_ = 0;  // and its checksum so far.
  std::uint32_t target_ = 0;    // Searching: what for,
  std::string_view name_;       // or the id's name;
  std::size_t low_ = 0;         // the range of pages still to search,
  std::size_t high_ = 0;
  std::size_t number_ = 0;  // the current page,
  Entry entry_;             // and its entry.
  std::uint32_t into_ = 0;
  bool resolving_ = false;  // The search found an id, and is looking up its block.
  // The page holds an index page, checked: which one, and how many records
  // it has. False once anything else has been read into the page.
  bool indexInHand_ = false;
  std::size_t indexNumber_ = 0;
  std::size_t indexRecords_ = 0;
  // An anchor page that was read for NextAnchor(): its length, and how far
  // through it NextAnchor() has read. Zero bytes once the page has been used
  // for anything else.
  std::size_t anchorsBytes_ = 0;
  std::size_t anchorsAt_ = 0;
  // How many rows of a page of characters the page holds, read and
  // checked: none, once the page has been used for anything else.
  std::size_t charactersInHand_ = 0;
  SegmentPlace place_;
  // The last table's columns read.
  std::array<SegmentColumn, kSegmentTableColumns> columns_{};
  std::size_t columnCount_ = 0;

  // A few of the directory's entries, as last read: which list of entries
  // (the anchor pages' or the index pages'), from which entry, and how many.
  std::array<std::uint8_t, 96> entries_{};
  bool entriesAnchors_ = false;
  std::size_t entriesFirst_ = 0;
  std::size_t entriesCount_ = 0;

  // Reading blocks: where the next record is, which block it belongs to, and
  // the current block.
  std::uint32_t position_ = 0;
  std::uint32_t blockIndex_ = 0;
  std::uint32_t charactersBefore_ = 0;
  bool inBlock_ = false;
  // The length that the anchor page at position_ gives itself, which the next
  // call checks against the directory; 0 if no anchor page is there to check.
  std::uint32_t anchorPageBytes_ = 0;
  std::uint32_t blockChecksum_ = 0;
  std::uint32_t blockCharacters_ = 0;
  std::uint32_t unknownItems_ = 0;
};

}  // namespace bn::epub

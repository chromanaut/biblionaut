#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "core/block_file.h"
#include "epub/bundle.h"
#include "epub/character_set.h"
#include "epub/style_values.h"

// A chapter's segment: what a chapter of a book is, once imported, as bytes
// in the book's bundle (epub/bundle.h), with what writes one and what reads
// one.
//
// A chapter is blocks, one after another in the document's order: a
// paragraph, a heading, an item of a list, a picture standing by itself, a
// rule, a cell of a table. No block is inside another, and each says of
// itself all that setting it needs, so reading can begin at any block with
// nothing before it read.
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
// Everything before the directory is records, each begun by four bytes: a
// kind, a byte the kind may use, and a length in two bytes.
//
//   A block's head     the block's kind; a heading's level; the length of
//                      its style record, which follows. Then its items.
//   An item            its kind; a byte for the kind; the length of what
//                      follows, kSegmentMostItem at the most. The last item
//                      of a block is its end, which has how many characters
//                      the block is and the checksum of the block from its
//                      first byte to the one before that checksum; its
//                      byte is kEndCarriedOn where the block after carries
//                      the block on, and 0 otherwise. A block has
//                      kSegmentMostBlockCharacters at the most.
//   A page             kSegmentIndexPage, kSegmentAnchorPage,
//                      kSegmentColumnsPage or kSegmentCharactersPage; for
//                      the third, how many columns, for the fourth how many
//                      rows, and for the others nothing; the length of the
//                      page, which follows. It lies between two blocks or
//                      between two items of one, is no part of the block or
//                      of its checksum, and whoever goes from block to block
//                      passes over it.
//
// An index page is a record of 16 bytes for each of up to 256 blocks: where
// the block begins in the segment, how many characters the chapter has
// before it, where in the source document whatever began it began, its
// kind and its bits for breaking, and two bytes of nothing. The first
// 65,536 blocks are indexed. Those after are written and are read by going
// on from the last that is.
//
// An anchor page is the ids of the document, in the order they were met:
// for each the length of its name in a byte, the name, the block it is in
// (two bytes) and how many characters into the block (four). An id on what
// makes no block is at the start of the block that follows, and one after
// the last block is at the chapter's end: the block it names is one past
// the last. There are 128 pages at the most.
//
// A table's columns page is, for each column of a table, what its cells
// come to (SegmentColumn): the longest word and the longest block, in two
// bytes each. The writer measures them as the blocks go by and writes the
// page once the table's last block has been written (SegmentWriter, "A
// table's columns").
//
// The page of characters is the characters the chapter's text uses, by
// rows of 256 (character_set.h): for each row its number in two bytes and
// a bit for each of its characters, in the order of the rows' numbers,
// kCharacterSetRows rows at the most. A chapter with no text has none, and
// nor has one whose writer was given nothing to keep them in. A character
// of a row past those is not kept, which the directory says.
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
//                (2, 2), whether they could be read (1), nothing (1)
//   12 each      for each table with a columns page, in the order of the
//                chapter: its first block, where the page is, its checksum
//   8            if there is a page of characters: where it is, its
//                checksum
//   the rest     the tags of the languages the text names, each a length
//                in a byte and its bytes
//
// The chapter's record in the bundle says where the directory is and has
// its checksum; the directory has the checksum of each page; and a block
// has its own. So everything read is checked by something checked before
// it, with no pass over the segment.
//
// Characters are what a place in a chapter is counted in: the bytes of its
// text, one for each picture, and one for a block that has neither.
//
// Numbers are little-endian. A checksum is a CRC-32 (core/checksum.h).

namespace bn::epub {

// How something asked of a segment's writer or reader ended.
enum class SegmentStatus : std::uint8_t {
  kOk = 0,
  kEnd,          // There is no more: no block after the last.
  kMore,         // Something that is not what was asked for was passed over: ask again.
  kDamaged,      // It fails a checksum, or says of itself what cannot be.
  kStoreFailed,  // Storage did not do what it was asked.
  kTooBig,       // The segment would not fit in a file.
  kMisused,      // Asked for what cannot be, or out of turn.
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
// The most characters a block has. A page that begins part of the way down
// a block has the block set from its start, since a paragraph's lines are
// chosen together; so this is what bounds the work of a page, however long
// a paragraph is. The importer cuts a longer paragraph into blocks of no
// more, each after the first carrying on the one before (kBreakCarriesOn),
// and the reader takes a block of more as damaged. 8,192 leaves whole the
// paragraphs of ordinary prose, the longest of which are about half that
// (in the books of corpus/, 148 blocks of 53,355 are longer, 91 of them in
// one Chinese novel); and the most a page then sets that it does not show
// is a few such blocks (layout/chapter_pager.h), where a block of 8,192
// characters is about an eighth of a second's setting on an X4 (worked out
// from the 15 microseconds a character the X4 was measured to set text in).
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
// What the directory's count of rows of characters has set where some of
// the chapter's characters had no room in its page.
inline constexpr std::uint16_t kSegmentCharactersLeftOut = 0x8000;

// The kinds of block, as the numbers a segment has for them: the kinds a
// document's blocks are (document_blocks.h) and a picture standing by
// itself, from 1 so that no record begins with nothing. A reader gives a
// block's kind as the number the segment has, which may be one that is
// not here.
enum class SegmentBlockKind : std::uint8_t {
  kParagraph = 1,
  kHeading,  // Its level is 1 to 6.
  kListItem,
  kPicture,  // A picture standing by itself.
  kRule,
  kTableCell,
};

// "paragraph", "heading", "list-item", "picture", "rule", "table-cell";
// "?" for a number that is no kind.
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

// The bits of "breaking and the rest". The low byte is what a block's
// record in the index has, so that a page can be chosen without reading
// the block.
inline constexpr std::uint16_t kBreakPageBefore = 1U << 0U;
inline constexpr std::uint16_t kBreakKeepWithNext = 1U << 1U;
inline constexpr std::uint16_t kBreakKeepTogether = 1U << 2U;
inline constexpr std::uint16_t kBreakSpaceAsWritten = 1U << 3U;  // `pre`.
inline constexpr std::uint16_t kBreakFloated = 1U << 4U;
inline constexpr std::uint16_t kBreakNote = 1U << 5U;     // It is a note's text.
inline constexpr std::uint16_t kBreakCentred = 1U << 6U;  // By margins that are `auto`.
// It carries on the block before it: the two are one paragraph, cut where
// it was longer than a block may be (kSegmentMostBlockCharacters). Its
// record is the paragraph's, but for what only the paragraph's first block
// has: it has no indent, no space above, no page break before, no marker
// and no capital dropped.
inline constexpr std::uint16_t kBreakCarriesOn = 1U << 7U;
// How many of the block's first characters are a capital that is dropped,
// none to three, in two bits. The characters are in the block's text, set
// as the style item they stand under says; a picture is one character.
inline constexpr unsigned kBreakDroppedShift = 8;
inline constexpr std::uint16_t kBreakDropped = 3U << kBreakDroppedShift;
// A rule (SegmentBlockKind::kRule) that the book shows as a line: its
// border along its top or its bottom shows. A rule without it is space.
inline constexpr std::uint16_t kBreakRuleLine = 1U << 10U;

// What a block's style record says. Only the fields whose bits are in
// `has` are in the record, and the others here are as nothing said; a bit
// of `fromBook` says the field came from the book's own style sheets and
// not from what the element is.
struct BlockStyle {
  std::uint16_t has = 0;
  std::uint16_t fromBook = 0;
  std::uint8_t align = 0;      // An AlignNumber(): 0 left, 1 right, 2 centre, 3 justified, 4 start, 5 end.
  std::uint8_t direction = 0;  // 0 left to right, 1 right to left.
  std::uint16_t size = 1000;   // Of the reader's text size, in thousandths.
  // The height of a line: a multiple of the text's size in thousandths,
  // or, where that is 0, a length.
  std::uint16_t lineMultiple = 0;
  StyleLength lineHeight;
  StyleLength indent;  // Of the first line.
  // Every enclosing element's margin and padding on that side, added up.
  StyleLength marginLeft;
  StyleLength marginRight;
  StyleLength spaceBefore;
  StyleLength spaceAfter;
  std::uint16_t breaking = 0;  // kBreakPageBefore and the rest.
  std::uint8_t quoteDepth = 0;
  std::uint8_t listDepth = 0;
  std::uint8_t marker = 0;  // What stands before an item of a list: a StyleMarker, as its number.
  std::uint32_t markerNumber = 0;
  // Which table of the chapter, the row and the column, how many of each
  // the cell spans, whether it is a header cell (1), how deep in tables.
  std::uint16_t table = 0;
  std::uint16_t row = 0;
  std::uint16_t column = 0;
  std::uint8_t rowSpan = 0;
  std::uint8_t columnSpan = 0;
  std::uint8_t tableBits = 0;
  std::uint8_t tableDepth = 0;
  // As declared, for a picture.
  StyleLength width;
  StyleLength height;
  // Of a block in a cell: how many blocks back the row of the outermost
  // table it is in begins, and that table, each 0 for a block that begins
  // one. A row is the blocks one after another in its cells, those in
  // tables inside them among them, and a table is its rows one after
  // another; a block in no cell ends both. 65535 is that far or further.
  // And, of a block after the table's first row, how many columns that
  // row's cells of the outermost table reach to, spans counted, held at
  // 255; 0 in the first row, which is not over when its blocks are
  // written, and where it has no such cell.
  std::uint16_t rowStart = 0;
  std::uint16_t tableStart = 0;
  std::uint8_t tableColumns = 0;

  bool operator==(const BlockStyle& other) const noexcept = default;
};

// The most bytes a style record is.
inline constexpr std::size_t kBlockStyleMostBytes = 82;

// Writes a style record, and says how long it is: nothing at all for a
// style that has no field. Fields whose bits are not in `has` are not
// written, and a bit of `fromBook` for such a field is dropped.
std::size_t StoreBlockStyle(const BlockStyle& style, std::span<std::uint8_t, kBlockStyleMostBytes> out) noexcept;
// Reads one. False if `in` is not a style record from end to end: a length
// that is not what its fields come to, a field marked as the book's that
// is not there, an alignment or a direction there is none of.
[[nodiscard]] bool LoadBlockStyle(std::span<const std::uint8_t> in, BlockStyle& style) noexcept;

// A style item: how the text after it is set, until the next style item
// or the block's end. A block begins as one of these is made.
//
// It is not the TextStyle a document's styles come to (epub/style_stack.h),
// though it has the same bits: its size is of the block's size, where
// that one's is of the reader's; its language is a number the chapter
// gives; and whether the size is the book's is not kept.
struct RunStyle {
  std::uint16_t bits = 0;      // kTextBold and the rest (epub/style_values.h).
  std::uint16_t fromBook = 0;  // The same bits: for each, whether the book said so.
  // The class of the font family, 0 to 7 (CssFamilyClass has the six there
  // are), and whether the book named it.
  std::uint8_t familyClass = 0;
  bool familyFromBook = false;
  // Which of the chapter's languages, from 1; 0 for the book's own.
  std::uint8_t language = 0;
  std::uint16_t size = 1000;  // Of the block's size, in thousandths.

  bool operator==(const RunStyle& other) const noexcept = default;
};

// What a link leads to.
enum class LinkKind : std::uint8_t {
  kInside = 0,  // A place in the book.
  kNote,        // A note in the book: the link is its reference.
  kOutside,     // Somewhere that is not the book. Nothing is kept of where.
};

// A picture's bits: it stands in a line of text, and not as its own block.
inline constexpr std::uint16_t kPictureInLine = 1U << 0U;

// What the directory says of a picture the chapter shows.
struct SegmentPicture {
  std::uint16_t number = 0;
  std::uint16_t width = 0;  // In pixels.
  std::uint16_t height = 0;
  bool sized = false;  // Its size could be read.
};

// What the cells of a column of a table come to, in characters (a
// character being a byte that does not go on with the one before; a
// picture is one), each held at 65535: its longest word, a run of
// characters with no space, tab or line end in it; and its longest block.
struct SegmentColumn {
  std::uint16_t word = 0;
  std::uint16_t line = 0;

  bool operator==(const SegmentColumn& other) const noexcept = default;
};

// What the caller must give a SegmentWriter to work in; and, for it to
// keep which characters the text uses, kCharacterSetBytes besides.
inline constexpr std::size_t kSegmentWriterBytes = 20072;
// The most text one call of SegmentWriter::Text() takes.
inline constexpr std::size_t kSegmentMostText = kSegmentMostItem;

// Writes a chapter's segment at the end of a bundle's segments.
//
//   Begin(file, bundle.DataEnd())
//   for each block:
//     BeginBlock(), then Text(), Style(), LinkStart(), LinkEnd() and
//     Picture() as the block has them, then EndBlock()
//   Anchor() wherever an id is met, in a block or between two
//   BeginEndBlocks(), then Step() until it says there is no more
//   SetPictureSize() for each of Pictures() whose size could be read
//   BeginFinish(), then Step() until it says there is no more
//   bundle.Commit(chapter, writer.Chapter())
//
// The file is the bundle's, opened to be changed, and is used by nothing
// else from Begin() to the end. Nothing written is part of the bundle
// until it is committed: a segment that is given up, or cut off by the
// power going, lies past where the segments end and is written over by
// the next.
//
// Its memory is kSegmentWriterBytes the caller gives, and
// kCharacterSetBytes more if it is to keep which characters the text uses;
// none of it grows with the chapter or with a paragraph. It writes whole
// pages, in order. A call writes two pages at the most, and a Step() one.
//
// Text is written as it is given: nothing here looks at what it says but
// to count the characters it uses, to keep which they are where it was
// given the memory for that, and to measure a table's columns. It has to
// be whole characters at each call. Text given in several calls with
// nothing between them is put together into items of about a kilobyte.
// The characters kept are written as the page of characters once the
// blocks are ended; where a character's row has no room in it, that is one
// thing left out. Without that memory no character is looked up, and the
// directory says the chapter's characters were not kept (a chapter with
// no text then says it has none).
//
// A table's columns: a table is the blocks from one whose style says it
// is in a cell and begins its table (kBlockTable and kBlockTableStart, a
// tableStart of 0) up to the next that is in no cell, or begins another
// table, or the blocks' end. What each column of its outermost table comes
// to (SegmentColumn) is measured over the blocks that say they are in
// that table's cells (tableDepth 1) and span one column, a column past
// kSegmentTableColumns counted as the last; and where the columns measured
// reach past the first, a columns page of as many columns as they reach
// (those with no block measured having nothing) is written after the
// table's last block, for kSegmentTables tables at the most, a table after
// those being counted as left out.
//
// Once a call has ended in anything but kOk, every later one ends the
// same way, until Begin().
//
// Used by one task.
class SegmentWriter {
 public:
  // `memory` is kSegmentWriterBytes that begin at a multiple of four, and
  // `characters` kCharacterSetBytes to keep which characters the text uses
  // in, or none (anything shorter is none): both the caller's, alive and
  // left alone for as long as this is in use.
  explicit SegmentWriter(std::span<std::uint8_t> memory, std::span<std::uint8_t> characters = {}) noexcept;

  SegmentWriter(const SegmentWriter&) = delete;
  SegmentWriter& operator=(const SegmentWriter&) = delete;
  ~SegmentWriter() = default;

  // Begins a segment at `offset` of `file`, which is a multiple of
  // kBundleSectorBytes and not past the file's end.
  [[nodiscard]] SegmentStatus Begin(core::BlockFile& file, std::uint32_t offset) noexcept;

  // Begins a block. `level` is 1 to 6 for a heading and 0 for the others.
  // `source` is where in the document whatever began the block began; one
  // that is before the last block's is taken as the last block's.
  [[nodiscard]] SegmentStatus BeginBlock(SegmentBlockKind kind, std::uint8_t level, const BlockStyle& style,
                                         std::uint32_t source) noexcept;
  // Text of the block in hand: kSegmentMostText bytes at the most, and no
  // more than take the block to kSegmentMostBlockCharacters.
  [[nodiscard]] SegmentStatus Text(std::string_view text) noexcept;
  // How the text after this is set.
  [[nodiscard]] SegmentStatus Style(const RunStyle& style) noexcept;
  // The text from here to LinkEnd() is a link to `fragment` of `chapter`:
  // a name of kSegmentMostName bytes at the most, which may be none. No
  // link is begun inside another, and a block ends with none open.
  [[nodiscard]] SegmentStatus LinkStart(LinkKind kind, std::uint16_t chapter, std::string_view fragment) noexcept;
  [[nodiscard]] SegmentStatus LinkEnd() noexcept;
  // A picture: its number among the book's (kSegmentNoPicture for one the
  // book does not have), kPictureInLine or not, its width and height as
  // the document declares them, and the text that stands for it, of
  // kSegmentMostName bytes at the most. It is a character of the block.
  [[nodiscard]] SegmentStatus Picture(std::uint16_t number, std::uint16_t bits, const StyleLength& width,
                                      const StyleLength& height, std::string_view alt) noexcept;
  // Ends the block in hand: `carriedOn` where the block after it carries
  // it on (kBreakCarriesOn), which its end says (SegmentItem::carriedOn).
  [[nodiscard]] SegmentStatus EndBlock(bool carriedOn = false) noexcept;
  // How many characters the block in hand has so far.
  std::uint32_t BlockCharacters() const noexcept { return inBlock_ ? blockCharacters_ : 0U; }

  // An id of the document: here, in the block in hand; or, between blocks,
  // at the start of the next. One that cannot be kept is left out and
  // counted: a name of more than kSegmentMostName bytes, one for which
  // there is no page left, one in a block that is not indexed. A name of
  // no bytes is no id.
  [[nodiscard]] SegmentStatus Anchor(std::string_view name) noexcept;

  // The number a style item gives the language `tag`: the same for the
  // same tag. 0, the book's own, for a tag of no bytes; and for one that
  // cannot be kept (longer than kSegmentMostLanguage, or one more than
  // kSegmentLanguages), which is counted as left out.
  [[nodiscard]] std::uint8_t Language(std::string_view tag) noexcept;

  // Counts `count` more things left out for a limit, which are the
  // caller's to know of.
  void CountLeftOut(std::uint32_t count) noexcept;

  // Ends the blocks: the last index page and the last anchor page are
  // written. Then Step().
  [[nodiscard]] SegmentStatus BeginEndBlocks() noexcept;
  // Once the blocks are ended: how many pictures the chapter shows that
  // the directory has room for, the number of each in rising order, and
  // the size of one, for those whose size could be read.
  std::size_t Pictures() const noexcept { return pictureCount_; }
  std::uint16_t PictureNumber(std::size_t index) const noexcept;
  [[nodiscard]] SegmentStatus SetPictureSize(std::size_t index, std::uint16_t width, std::uint16_t height) noexcept;
  // Writes the directory and what is left of the last page. `state` is
  // kWhole or kCutShort, and `reason` what the chapter's record is to give
  // as why; `sourceBytes` is the document's length. Then Step().
  [[nodiscard]] SegmentStatus BeginFinish(ChapterState state, std::uint8_t reason, std::uint32_t sourceBytes) noexcept;

  // Does the next piece of what was begun. Returns true if there is more
  // to do, false once it is over: Status() says how it ended.
  [[nodiscard]] bool Step() noexcept;
  SegmentStatus Status() const noexcept { return status_; }

  // How many blocks have been ended, and the characters in them.
  std::uint32_t Blocks() const noexcept { return blocks_; }
  std::uint32_t Characters() const noexcept { return characters_; }
  // How many bytes the segment is so far.
  std::uint32_t Bytes() const noexcept { return flushed_ + static_cast<std::uint32_t>(fill_); }
  // How many things have been left out for a limit.
  std::uint32_t LeftOut() const noexcept { return leftOut_; }
  // How many tables have had their columns page written.
  std::size_t Tables() const noexcept { return tables_; }

  // The chapter's record, to be committed: once BeginFinish() and its
  // steps have ended kOk.
  const BundleChapter& Chapter() const noexcept { return chapter_; }

 private:
  enum class Stage : std::uint8_t {
    kIdle,
    kBlocks,         // Blocks are being given.
    kEndIndex,       // The blocks are ended: the last index page,
    kEndAnchors,     // and the last anchor page,
    kEndCharacters,  // and the page of characters, are being written,
    kEndLast,        // and the pictures' records made ready.
    kPictures,       // The pictures' sizes are being given.
    kDirectory,      // The directory is being written,
    kLastPage,       // and what is left of the last page.
    kDone,
  };

  SegmentStatus Fail(SegmentStatus status) noexcept;
  // Adds bytes to the segment, writing a page whenever one is full; the
  // second counts them in the block's checksum as well.
  bool Append(std::span<const std::uint8_t> bytes) noexcept;
  bool AppendToBlock(std::span<const std::uint8_t> bytes) noexcept;
  bool Flush() noexcept;
  // Writes the text item that is being put together, if there is one.
  bool EmitText() noexcept;
  bool EmitItem(std::uint8_t kind, std::uint8_t byte, std::span<const std::uint8_t> bytes) noexcept;
  // Begins the record of the page being filled, notes it for the
  // directory, and gives the page, which is to be added next. Nothing, if
  // that failed.
  std::span<const std::uint8_t> BeginIndexPage() noexcept;
  std::span<const std::uint8_t> BeginAnchorPage() noexcept;
  // Adds what it can of what is waiting, as far as one page written.
  // Returns true once nothing is waiting.
  bool Drain() noexcept;
  void CountCharacters(std::string_view text) noexcept;
  void NotePicture(std::uint16_t number) noexcept;
  // A table's columns: what the block about to begin does to the table in
  // hand, and what the block that has ended adds to its column. False if
  // writing a columns page failed.
  bool TableBefore(const BlockStyle& style) noexcept;
  void MeasureBlock() noexcept;
  bool EndTable() noexcept;

  // The caller's memory, in its parts.
  std::span<std::uint8_t> out_;                    // The page being filled.
  std::span<std::uint8_t> text_;                   // The text item being put together.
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

  // The block in hand.
  bool inBlock_ = false;
  bool linkOpen_ = false;
  std::uint8_t blockKind_ = 0;
  std::uint8_t blockBreaking_ = 0;
  std::uint8_t runClass_ = 0;
  std::uint32_t blockStart_ = 0;
  std::uint32_t blockSource_ = 0;
  std::uint32_t blockCharacters_ = 0;
  std::uint32_t blockChecksum_ = 0;
  std::size_t textFill_ = 0;
  // Of a block measured for its table's column: which column, its
  // characters, the word it is in and its longest.
  bool blockMeasured_ = false;
  std::uint8_t blockColumn_ = 0;
  std::uint32_t blockLetters_ = 0;
  std::uint32_t wordRun_ = 0;
  std::uint32_t blockWord_ = 0;

  // The table in hand: whether there is one, its first block, its columns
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

// The byte of a block's end where the block after it carries it on.
inline constexpr std::uint8_t kEndCarriedOn = 1;

// An item of a block, as a reader gives it. What is not of the item's
// kind is as nothing said.
struct SegmentItem {
  ItemKind kind = ItemKind::kEnd;
  // kText: the text. kLinkStart: the fragment's name. kPicture: the text
  // that stands for it. It lies in the reader's page, and is gone at the
  // next thing asked of the reader. It is the bytes the segment has, which
  // nothing here has looked at.
  std::string_view text;
  RunStyle style;                     // kStyle.
  LinkKind link = LinkKind::kInside;  // kLinkStart: what it leads to,
  std::uint16_t chapter = 0;          // and the chapter.
  std::uint16_t picture = 0;          // kPicture: its number, its bits,
  std::uint16_t pictureBits = 0;      // and its size as declared.
  StyleLength width;
  StyleLength height;
  std::uint32_t characters = 0;  // kEnd: how many characters the block is,
  bool carriedOn = false;        // and whether the block after it carries it on.
};

// A block's head, as a reader gives it.
struct SegmentBlock {
  std::uint8_t kind = 0;  // A SegmentBlockKind, or a number that is none.
  std::uint8_t level = 0;
  BlockStyle style;
  // Which block of the chapter it is, where it begins in the segment, and
  // how many characters the chapter has before it.
  std::uint32_t index = 0;
  std::uint32_t offset = 0;
  std::uint32_t charactersBefore = 0;
};

// A place in a chapter that was looked for.
struct SegmentPlace {
  bool found = false;
  // The place is the chapter's end, after its last block: there is no
  // block to read, and only `block` and `charactersBefore` say anything.
  bool atEnd = false;
  std::uint32_t block = 0;             // Which block,
  std::uint32_t offset = 0;            // where it begins in the segment,
  std::uint32_t charactersBefore = 0;  // the chapter's characters before it,
  std::uint32_t source = 0;            // and where in the document it began.
  std::uint8_t kind = 0;               // What the index says of it: its kind,
  std::uint8_t breaking = 0;           // and the low byte of its bits for breaking.
  // How many characters into the block the place is: for an id, and for a
  // count of characters. It may be past the block's end, where the place
  // is in a block after the last that is indexed.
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
//   BeginOpen(file, record), then Step() until it says there is no more
//   to find a place: BeginFindBlock(), BeginFindCharacters(),
//     BeginFindSource() or BeginFindAnchor(), then Step(); then Place()
//   to read: Seek(place) or SeekStart(); then, for each block,
//     ReadBlock() until it is not kMore, and NextItem() until the item
//     is the block's end, asking again whenever it says kMore
//
// The file is the bundle's, open; the record is the chapter's, which must
// be of a chapter that was imported. Whatever the bytes of the segment
// are, everything asked ends in a status.
//
// A block's items are given as they are read, before its checksum can be
// known: the item that is the block's end is given only if the block is
// what was written, and otherwise the reading ends kDamaged there.
//
// Its memory is a page the caller gives. A Step(), a ReadBlock() and a
// NextItem() each ask the file for one page's worth of bytes at the most,
// which is two reads of storage where they lie across two of the file's
// blocks.
//
// Used by one task.
class SegmentReader {
 public:
  // `page` is kBundlePageBytes that begin at a multiple of four, the
  // caller's, alive and left alone for as long as this is in use.
  explicit SegmentReader(std::span<std::uint8_t> page) noexcept;

  SegmentReader(const SegmentReader&) = delete;
  SegmentReader& operator=(const SegmentReader&) = delete;
  ~SegmentReader() = default;

  // Begins opening the segment `record` says a chapter has in `file`: its
  // directory is read and checked. Then Step().
  [[nodiscard]] SegmentStatus BeginOpen(core::BlockFile& file, const BundleChapter& record) noexcept;
  // The same, to its end, in one call: for a tool or a test.
  [[nodiscard]] SegmentStatus Open(core::BlockFile& file, const BundleChapter& record) noexcept;
  void Close() noexcept;
  bool IsOpen() const noexcept { return open_; }

  // Does the next piece of whatever was begun. Returns true if there is
  // more to do, false once it is over: Status() says how it ended.
  [[nodiscard]] bool Step() noexcept;
  SegmentStatus Status() const noexcept { return status_; }

  // What follows is of an open segment, and not to be asked while a piece
  // of work is under way.

  std::uint32_t Blocks() const noexcept { return blocks_; }
  std::uint32_t Characters() const noexcept { return characters_; }
  std::uint32_t SourceBytes() const noexcept { return sourceBytes_; }
  // How many of the blocks are indexed: the first so many.
  std::uint32_t IndexedBlocks() const noexcept;
  std::size_t IndexPages() const noexcept { return indexPages_; }
  std::size_t AnchorPages() const noexcept { return anchorPages_; }
  std::size_t Pictures() const noexcept { return pictures_; }
  std::size_t Languages() const noexcept { return languages_; }
  // The tag of a language, by the number a style item gives it, from 1.
  // Nothing for a number the chapter has no language of.
  std::string_view Language(std::size_t number) const noexcept;

  // What the directory says of the picture `number`. It uses the page:
  // what the last item gave is gone. `found` is false if the chapter's
  // directory has no such picture.
  [[nodiscard]] SegmentStatus ReadPicture(std::uint16_t number, SegmentPicture& picture, bool& found) noexcept;
  // The same for the picture at a place among the directory's, in their
  // order: for whoever goes through them all.
  [[nodiscard]] SegmentStatus ReadPictureAt(std::size_t index, SegmentPicture& picture) noexcept;

  // How many tables have a columns page.
  std::size_t Tables() const noexcept { return tables_; }
  // Begins reading what the columns page of the table whose first block is
  // `table` says; then Step(), and Columns(). The tables' entries were kept
  // when the segment was opened: a step reads the page, checked, into the
  // page, and what the last item gave is gone; where the chapter has no
  // page for that table, nothing is read.
  [[nodiscard]] SegmentStatus BeginReadColumns(std::uint32_t table) noexcept;
  // What the last reading of a table's columns found, once it has ended
  // kOk: its columns, in their order; none, if the chapter has no page for
  // that table.
  std::span<const SegmentColumn> Columns() const noexcept { return std::span(columns_).first(columnCount_); }
  // The same, to its end, in one call: `count` of the columns, put in
  // `columns`. For a tool or a test.
  [[nodiscard]] SegmentStatus ReadColumns(std::uint32_t table, std::span<SegmentColumn, kSegmentTableColumns> columns,
                                          std::size_t& count) noexcept;
  // The same for the table at a place among the directory's, in the
  // chapter's order, with its first block: for a tool that goes through
  // them all. It reads the table's page: one read of the file, which may be
  // two of storage.
  [[nodiscard]] SegmentStatus ReadColumnsAt(std::size_t index, std::uint32_t& table,
                                            std::span<SegmentColumn, kSegmentTableColumns> columns,
                                            std::size_t& count) noexcept;

  // How many rows the chapter's page of characters has, none for a chapter
  // with no text; whether every character of its text had room there; and
  // whether its characters were kept at all, which they were not where it
  // has no rows and is not whole.
  std::size_t CharacterRows() const noexcept { return characterRows_; }
  bool CharactersWhole() const noexcept { return charactersWhole_; }
  bool CharactersKept() const noexcept { return characterRows_ > 0 || charactersWhole_; }
  // Begins reading the page of characters; then Step(). A step reads the
  // page, checked, into the page: what the last item gave is gone. Once it
  // has ended kOk, CharacterRowAt() gives the page's rows, until the next
  // thing asked of the reader that reads. A page whose rows are not in the
  // order of their numbers, are past the last there is, or have no
  // characters, is damaged.
  [[nodiscard]] SegmentStatus BeginReadCharacters() noexcept;
  // A row of the page read, by its place among them: its number, and a bit
  // for each of its characters (character_set.h). False if there is no
  // such row in hand.
  [[nodiscard]] bool CharacterRowAt(std::size_t index, std::uint32_t& row,
                                    std::span<const std::uint8_t, kCharacterRowBits>& bits) const noexcept;
  // The same, to its end, in one call: the page's characters added to
  // `set`, which is marked not whole where the chapter's characters were
  // not all kept. For a tool or a test.
  [[nodiscard]] SegmentStatus ReadCharacters(CharacterSet& set) noexcept;

  // Begins looking for a place; then Step(), and Place().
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
  // once. `name` must stay as it is until the looking is over.
  [[nodiscard]] SegmentStatus BeginFindAnchor(std::string_view name) noexcept;
  // The same, each to its end in one call: for a tool or a test.
  [[nodiscard]] SegmentStatus FindBlock(std::uint32_t block) noexcept;
  [[nodiscard]] SegmentStatus FindCharacters(std::uint32_t characters) noexcept;
  [[nodiscard]] SegmentStatus FindSource(std::uint32_t source) noexcept;
  [[nodiscard]] SegmentStatus FindAnchor(std::string_view name) noexcept;
  // What the last looking found. `found` is false if there was no such
  // place: a chapter of no blocks, an id the chapter does not have.
  const SegmentPlace& Place() const noexcept { return place_; }
  // The place of another block, from the page of the index the last
  // looking found its block in: for whoever will want the blocks about
  // the one it looked for, and would otherwise look for each. Nothing is
  // read. False if that page has no record of the block, or is no longer
  // in hand: it is in hand from a looking that found a block until the
  // next thing asked of the reader that reads.
  [[nodiscard]] bool PlaceInHand(std::uint32_t block, SegmentPlace& place) const noexcept;

  // Begins reading the anchor page of that number, of AnchorPages(); then
  // Step(). Once that has ended kOk, NextAnchor() gives the page's ids one
  // after another, in the order the document has them, and says false
  // when there are no more. They lie in the page, and are gone at the
  // next thing asked of the reader that is not NextAnchor().
  [[nodiscard]] SegmentStatus BeginReadAnchors(std::size_t page) noexcept;
  [[nodiscard]] bool NextAnchor(SegmentAnchor& anchor) noexcept;

  // Goes to the block at a place that was found and is not the chapter's
  // end; and to the chapter's first block.
  [[nodiscard]] SegmentStatus Seek(const SegmentPlace& place) noexcept;
  [[nodiscard]] SegmentStatus SeekStart() noexcept;
  // Reads the head of the next block. kMore if a page was passed over and
  // the block is still to come; kEnd if there is no block after the last
  // read.
  [[nodiscard]] SegmentStatus ReadBlock(SegmentBlock& block) noexcept;
  // Reads the next item of the block whose head was read. kMore if what
  // was there was passed over: a page, or an item of a kind this does not
  // know, which is counted. After the item that is the block's end, the
  // next block's head is to be read.
  [[nodiscard]] SegmentStatus NextItem(SegmentItem& item) noexcept;
  // How many items of kinds this does not know have been passed over
  // since the segment was opened.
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
    kEntries,    // Looking: the directory's entries for the index pages,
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
  void StepCharacters() noexcept;
  // Copies what of the directory's bytes from `begin` to the end of `kept`
  // the piece just read holds into `kept`.
  void KeepPassing(std::span<const std::uint8_t> piece, std::size_t begin, std::span<std::uint8_t> kept) const noexcept;
  bool CheckDirectory() noexcept;
  // Reads a table's columns page, from where and with the checksum its
  // entry says.
  SegmentStatus LoadColumns(std::uint32_t offset, std::uint32_t checksum,
                            std::span<SegmentColumn, kSegmentTableColumns> columns, std::size_t& count) noexcept;
  // The entry of the index page or the anchor page `number`.
  bool LoadEntry(bool anchors, std::size_t number, Entry& entry) noexcept;
  // Reads the index page `number`, checked, into the page; and says how
  // many records it has.
  bool LoadIndexPage(const Entry& entry, std::size_t number, std::size_t& records) noexcept;
  bool PlaceFromRecord(std::size_t number, std::size_t record) noexcept;
  // What a record of the index page in the page says: false if it says a
  // place outside the chapter's blocks.
  bool RecordPlace(std::size_t number, std::size_t record, SegmentPlace& place) const noexcept;
  void PlaceAtEnd() noexcept;
  void SearchAnchorPage() noexcept;
  std::size_t RecordsInPage(std::size_t number) const noexcept;

  std::span<std::uint8_t> page_;
  core::BlockFile* file_ = nullptr;
  bool open_ = false;
  SegmentStatus status_ = SegmentStatus::kMisused;
  Job job_ = Job::kNone;
  Stage stage_ = Stage::kDirectory;

  // The chapter's record, and what its directory says.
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
  // The tables' entries, kept as the directory goes by: each a table's
  // first block, where its page's body begins and its checksum.
  std::array<std::uint8_t, kSegmentTables * 12> tableEntries_{};

  // The piece of work under way.
  std::uint32_t done_ = 0;      // Opening: how much of the directory has been read,
  std::uint32_t checksum_ = 0;  // and its checksum so far.
  std::uint32_t target_ = 0;    // Looking: what for,
  std::string_view name_;       // or the id's name;
  std::size_t low_ = 0;         // the pages still to be looked among,
  std::size_t high_ = 0;
  std::size_t number_ = 0;  // the page in hand,
  Entry entry_;             // and its entry.
  std::uint32_t into_ = 0;
  bool resolving_ = false;  // An id was found, and its block is being looked up.
  // The page holds a page of the index, checked: which, and how many
  // records it has. Not once anything else has been read.
  bool indexInHand_ = false;
  std::size_t indexNumber_ = 0;
  std::size_t indexRecords_ = 0;
  // An anchor page that was read to be gone through: how long it is, and
  // how far through it NextAnchor() has got. No bytes, once the page has
  // been used for anything else.
  std::size_t anchorsBytes_ = 0;
  std::size_t anchorsAt_ = 0;
  // How many rows of a page of characters the page holds, read and
  // checked: none, once the page has been used for anything else.
  std::size_t charactersInHand_ = 0;
  SegmentPlace place_;
  // The last table's columns read.
  std::array<SegmentColumn, kSegmentTableColumns> columns_{};
  std::size_t columnCount_ = 0;

  // A few of the directory's entries, as last read: which table, from
  // which entry, how many.
  std::array<std::uint8_t, 96> entries_{};
  bool entriesAnchors_ = false;
  std::size_t entriesFirst_ = 0;
  std::size_t entriesCount_ = 0;

  // Reading blocks: where the next record is, which block it is of, and
  // the block in hand.
  std::uint32_t position_ = 0;
  std::uint32_t blockIndex_ = 0;
  std::uint32_t charactersBefore_ = 0;
  bool inBlock_ = false;
  std::uint32_t blockChecksum_ = 0;
  std::uint32_t blockCharacters_ = 0;
  std::uint32_t unknownItems_ = 0;
};

}  // namespace bn::epub

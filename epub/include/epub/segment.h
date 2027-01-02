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

// The part of a book's bundle (epub/bundle.h) that holds one imported chapter,
// called a segment, with the class that writes it and the class that reads it.
//
// A chapter is a sequence of blocks, such as paragraphs, headings, and table
// cells. A block has a style record, and then a sequence of items, such as text
// and pictures. A place in a chapter is a number of characters: each byte of
// text counts as one, each picture as one, and a block with neither as one.
//
// docs/segment.md describes the format. When you change the bytes of a segment,
// raise kBundleFormat.

namespace bn::epub {

// The result of a call to a SegmentWriter or a SegmentReader.
enum class SegmentStatus : std::uint8_t {
  kOk = 0,
  kEnd,          // There is no other block.
  kMore,         // The call did part of the work. Call the function again.
  kDamaged,      // The segment fails a checksum, or holds an impossible value.
  kStoreFailed,  // A storage operation failed.
  kTooBig,       // The segment would not fit in a file.
  kMisused,      // The call is out of order, or an argument is not valid.
};

// Returns the name of a status for diagnostics, such as "ok" or "end".
const char* SegmentStatusName(SegmentStatus status) noexcept;

// The limits of the format. docs/segment.md (Limits) explains what a chapter
// lacks if it exceeds one.
inline constexpr std::size_t kSegmentBlocksInPage = 256;
inline constexpr std::size_t kSegmentIndexPages = 256;
inline constexpr std::size_t kSegmentIndexedBlocks = kSegmentBlocksInPage * kSegmentIndexPages;
inline constexpr std::size_t kSegmentAnchorPages = 128;
// The most bytes in the name of an id, in the fragment of a link, and in the
// alternative text of a picture.
inline constexpr std::size_t kSegmentMostName = 255;
// The most pictures whose sizes the directory holds.
inline constexpr std::size_t kSegmentPictures = 512;
// The most languages that the directory holds, and the most bytes in a
// tag.
inline constexpr std::size_t kSegmentLanguages = 15;
inline constexpr std::size_t kSegmentMostLanguage = 23;
// The most bytes that an item has after its head.
inline constexpr std::size_t kSegmentMostItem = 4088;
// The most characters in a block. The importer divides a longer paragraph into
// several blocks (kBreakCarriesOn). The limit bounds the work for a page that
// begins partway down a block, because the pager lays out the block from its
// start. SegmentReader treats a longer block as damaged.
inline constexpr std::uint32_t kSegmentMostBlockCharacters = 8192;
// The number that a picture item has if the book lacks the picture.
inline constexpr std::uint16_t kSegmentNoPicture = 65535;
// The most columns pages in a chapter, and the most columns in one.
inline constexpr std::size_t kSegmentTables = 64;
inline constexpr std::size_t kSegmentTableColumns = 16;

// The kinds of the records that are pages.
inline constexpr std::uint8_t kSegmentIndexPage = 0xF0;
inline constexpr std::uint8_t kSegmentAnchorPage = 0xF1;
inline constexpr std::uint8_t kSegmentColumnsPage = 0xF2;
inline constexpr std::uint8_t kSegmentCharactersPage = 0xF3;
// A bit in the directory's count of rows of characters. The writer sets it if
// the page of characters lacks some of the chapter's characters.
inline constexpr std::uint16_t kSegmentCharactersLeftOut = 0x8000;

// The kinds of block, with the numbers that a segment stores: the kinds of
// document_blocks.h, and a picture outside a line of text. They begin at 1, so
// that no record begins with a zero. SegmentReader returns the number in the
// segment, even if it is none of these.
enum class SegmentBlockKind : std::uint8_t {
  kParagraph = 1,
  kHeading,  // Its level is 1 to 6.
  kListItem,
  kPicture,  // A picture outside a line of text.
  kRule,
  kTableCell,
};

// Returns the name of a kind, such as "paragraph" or "list-item", or "?" for a
// number that is not a kind.
const char* SegmentBlockKindName(std::uint8_t kind) noexcept;

// The fields that a block's style record may have, as the bits of its two masks
// (BlockStyle::has and BlockStyle::fromBook).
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

// The bits of BlockStyle::breaking: how pages may break around the block, and
// other facts that the pager needs before it reads the block. The index holds
// them too.
inline constexpr std::uint16_t kBreakPageBefore = 1U << 0U;
inline constexpr std::uint16_t kBreakKeepWithNext = 1U << 1U;
inline constexpr std::uint16_t kBreakKeepTogether = 1U << 2U;
// The block keeps its white space as written, as a `pre` does. The spaces that
// begin a line of its text are the line's indentation.
inline constexpr std::uint16_t kBreakSpaceAsWritten = 1U << 3U;
inline constexpr std::uint16_t kBreakFloated = 1U << 4U;
// The block is part of a note: it begins inside an element that the book marks
// as a note (document_blocks.h).
inline constexpr std::uint16_t kBreakNote = 1U << 5U;
inline constexpr std::uint16_t kBreakCentred = 1U << 6U;  // The left and right margins are `auto`.
// The block continues the previous block: the two are parts of one paragraph
// that is longer than kSegmentMostBlockCharacters. The block has the style
// record of the paragraph's first block, without the indent, the space before,
// the marker, and the drop cap. It also lacks the bits kBreakPageBefore,
// kBreakNoteStart, and kBreakKeepWithPrevious.
inline constexpr std::uint16_t kBreakCarriesOn = 1U << 7U;
// The number of characters in the block's drop cap, 0 to 3. They are the first
// characters of the block's text, and have the style of the style item before
// them. A picture counts as one character.
inline constexpr unsigned kBreakDroppedShift = 8;
inline constexpr std::uint16_t kBreakDropped = 3U << kBreakDroppedShift;
// The most characters that a drop cap can have.
inline constexpr unsigned kMostDropped = kBreakDropped >> kBreakDroppedShift;
// A rule (SegmentBlockKind::kRule) that appears as a line, because its top or
// bottom border shows. A rule without this bit is only space.
inline constexpr std::uint16_t kBreakRuleLine = 1U << 10U;
// No page may end between the previous block and this block. The previous block
// can request the same with kBreakKeepWithNext.
inline constexpr std::uint16_t kBreakKeepWithPrevious = 1U << 11U;
// The first block of a note. This bit separates two consecutive notes.
inline constexpr std::uint16_t kBreakNoteStart = 1U << 12U;

// The marker of an outer list item, in the first block of an inner item. A
// block that is the first of both items holds both markers (BlockStyle::outer).
struct OuterMarker {
  std::uint8_t marker = 0;  // A StyleMarker, as its number.
  std::uint32_t number = 0;
  // The distance from the start side of the outer item to the start side of the
  // block: the sum of the margins and paddings of the block elements between
  // them. The pager places the marker outside the item's start side.
  StyleLength offset;

  bool operator==(const OuterMarker& other) const noexcept = default;
};

// The contents of a block's style record. The record holds only the fields
// whose bits are set in `has`, and the other members have their defaults. A bit
// in `fromBook` means that the book's style sheets set the field. Without it,
// the field comes from the element itself, as the indentation of a list does.
struct BlockStyle {
  std::uint16_t has = 0;
  std::uint16_t fromBook = 0;
  std::uint8_t align = 0;      // An AlignNumber(): 0 left, 1 right, 2 center, 3 justified, 4 start, 5 end.
  std::uint8_t direction = 0;  // 0 left to right, 1 right to left.
  std::uint16_t size = 1000;   // In thousandths of the reader's text size.
  // The line height: a multiple of the text's size, in thousandths, or
  // `lineHeight` if the multiple is 0.
  std::uint16_t lineMultiple = 0;
  StyleLength lineHeight;
  StyleLength indent;  // The indent of the first line.
  // The sum of the margins and paddings of all the enclosing elements on that
  // side.
  StyleLength marginLeft;
  StyleLength marginRight;
  StyleLength spaceBefore;
  StyleLength spaceAfter;
  std::uint16_t breaking = 0;  // The kBreak bits.
  std::uint8_t quoteDepth = 0;
  std::uint8_t listDepth = 0;
  // The marker of a list item, as the number of a StyleMarker. The record has
  // six bits for it, so it is below 64.
  std::uint8_t marker = 0;
  std::uint32_t markerNumber = 0;
  // The markers of the outer items whose first block this block also is, from
  // the nearest item outward, and their number.
  std::uint8_t outerMarkers = 0;
  std::array<OuterMarker, kMostOuterMarkers> outer{};
  // For a block in a cell: the number of the table in the chapter, the cell's
  // row and column, the rows and columns that it spans, whether it is a header
  // cell (`tableBits` is 1), and the number of tables around the block.
  std::uint16_t table = 0;
  std::uint16_t row = 0;
  std::uint16_t column = 0;
  std::uint8_t rowSpan = 0;
  std::uint8_t columnSpan = 0;
  std::uint8_t tableBits = 0;
  std::uint8_t tableDepth = 0;
  // The declared width of a block that has kBreakCentred. The importer never
  // sets the height.
  StyleLength width;
  StyleLength height;
  // For a block in a cell: the number of blocks from the start of its row to
  // this block, and from the start of its table to this block. Both refer to
  // the outermost table that contains the block. 65,535 means that many or
  // more. A block in no cell ends the row and the table.
  std::uint16_t rowStart = 0;
  std::uint16_t tableStart = 0;
  // The number of columns that the cells of the outermost table's first row
  // reach, at most 255. A cell that spans several columns reaches the last of
  // them. The number is 0 for a block in the first row, because that row is not
  // complete when the importer writes the block. It is also 0 if the first row
  // has no cells of its own, only cells of tables inside it.
  std::uint8_t tableColumns = 0;

  bool operator==(const BlockStyle& other) const noexcept = default;
};

// The most bytes in a style record.
inline constexpr std::size_t kBlockStyleMostBytes = 115;

// Writes the style record of `style`, and returns its length, which is 0 if
// `style` has no fields. Ignores the bits of `fromBook` for fields that are not
// in `has`, and any outer markers after the first kMostOuterMarkers.
std::size_t StoreBlockStyle(const BlockStyle& style, std::span<std::uint8_t, kBlockStyleMostBytes> out) noexcept;
// Reads a style record that occupies all of `in`. Returns false if the record
// is not valid: its length does not match its fields, `fromBook` names a field
// that is not in `has`, an alignment or a direction does not exist, or it has
// more than kMostOuterMarkers outer markers.
[[nodiscard]] bool LoadBlockStyle(std::span<const std::uint8_t> in, BlockStyle& style) noexcept;

// A style item: the style of the text after it, until the next style item or
// the end of the block. Text before the first style item has the default
// RunStyle.
//
// TextStyle (epub/style_stack.h) has the same bits, but its size is relative to
// the reader's text size, and its language number is the style stack's.
struct RunStyle {
  std::uint16_t bits = 0;      // kTextBold and the rest (epub/style_values.h).
  std::uint16_t fromBook = 0;  // The bits that the book's style sheets set.
  // The class of the font family, a CssFamilyClass as its number, and whether
  // the book declared the family.
  std::uint8_t familyClass = 0;
  bool familyFromBook = false;
  std::uint32_t familyKey = 0;  // CssFamilyKey of the first requested face.
  // The number of the text's language (SegmentWriter::Language()), or 0 for the
  // book's language.
  std::uint8_t language = 0;
  std::uint16_t size = 1000;  // In thousandths of the block's size.
  // The space added after each character, in thousandths of the reader's text
  // size. A negative value moves the characters closer together.
  std::int16_t letterSpacing = 0;

  bool operator==(const RunStyle& other) const noexcept = default;
};

// The kinds of link.
enum class LinkKind : std::uint8_t {
  kInside = 0,    // A place in the book.
  kNote,          // A reference to a note that the book marks as one.
  kOutside,       // A place outside the book. The segment does not record the address.
  kInferredNote,  // A probable reference to a note: raised text, or a link to a non-linear chapter.
  kBacklink,      // A link that the book marks as the way back from a note.
};

constexpr bool IsNoteLink(LinkKind kind) noexcept { return kind == LinkKind::kNote || kind == LinkKind::kInferredNote; }

// The bit of a picture item that means that the picture is an inline picture.
inline constexpr std::uint16_t kPictureInLine = 1U << 0U;

// The directory's entry for a picture that the chapter shows.
struct SegmentPicture {
  std::uint16_t number = 0;
  std::uint16_t width = 0;  // In pixels.
  std::uint16_t height = 0;
  bool sized = false;  // Whether the importer could read the size.
};

// The measurements of a column of a table: the numbers of characters in its
// longest word and in its longest block, each at most 65,535. A word ends at a
// space, a tab, or a line end. These are characters of UTF-8, not bytes, and a
// picture counts as one.
struct SegmentColumn {
  std::uint16_t word = 0;
  std::uint16_t line = 0;

  bool operator==(const SegmentColumn& other) const noexcept = default;
};

// The memory that a SegmentWriter needs, without the memory for the characters
// that the text uses (kCharacterSetBytes).
inline constexpr std::size_t kSegmentWriterBytes = 20072;
// The most bytes of text that one call of SegmentWriter::Text() accepts.
inline constexpr std::size_t kSegmentMostText = kSegmentMostItem;

// Writes a segment after the last segment of a bundle. docs/segment.md explains
// the design. Call the functions in this order:
//
//   Begin(file, bundle.DataEnd())
//   for each block: BeginBlock(), the functions that add items, EndBlock()
//   Anchor() for each id, in a block or between two
//   BeginEndBlocks(), then Step() until it returns false
//   SetPictureSize() for each of Pictures() that has a size
//   BeginFinish(), then Step() until it returns false
//   commit Chapter() to the bundle
//
// A call writes at most two pages, and Step() at most one. Nothing else may
// write to the bundle's file until the last step. The segment becomes part of
// the bundle only when the caller commits it.
//
// After a call fails, every later call returns the same status, until Begin().
//
// Used by one task.
class SegmentWriter {
 public:
  // `memory` must have kSegmentWriterBytes, and begin at a multiple of four.
  // `characters` must have kCharacterSetBytes if the segment is to have a page
  // of characters. If it is shorter, the writer does not keep the characters.
  // Both must outlast this object, and nothing else may change them.
  explicit SegmentWriter(std::span<std::uint8_t> memory, std::span<std::uint8_t> characters = {}) noexcept;

  SegmentWriter(const SegmentWriter&) = delete;
  SegmentWriter& operator=(const SegmentWriter&) = delete;
  ~SegmentWriter() = default;

  // Begins a segment at `offset` in `file`. `offset` must be a multiple of
  // kBundleSectorBytes, and not past the end of the file.
  [[nodiscard]] SegmentStatus Begin(core::BlockFile& file, std::uint32_t offset) noexcept;

  // Begins a block. `level` is 1 to 6 for a heading, and 0 for any other block.
  // `source` is the offset in the document of the tag or the text that began
  // the block. If it is lower than the previous block's offset, the writer
  // stores the previous block's offset.
  [[nodiscard]] SegmentStatus BeginBlock(SegmentBlockKind kind, std::uint8_t level, const BlockStyle& style,
                                         std::uint32_t source) noexcept;
  // Adds text to the block. Fails with kMisused if `text` has more than
  // kSegmentMostText bytes, or if the block would have more than
  // kSegmentMostBlockCharacters. `text` must consist of whole characters.
  [[nodiscard]] SegmentStatus Text(std::string_view text) noexcept;
  // Sets the style of the text that follows.
  [[nodiscard]] SegmentStatus Style(const RunStyle& style) noexcept;
  // Begins a link to the id `fragment` in `chapter`. `fragment` has at most
  // kSegmentMostName bytes, and may be empty. Links cannot be nested, and the
  // caller must call LinkEnd() before EndBlock().
  [[nodiscard]] SegmentStatus LinkStart(LinkKind kind, std::uint16_t chapter, std::string_view fragment) noexcept;
  [[nodiscard]] SegmentStatus LinkEnd() noexcept;
  // Adds a picture. `number` is its number among the book's pictures, or
  // kSegmentNoPicture, and `bits` is kPictureInLine or 0. `width` and `height`
  // are the size that the document declares. `alt` is the alternative text, of
  // at most kSegmentMostName bytes.
  [[nodiscard]] SegmentStatus Picture(std::uint16_t number, std::uint16_t bits, const StyleLength& width,
                                      const StyleLength& height, std::string_view alt) noexcept;
  // Ends the block. `carriedOn` is whether the next block continues it
  // (kBreakCarriesOn).
  [[nodiscard]] SegmentStatus EndBlock(bool carriedOn = false) noexcept;
  // The number of characters in the current block so far.
  std::uint32_t BlockCharacters() const noexcept { return inBlock_ ? blockCharacters_ : 0U; }

  // Records an id of the document at the current place in the block, or at the
  // start of the next block if no block is open. Ignores an empty name. If the
  // id exceeds a limit, the writer leaves it out and counts it.
  [[nodiscard]] SegmentStatus Anchor(std::string_view name) noexcept;

  // Returns the number of the language `tag` for RunStyle::language, and adds
  // the tag to the chapter's languages if it is new. Returns 0, the book's
  // language, if `tag` is empty. If the tag exceeds a limit, the writer counts
  // it as left out, and also returns 0.
  [[nodiscard]] std::uint8_t Language(std::string_view tag) noexcept;

  // Adds `count` to LeftOut(), for the things that the caller left out.
  void CountLeftOut(std::uint32_t count) noexcept;

  // Ends the blocks, and begins to write the last pages. Then call Step() until
  // it returns false.
  [[nodiscard]] SegmentStatus BeginEndBlocks() noexcept;
  // The pictures in the directory: their count, and the number of each among
  // the book's pictures, in ascending order. Call SetPictureSize() only after
  // the steps of BeginEndBlocks(), and before BeginFinish().
  std::size_t Pictures() const noexcept { return pictureCount_; }
  std::uint16_t PictureNumber(std::size_t index) const noexcept;
  [[nodiscard]] SegmentStatus SetPictureSize(std::size_t index, std::uint16_t width, std::uint16_t height) noexcept;
  // Begins to write the directory and the rest of the last page. `state` must
  // be kWhole, kCutShort, or kStarted. `reason` is the value for
  // BundleChapter::reason, and `sourceBytes` is how far the importer read the
  // document. Then call Step() until it returns false.
  [[nodiscard]] SegmentStatus BeginFinish(ChapterState state, std::uint8_t reason, std::uint32_t sourceBytes) noexcept;

  // Does the next part of the work, and returns whether there is more. After it
  // returns false, Status() returns the result.
  [[nodiscard]] bool Step() noexcept;
  SegmentStatus Status() const noexcept { return status_; }

  // The number of blocks that have ended, and the characters in them.
  std::uint32_t Blocks() const noexcept { return blocks_; }
  std::uint32_t Characters() const noexcept { return characters_; }
  // The length of the segment so far.
  std::uint32_t Bytes() const noexcept { return flushed_ + static_cast<std::uint32_t>(fill_); }
  // The number of things left out because of a limit.
  std::uint32_t LeftOut() const noexcept { return leftOut_; }
  // The number of columns pages.
  std::size_t Tables() const noexcept { return tables_; }

  // The chapter's record. It is complete once the steps of BeginFinish() have
  // ended in kOk.
  const BundleChapter& Chapter() const noexcept { return chapter_; }
  // Returns whether the segment has an id. Valid at the same time as Chapter().
  bool HasAnchors() const noexcept { return anchorPages_ != 0; }

 private:
  enum class Stage : std::uint8_t {
    kIdle,
    kBlocks,         // The caller is passing blocks.
    kEndIndex,       // Step() writes the last index page next.
    kEndAnchors,     // Step() writes the last anchor page next.
    kEndCharacters,  // Step() writes the page of characters next.
    kEndLast,        // Step() prepares the pictures' entries next.
    kPictures,       // The caller is passing the pictures' sizes.
    kDirectory,      // Step() writes the directory, one part after another.
    kLastPage,       // Step() writes the rest of the last page next.
    kDone,
  };

  SegmentStatus Fail(SegmentStatus status) noexcept;
  // Adds bytes to the segment, and writes each page that becomes full.
  // AppendToBlock() also adds the bytes to the block's checksum. Both return
  // false if a write fails.
  bool Append(std::span<const std::uint8_t> bytes) noexcept;
  bool AppendToBlock(std::span<const std::uint8_t> bytes) noexcept;
  bool Flush() noexcept;
  // Adds the text item in text_ to the segment, if it has any text.
  bool EmitText() noexcept;
  bool EmitItem(std::uint8_t kind, std::uint8_t byte, std::span<const std::uint8_t> bytes) noexcept;
  // Adds the head of the page to the segment, stores the page's entry for the
  // directory, and returns the page, which the caller must add next. Returns an
  // empty span on failure.
  std::span<const std::uint8_t> BeginIndexPage() noexcept;
  std::span<const std::uint8_t> BeginAnchorPage() noexcept;
  // Adds bytes of waiting_ to the segment until a page is full, and writes that
  // page. Returns whether waiting_ is empty.
  bool Drain() noexcept;
  void CountCharacters(std::string_view text) noexcept;
  void NotePicture(std::uint16_t number) noexcept;
  // Ends the current table, or begins a new one, if the style of the next block
  // requires it. Returns false if it could not write the columns page.
  bool TableBefore(const BlockStyle& style) noexcept;
  // Adds the measurements of the block that has ended to its column.
  void MeasureBlock() noexcept;
  bool EndTable() noexcept;

  // The parts of the caller's memory. After the last index page, index_ holds
  // the pictures' entries for the directory.
  std::span<std::uint8_t> out_;                    // The page being filled.
  std::span<std::uint8_t> text_;                   // The text item being filled, after room for its head.
  std::span<std::uint8_t> index_;                  // The index page being filled.
  std::span<std::uint8_t> anchors_;                // The anchor page being filled.
  std::span<std::uint8_t> indexEntries_;           // The directory's entries for the index pages.
  std::span<std::uint8_t> anchorEntries_;          // The directory's entries for the anchor pages.
  std::span<std::uint8_t> pictures_;               // The numbers of the pictures, in ascending order.
  std::span<std::uint8_t> tags_;                   // The languages' tags, each after its length.
  std::span<std::uint8_t> tableEntries_;           // The directory's entries for the columns pages.
  CharacterSet characterSet_;                      // The characters that the text uses.
  std::array<std::uint8_t, 8> charactersEntry_{};  // The directory's entry for the page of characters.

  core::BlockFile* file_ = nullptr;
  SegmentStatus status_ = SegmentStatus::kMisused;
  Stage stage_ = Stage::kIdle;
  std::uint32_t offset_ = 0;   // The offset of the segment in the file.
  std::uint32_t flushed_ = 0;  // The bytes of the segment in the file.
  std::size_t fill_ = 0;       // The bytes in out_, which are not in the file yet.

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
  // If the writer measures the block for a table: the block's column, its
  // number of characters, the length of its last word so far, and the length of
  // its longest word before that.
  bool blockMeasured_ = false;
  std::uint8_t blockColumn_ = 0;
  std::uint32_t blockLetters_ = 0;
  std::uint32_t wordRun_ = 0;
  std::uint32_t blockWord_ = 0;

  // The current table: whether there is one, its first block, its columns, and
  // the number of columns that the measured blocks reach.
  bool tableOpen_ = false;
  std::uint32_t tableFirst_ = 0;
  std::array<SegmentColumn, kSegmentTableColumns> columns_{};
  std::size_t columnsMeasured_ = 0;
  std::size_t tables_ = 0;  // The number of columns pages.

  // The chapter so far.
  std::uint32_t blocks_ = 0;
  std::uint32_t characters_ = 0;
  std::uint32_t leftOut_ = 0;
  std::uint32_t lastSource_ = 0;
  std::size_t indexPages_ = 0;    // The complete index pages.
  std::size_t indexRecords_ = 0;  // The records in index_.
  std::uint32_t indexFirst_ = 0;  // The chapter's characters before the first block in index_.
  std::size_t anchorPages_ = 0;   // The complete anchor pages.
  std::size_t anchorFill_ = 0;    // The bytes in anchors_.
  std::size_t anchorIds_ = 0;     // The ids in anchors_.
  std::size_t pictureCount_ = 0;
  std::size_t languages_ = 0;
  std::size_t tagsFill_ = 0;

  // The bytes that Step() still has to add to the segment, and whether they are
  // part of the directory.
  std::span<const std::uint8_t> waiting_;
  bool waitingInDirectory_ = false;
  // Whether the caller provided the memory for the characters.
  bool keepCharacters_ = false;
  std::size_t directoryPart_ = 0;  // The next part of the directory to add.
  std::uint32_t directoryOffset_ = 0;
  std::uint32_t directoryChecksum_ = 0;

  BundleChapter chapter_;
};

// The kinds of item, with the numbers that a segment stores.
enum class ItemKind : std::uint8_t {
  kText = 1,
  kStyle,
  kLinkStart,
  kLinkEnd,
  kPicture,
  kEnd,
};

// The second byte of an end item if the next block continues the block.
inline constexpr std::uint8_t kEndCarriedOn = 1;

// An item that SegmentReader returns. The members that do not belong to the
// item's kind have their defaults.
struct SegmentItem {
  ItemKind kind = ItemKind::kEnd;
  // kText: the text. kLinkStart: the id to which the link leads. kPicture: the
  // alternative text. It is in the segment reader's page, and is valid until
  // the next call that reads, except PeekEnd(). It may not be valid UTF-8.
  std::string_view text;
  // kStyle:
  RunStyle style;
  // kLinkStart: the kind of link, and the chapter to which it leads.
  LinkKind link = LinkKind::kInside;
  std::uint16_t chapter = 0;
  // kPicture: its number, its bits, and the size that the document declares.
  std::uint16_t picture = 0;
  std::uint16_t pictureBits = 0;
  StyleLength width;
  StyleLength height;
  // kEnd: the block's length, and whether the next block continues it.
  std::uint32_t characters = 0;
  bool carriedOn = false;
};

// The head of a block that SegmentReader returns.
struct SegmentBlock {
  std::uint8_t kind = 0;  // A SegmentBlockKind, or a number that is not one.
  std::uint8_t level = 0;
  BlockStyle style;
  // The block's number in the chapter, its offset in the segment, and the
  // number of characters before it in the chapter.
  std::uint32_t index = 0;
  std::uint32_t offset = 0;
  std::uint32_t charactersBefore = 0;
};

// The result of a search for a place in a chapter.
struct SegmentPlace {
  bool found = false;
  // Whether the place is the end of the chapter, after its last block. Only
  // `block` and `charactersBefore` are then meaningful.
  bool atEnd = false;
  std::uint32_t block = 0;             // The number of the block that contains the place.
  std::uint32_t offset = 0;            // The block's offset in the segment.
  std::uint32_t charactersBefore = 0;  // The characters before the block in the chapter.
  std::uint32_t source = 0;            // The block's offset in the source document.
  std::uint8_t kind = 0;               // The block's kind.
  std::uint16_t breaking = 0;          // The block's breaking bits.
  // The characters between the start of the block and the place, after a search
  // for a character or an id. It is past the block's end if the character is in
  // a later block that the index does not include.
  std::uint32_t into = 0;
};

// An id from an anchor page.
struct SegmentAnchor {
  std::string_view name;
  // The number of its block, which is SegmentReader::Blocks() for an id after
  // the last block, and the number of characters before it in the block.
  std::uint32_t block = 0;
  std::uint32_t into = 0;
};

// Reads a segment. docs/segment.md explains the design. Call the functions in
// this order:
//
//   BeginOpen(file, record), then Step() until it returns false
//   to find a place: a BeginFind function, then Step(), then Place()
//   to read: Seek() or SeekStart(); then for each block, ReadBlock() while it
//     returns kMore, and NextItem() until it returns the end item
//
// No call requests more than a page of data from the file, except the functions
// that are only for tools and tests.
//
// NextItem() returns items before it can check the block's checksum. If the
// check fails, it returns kDamaged instead of the end item.
//
// Used by one task.
class SegmentReader {
 public:
  // `page` must have kBundlePageBytes, and begin at a multiple of four. It must
  // outlast this object, and nothing else may change it.
  explicit SegmentReader(std::span<std::uint8_t> page) noexcept;

  SegmentReader(const SegmentReader&) = delete;
  SegmentReader& operator=(const SegmentReader&) = delete;
  ~SegmentReader() = default;

  // Begins to open the segment that `record` describes in the bundle's file, by
  // reading and checking the directory. Then call Step() until it returns
  // false. `file` must stay open while the segment is open.
  [[nodiscard]] SegmentStatus BeginOpen(core::BlockFile& file, const BundleChapter& record) noexcept;
  // Does all the work of BeginOpen() in one call, for tools and tests.
  [[nodiscard]] SegmentStatus Open(core::BlockFile& file, const BundleChapter& record) noexcept;
  void Close() noexcept;
  bool IsOpen() const noexcept { return open_; }

  // Does the next part of the work that a Begin function began, and returns
  // whether there is more. After it returns false, Status() returns the result.
  [[nodiscard]] bool Step() noexcept;
  SegmentStatus Status() const noexcept { return status_; }
  // Abandons the work that a Begin function began, so that the caller can begin
  // other work. If the function was BeginOpen(), the segment is closed.
  void GiveUp() noexcept;

  // Call the functions below only while the segment is open, and not between a
  // Begin function and its last Step().

  std::uint32_t Blocks() const noexcept { return blocks_; }
  std::uint32_t Characters() const noexcept { return characters_; }
  std::uint32_t SourceBytes() const noexcept { return sourceBytes_; }
  // The number of blocks in the index, which are the first blocks.
  std::uint32_t IndexedBlocks() const noexcept;
  std::size_t IndexPages() const noexcept { return indexPages_; }
  std::size_t AnchorPages() const noexcept { return anchorPages_; }
  std::size_t Pictures() const noexcept { return pictures_; }
  std::size_t Languages() const noexcept { return languages_; }
  // Returns the tag of a language by its number in a style item
  // (RunStyle::language), or an empty text if the chapter has no such language.
  std::string_view Language(std::size_t number) const noexcept;

  // Returns the directory's entry for the picture `number`, or std::nullopt if
  // it has none. The read invalidates the text of the last item.
  [[nodiscard]] std::expected<std::optional<SegmentPicture>, SegmentStatus> ReadPicture(std::uint16_t number) noexcept;
  // Returns the entry at `index` in the directory, for code that reads them
  // all.
  [[nodiscard]] std::expected<SegmentPicture, SegmentStatus> ReadPictureAt(std::size_t index) noexcept;

  // The number of columns pages.
  std::size_t Tables() const noexcept { return tables_; }
  // Returns whether the table whose first block is `table` may have a cell that
  // spans one column and is not in the first column. Reads nothing: a table
  // with such a cell has a columns page, unless the directory is full.
  bool MayHaveColumns(std::uint32_t table) const noexcept;
  // Begins to read the columns page of the table whose first block is `table`.
  // Then call Step() until it returns false, and then Columns(). The read
  // invalidates the text of the last item.
  [[nodiscard]] SegmentStatus BeginReadColumns(std::uint32_t table) noexcept;
  // The columns that BeginReadColumns() read, or none if the table has no
  // columns page.
  std::span<const SegmentColumn> Columns() const noexcept { return std::span(columns_).first(columnCount_); }
  // Does all the work of BeginReadColumns() in one call, for tools and tests.
  // Writes the columns to `columns`, and returns their number.
  [[nodiscard]] std::expected<std::size_t, SegmentStatus> ReadColumns(
      std::uint32_t table, std::span<SegmentColumn, kSegmentTableColumns> columns) noexcept;
  // Reads the columns page at `index` in the directory, for a tool that reads
  // them all. Sets `table` to the table's first block.
  [[nodiscard]] SegmentStatus ReadColumnsAt(std::size_t index, std::uint32_t& table,
                                            std::span<SegmentColumn, kSegmentTableColumns> columns,
                                            std::size_t& count) noexcept;

  // CharacterRows() returns the number of rows in the page of characters, or 0
  // if the chapter has no such page. CharactersWhole() returns whether the page
  // has all the characters of the text. CharactersKept() returns false if the
  // chapter has text but the writer had no memory to keep its characters.
  std::size_t CharacterRows() const noexcept { return characterRows_; }
  bool CharactersWhole() const noexcept { return charactersWhole_; }
  bool CharactersKept() const noexcept { return characterRows_ > 0 || charactersWhole_; }
  // Begins to read the page of characters. Then call Step() until it returns
  // false. CharacterRowAt() then returns the rows, until the next call that
  // reads. The read invalidates the text of the last item.
  [[nodiscard]] SegmentStatus BeginReadCharacters() noexcept;
  // Sets `row` to the number of the row at `index`, and `bits` to its
  // characters (character_set.h). Returns false if the segment reader does not
  // hold that row.
  [[nodiscard]] bool CharacterRowAt(std::size_t index, std::uint32_t& row,
                                    std::span<const std::uint8_t, kCharacterRowBits>& bits) const noexcept;
  // Does all the work of BeginReadCharacters() in one call, for tools and
  // tests. Adds the characters to `set`, and calls set.MarkNotWhole() if the
  // page lacks some of the chapter's characters.
  [[nodiscard]] SegmentStatus ReadCharacters(CharacterSet& set) noexcept;

  // Each of these begins a search. Then call Step() until it returns false, and
  // then Place().
  //
  // BeginFindBlock() finds the block with that number, if the index has it.
  [[nodiscard]] SegmentStatus BeginFindBlock(std::uint32_t block) noexcept;
  // Finds the block that contains the character with that number, counted from
  // 0. Finds the end of the chapter if the number is not below Characters().
  [[nodiscard]] SegmentStatus BeginFindCharacters(std::uint32_t characters) noexcept;
  // Finds the last block in the index that begins at or before the offset
  // `source` in the source document, or the first block if none does.
  [[nodiscard]] SegmentStatus BeginFindSource(std::uint32_t source) noexcept;
  // Finds the first id with that name. `name` must stay valid until the search
  // ends.
  [[nodiscard]] SegmentStatus BeginFindAnchor(std::string_view name) noexcept;
  // Each of these does a whole search in one call, for tools and tests.
  [[nodiscard]] SegmentStatus FindBlock(std::uint32_t block) noexcept;
  [[nodiscard]] SegmentStatus FindCharacters(std::uint32_t characters) noexcept;
  [[nodiscard]] SegmentStatus FindSource(std::uint32_t source) noexcept;
  [[nodiscard]] SegmentStatus FindAnchor(std::string_view name) noexcept;
  // The result of the last search. `found` is false if the chapter has no such
  // place.
  const SegmentPlace& Place() const noexcept { return place_; }
  // Sets `place` to the place of another block on the index page in which the
  // last search found its block, without a read. Returns false if the page does
  // not include the block, or if any other call has read since.
  [[nodiscard]] bool PlaceInHand(std::uint32_t block, SegmentPlace& place) const noexcept;

  // Begins to read an anchor page, by its number below AnchorPages(). Then call
  // Step() until it returns false. NextAnchor() then returns the page's ids in
  // the document's order, and returns false after the last. The names are valid
  // until the next call other than NextAnchor().
  [[nodiscard]] SegmentStatus BeginReadAnchors(std::size_t page) noexcept;
  [[nodiscard]] bool NextAnchor(SegmentAnchor& anchor) noexcept;

  // Seek() makes the block at `place` the next block to read. `place` must come
  // from a search, and not be the end of the chapter. SeekStart() makes the
  // first block the next block to read.
  [[nodiscard]] SegmentStatus Seek(const SegmentPlace& place) noexcept;
  [[nodiscard]] SegmentStatus SeekStart() noexcept;
  // Reads the head of the next block. Returns kMore if it skipped a page, or
  // read part of an anchor page, before the block. Returns kEnd if there is no
  // other block.
  [[nodiscard]] SegmentStatus ReadBlock(SegmentBlock& block) noexcept;
  // Reads the next item of the block. Returns kMore if it read part of an
  // anchor page, or skipped an item of an unknown kind. After the end item,
  // call ReadBlock() for the next block.
  [[nodiscard]] SegmentStatus NextItem(SegmentItem& item) noexcept;
  // Sets `ends` to whether the next record is the end of a block that the next
  // block does not continue. Does not invalidate the text of the last item. The
  // caller must still read the end item with NextItem(), which checks the
  // block.
  [[nodiscard]] SegmentStatus PeekEnd(bool& ends) noexcept;
  // Appends the next text item to `text`, which must be the text that
  // NextItem() or this function returned last, and returns kMore. Returns kOk
  // if the next record is not text, or if the text would exceed
  // kSegmentMostText. `ends` is then as for PeekEnd(), and NextItem() returns
  // the next record.
  [[nodiscard]] SegmentStatus GatherText(std::string_view& text, bool& ends) noexcept;
  // The number of items of unknown kinds that NextItem() has skipped since
  // BeginOpen().
  std::uint32_t UnknownItems() const noexcept { return unknownItems_; }
  // Returns the number of calls, since construction, that read the file or
  // moved this object. If the number has not changed, neither have the next
  // record and the text of the last item.
  std::uint32_t Uses() const noexcept { return uses_; }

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
    // The part of the segment that Step() reads next:
    kDirectory,  // The directory, a page at a time.
    kEntries,    // The directory's entries for all the index pages.
    kEntry,      // The directory's entry for one page.
    kPage,       // The page.
  };
  // The directory's entry for a page.
  struct Entry {
    std::uint32_t offset = 0;
    std::uint32_t first = 0;  // For an index page: the characters before its first block.
    std::uint16_t bytes = 0;  // For an anchor page: its length.
    std::uint16_t ids = 0;    // For an anchor page: its number of ids.
    std::uint32_t checksum = 0;
  };

  SegmentStatus Fail(SegmentStatus status) noexcept;
  SegmentStatus Done(SegmentStatus status) noexcept;
  bool ReadAt(std::uint32_t offset, std::span<std::uint8_t> dst) noexcept;
  SegmentStatus BeginFind(Job job) noexcept;
  void StepOpen() noexcept;
  void StepFind() noexcept;
  void StepColumns() noexcept;
  // Returns the index in tableEntries_ of the table whose first block is
  // `table`, or tables_ if it has no entry.
  std::size_t TableEntryOf(std::uint32_t table) const noexcept;
  void StepCharacters() noexcept;
  // Copies the bytes of the directory that begin at the offset `begin` to
  // `kept`. Copies only those in `piece`, the part of the directory that
  // StepOpen() just read.
  void KeepPassing(std::span<const std::uint8_t> piece, std::size_t begin, std::span<std::uint8_t> kept) const noexcept;
  bool CheckDirectory() noexcept;
  // Reads and checks the columns page at `offset`. Writes its columns to
  // `columns`, and returns their number.
  std::expected<std::size_t, SegmentStatus> LoadColumns(
      std::uint32_t offset, std::uint32_t checksum, std::span<SegmentColumn, kSegmentTableColumns> columns) noexcept;
  // Reads the directory's entry for an anchor page or an index page, unless
  // entries_ has it.
  bool LoadEntry(bool anchors, std::size_t number, Entry& entry) noexcept;
  // Reads the index page `number` into page_, and checks it. Sets `records` to
  // its number of records.
  bool LoadIndexPage(const Entry& entry, std::size_t number, std::size_t& records) noexcept;
  bool PlaceFromRecord(std::size_t number, std::size_t record) noexcept;
  // Sets `place` from a record of the index page in page_. Returns false if the
  // record's offset is not before the directory.
  bool RecordPlace(std::size_t number, std::size_t record, SegmentPlace& place) const noexcept;
  void PlaceAtEnd() noexcept;
  // Checks the length of the page at position_, whose head is `head`, and skips
  // the page. For an anchor page, it only records the length, and the caller's
  // next call runs PassAnchorPage() to do the rest. Both return kMore if the
  // page is valid.
  SegmentStatus PassPage(std::span<const std::uint8_t, 4> head) noexcept;
  SegmentStatus PassAnchorPage() noexcept;
  // Reads a text item into page_ after `text`, and extends `text` to include
  // it. The caller must have checked that both fit in kSegmentMostText bytes.
  SegmentStatus ReadText(std::span<const std::uint8_t, 4> head, std::string_view& text) noexcept;
  void SearchAnchorPage() noexcept;
  std::size_t RecordsInPage(std::size_t number) const noexcept;

  std::span<std::uint8_t> page_;
  core::BlockFile* file_ = nullptr;
  bool open_ = false;
  SegmentStatus status_ = SegmentStatus::kMisused;
  Job job_ = Job::kNone;
  Stage stage_ = Stage::kDirectory;

  // Values from the chapter's record, and then from the directory.
  std::uint32_t segmentOffset_ = 0;
  std::uint32_t directoryOffset_ = 0;  // Relative to the segment.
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
  std::array<std::uint8_t, 8> charactersEntry_{};  // The entry for the page of characters.
  std::array<std::uint8_t, kSegmentLanguages*(kSegmentMostLanguage + 1)> tags_{};
  std::size_t tagsBytes_ = 0;
  // The directory's entries for the columns pages.
  std::array<std::uint8_t, kSegmentTables * 12> tableEntries_{};

  // The state of the current work.
  std::uint32_t done_ = 0;      // BeginOpen(): the bytes of the directory read so far.
  std::uint32_t checksum_ = 0;  // BeginOpen(): their checksum.
  std::uint32_t target_ = 0;    // The number for which the search looks.
  std::string_view name_;       // The id for which the search looks.
  std::size_t low_ = 0;         // BeginFindSource(): the index pages still to search.
  std::size_t high_ = 0;
  std::size_t number_ = 0;  // The number of the current page.
  Entry entry_;             // The directory's entry for the current page.
  std::uint32_t into_ = 0;
  bool resolving_ = false;  // Whether the search has found the id, and is looking for its block.
  // Whether page_ holds a checked index page, its number, and its number of
  // records. Every read sets indexInHand_ to false.
  bool indexInHand_ = false;
  std::size_t indexNumber_ = 0;
  std::size_t indexRecords_ = 0;
  // The length of the anchor page in page_, and the position from which
  // NextAnchor() continues. The length is 0 if page_ holds anything else.
  std::size_t anchorsBytes_ = 0;
  std::size_t anchorsAt_ = 0;
  // The number of rows of the checked page of characters in page_, or 0 if
  // page_ holds anything else.
  std::size_t charactersInHand_ = 0;
  SegmentPlace place_;
  // The result of BeginReadColumns().
  std::array<SegmentColumn, kSegmentTableColumns> columns_{};
  std::size_t columnCount_ = 0;

  // Some consecutive entries of the directory that LoadEntry() read last:
  // whether they are for anchor pages, the number of the first, and how many
  // there are.
  std::array<std::uint8_t, 96> entries_{};
  bool entriesAnchors_ = false;
  std::size_t entriesFirst_ = 0;
  std::size_t entriesCount_ = 0;

  // The offset of the next record, the number of the block at or after it, and
  // the state of the current block.
  std::uint32_t position_ = 0;
  std::uint32_t blockIndex_ = 0;
  std::uint32_t charactersBefore_ = 0;
  bool inBlock_ = false;
  // The length in the head of the anchor page at position_, which
  // PassAnchorPage() checks next, or 0 if there is no such page.
  std::uint32_t anchorPageBytes_ = 0;
  std::uint32_t blockChecksum_ = 0;
  std::uint32_t blockCharacters_ = 0;
  std::uint32_t unknownItems_ = 0;
  std::uint32_t uses_ = 0;
};

}  // namespace bn::epub

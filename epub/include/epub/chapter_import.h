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

namespace bn::epub {

// The state of a chapter's import, or how the import ended.
enum class ImportStatus : std::uint8_t {
  kOk = 0,       // Nothing has failed so far. At the end, the caller commits Chapter().
  kStoreFailed,  // Storage failed while the importer wrote the bundle.
  kTooBig,       // The segment would not fit in a file.
  kMisused,      // The memory had the wrong size, or a call came out of order.
};

// "ok", "store failed", "too big", "misused".
const char* ImportStatusName(ImportStatus status) noexcept;

// The kinds of content that the importer cannot import as written, and counts
// itself. The segment writer and the StyleStack count other kinds.
enum class ImportLeftOut : std::uint8_t {
  kEntity,  // A character written as a name that HTML does not define.
  kHeld,    // A character of preserved white space before a block's first text, beyond kMostHeld.
};

inline constexpr std::size_t kImportLeftOutKinds = 2;

// The versions of the import rules, which a bundle's header page records
// (BundleBook). The book viewer rebuilds a bundle that records another value of
// either, so that the importer imports every chapter of a book under the same
// rules.
//
// Raise kImportTextRules when a change can move text within a paragraph or
// change which paragraphs exist. Raise kImportVersion for any other improvement
// to importing. docs/chapter-import.md (The versions) explains the
// consequences.
inline constexpr std::uint16_t kImportTextRules = 18;
inline constexpr std::uint16_t kImportVersion = 20;

// Returns whether the caller must skip the import, because the book does not
// have the file or the file is not a text document. If so, sets `chapter` to
// the record for the caller to commit: kRefused for a missing file, and
// kNotDocument for a file of another kind. `file` is the document's entry in
// the bundle's table of the spine.
[[nodiscard]] bool ChapterWithoutDocument(const BundleFile& file, BundleChapter& chapter) noexcept;

// How much of a chapter to import while the reader waits for one page of it
// (ChapterImporter::StopAfter()).
struct ChapterStart {
  // How many characters to import from the place that the reader goes to:
  // enough for the page there. 0 requests the whole chapter.
  std::uint32_t characters = 0;
  // The document's length, as the bundle's table of the spine records it.
  std::uint32_t documentBytes = 0;
  // The id that marks the place, or empty for the chapter's beginning.
  std::string_view id;
};

// Imports one chapter: writes the text of a document, with its styles, links,
// pictures, and ids, as a segment (epub/segment.h) at the end of the book's
// bundle. docs/chapter-import.md explains the rules and the design.
//
//   Begin()
//   StopAfter(), if the start of the chapter is enough
//   Step() until it returns false
//   bundle.Commit(chapter, importer.Chapter()), if Status() is kOk
//
// The caller provides the memory, which does not grow with the chapter. Before
// the first chapter of a book, the caller calls DocumentSheets::BeginBook():
// the sheet finder keeps the book's sheets from one chapter to the next.
//
// A damaged document does not make the import fail. The chapter's record then
// has the state kCutShort or kRefused, and the reason.
//
// One Step() reads at most kMostBytesPerStep bytes of the book, or what one
// step of the sizer reads (PictureSizer::MostBytesPerStep()). It writes at most
// kMostPagesPerStep pages of the bundle, and handles at most one tag more than
// kMostTagsPerStep. The cascade's work in a step is less than
// kCascadeWorkPerStep plus the most that one element can cost
// (CssCascade::MostWorkFor()).
//
// Used by one task.
class ChapterImporter final : private XmlHandler {
 public:
  // The most open elements that the importer keeps.
  static constexpr std::size_t kLevels = 32;
  static constexpr std::size_t kCascadeBytes = 2048;
  static constexpr std::size_t kBlocksBytes = StyleStack::kLanguagesBytes + (kLevels * DocumentBlocks::kLevelBytes);
  // The memory that the caller must provide: for the segment writer, the
  // cascade, the blocks, the document's path, and the path of a picture or a
  // link.
  static constexpr std::size_t kWorkBytes =
      kSegmentWriterBytes + kCascadeBytes + kBlocksBytes + kMaxBookPath + kMaxBookPath;
  // The most bytes of preserved white space that the importer holds before a
  // block's first text.
  static constexpr std::size_t kMostHeld = 64;
  // The size of the buffer for a block's first characters, which the importer
  // holds until it knows whether they are a drop cap. Combining marks that do not
  // fit become text after the letter. Also the longest alternative text, in
  // bytes, of a picture that may be a drop cap.
  static constexpr std::size_t kMostFirst = 64;
  static constexpr std::size_t kMostBytesPerStep = DocumentSheets::kMostBytesPerStep;
  // A step also adds less than 49 KB to the segment. chapter_import.cpp
  // computes both limits from the sizes of the segment's records, and the build
  // fails if a step can exceed either.
  static constexpr std::size_t kMostPagesPerStep = 13;
  static constexpr std::size_t kMostTagsPerStep = 16;
  // A step ends after the tag with which the cascade's work
  // (CssCascade::Work()) reaches this amount. It is many times the work of any
  // step for a book in corpus/, so only a book made to be slow reaches it.
  static constexpr std::uint64_t kCascadeWorkPerStep = 100000;
  // The importer may divide a long paragraph if the block has at most this many
  // characters left before its limit (kSegmentMostBlockCharacters): kCarryNear
  // after a line end or a sentence, and kCarrySoon at any space. In prose,
  // kCarryNear is a few sentences long, so the importer nearly always finds the
  // end of a sentence.
  static constexpr std::uint32_t kCarryNear = 512;
  static constexpr std::uint32_t kCarrySoon = 256;
  // Replaces both values inside a link and directly after an id, so that most
  // links stay whole in one block.
  static constexpr std::uint32_t kCarryLate = 96;
  // With at most this many characters left, the importer may also cut between any
  // two characters, but not before a combining mark. The value leaves room for a
  // letter and several marks.
  static constexpr std::uint32_t kCarryLast = 32;
  // StopAfter() has no effect if fewer bytes than this are left of the
  // document. An X4 imports this many in about a quarter of a second
  // (calculated), which does not justify importing the start twice.
  static constexpr std::uint32_t kStartLeavesBytes = 16384;

  // `rules` is the table of the book's style rules. `work` has kWorkBytes, and
  // is aligned to four bytes. `characters` is empty, or has kCharacterSetBytes,
  // in which the segment writer records the characters that the text uses. All
  // three must outlast the importer, and nothing else may use the memory from
  // Begin() to the end of the import.
  ChapterImporter(const CssRules& rules, std::span<std::uint8_t> work,
                  std::span<std::uint8_t> characters = {}) noexcept;

  ChapterImporter(const ChapterImporter&) = delete;
  ChapterImporter& operator=(const ChapterImporter&) = delete;
  ~ChapterImporter() = default;

  // Prepares to import `document` into a segment at `offset` of `file`, where
  // the bundle's segments end. Reads and writes nothing. Returns kMisused if
  // `work` was too small.
  //
  // `sheets` finds the document's style sheets, and must read them into the
  // importer's `rules`. `parser` reads the document. `language` is the tag of
  // the book's own language, and may be empty; the importer copies it.
  // `pictures`, `sizer`, and `chapters` may be null. Without `pictures`, the
  // chapter records that the book has none of the pictures. Without `sizer`, it
  // records no picture's size. Without `chapters`, every link leads out of the
  // book. All the objects must stay alive until the import is over.
  [[nodiscard]] ImportStatus Begin(ChapterDocument& document, DocumentSheets& sheets, XmlParser& parser,
                                   core::BlockFile& file, std::uint32_t offset, std::string_view language,
                                   BookPictures* pictures, core::PictureSizer* sizer,
                                   const BookChapters* chapters) noexcept;

  // Requests only the start of the chapter. The importer then stops at the end
  // of the block that completes `start.characters` characters from the place
  // that `start` names. The segment holds the first blocks of the whole
  // chapter, and the chapter's state is kStarted.
  //
  // In some cases, the importer still imports the whole chapter, for example if
  // the place does not exist. docs/chapter-import.md (The start of a chapter)
  // lists the cases.
  //
  // Call this after Begin(), or between two steps. The importer looks for the
  // id in the rest of the document only. `start.id` must stay valid until the
  // import is over.
  void StopAfter(const ChapterStart& start) noexcept;

  // Does the next piece of work. Returns false once the import is over:
  // Status() then returns how it ended, and if that is kOk, Chapter() returns
  // the chapter's record. If `deadline` is not null, the step may end early
  // once it passes.
  [[nodiscard]] bool Step(const core::Deadline* deadline = nullptr) noexcept;
  ImportStatus Status() const noexcept { return status_; }

#ifdef BN_IMPORT_JOBS
  // Sets where the importer gets the document's content: from `jobs`, which
  // parses it on a second core, or from the parser if null. Use jobs only while
  // ReadingText() is true, because the other passes share the ZIP reader's
  // window.
  void UseJobs(XmlJobs* jobs) noexcept { jobs_ = jobs; }
  bool ReadingText() const noexcept { return stage_ == Stage::kDocument; }
#endif

  // Makes a step end after the parser has read a batch. The next step delivers
  // the batch's events.
  void SplitBatches() noexcept { splitBatches_ = true; }

  // Returns whether the next step would skip the pictures' sizes because
  // Begin() received no sizer. The caller can then provide one with
  // UsePictureSizer(). The document has ended, so the sizer may use the
  // parser's memory until the next document
  // (XmlParser::ScratchAfterDocument()).
  bool NeedsPictureSizer() const noexcept {
    return stage_ == Stage::kSizes && pictures_ != nullptr && sizer_ == nullptr && writer_.Pictures() != 0;
  }
  void UsePictureSizer(core::PictureSizer& sizer) noexcept {
    if (NeedsPictureSizer()) {
      sizer_ = &sizer;
    }
  }

  // Returns the chapter's record, for the caller to commit: whole, started, cut
  // short, or refused.
  const BundleChapter& Chapter() const noexcept { return chapter_; }
  ImportReason Reason() const noexcept { return reason_; }

  // Returns the path of the document in the book, once the importer has opened
  // it.
  std::string_view Path() const noexcept { return {path_.data(), pathLength_}; }
  // Returns how much the importer could not import as written, by kind.
  std::uint32_t LeftOut(ImportLeftOut kind) const noexcept { return hand_.leftOut[std::to_underlying(kind)]; }
  // Return the objects that find and write the chapter's blocks, for their
  // counts.
  const DocumentBlocks& Blocks() const noexcept { return blocks_; }
  const SegmentWriter& Writer() const noexcept { return writer_; }
  // Returns how many blocks begin with a drop cap.
  std::uint32_t Dropped() const noexcept { return hand_.dropped; }
  // Return how many pictures the importer wrote: all of them, those that the
  // book does not have, and those that stand alone.
  std::uint32_t PicturesWritten() const noexcept { return hand_.pictures; }
  std::uint32_t PicturesUnknown() const noexcept { return hand_.picturesUnknown; }
  std::uint32_t PicturesAlone() const noexcept { return hand_.picturesAlone; }
  // Returns how many pictures of the chapter's directory have a size.
  std::uint32_t PicturesSized() const noexcept { return picturesSized_; }
  // Returns how many elements the cascade did not keep because they were nested
  // too deeply.
  std::uint32_t CascadeTooDeep() const noexcept { return cascade_.TooDeep(); }
  // Returns how many elements had more tests of their attributes than
  // CssCascade::kMostTestWork allows.
  std::uint32_t CascadeTooManyTests() const noexcept { return cascade_.TooManyTests(); }
  // Return the cascade's work (CssCascade::Work()) in the last step, and its
  // most work for one element of this document.
  std::uint64_t CascadeWorkOfStep() const noexcept { return stepWork_; }
  std::uint64_t MostCascadeWork() const noexcept { return cascade_.MostWork(); }
  // Return how many links the importer wrote: all of them, the note references,
  // and the links out of the book.
  std::uint32_t LinksWritten() const noexcept { return hand_.links; }
  std::uint32_t LinksToNotes() const noexcept { return hand_.linksToNotes; }
  std::uint32_t LinksOutside() const noexcept { return hand_.linksOutside; }
  // Returns how many blocks continue a paragraph that was too long for one
  // block.
  std::uint32_t CarriedOn() const noexcept { return hand_.carried; }
  // Returns whether the importer read the document's content twice, to number a
  // reversed list.
  bool ReadAgain() const noexcept { return readAgain_; }
  // ChoseRules() returns whether the table holds only the rules that the
  // document can use, because it had no room for all of the book's rules.
  // RulesLeftOut() returns how many of the rules that the document can use had
  // no room. The chapter's record counts those as left out.
  bool ChoseRules() const noexcept { return namesRead_; }
  std::uint32_t RulesLeftOut() const noexcept { return rulesLeftOut_; }

 private:
  enum class Stage : std::uint8_t {
    kIdle,
    kSheets,     // Finding the document's sheets.
    kNames,      // Reading the document for the names that it uses, before the search for its sheets begins again.
    kOpen,       // Opening the document again, to read all of it.
    kDocument,   // Reading the document.
    kEndBlocks,  // Ending the blocks: the writer's last pages.
    kSizes,      // Reading the pictures' sizes.
    kFinish,     // Writing the directory.
    kDone,
  };
  // The part of the document that the importer waits for before it writes the
  // characters or the picture that it holds. docs/chapter-import.md (Deferred
  // content) explains the states.
  enum class Waiting : std::uint8_t {
    // The importer holds neither characters nor a picture.
    kNothing,
    // In these three states, DocumentBlocks has begun a block, and the segment
    // writer has not. The importer waits for:
    kLetter,   // the first letter, which has its own style;
    kFloated,  // the end of the floated text that the block begins with;
    kAlone,    // anything besides the block's first picture, in a paragraph or a heading.
    // Between two blocks. The importer waits for the next block, and holds a
    // picture that was all of the previous one and may be the next one's drop
    // cap.
    kNextBlock,
    // In a block that the writer has begun. The importer waits for the rest of
    // a line, and holds the picture that begins the line. The picture becomes a
    // separate block if it is alone there.
    kRestOfLine,
  };

  // The value of linkFrom and linkTo while the link does not begin or end among
  // the characters that a waiting block holds.
  static constexpr std::size_t kNotHeld = static_cast<std::size_t>(-1);

  // The end of the current block's text, which decides whether the importer may
  // continue the paragraph in another block there.
  enum class Ending : std::uint8_t {
    kWord,      // Anything else.
    kSpace,     // A space or a tab, as written.
    kLineEnd,   // A line feed.
    kStop,      // A full stop, a question mark, an exclamation mark, or an ellipsis, and any closing marks after it.
    kWideStop,  // A Chinese or Japanese stop, and any closing marks after it.
  };

  // A picture as the importer writes it.
  struct HeldPicture {
    std::uint16_t number = kSegmentNoPicture;
    StyleLength width;
    StyleLength height;
    std::array<char, kSegmentMostName> alt{};
    std::size_t altFill = 0;
  };

  // Tracks where the tables in the chapter begin and where their rows begin,
  // for the style records of the blocks in cells (epub/src/import_styles.cpp).
  // Only the outermost table that has a cell open counts.
  struct TableStarts {
    std::uint32_t rowFirst = 0;        // The first block of the last cell's row.
    std::uint32_t tableFirst = 0;      // The first block of the last cell's table.
    std::uint16_t cellTable = 0;       // The number of that table in the document.
    std::uint16_t cellRow = 0;         // The number of that row in the table.
    std::uint8_t firstRowColumns = 0;  // How many columns the table's first row reaches so far.
    bool firstRowOver = false;         // Whether the table's first row has ended.
    bool inCell = false;               // Whether the last block was in a cell.

    // Records that the writer begins block `number`. Carry() does not call
    // this, because a block that continues a paragraph is in the same cell as
    // the previous block.
    void Enter(const BlockRecord& record, std::uint32_t number) noexcept;
    // Sets in the style of block `number` how far back its row and its table
    // begin, and, after the table's first row, how many columns that row
    // reaches.
    void Fill(BlockStyle& style, std::uint32_t number) const noexcept;
  };

  // The state of one pass over the document's content. The importer resets all
  // of it before each pass.
  struct Hand {
    std::array<std::uint32_t, kImportLeftOutKinds> leftOut{};
    std::uint32_t dropped = 0;

    // The block that the writer has begun, or the last one.
    bool inBlock = false;        // Whether the writer has begun a block and not ended it.
    bool atStart = true;         // Whether the block's current line is still empty.
    bool fresh = true;           // Whether the block is still empty.
    bool spaced = false;         // Whether white space waits. It becomes a space if something follows it on its line.
    RunStyle spaceStyle;         // The style of that space.
    RunStyle run;                // The style of the last style item in the block.
    std::uint16_t size = 1000;   // The block's size. A run's size is a fraction of it.
    std::uint32_t heldOver = 0;  // How many characters of white space did not fit in `held`.
    std::size_t heldFill = 0;    // The length of the white space in `held`.
    std::array<char, kMostHeld> held{};  // Preserved white space before the block's first text.
    // For each of the StyleStack's languages, the segment writer's number for
    // it plus one, or 0 if the importer has not requested a number from the
    // writer.
    std::array<std::uint8_t, StyleStack::kMaxLanguages + 1> languages{};

    // The offsets in the document of the last tag, and of the tag at which the
    // writer's next block begins.
    std::uint32_t tag = 0;
    std::uint32_t began = 0;

    // The record of the current block, or of the last one if none is open.
    BlockRecord record;

    // The part that the importer waits for, and the block's first characters or
    // the picture that it holds until then.
    Waiting waiting = Waiting::kNothing;
    std::array<char, kMostFirst> first{};  // The characters.
    std::size_t firstFill = 0;             // Their length in bytes.
    unsigned firstCount = 0;               // The number of characters.
    bool firstLetter = false;              // Whether they include a letter (or a digit, in kLetter).
    RunStyle firstRun;                     // The style of the characters.
    bool holdsPicture = false;             // Whether the importer holds `picture`.
    HeldPicture picture;
    // Whether the importer has already written a block for the current element,
    // and ended it at a picture. The next block is then not the element's
    // first.
    bool split = false;

    std::uint32_t pictures = 0;         // All the pictures that the importer wrote.
    std::uint32_t picturesUnknown = 0;  // The pictures that the book does not have.
    std::uint32_t picturesAlone = 0;    // The pictures that stand alone.

    TableStarts tables;

    // The current link: an open `a` with an `href`. The fields are in the order
    // of their sizes, to avoid padding.
    //
    // linkFrom and linkTo are where the link begins and ends among the
    // characters that a waiting block holds, in bytes. For a held picture they
    // are 0 and 1.
    std::size_t linkFrom = kNotHeld;
    std::size_t linkTo = kNotHeld;
    std::size_t linkPlaceFill = 0;   // The length of linkPlace.
    std::uint32_t linkDepth = 0;     // How many elements are open inside it.
    std::uint32_t links = 0;         // All the links that the importer wrote.
    std::uint32_t linksToNotes = 0;  // The note references.
    std::uint32_t linksOutside = 0;  // The links out of the book.
    std::uint16_t linkChapter = 0;   // The chapter that the link leads to.
    bool linkOpen = false;
    LinkKind linkKind = LinkKind::kInside;
    bool linkWritten = false;                        // Whether the writer has begun it, in the current block.
    bool linkCarried = false;                        // Whether it began in an earlier block of the paragraph.
    bool linkRaised = false;                         // Whether its first text, which the importer holds, is raised.
    std::array<char, kSegmentMostName> linkPlace{};  // The name of the place it leads to in that chapter.

    // Whether the paragraph so far has a character that is neither a blank nor
    // an ornament. The importer writes the text before the first such character
    // without letter spacing.
    bool hasWords = false;

    Ending ending = Ending::kWord;  // The end of the current block's text.
    bool anchored = false;          // Whether an id is at that end.
    std::uint32_t carried = 0;      // How many blocks continue another.

    // How many quotations are open in the document (CSS's quote depth), which
    // decides the marks that the next quote shows.
    std::uint32_t quotes = 0;
  };

  void OnStartElement(std::string_view name, const XmlAttributes& attributes) noexcept override;
  void OnEndElement(std::string_view name) noexcept override;
  void OnText(std::string_view text) noexcept override;
  void OnEntity(std::string_view name) noexcept override;

  // Returns whether the chapter's start (StopAfter()) ends with the block that
  // has just ended. If so, stops the parser.
  bool StopsHere() noexcept;
  // Handle what DocumentBlocks reported: a block ended, or a block began.
  // `text` is true if text begins the block.
  void Ended() noexcept;
  void Began(bool text = false) noexcept;
  // Returns whether the importer waits for something before the writer begins
  // the current block.
  bool BlockWaits() const noexcept;
  // Returns whether the held picture, which is all of its block, may be the
  // drop cap of the next paragraph.
  bool MayBeDropped() const noexcept;
  // Writes the held picture as a separate block.
  void WriteAlone() noexcept;
  // Returns whether the importer writes a picture that is alone on a line of
  // the current block as a separate block. It does in a paragraph or a heading
  // that is in no cell.
  bool SplitsAtPictures() const noexcept;
  // Returns whether the importer holds a picture that begins a line of a block
  // for which SplitsAtPictures() is true.
  bool HoldsLinePicture() const noexcept;
  // Ends the block that has the text before the held picture, if there is one,
  // and writes the picture as a separate block, because it is alone on its
  // line.
  void WriteLinePicture() noexcept;
  // Writes the held picture inline, because something follows it on its line.
  void WriteHeldInLine() noexcept;
  // Ends the block that the writer has begun, and the link in it.
  void EndPiece() noexcept;
  // Receives text of the document from the parser, puts it in the case that its
  // element's style requests (TextCaser), and passes it to Compose().
  void Tell(std::string_view text) noexcept;
  // Composes text (MarkComposer) and passes it to Told().
  void Compose(std::string_view text) noexcept;
  // Passes the text that the composer holds to Told(), and writes a held first
  // letter that has its own style. The importer calls this before an element
  // begins or ends, and at the document's end, because a letter and its marks do
  // not belong together across them.
  void LetGo() noexcept;
  // Handles text of the document after the composer.
  void Told(std::string_view text) noexcept;
  // Handles a quote that an element generates before or after its content.
  // Updates how many quotations are open, and writes the mark as the element's
  // text, unless `noMarks` is true. `language` is the StyleStack's number for
  // the element's language, or 0 if no element names one.
  void Quote(StyleQuote quote, bool noMarks, std::uint8_t language) noexcept;
  // Write text of the current block: Collapsed() if white space collapses,
  // AsWritten() if it is preserved, and LineEnds() if only its line ends are.
  void Collapsed(std::string_view text) noexcept;
  void AsWritten(std::string_view text) noexcept;
  void LineEnds(std::string_view text) noexcept;
  // Ends the current line of the block: at a `br`, or at a line end that
  // `white-space: pre-line` preserves.
  void LineEnd() noexcept;
  // Holds a character of preserved white space before a block's first text.
  void Hold(char blank) noexcept;
  // Writes text of the current block in the style `run`, after the picture or
  // the white space that waits before it.
  void Put(const RunStyle& run, std::string_view text) noexcept;
  // Write text, but not what waits before it. If the block waits, Write() first
  // holds the characters that may be a drop cap. It also removes the letter
  // spacing from the ornaments that begin a block. WriteRun() passes the text
  // to the segment writer in one style, and continues a long paragraph in
  // another block. `content` is false for white space that waited, which does
  // not begin a link.
  void Write(const RunStyle& run, std::string_view text, bool content) noexcept;
  void WriteRun(const RunStyle& run, std::string_view text, bool content) noexcept;
  // Handles a picture of the document. `said` is the style that the picture's
  // element resolves to.
  void PutPicture(std::string_view name, const XmlAttributes& attributes, const ElementStyle& said) noexcept;
  // Writes a picture. `bits` is kPictureInLine, or 0 for a picture that stands
  // alone.
  void WritePicture(const HeldPicture& picture, std::uint16_t bits) noexcept;
  // OpenLink() handles the start of an `a`, which is a link if it has an
  // `href`. CloseLink() handles the end of the link's element.
  void OpenLink(const XmlAttributes& attributes) noexcept;
  void CloseLink() noexcept;
  // StartLink() begins the current link in the writer, unless the writer has
  // already begun it. `raised` is true if the link's first text is raised.
  // WriteLinkStart() and WriteLinkEnd() begin and end the link without
  // checking.
  void StartLink(bool raised) noexcept;
  void WriteLinkStart(bool raised) noexcept;
  void WriteLinkEnd() noexcept;
  // Returns whether the current block is a rule.
  bool InRule() const noexcept { return hand_.inBlock && hand_.record.kind == BlockKind::kRule; }
  // CarryBefore() returns whether to continue the paragraph in another block
  // before `character`, which has `bytes` bytes and would be `at` characters
  // into the block. CarryAtSpace() returns whether to do so in place of the
  // space that waits.
  bool CarryBefore(std::uint32_t character, std::size_t bytes, std::uint32_t at) const noexcept;
  bool CarryAtSpace() const noexcept;
  // Returns whether a block of `at` characters has at most `most` characters left
  // before its limit. Inside a link, or directly after an id, uses kCarryLate in
  // place of `most`.
  bool CarriesFrom(std::uint32_t at, std::uint32_t most) const noexcept;
  // Returns how many bytes of text fit in the current block before the importer
  // has to look for a place to cut the paragraph.
  std::size_t RoomBeforeCarry() const noexcept;
  // Returns how many bytes of `text` belong in the current block. If some
  // remain, the caller continues the paragraph in another block. Updates
  // `ending`.
  std::size_t CarryWithin(std::string_view text) noexcept;
  // Ends the current block, and begins another that continues the paragraph.
  void Carry() noexcept;
  // Begins the waiting block in the writer, and writes what the importer holds
  // of it. `dropped` is how many of its first characters are a drop cap. If the
  // importer holds a letter for a first-letter rule (HoldsFirstLetter()), the
  // rule decides this instead. `alone` is true if the held picture is the whole
  // block.
  void Settle(unsigned dropped, bool alone = false) noexcept;
  // Settles a block whose floated text has ended.
  void SettleFloated() noexcept;
  // Returns whether the importer holds the letter to which the block's
  // first-letter rule applies.
  bool HoldsFirstLetter() const noexcept;
  // Returns how many of the held characters are a drop cap, if they are floated.
  // Returns 0 if they include no letter, or are more than kMostDropped.
  unsigned DroppedLetters() const noexcept;
  // Returns the style record of the block that the writer begins next
  // (BlockStyleOf()), with where its row and its table begin.
  BlockStyle StyleOf(const BlockRecord& record, unsigned dropped) const noexcept;
  // Returns the style record of a later block of the current element
  // (RestOf()). `carriesOn` is true for a block that continues a paragraph, and
  // false for a block that follows a picture's separate block.
  BlockStyle RestStyle(bool carriesOn) const noexcept;
  // RunOf() returns the style of text in the current block (RunStyleOf()), with
  // the StyleStack's number for its language. Emit() writes a style item for
  // it, with the segment writer's number.
  RunStyle RunOf(const TextStyle& text) const noexcept;
  bool Emit(const RunStyle& run) noexcept;
  // Returns whether `status` is kOk. If it is not, records that the import
  // failed.
  bool Wrote(SegmentStatus status) noexcept;
  bool End(ImportStatus status) noexcept;
  bool StepSheets() noexcept;
  bool StepNames() noexcept;
  bool StepOpen() noexcept;
  bool StepDocument(const core::Deadline* deadline) noexcept;
  // Ends the chapter's blocks. The caller sets state_ first.
  bool EndText() noexcept;
  bool StepEndBlocks() noexcept;
  bool StepSizes() noexcept;
  bool StepFinish() noexcept;
  void Refuse(ImportReason reason) noexcept;

  std::span<char> path_;
  std::size_t pathLength_ = 0;
  std::span<char> resolvedPath_;  // The buffer for the resolved path of a picture or a link.
  BookPictures* pictures_ = nullptr;
  core::PictureSizer* sizer_ = nullptr;
  const BookChapters* chapters_ = nullptr;
  std::size_t sizing_ = 0;   // The index of the writer's picture that the importer is sizing.
  bool sizerBegun_ = false;  // Whether the file of that picture is open.
  std::uint32_t picturesSized_ = 0;
  CssCascade cascade_;
  DocumentBlocks blocks_;
  MarkComposer composer_;
  TextCaser caser_;
  SegmentWriter writer_;
  // The names that the document uses. They are in the writer's memory, which
  // the writer does not use until the importer has found the sheets.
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
  std::uint32_t began_ = 0;     // When Begin() was called, for the trace.
  bool sheetsBegun_ = false;    // Whether the importer has opened the document for its head.
  bool namesBegun_ = false;     // Whether the importer has opened the document for its names.
  bool namesRead_ = false;      // Whether the pass for the names has ended.
  bool namesFailed_ = false;    // Whether the source failed during that pass.
  std::uint32_t namesEnd_ = 0;  // The offset at which the source failed.
  std::uint32_t rulesLeftOut_ = 0;
  std::uint64_t stepWork_ = 0;  // The cascade's work in the current step.
  bool readAgain_ = false;      // Whether this is the second pass over the content (DocumentBlocks::NeedsAgain()).
  ChapterStart start_;          // How much of the chapter to import.
  bool placeMet_ = false;       // Whether the importer has reached the place that start_ names.
  bool stopped_ = false;        // Whether the importer has stopped after the start.
  std::uint32_t placeAt_ = 0;   // How many characters the importer had written at that place.
  ImportStatus status_ = ImportStatus::kMisused;
  ImportReason reason_ = ImportReason::kNone;
  ChapterState state_ = ChapterState::kWhole;
  BundleChapter chapter_;
  std::array<char, kSegmentMostLanguage> bookLanguage_{};
  std::size_t bookLanguageLength_ = 0;
  Hand hand_;
};

}  // namespace bn::epub

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <utility>

#include "core/byte_source.h"
#include "epub/book_files.h"
#include "epub/book_path.h"
#include "epub/css.h"
#include "epub/css_rules.h"
#include "epub/document_names.h"
#include "epub/xml.h"

// Finds the style sheets that a document requests.
//
// A document of a book receives the rules it requests and no others, in the
// order CSS specifies. DocumentSheets finds them: it parses the document's
// head, reads each sheet that the head names into the book's rule table
// (CssRules) once for the whole book, and returns the list of sheets that
// CssCascade::Begin() accepts for that document.
//
// What a document requests, in the order of its list:
//
//   1. The sheets it links, in link order. Each linked sheet comes after the
//      sheets it imports with `@import`, and each of those comes after its
//      own imports. A `link` element counts if its `rel` contains the word
//      `stylesheet` and not the word `alternate`, its `type` is `text/css`
//      or absent, and it has an `href`. The sheet is the file of the book
//      that the `href` names, resolved from the document's folder
//      (ResolveBookPath()), whether or not the book's manifest lists it.
//   2. The rules in its own `<style>` elements, as one sheet, which stays in
//      the table only until the next document begins. A `<style>` counts if
//      its `type` is `text/css` or absent.
//
// An element's own `style` attribute takes precedence over all of these,
// and the cascade reads it.
//
// A sheet named more than once, by two links or by two sheets that import
// it, appears in the list once, at the place where it was named last. Its
// rules then come after everything named before that place, as they would
// if DocumentSheets read the sheet again.
//
// Two paths that differ only in the case of ASCII letters name one sheet, as
// BookFiles finds one file for both. DocumentSheets reads that sheet once,
// and knows it by the path that named it first.
//
// DocumentSheets parses only the head. It stops the parser when the
// document's `<body>` opens, and never examines the rest. A document whose
// root element is not `html` has no head, and receives no sheets.
//
// DocumentSheets counts everything it leaves out by kind (SheetLeftOut),
// and leaves out nothing without counting it:
//
//   - A link or a `<style>` whose `media` is for another device type, by the
//     rule for `@media` (CssMediaApplies()). So DocumentSheets reads neither
//     a sheet linked for `amzn-mobi` nor one linked for
//     `(min-device-width: 0px)`. It never accepts a condition in
//     parentheses, so that the result for a book does not depend on the
//     device that produces it.
//   - A link or an import that names something that is not a file of the
//     book, or a file that the book does not have.
//   - A link after the first kMaxLinks of a document.
//   - An import more than kMaxDepth sheets below its link, and an import of
//     a sheet that is already on the chain of imports that leads to it.
//     DocumentSheets counts such an import, or one of a file that the book does
//     not have, once for a document, however many chains lead to the sheet that
//     names it. The shortest chain decides whether the import is too deep or
//     circular, and, of several of the same length, the last named.
//   - A sheet for which there is no room: the book already has kMaxSheets
//     known sheets, or the caller's memory for their names is full, or the
//     table holds as many sheets as it can (CssRules::kMaxSheets). Also an
//     import after the first kMaxImports of a book.
//   - A sheet whose file could not be read to the end. DocumentSheets keeps
//     the rules that it read before the failure.
//   - A `<style>` whose text does not fit in the memory that holds it (see
//     the constructor), and an `@import` inside a `<style>`, which
//     DocumentSheets does not follow. DocumentSheets does not count a
//     `<style>` that is still open when the head ends, and reads none of
//     its text. If that element's `media` was for another device type,
//     DocumentSheets counted it when the element opened.
//   - A head that could not be parsed to the end, because the document is
//     not XML or its file failed. DocumentSheets still returns the sheets
//     named before the failure. It counts a file that fails unless the
//     parser has already reported the `<body>` tag. The parser reports a tag
//     in the same step that reads the tag's last byte, so DocumentSheets
//     never counts a file that fails in a later step.
//
// Where this differs from CSS:
//
//   - DocumentSheets reads a `<style>` after the linked sheets even when it
//     appears before a link. No book of 548 has one.
//   - DocumentSheets does not see a `<style>` in the body, because it reads
//     only the head. Code that reads the body can count those.
//   - DocumentSheets does not read `<?xml-stylesheet?>`. Of 548 books, only
//     one has it, in the SVG pages of its SVG spine.
//   - Text inside a comment is not a `<style>`, whatever it looks like:
//     `<!--[if gte mso 9]><style>...` is a comment, to XML and to
//     DocumentSheets.
//
// DocumentSheets opens the document by its path, through the book's files.
// Alternatively, the caller opens the document and passes it in (Begin()
// with a source), and DocumentSheets then opens only the sheets by their
// paths, each once per book.
//
// The table can have no room for all the rules of a book's sheets. It then
// leaves out the rules that come last, which are the ones that CSS lets win.
// Overflowed() tells the caller, which can read the document's names
// (DocumentNames) and begin the document again with them. DocumentSheets then
// forgets every sheet, reads those that this document requests, and passes the
// table only the selectors that may match something in the document. The list
// and the styles that come of it are those of a table with room for
// everything, unless even the rules that the document can use do not fit. The
// same holds where the book has more sheets or imports, or longer names for
// them, than DocumentSheets has room for: forgetting the sheets of the book's
// other documents makes the room. Such a book's sheets are read again for each
// document, since each has names of its own.
//
// DocumentSheets does its work one step at a time (Step()). A step does one
// step of opening a file of the book (BookFiles::StepOpen()), or has the XML
// parser read one chunk of the document (XmlParser::kChunkBytes), or has the
// CSS reader read one chunk of a sheet (CssReader::kChunkBytes), or makes one
// move from sheet to sheet along the imports, or computes the list, which looks
// at each import that DocumentSheets remembers at most kMaxDepth + 1 times. A
// step never does two of these, so it reads at most kMostBytesPerStep bytes
// of the book's files, or what one step of opening a file reads. The book
// decides how many steps finding a file takes, and does not decide how long
// a step takes. However the sheets import one another, a document's sheets
// take at most kMostMoves moves.
//
// The document and the sheets are untrusted: whatever their bytes, every
// document ends with a list and the counts of what was left out.
//
// The object is about 2 KB, and its caller provides the memory for the
// sheets' names and for the `<style>` text. Used by one task at a time.

namespace bn::epub {

// The kinds of thing that DocumentSheets leaves out and counts. The text it
// reports with each is what it left out: a path in the book, or a reference
// as written.
enum class SheetLeftOut : std::uint8_t {
  kLinkMedia,        // A link for some other kind of device. The text is its `href`.
  kLinkNotInBook,    // A link to no file of the book, or to one it does not have. Its `href`, or the path.
  kLinkTooMany,      // A link after the first kMaxLinks. The path.
  kImportNotInBook,  // An import of no file of the book, or of one it does not have. As written, or the path.
  kImportTooDeep,    // An import more than kMaxDepth levels below a link. The path.
  kImportLoop,       // An import of a sheet already on the chain of imports that leads to it. The path.
  kImportTooMany,    // An import after the first kMaxImports of a book. The path.
  kSheetTooMany,     // A sheet there is no room for. The path, or "style" for a document's own.
  kSheetNotRead,     // A sheet whose file could not be read to its end. The path.
  kStyleMedia,       // A `<style>` for some other kind of device. The text is its `media`.
  kStyleTooLong,     // A `<style>` whose text does not fit. No text.
  kStyleImport,      // An `@import` inside a `<style>`. As written.
  kHeadNotRead,      // A head that could not be read through. The text is why: the XML parser's status.
};
inline constexpr std::size_t kSheetLeftOutKinds = 13;

// "link for another medium", "import too deep", ...
const char* SheetLeftOutName(SheetLeftOut what) noexcept;

// Receives reports on the sheets as DocumentSheets finds them. The text is
// valid only during the call.
class SheetsListener {
 public:
  // DocumentSheets has read a sheet of the book into the table, to its end
  // or as far as its file could be read. The call passes the sheet's path,
  // the number the table knows it by, and the CSS reader, which still holds
  // its counts for the sheet.
  virtual void OnSheetRead(std::string_view path, std::uint8_t sheet, const CssReader& reader) noexcept = 0;
  // DocumentSheets left something out.
  virtual void OnLeftOut(SheetLeftOut what, std::string_view text) noexcept = 0;

 protected:
  ~SheetsListener() = default;  // Never destroyed through the interface.
};

// The status of the search for a document's sheets.
enum class SheetsStatus : std::uint8_t {
  kOk = 0,      // Nothing wrong so far; at the end, the document has its list.
  kNotStarted,  // Begin() has not been called.
  kNoDocument,  // The book has no such document, or it could not be opened.
};

// "ok", "not started" or "no document".
const char* SheetsStatusName(SheetsStatus status) noexcept;

// Both callback interfaces are stateless. XmlHandler has a dispatch helper
// and CssHandler supplies defaults for the optional font descriptors.
// NOLINTNEXTLINE(misc-multiple-inheritance)
class DocumentSheets final : private XmlHandler, private CssHandler {
 public:
  // The most links of one document that DocumentSheets follows. In 548
  // books, no document has more than 7.
  static constexpr std::size_t kMaxLinks = 8;
  // How many levels below a link DocumentSheets follows imports: a link's
  // own imports are one level down. Through the links that count, the
  // books' imports go one level down.
  static constexpr std::size_t kMaxDepth = 4;
  // The most sheets of one book that DocumentSheets knows, whether it read
  // them or found them missing. The most in a book is 18.
  static constexpr std::size_t kMaxSheets = CssRules::kMaxSheets;
  // The most imports that DocumentSheets remembers across all of a book's
  // sheets. The most in one sheet is 2.
  static constexpr std::size_t kMaxImports = 64;
  // The most steps that move from sheet to sheet, for one document. Two for
  // each link and one at the end; and, since DocumentSheets goes through a sheet
  // again only where fewer imports lead to it than before, for each depth at
  // most two for each import and one for each sheet.
  static constexpr std::size_t kMostMoves =
      1 + (2 * kMaxLinks) + (2 * kMaxDepth * kMaxImports) + ((kMaxDepth + 1) * kMaxSheets);
  // The recommended sizes of the caller's buffers: for the names of a
  // book's sheets (the longest name in the books is 74 bytes, and a book
  // has up to 18 sheets), and for a document's `<style>` text (the most in
  // one head is 2.0 KB).
  static constexpr std::size_t kNamesBytes = 2048;
  static constexpr std::size_t kStyleBytes = 4096;
  // The most bytes of the book's files that one Step() reads.
  static constexpr std::size_t kMostBytesPerStep =
      XmlParser::kChunkBytes > CssReader::kChunkBytes ? XmlParser::kChunkBytes : CssReader::kChunkBytes;

  // `files` holds the book's files, `parser` and `reader` read them, and
  // `rules` is the table that receives the rules. All four must outlive
  // this object, and nothing else may use them while DocumentSheets finds a
  // document's sheets. Only this object adds to the table: from BeginBook()
  // on, nothing else may add a sheet to it or remove one.
  //
  // `names` holds the paths of the book's sheets, and `style` holds the
  // text of one document's `<style>` elements, each followed by a byte that
  // terminates it. DocumentSheets leaves out the whole of a `<style>` that
  // does not fit in the space that remains.
  DocumentSheets(BookFiles& files, XmlParser& parser, CssReader& reader, CssRules& rules, std::span<char> names,
                 std::span<std::uint8_t> style) noexcept;

  DocumentSheets(const DocumentSheets&) = delete;
  DocumentSheets& operator=(const DocumentSheets&) = delete;
  ~DocumentSheets() = default;

  // Sets the listener that receives each sheet read and each thing left
  // out; null for none. Do not call it while DocumentSheets is finding a
  // document's sheets.
  void SetListener(SheetsListener* listener) noexcept { listener_ = listener; }

  // Starts a new book: forgets every sheet, clears the table, and resets
  // the counts.
  void BeginBook() noexcept;

  // Prepares to find the sheets of the document at `path`, a path from the
  // root of the book as BookFiles accepts it. Drops any search in progress,
  // and removes the last document's own `<style>` rules from the table,
  // which invalidates that document's list. Reads nothing yet. An empty
  // path, or one longer than kMaxBookPath, names no document: DocumentSheets
  // opens nothing for it, and the search ends with kNoDocument.
  void Begin(std::string_view path) noexcept;

  // The same, for a document that the caller has already opened: `source`
  // returns the document from its first byte, and `path` serves only to
  // resolve its links. DocumentSheets opens nothing for the document, so
  // nobody has to find the document in the book by its name. A caller that
  // has the book's package can skip that search, because the package
  // records where each document is. DocumentSheets reads `source` only as
  // far as the end of the head, and never after the first step that opens a
  // sheet, so `source` may be the one ByteSource through which the book's
  // files are read. It must stay valid until then, or until the next
  // Begin().
  void Begin(std::string_view path, core::ByteSource& source) noexcept;

  // The same, for a document whose names the caller has read into `names`,
  // which must stay alive and unchanged until the search is over. Forgets every
  // sheet of the book, and keeps only the rules that the document can use (see
  // above). Any Begin() after this one forgets the sheets again, because the
  // table lacks rules that another document could use.
  void Begin(std::string_view path, core::ByteSource& source, const DocumentNames& names) noexcept;

  // Does the next step. Returns true if there is more to do, false once
  // the document has its list or could not be opened: Status() reports which.
  [[nodiscard]] bool Step() noexcept;

  // Calls Begin(), then Step() until it returns false.
  SheetsStatus Find(std::string_view path) noexcept;
  SheetsStatus Find(std::string_view path, core::ByteSource& source) noexcept;

  SheetsStatus Status() const noexcept { return status_; }
  // Whether the document has its list.
  bool Finished() const noexcept { return phase_ == Phase::kDone && status_ == SheetsStatus::kOk; }

  // The document's list, for CssCascade::Begin(): the rules of the first
  // sheet apply first. Valid until the next Begin() or BeginBook().
  std::span<const std::uint8_t> Sheets() const noexcept { return {list_.data(), listed_}; }
  // The path of the sheet that the table knows by that number, as the book
  // first named it; empty for the document's own sheet, and for a number
  // that belongs to no sheet.
  std::string_view PathOf(std::uint8_t sheet) const noexcept;
  // Whether the document's list ends with a sheet of its own `<style>`
  // rules.
  bool HasOwnStyle() const noexcept { return ownStyle_; }

  // Whether the book has had more than there is room for since BeginBook(): the
  // table left out a rule, or DocumentSheets a sheet or an import. It can become
  // true at any step, and the caller need not finish the search before it
  // begins the document again with its names.
  bool Overflowed() const noexcept { return overflowed_ || RulesLeftOut() != 0; }
  // How many rules the table has left out of the sheets that it holds. After a
  // search with a document's names, that is how many the document could have
  // used.
  std::uint32_t RulesLeftOut() const noexcept { return rules_.LeftOutForRoom() + rules_.LeftOutForNodes(); }

  // The memory for a document's `<style>` text. DocumentSheets keeps nothing in
  // it from the end of a search, or from where the caller gives the search up,
  // until the next Begin() or BeginBook(). The caller may use it until then.
  std::span<std::uint8_t> SpareMemory() const noexcept { return style_; }

  // How many things of each kind were left out since BeginBook().
  std::uint32_t LeftOut(SheetLeftOut what) const noexcept { return leftOut_[std::to_underlying(what)]; }
  // How many of the book's sheets DocumentSheets has read into the table and
  // not forgotten, and how many bytes of `names` are in use.
  std::size_t SheetsRead() const noexcept { return sheetsRead_; }
  std::size_t NamesBytes() const noexcept { return namesUsed_; }

 private:
  // What is known of one sheet of the book.
  enum class Known : std::uint8_t {
    kUnread,   // Named, and not yet read.
    kRead,     // Read into the table, with its imports remembered.
    kMissing,  // The book has no such file, or it could not be opened.
    kNowhere,  // Not a file of the book at all: the name is the reference as written.
  };
  struct Sheet {
    std::uint16_t nameAt = 0;
    std::uint16_t nameLength = 0;
    Known known = Known::kUnread;
    std::uint8_t number = 0;       // In the table, once read.
    std::uint8_t firstImport = 0;  // Its imports, in imports_.
    std::uint8_t imports = 0;
  };
  // A sheet on the chain of imports below a link, and how many of its imports
  // the walk has taken.
  struct Level {
    std::uint8_t sheet = 0;
    std::uint8_t next = 0;
  };
  enum class Phase : std::uint8_t {
    kIdle,             // No document.
    kOpening,          // About to open the document.
    kFindingDocument,  // Finding the document among the book's files.
    kHead,             // Parsing its head.
    kWalking,          // Going from the links along the imports, and then computing the list.
    kFindingSheet,     // Finding a sheet among the book's files.
    kSheet,            // Reading a sheet of the book.
    kOwnStyle,         // Reading the document's own `<style>` text.
    kDone,
  };
  static constexpr std::uint8_t kNone = 0xFF;

  // The XML parser's callbacks for the head.
  void OnStartElement(std::string_view name, const XmlAttributes& attributes) noexcept override;
  void OnEndElement(std::string_view name) noexcept override;
  void OnText(std::string_view text) noexcept override;
  void OnEntity(std::string_view name) noexcept override;
  // The CSS reader's callbacks for a sheet: each except OnImport() passes
  // what it receives on to the table.
  void OnRuleBegin() noexcept override;
  void OnSelector(const CssSelector& selector) noexcept override;
  void OnDeclaration(const CssDeclaration& declaration) noexcept override;
  void OnRuleEnd() noexcept override;
  void OnImport(std::string_view url) noexcept override;
  void OnDropped(CssDropped dropped, std::string_view text) noexcept override;

  // Forgets every sheet, and clears the table. Keeps the counts, and whether
  // the book has had more than there is room for.
  void ForgetSheets() noexcept;
  void Link(const XmlAttributes& attributes) noexcept;
  void StepHead() noexcept;
  // Makes a move of the walk that reads the document's sheets, in the order in
  // which the links and the imports name them, and records in nearest_ how few
  // imports lead to each. After the last move, computes the list.
  void StepWalk() noexcept;
  // Computes the list, and counts the imports that it leaves out.
  void ListSheets() noexcept;
  // Puts the sheet on the chain of imports, unless it has not been read, or
  // `entered` has it entered through as few imports as are on the chain now.
  // Returns whether this is the first time that it is entered.
  bool Enter(std::uint8_t index, std::span<std::uint8_t, kMaxSheets> entered) noexcept;
  // Whether the sheet is no file of the book, or one the book does not have.
  bool NotInBook(std::uint8_t index) const noexcept;
  // Whether the sheet is on the chain of imports.
  bool OnTheWay(std::uint8_t index) const noexcept;
  void StepSheet() noexcept;
  void StepOwnStyle() noexcept;
  // Begins parsing the head of the document that `source` returns; or ends
  // the search with kNoDocument if `source` is null.
  void BeginHead(core::ByteSource* source) noexcept;
  // Begins the sheet in the table and begins opening its file, and does the
  // first step of the opening; or finds that the table has no room for the
  // sheet.
  void OpenSheet(std::uint8_t sheet) noexcept;
  // Does a step of opening the sheet's file. At the end, begins reading the
  // sheet, or finds that its file is missing.
  void StepFindSheet() noexcept;
  // Undoes a partly read sheet, as if DocumentSheets had never begun it.
  void DropSheetInHand() noexcept;
  // Begins reading the next of the document's `<style>` texts; returns
  // false when there are no more.
  bool NextOwnStyle() noexcept;
  void Finish() noexcept;

  // Returns the sheet of that name, adding it if it is not known yet;
  // kNone if there is no room for another.
  std::uint8_t Know(std::string_view name, Known as) noexcept;
  std::string_view NameOf(const Sheet& sheet) const noexcept;
  void Leave(SheetLeftOut what, std::string_view text) noexcept;

  BookFiles& files_;
  XmlParser& parser_;
  CssReader& reader_;
  CssRules& rules_;
  std::span<char> names_;
  std::span<std::uint8_t> style_;
  SheetsListener* listener_ = nullptr;

  SheetsStatus status_ = SheetsStatus::kNotStarted;
  Phase phase_ = Phase::kIdle;
  std::uint32_t began_ = 0;  // Trace time of Begin().

  // The book's sheets.
  std::array<Sheet, kMaxSheets> sheets_{};
  std::size_t known_ = 0;
  std::size_t sheetsRead_ = 0;
  std::size_t namesUsed_ = 0;
  std::array<std::uint8_t, kMaxImports> imports_{};
  std::size_t imported_ = 0;
  std::array<std::uint32_t, kSheetLeftOutKinds> leftOut_{};

  // Whether the book has had more than there is room for, apart from what the
  // table counts; whether the table holds only the rules that one document can
  // use; and that document's names, while its sheets are being read.
  bool overflowed_ = false;
  bool chosen_ = false;
  const DocumentNames* chooses_ = nullptr;

  // The current document: its folder, what its head named, and its list.
  std::array<char, kMaxBookPath> document_{};
  std::size_t documentLength_ = 0;
  // The document that the caller opened, until DocumentSheets begins
  // reading it; null if this object opens the document itself.
  core::ByteSource* given_ = nullptr;
  std::array<char, kMaxBookPath> path_{};  // A reference being resolved.
  bool rootSeen_ = false;
  std::array<std::uint8_t, kMaxLinks> links_{};
  std::size_t linked_ = 0;
  std::size_t linkAt_ = 0;
  std::array<std::uint8_t, CssRules::kMaxSheets> list_{};
  std::size_t listed_ = 0;

  // The chain of imports below the current link, and a sheet that is
  // waiting to be entered: kNone for none.
  std::array<Level, kMaxDepth + 1> way_{};
  std::size_t depth_ = 0;
  std::uint8_t pending_ = kNone;
  // For each sheet, the fewest imports that lead to it from one of the
  // document's links; kNone for a sheet that the document has not reached.
  std::array<std::uint8_t, kMaxSheets> nearest_{};

  // The sheet being found or read, and the table's place before it.
  std::uint8_t reading_ = kNone;
  CssRules::Place sheetPlace_{};

  // The document's own `<style>` text: how much of style_ it occupies; the
  // `<style>` element the parser is in (how deep the parser is in it,
  // whether DocumentSheets keeps its text, where that text began, whether
  // it fits); and the text being read.
  std::size_t styleUsed_ = 0;
  std::size_t styleDepth_ = 0;
  bool styleTaken_ = false;
  std::size_t styleBegan_ = 0;
  bool styleFits_ = true;
  std::size_t styleAt_ = 0;
  bool styleReading_ = false;
  core::MemoryByteSource styleSource_{{}};
  bool ownStyle_ = false;       // The list ends with the document's own sheet,
  bool ownStyleKept_ = false;   // which is in the table from ownStylePlace_ on.
  bool ownStyleBegun_ = false;  // Its sheet has been begun in the table.
  std::uint8_t ownStyleNumber_ = 0;
  CssRules::Place ownStylePlace_{};
};

}  // namespace bn::epub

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

namespace bn::epub {

// The kinds of thing that DocumentSheets leaves out and counts. Each comment
// ends with the text that SheetsListener::OnLeftOut() receives. For a file that
// is not in the book, that is the path, or the reference as written if it
// names no path in the book.
enum class SheetLeftOut : std::uint8_t {
  kLinkMedia,        // A link for another type of device: its `href`.
  kLinkNotInBook,    // A link to a file that is not in the book.
  kLinkTooMany,      // A link after the first kMaxLinks of a document: the path.
  kImportNotInBook,  // An import of a file that is not in the book.
  kImportTooDeep,    // An import more than kMaxDepth levels below a link: the path.
  kImportLoop,       // An import of a sheet that is already on the chain of imports: the path.
  kImportTooMany,    // An import after the first kMaxImports of a book: the path.
  kSheetTooMany,     // A sheet that does not fit: the path, or "style" for the document's own rules.
  kSheetNotRead,     // The rest of a sheet, after its file failed: the path.
  kStyleMedia,       // A `<style>` for another type of device: its `media`.
  kStyleTooLong,     // A `<style>` whose text does not fit: no text.
  kStyleImport,      // An `@import` in a `<style>`, which DocumentSheets does not follow: the URL as written.
  kHeadNotRead,      // The rest of a head, after the XML parser failed: the name of the XML parser's status.
};
inline constexpr std::size_t kSheetLeftOutKinds = 13;

// Returns a name for logs, such as "import too deep". A book's checksum
// (epub/sheets_digest.h) covers these names.
const char* SheetLeftOutName(SheetLeftOut what) noexcept;

// Receives reports while DocumentSheets works. The text is valid only during
// the call.
class SheetsListener {
 public:
  // Reports that DocumentSheets has read a sheet into the table, completely or
  // until its file failed. `sheet` is the sheet's number in the table. `reader`
  // still has its counts for the sheet.
  virtual void OnSheetRead(std::string_view path, std::uint8_t sheet, const CssReader& reader) noexcept = 0;
  virtual void OnLeftOut(SheetLeftOut what, std::string_view text) noexcept = 0;

 protected:
  ~SheetsListener() = default;  // Never destroyed through the interface.
};

// The status of the search for a document's sheets.
enum class SheetsStatus : std::uint8_t {
  kOk = 0,      // No failure. Once Step() has returned false, the document has its list.
  kNotStarted,  // The caller has not called Begin().
  kNoDocument,  // The book does not have the document, or the document could not be opened.
};

// Returns a name for logs: "ok", "not started", or "no document".
const char* SheetsStatusName(SheetsStatus status) noexcept;

// Finds the style sheets that apply to each document of a book. It parses the
// document's head, reads each sheet that the head names into the book's rules
// table once, and returns the document's list of sheets for
// CssCascade::Begin(). docs/document-sheets.md explains which sheets apply, and
// what is left out.
//
// Call BeginBook() for each book, and Begin() for each document of it. Then
// call Step() until it returns false. If Overflowed() becomes true, the table
// or this object has no room for all sheets of the book, and the list may lack
// sheets or their rules. The caller can then begin the document again with its
// names (DocumentNames), to keep only the rules that the document can use.
//
// A step reads at most kMostBytesPerStep bytes of the document or a sheet, or
// does one step of opening a file (BookFiles::StepOpen()). The document and the
// sheets are untrusted. The search ends with a list for any bytes, and
// LeftOut() counts what the list lacks.
//
// Used by one task at a time.
//
// Both callback interfaces are stateless. XmlHandler has a dispatch helper
// and CssHandler supplies defaults for the optional font descriptors.
// NOLINTNEXTLINE(misc-multiple-inheritance)
class DocumentSheets final : private XmlHandler, private CssHandler {
 public:
  // The most links of one document.
  static constexpr std::size_t kMaxLinks = 8;
  // How many levels of imports DocumentSheets follows below a link. The imports
  // of a linked sheet are the first level.
  static constexpr std::size_t kMaxDepth = 4;
  // The most sheets of one book, including those that are missing from it.
  static constexpr std::size_t kMaxSheets = CssRules::kMaxSheets;
  // The most imports in all of a book's sheets together.
  static constexpr std::size_t kMaxImports = 64;
  // The most steps of one document that move from sheet to sheet. Each link
  // needs two, and the end needs one. DocumentSheets enters a sheet again only
  // through fewer imports than before, so it enters a sheet at most once for
  // each depth. Each time, it needs at most two steps for each import of the
  // sheet, and one to leave the sheet.
  static constexpr std::size_t kMostMoves =
      1 + (2 * kMaxLinks) + (2 * kMaxDepth * kMaxImports) + ((kMaxDepth + 1) * kMaxSheets);
  // The recommended sizes of the constructor's `names` and `style`.
  static constexpr std::size_t kNamesBytes = 2048;
  static constexpr std::size_t kStyleBytes = 4096;
  // The most bytes of a document or a sheet that one Step() reads.
  static constexpr std::size_t kMostBytesPerStep =
      XmlParser::kChunkBytes > CssReader::kChunkBytes ? XmlParser::kChunkBytes : CssReader::kChunkBytes;

  // All the arguments must outlast this object. Other code must not use
  // `files`, `parser`, or `reader` during a search. After BeginBook(), other
  // code must not add sheets to `rules`, the table that receives the rules, or
  // remove sheets from it.
  //
  // `names` holds the paths of the book's sheets, and `style` the text of one
  // document's `<style>` elements, with a byte after each element.
  DocumentSheets(BookFiles& files, XmlParser& parser, CssReader& reader, CssRules& rules, std::span<char> names,
                 std::span<std::uint8_t> style) noexcept;

  DocumentSheets(const DocumentSheets&) = delete;
  DocumentSheets& operator=(const DocumentSheets&) = delete;
  ~DocumentSheets() = default;

  // Sets the listener, or none if `listener` is null. Do not call this during a
  // search.
  void SetListener(SheetsListener* listener) noexcept { listener_ = listener; }

  // Begins a book: forgets every sheet, clears the table, and resets the
  // counts.
  void BeginBook() noexcept;

  // Begins a search for the sheets of the document at `path`, a path for
  // BookFiles. Reads nothing yet. Drops any search in progress, and removes the
  // previous document's own `<style>` rules from the table, which invalidates
  // that document's list. If `path` is empty or longer than kMaxBookPath, the
  // search ends with kNoDocument.
  void Begin(std::string_view path) noexcept;

  // The same, for a document that the caller has already opened. `source` must
  // return the document from its first byte. `path` serves only to resolve the
  // document's links. DocumentSheets does not read `source` after it opens the
  // first sheet, so `source` may be the ByteSource that `files` uses. It must
  // stay valid until then, or until the next Begin().
  void Begin(std::string_view path, core::ByteSource& source) noexcept;

  // The same, but stores only the rules that the document can use. `names`
  // holds the document's names, and must stay valid and unchanged until the
  // search ends. Forgets every sheet of the book. The next Begin() forgets them
  // again, because the table lacks rules that other documents could use.
  void Begin(std::string_view path, core::ByteSource& source, const DocumentNames& names) noexcept;

  // Does the next step. Returns true if there is more to do. After the last
  // step, Status() returns whether the document could be opened.
  [[nodiscard]] bool Step() noexcept;

  // Calls Begin(), then Step() until it returns false.
  SheetsStatus Find(std::string_view path) noexcept;
  SheetsStatus Find(std::string_view path, core::ByteSource& source) noexcept;

  SheetsStatus Status() const noexcept { return status_; }
  // Returns whether the search has ended with a list.
  bool Finished() const noexcept { return phase_ == Phase::kDone && status_ == SheetsStatus::kOk; }

  // Returns the document's list for CssCascade::Begin(), valid until the next
  // Begin() or BeginBook().
  std::span<const std::uint8_t> Sheets() const noexcept { return {list_.data(), listed_}; }
  // Returns the path of the sheet with this number in the table, as the book
  // first names it. Empty for the sheet of the document's own rules, and for an
  // unknown number.
  std::string_view PathOf(std::uint8_t sheet) const noexcept;
  // Returns whether the last sheet of the list holds the document's own
  // `<style>` rules.
  bool HasOwnStyle() const noexcept { return ownStyle_; }

  // Returns whether a rule, a sheet, or an import did not fit since
  // BeginBook(). This can become true at any step. The caller does not need to
  // finish the search before it begins the document again with its names.
  bool Overflowed() const noexcept { return overflowed_ || RulesLeftOut() != 0; }
  // Returns how many rules did not fit since DocumentSheets last cleared the
  // table. After a search with a document's names, the count has only rules that
  // the document could use.
  std::uint32_t RulesLeftOut() const noexcept { return rules_.LeftOutForRoom() + rules_.LeftOutForNodes(); }

  // Returns the memory for `<style>` text. The caller may use it from the end
  // of a search, or from when it abandons a search, until the next Begin() or
  // BeginBook().
  std::span<std::uint8_t> SpareMemory() const noexcept { return style_; }

  // Returns how many things of this kind were left out since BeginBook().
  std::uint32_t LeftOut(SheetLeftOut what) const noexcept { return leftOut_[std::to_underlying(what)]; }
  // The number of the book's sheets in the table, and the bytes of `names` in
  // use.
  std::size_t SheetsRead() const noexcept { return sheetsRead_; }
  std::size_t NamesBytes() const noexcept { return namesUsed_; }

 private:
  // The state of one sheet of the book.
  enum class Known : std::uint8_t {
    kUnread,   // Not read yet.
    kRead,     // In the table, with its imports in imports_.
    kMissing,  // The book does not have the file, or the file could not be opened.
    kNowhere,  // The reference names no path in the book. The name is the reference as written.
  };
  struct Sheet {
    std::uint16_t nameAt = 0;
    std::uint16_t nameLength = 0;
    Known known = Known::kUnread;
    std::uint8_t number = 0;       // In the table, for kRead.
    std::uint8_t firstImport = 0;  // The index of its first import in imports_.
    std::uint8_t imports = 0;
  };
  // A sheet on the chain of imports below a link, and how many of its imports
  // the walk has followed.
  struct Level {
    std::uint8_t sheet = 0;
    std::uint8_t next = 0;
  };
  enum class Phase : std::uint8_t {
    kIdle,             // No document.
    kOpening,          // The next step begins to open the document.
    kFindingDocument,  // Opening the document.
    kHead,             // Parsing the head.
    kWalking,          // Following the links and the imports, and then computing the list.
    kFindingSheet,     // Opening a sheet.
    kSheet,            // Reading a sheet.
    kOwnStyle,         // Reading the document's own `<style>` text.
    kDone,
  };
  static constexpr std::uint8_t kNone = 0xFF;

  // The XML parser's callbacks for the head.
  void OnStartElement(std::string_view name, const XmlAttributes& attributes) noexcept override;
  void OnEndElement(std::string_view name) noexcept override;
  void OnText(std::string_view text) noexcept override;
  void OnEntity(std::string_view name) noexcept override;
  // The CSS reader's callbacks for a sheet. All except OnImport() pass their
  // arguments to the table, except for selectors that the document cannot use.
  void OnRuleBegin() noexcept override;
  void OnSelector(const CssSelector& selector) noexcept override;
  void OnDeclaration(const CssDeclaration& declaration) noexcept override;
  void OnRuleEnd() noexcept override;
  void OnImport(std::string_view url) noexcept override;
  void OnDropped(CssDropped dropped, std::string_view text) noexcept override;

  // Forgets every sheet, and clears the table. Keeps the counts of what was
  // left out, and the result of Overflowed().
  void ForgetSheets() noexcept;
  // Adds the sheet of a `link` element to links_, if the element counts.
  void Link(const XmlAttributes& attributes) noexcept;
  void StepHead() noexcept;
  // Makes one move of the walk that reads the document's sheets, in the order
  // in which the links and the imports name them. After the last move, computes
  // the list.
  void StepWalk() noexcept;
  // Computes the list, and counts the imports that it leaves out.
  void ListSheets() noexcept;
  // Puts the sheet on the chain of imports, unless it is not in the table, or
  // the walk has already entered it through as few imports. `entered` holds the
  // fewest imports for each sheet. Returns whether the walk enters the sheet
  // for the first time.
  bool Enter(std::uint8_t index, std::span<std::uint8_t, kMaxSheets> entered) noexcept;
  // Returns whether the sheet's state is kMissing or kNowhere.
  bool NotInBook(std::uint8_t index) const noexcept;
  // Returns whether the sheet is on the chain of imports.
  bool OnTheWay(std::uint8_t index) const noexcept;
  void StepSheet() noexcept;
  void StepOwnStyle() noexcept;
  // Begins parsing the head of the document in `source`. Ends the search with
  // kNoDocument if `source` is null.
  void BeginHead(core::ByteSource* source) noexcept;
  // Begins the sheet in the table, and does the first step of opening its file.
  // If the table has no room for another sheet, counts that and opens nothing.
  void OpenSheet(std::uint8_t sheet) noexcept;
  // Does one step of opening the sheet's file. After the last step, begins to
  // read the sheet, or records that it is missing.
  void StepFindSheet() noexcept;
  // Removes a sheet that is partly read, as if DocumentSheets had not begun it.
  void DropSheetInHand() noexcept;
  // Begins to read the text of the document's next `<style>`. Returns false if
  // there are no more.
  bool NextOwnStyle() noexcept;
  void Finish() noexcept;

  // Returns the index of the sheet of that name, which it adds if the name is
  // new. Returns kNone if there is no room for it.
  std::uint8_t Know(std::string_view name, Known as) noexcept;
  std::string_view NameOf(const Sheet& sheet) const noexcept;
  // Counts a thing that DocumentSheets leaves out, and reports it to the
  // listener.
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
  std::uint32_t began_ = 0;  // The trace time of Begin().

  // The book's sheets.
  std::array<Sheet, kMaxSheets> sheets_{};
  std::size_t known_ = 0;
  std::size_t sheetsRead_ = 0;
  std::size_t namesUsed_ = 0;
  std::array<std::uint8_t, kMaxImports> imports_{};
  std::size_t imported_ = 0;
  std::array<std::uint32_t, kSheetLeftOutKinds> leftOut_{};

  bool overflowed_ = false;                 // As Overflowed(), but without the table's current counts.
  bool chosen_ = false;                     // Whether the table has only the rules that one document can use.
  const DocumentNames* chooses_ = nullptr;  // The names of that document, during its search.

  // The current document: its path, the sheets that it links, and its list.
  std::array<char, kMaxBookPath> document_{};
  std::size_t documentLength_ = 0;
  // The document that the caller opened, until the first step. Null if
  // DocumentSheets opens the document.
  core::ByteSource* given_ = nullptr;
  std::array<char, kMaxBookPath> path_{};  // The result of ResolveBookPath().
  bool rootSeen_ = false;
  std::array<std::uint8_t, kMaxLinks> links_{};
  std::size_t linked_ = 0;
  std::size_t linkAt_ = 0;
  std::array<std::uint8_t, CssRules::kMaxSheets> list_{};
  std::size_t listed_ = 0;

  // The chain of imports below the current link, and the sheet that the walk
  // enters next, or kNone.
  std::array<Level, kMaxDepth + 1> way_{};
  std::size_t depth_ = 0;
  std::uint8_t pending_ = kNone;
  // For each sheet, the fewest imports through which the walk has entered it,
  // or kNone.
  std::array<std::uint8_t, kMaxSheets> nearest_{};

  // The sheet that DocumentSheets is opening or reading, and the end of the
  // table before it.
  std::uint8_t reading_ = kNone;
  CssRules::Place sheetPlace_{};

  // The text of the document's `<style>` elements, in style_.
  std::size_t styleUsed_ = 0;   // The bytes of style_ in use.
  std::size_t styleDepth_ = 0;  // How many elements are open, from the current `<style>` on.
  bool styleTaken_ = false;     // Whether the current `<style>` applies.
  std::size_t styleBegan_ = 0;  // Where the text of the current `<style>` begins.
  bool styleFits_ = true;       // Whether that text fits.
  std::size_t styleAt_ = 0;     // Where the next text to read begins.
  bool styleReading_ = false;   // Whether the CSS reader is reading a text.
  core::MemoryByteSource styleSource_{{}};
  // The sheet of the document's own rules.
  bool ownStyle_ = false;       // Whether the list has the sheet.
  bool ownStyleKept_ = false;   // Whether the table has the sheet, from ownStylePlace_ on.
  bool ownStyleBegun_ = false;  // Whether DocumentSheets has begun the sheet and not ended it.
  std::uint8_t ownStyleNumber_ = 0;
  CssRules::Place ownStylePlace_{};
};

}  // namespace bn::epub

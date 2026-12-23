#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

#include "core/block_file.h"
#include "core/fixed_text.h"
#include "epub/book_path.h"
#include "epub/package.h"
#include "epub/xml.h"
#include "epub/zip.h"

// A book's table of contents: the names of its parts, each with the place
// in the book where that part begins. An EPUB has it in one of two forms,
// or in both. EPUB 3 has an XHTML page with a list of links in it (the
// "nav"). EPUB 2 has an XML file made for the purpose (the "NCX"). Package
// finds the two files, and TocReader reads them.

namespace bn::epub {

// How reading a table of contents has gone.
enum class TocStatus : std::uint8_t {
  kOk = 0,      // Nothing has gone wrong so far; at the end, TocReader read the file (see CutShort()).
  kNotStarted,  // Begin() has not been called.
  kNoToc,       // The book has no table of contents of the kind that the caller requested.
  kNotToc,      // The file is not a table of contents: it is not XML, or holds no list of entries.
  kNoMemory,    // The XML parser needs more memory than it has.
  kUnreadable,  // The ZIP file is damaged where the file is, or storage failed.
  kStopped,     // The handler returned false, to receive no more entries.
};

// The name of a status, for diagnostics: "ok", "no table of contents", ...
const char* TocStatusName(TocStatus status) noexcept;

// Which of a book's tables of contents.
enum class TocKind : std::uint8_t {
  kBest = 0,  // For requests only: the nav if the book has one and it has entries, and the NCX if not.
  kNav,
  kNcx,
};

// "best", "nav" or "ncx".
const char* TocKindName(TocKind kind) noexcept;

// One entry of a table of contents. Its text is valid only while the
// handler that received it is running.
struct TocEntry {
  // The entry's label, with every run of spaces and line ends in it
  // collapsed to one space. TocReader truncates a label longer than
  // TocReader::kMaxLabel bytes at a character boundary, and sets `labelCut`.
  std::string_view label;
  bool labelCut = false;
  // The entry's depth: 0 for an entry of the outermost list, 1 for one
  // under such an entry, and so on.
  std::uint16_t depth = 0;
  // The document that the entry points into: its index in Package::Spine().
  // Package::kNotInSpine for an entry that points at nothing (a heading for
  // the entries under it) or at something that is not a document of the spine.
  std::size_t document = Package::kNotInSpine;
  // The place within the document: the id of an element there, which is
  // the part of the link after its '#'. Empty for the document's start, and
  // for an id longer than TocReader::kMaxFragment bytes.
  std::string_view fragment;
};

// Receives the entries of a table of contents as TocReader reads them.
class TocHandler {
 public:
  // Called for each entry, in the table of contents' own order: an entry
  // before the entries under it. Return false to receive no more entries.
  [[nodiscard]] virtual bool OnEntry(const TocEntry& entry) noexcept = 0;

 protected:
  ~TocHandler() = default;  // Never destroyed through the interface.
};

// Reads a table of contents, and passes each entry to a handler as soon as
// it finds the entry. TocReader keeps none of the entries, so a table of
// contents of any length costs the same memory: this object, which is
// about 1 KB, and what the XML parser needs.
//
// For a book with both kinds, TocReader reads the nav unless the caller
// requests the NCX. The two often differ, and a book made as EPUB 3 is
// meant to be read by its nav. If the nav gives no entry, TocReader reads
// the NCX in its place, unless the caller requested the nav (docs/toc.md).
//
// What counts as an entry. In an NCX: each navPoint inside the navMap, with
// the text of its navLabel and the src of its content, nested as the
// navPoints are. In a nav: within the nav element whose type is "toc", each
// link (a) in a list (ol), and each span that stands in place of a link, as
// a heading with no link, nested as the lists are. TocReader skips page
// lists, landmarks and anything else in either file.
//
// From a file in which the parser reports an error partway through,
// TocReader passes the entries that came before the error, and CutShort()
// reports that it did.
//
// TocReader can read any number of tables of contents, one after another.
// Used by one task.
class TocReader final : private XmlHandler {
 public:
  // The longest label and the longest fragment that TocReader keeps whole.
  // No book yet seen has a label of 170 bytes or a fragment of 40.
  static constexpr std::size_t kMaxLabel = 256;
  static constexpr std::size_t kMaxFragment = 128;

  TocReader() noexcept = default;

  TocReader(const TocReader&) = delete;
  TocReader& operator=(const TocReader&) = delete;
  ~TocReader() = default;

  // Prepares to read a table of contents of the book whose package
  // `package` has read, and to pass its entries to `handler`. `entries` is
  // the book, open for reading entries, `reader` reads the file from it,
  // and `xml` parses. All three belong to the caller, stay in use until the
  // reading is over, and must stay alive that long, as `package` and
  // `handler` must.
  //
  // Returns kOk if there is a table of contents to read. The handler has
  // received nothing yet.
  [[nodiscard]] TocStatus Begin(const Package& package, core::BlockFile& entries, ZipEntryReader& reader,
                                XmlParser& xml, TocHandler& handler, TocKind kind = TocKind::kBest) noexcept;

  // Reads the next piece of the file and passes the entries in it to the
  // handler. Returns true if there is more to do, and false once the
  // reading is over: Status() reports how it ended.
  //
  // A step makes at most Package::kComparesPerStep comparisons with the
  // manifest's files, or those of one link where the manifest lists more files
  // than that. So where the manifest lists many files, a step may end partway
  // through a piece, and the next step then reads nothing and passes on more of
  // the same piece.
  [[nodiscard]] bool Step() noexcept;

  // Calls Begin(), then Step() until it returns false.
  [[nodiscard]] TocStatus Read(const Package& package, core::BlockFile& entries, ZipEntryReader& reader, XmlParser& xml,
                               TocHandler& handler, TocKind kind = TocKind::kBest) noexcept;

  TocStatus Status() const noexcept { return status_; }
  // The kind that TocReader is reading or has read: kNav or kNcx. kBest if
  // it found none to read.
  TocKind Kind() const noexcept { return kind_; }
  // How many entries the handler has received.
  std::uint32_t Entries() const noexcept { return entries_; }
  // The parser reported an error partway through the file, after at least
  // one entry.
  bool CutShort() const noexcept { return cutShort_; }

 private:
  void OnStartElement(std::string_view name, const XmlAttributes& attributes) noexcept override;
  void OnEndElement(std::string_view name) noexcept override;
  void OnText(std::string_view text) noexcept override;
  void OnEntity(std::string_view name) noexcept override;

  void StartInNcx(std::string_view local, const XmlAttributes& attributes) noexcept;
  void StartInNav(std::string_view local, const XmlAttributes& attributes) noexcept;
  // Starts assembling an entry, at this depth of the table.
  void BeginEntry(int depth) noexcept;
  // Resolves what a link points at, for the entry being assembled.
  void SetTarget(std::string_view reference) noexcept;
  // Passes the assembled entry to the handler.
  void Emit() noexcept;
  TocStatus End(TocStatus status) noexcept;

  const Package* package_ = nullptr;
  core::BlockFile* entriesFile_ = nullptr;
  ZipEntryReader* reader_ = nullptr;
  XmlParser* xml_ = nullptr;
  TocHandler* handler_ = nullptr;
  // The caller requested the best table, TocReader is reading the nav, and
  // the book has an NCX to read if the nav gives no entry.
  bool ncxNext_ = false;
  // The nav gave no entry, and the next step begins the NCX.
  bool beginNcx_ = false;

  TocStatus status_ = TocStatus::kNotStarted;
  TocKind kind_ = TocKind::kBest;
  bool running_ = false;
  bool cutShort_ = false;
  bool stopped_ = false;
  std::uint32_t entries_ = 0;

  // The path of the file being read, from which TocReader resolves its links.
  core::FixedText<kMaxBookPath> ownPath_;

  // Where the parser is in the file. Depths count elements: the root
  // element's depth is 1, and 0 stands for "not inside one".
  int depth_ = 0;
  int tableDepth_ = 0;  // Of the navMap, or of the nav that is the table of contents.
  bool foundTable_ = false;
  int level_ = 0;         // How many navPoints, or lists, are open inside it.
  int captureDepth_ = 0;  // Of the element whose text TocReader is capturing as a label.
  // For a nav: whether the open list item at each level has produced an
  // entry yet, one bit for each level.
  std::uint32_t itemHasEntry_ = 0;

  // The entry being assembled.
  bool pending_ = false;
  bool hasLabel_ = false;
  bool hasTarget_ = false;
  std::uint16_t pendingDepth_ = 0;
  std::size_t document_ = Package::kNotInSpine;
  core::FixedText<kMaxLabel> label_;
  core::FixedText<kMaxFragment> fragment_;
};

}  // namespace bn::epub

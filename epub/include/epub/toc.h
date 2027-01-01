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

namespace bn::epub {

// The outcome of a read.
enum class TocStatus : std::uint8_t {
  kOk = 0,      // No error so far. At the end: TocReader has read the table (but see CutShort()).
  kNotStarted,  // The caller has not called Begin().
  kNoToc,       // The book has no table of contents of the requested kind.
  kNotToc,      // The file has no table of contents in it, or has an XML error before the first entry.
  kNoMemory,    // The XML parser's memory is too small.
  kUnreadable,  // The ZIP file is damaged at the table of contents, or storage failed.
  kStopped,     // The handler returned false.
};

// Returns the name of a status for diagnostics, such as "no table of contents".
const char* TocStatusName(TocStatus status) noexcept;

// The two forms of a table of contents: the nav of EPUB 3, and the NCX of EPUB
// 2.
enum class TocKind : std::uint8_t {
  kBest = 0,  // Only for requests: the nav, or the NCX if the book has no nav or its nav has no entries.
  kNav,
  kNcx,
};

// Returns "best", "nav", or "ncx".
const char* TocKindName(TocKind kind) noexcept;

// An entry of a table of contents. Its text is valid only during OnEntry().
struct TocEntry {
  // The label, with each run of white space collapsed to one space. If the
  // label is longer than TocReader::kMaxLabel bytes, TocReader truncates it at
  // the end of a character, and sets `labelCut`.
  std::string_view label;
  bool labelCut = false;
  // How deep the entry is nested. 0 for the outermost list.
  std::uint16_t depth = 0;
  // The index in Package::Spine() of the document that the entry links to, or
  // Package::kNotInSpine if the entry has no link, or its link leads to no
  // document of the spine.
  std::size_t document = Package::kNotInSpine;
  // The id of the element that the entry links to, from the part of the link
  // after its '#'. Empty if the link has no id, or an id longer than
  // TocReader::kMaxFragment bytes: the entry then leads to the document's
  // start.
  std::string_view fragment;
};

// Receives the entries of a table of contents.
class TocHandler {
 public:
  // Called for each entry in order, and for an entry before the entries under
  // it. Return false to stop the read.
  [[nodiscard]] virtual bool OnEntry(const TocEntry& entry) noexcept = 0;

 protected:
  ~TocHandler() = default;  // Never destroyed through the interface.
};

// Reads a book's table of contents, and passes each entry to a TocHandler.
// TocReader does not store the entries, so the memory that it needs does not
// depend on the length of the table. docs/toc.md explains what counts as an
// entry, and when TocReader reads the NCX instead of the nav.
//
// Call Begin(), and then Step() until it returns false. One TocReader can read
// several tables, one after another.
//
// Used by one task.
class TocReader final : private XmlHandler {
 public:
  // The most bytes of a label and of an id that TocReader passes on. Both
  // limits are above the lengths in real books.
  static constexpr std::size_t kMaxLabel = 256;
  static constexpr std::size_t kMaxFragment = 128;

  TocReader() noexcept = default;

  TocReader(const TocReader&) = delete;
  TocReader& operator=(const TocReader&) = delete;
  ~TocReader() = default;

  // Opens the table of contents of the book that `package` has read. `entries`
  // is the book's file, open for reading. The objects must outlast the read,
  // and nothing else may use `entries`, `reader`, and `xml` until the read
  // ends.
  //
  // Returns kOk if the book has a table of contents to read. Does not call the
  // handler.
  [[nodiscard]] TocStatus Begin(const Package& package, core::BlockFile& entries, ZipEntryReader& reader,
                                XmlParser& xml, TocHandler& handler, TocKind kind = TocKind::kBest) noexcept;

  // Parses at most 1 KB of the file, and passes the entries in it to the
  // handler. Returns true if more work remains. Once it returns false, Status()
  // is the outcome.
  //
  // To look up links, a step makes at most Package::kComparesPerStep
  // comparisons with files of the manifest. If the manifest lists more files
  // than that, a step looks up at most one link.
  [[nodiscard]] bool Step() noexcept;

  // Calls Begin(), and then Step() until it returns false. For tools and tests.
  [[nodiscard]] TocStatus Read(const Package& package, core::BlockFile& entries, ZipEntryReader& reader, XmlParser& xml,
                               TocHandler& handler, TocKind kind = TocKind::kBest) noexcept;

  TocStatus Status() const noexcept { return status_; }
  // The form of the table that TocReader reads, kNav or kNcx, or kBest if the
  // book does not have the requested table.
  TocKind Kind() const noexcept { return kind_; }
  // The number of entries that the handler has received.
  std::uint32_t Entries() const noexcept { return entries_; }
  // Whether the file has an XML error after the first entry. The handler has
  // received the entries before the error.
  bool CutShort() const noexcept { return cutShort_; }

 private:
  void OnStartElement(std::string_view name, const XmlAttributes& attributes) noexcept override;
  void OnEndElement(std::string_view name) noexcept override;
  void OnText(std::string_view text) noexcept override;
  void OnEntity(std::string_view name) noexcept override;

  void StartInNcx(std::string_view local, const XmlAttributes& attributes) noexcept;
  void StartInNav(std::string_view local, const XmlAttributes& attributes) noexcept;
  // Starts a new entry at this depth.
  void BeginEntry(int depth) noexcept;
  // Sets the document and the id of the entry from its link.
  void SetTarget(std::string_view reference) noexcept;
  // Passes the entry to the handler.
  void Emit() noexcept;
  TocStatus End(TocStatus status) noexcept;

  const Package* package_ = nullptr;
  core::BlockFile* entriesFile_ = nullptr;
  ZipEntryReader* reader_ = nullptr;
  XmlParser* xml_ = nullptr;
  TocHandler* handler_ = nullptr;
  // Whether to read the NCX if the nav has no entries.
  bool ncxNext_ = false;
  // Whether the next step begins the NCX.
  bool beginNcx_ = false;

  TocStatus status_ = TocStatus::kNotStarted;
  TocKind kind_ = TocKind::kBest;
  bool running_ = false;
  bool cutShort_ = false;
  bool stopped_ = false;
  std::uint32_t entries_ = 0;

  // The path of the file, whose folder is the base for its links.
  core::FixedText<kMaxBookPath> ownPath_;

  // The parser's position. The root element has depth 1. A tableDepth_ or a
  // captureDepth_ of 0 means that the parser is not in such an element.
  int depth_ = 0;
  int tableDepth_ = 0;  // The depth of the navMap, or of the nav element.
  bool foundTable_ = false;
  int level_ = 0;         // How many navPoints or lists are open in the table.
  int captureDepth_ = 0;  // The depth of the element whose text becomes the label.
  // One bit for each open list of a nav: whether TocReader has passed on an
  // entry for the list's current item. A later span in that item is then not an
  // entry.
  std::uint32_t itemHasEntry_ = 0;

  // The entry that TocReader is reading.
  bool pending_ = false;
  bool hasLabel_ = false;
  bool hasTarget_ = false;
  std::uint16_t pendingDepth_ = 0;
  std::size_t document_ = Package::kNotInSpine;
  core::FixedText<kMaxLabel> label_;
  core::FixedText<kMaxFragment> fragment_;
};

}  // namespace bn::epub

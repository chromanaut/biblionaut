#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

#include "core/block_file.h"
#include "epub/bundle.h"
#include "epub/package.h"
#include "epub/package_digest.h"
#include "epub/toc.h"
#include "epub/xml.h"
#include "epub/zip.h"

// BookBundler makes a book's bundle from its EPUB, before any chapter is
// imported: it fills the bundle's tables, and records which EPUB they came
// from. docs/bundle.md (Making a bundle from a book) describes the tables, and
// the order in which BookBundler reads the EPUB to fill them.
//
// A book whose table of contents is damaged still gets a bundle. The bundle
// holds the entries that BookBundler could read, and records that it lacks some
// (kBundleContentsNotWhole).

namespace bn::epub {

// BundleFile::kind is the package's MediaType as a number (epub/package.h), or
// 0 for a picture that the EPUB does not contain. These are the bits of
// BundleFile::flags.
inline constexpr std::uint8_t kBundleFileInRun = 1;    // A spine document in the book's linear reading order.
inline constexpr std::uint8_t kBundleFilePresent = 2;  // The file is in the EPUB, where the record's entry says.
inline constexpr std::uint8_t kBundleFileCover = 4;    // A picture that is the book's cover.

// The bits of BundleBook::amiss.
inline constexpr std::uint16_t kBundleContentsNotWhole =
    1;  // The bundle lacks entries of the table of contents, which is damaged or too long.
inline constexpr std::uint16_t kBundlePackageCutShort = 2;  // The package file failed after its spine.

// The document of an entry of the contents that points into no document.
inline constexpr std::uint16_t kBundleNoChapter = 0xFFFF;

// How making a book's bundle ended.
enum class BookBundleStatus : std::uint8_t {
  kOk = 0,
  kNoBook,       // The package has not been read, or could not be read, or the EPUB is not open.
  kUnreadable,   // The EPUB's directory could not be read, or storage failed while reading the EPUB.
  kStoreFailed,  // Storage failed while writing the bundle.
  kTooBig,       // The book has more documents or pictures than a bundle has room for.
  kMisused,      // Memory of the wrong size, or a file for the bundle that is not new and empty.
};

// Returns the name of a status, for diagnostics: "ok", "no book", ...
const char* BookBundleStatusName(BookBundleStatus status) noexcept;

// Makes a book's bundle: Begin(), and then Step() until it returns false.
//
// A step reads at most five blocks of 4 KB of the EPUB, writes at most two
// pages of the bundle, and syncs at most once. The number of steps depends on
// the book.
//
// Used by one task.
class BookBundler final : private TocHandler {
 public:
  // The limits of a step that reads the EPUB's ZIP directory. A step reads at
  // most kEntriesPerStep entries. It begins no further entry once it has read
  // kDirectoryBytesPerStep bytes of the directory, or compared names with
  // kComparesPerStep files of the manifest, so a step can exceed these two by
  // one entry.
  static constexpr std::uint32_t kEntriesPerStep = 16;
  static constexpr std::uint32_t kDirectoryBytesPerStep = 4096;
  static constexpr std::uint32_t kComparesPerStep = 16384;
  // How many records fit in the page that BookBundler fills during one pass
  // over the directory.
  static constexpr std::size_t kPicturesPerPass = kBundlePageBytes / kBundleFileBytes;
  static constexpr std::size_t kDocumentsPerPage = kPicturesPerPass;

  // Each must be kBundlePageBytes long, and aligned to four bytes. The
  // BundleMaker uses `page`. BookBundler uses `records` for the files' records,
  // the bytes of the ZIP directory, and parts of the paths table. The caller
  // owns both, and must keep them alive and unchanged while this object is in
  // use.
  BookBundler(std::span<std::uint8_t> page, std::span<std::uint8_t> records) noexcept;

  BookBundler(const BookBundler&) = delete;
  BookBundler& operator=(const BookBundler&) = delete;
  ~BookBundler() = default;

  // Begins the bundle of the book that `package` has read. `archive` is the
  // book's open ZIP file. `entries` is the same file, open for reading entries,
  // which `reader` reads and `xml` parses. `bundle` is a new, empty file, open
  // for creation (OpenMode::kCreate). The caller owns them all, and must keep
  // them alive until the work ends.
  //
  // `about` holds what the book cannot state: the versions of the importer's
  // rules, when the EPUB was last written, and which program makes the bundle.
  // BookBundler fills in the rest.
  //
  // Returns kOk if there is work to do.
  [[nodiscard]] BookBundleStatus Begin(const Package& package, ZipArchive& archive, core::BlockFile& entries,
                                       ZipEntryReader& reader, XmlParser& xml, core::BlockFile& bundle,
                                       const BundleBook& about) noexcept;

  // Does the next step. Returns true if there is more to do. Once it returns
  // false, Status() returns the result. If the work failed, make the bundle
  // again. The file is then not a bundle, unless only the last sync failed. In
  // that case, the card may not have stored all of it.
  [[nodiscard]] bool Step() noexcept;

  // Calls Begin(), and then Step() until it returns false.
  [[nodiscard]] BookBundleStatus Make(const Package& package, ZipArchive& archive, core::BlockFile& entries,
                                      ZipEntryReader& reader, XmlParser& xml, core::BlockFile& bundle,
                                      const BundleBook& about) noexcept;

  BookBundleStatus Status() const noexcept { return status_; }

  // Returns the book as the header page records it, once the bundle is
  // complete.
  const BundleBook& Book() const noexcept { return book_; }
  // Return how many of the pictures are in the EPUB, and how many passes
  // BookBundler made over the ZIP directory to find them.
  std::uint32_t PicturesPresent() const noexcept { return picturesPresent_; }
  std::uint32_t Passes() const noexcept { return passes_; }

 private:
  enum class Stage : std::uint8_t {
    kIdle,
    kStrings,
    kSpine,      // Reading the entries of a page of the spine's documents.
    kPictures,   // Reading the directory's entries, to find some of the pictures.
    kDirectory,  // Reading the directory's bytes, to compute their checksum.
    kContents,
    kPaths,
    kFinish,
  };

  [[nodiscard]] bool OnEntry(const TocEntry& entry) noexcept override;

  // Ends the work with `status`.
  bool End(BookBundleStatus status) noexcept;
  // Returns whether `status`, which the BundleMaker returned, is kOk. If it is
  // not, ends the work with the matching BookBundleStatus.
  bool Wrote(BundleStatus status) noexcept;
  void WriteStrings() noexcept;
  // Begins the next page of the spine's records, or, after the last page,
  // begins the pictures.
  void BeginSpinePage() noexcept;
  // Reads some of the page's entries, or writes the page once it has them all.
  void ReadSpineEntries() noexcept;
  void WriteSpinePage() noexcept;
  // Returns the record of file `index` of the page or the pass, in `records_`.
  std::span<std::uint8_t, kBundleFileBytes> RecordAt(std::size_t index) const noexcept {
    return records_.subspan(index * kBundleFileBytes).first<kBundleFileBytes>();
  }
  // Begins a pass over the directory for the next pictures. After the last
  // picture, begins to compute the directory's checksum.
  void BeginPass() noexcept;
  void GoThroughDirectory() noexcept;
  void SumDirectory() noexcept;
  void BeginContents() noexcept;
  void ReadContents() noexcept;
  void WritePaths() noexcept;

  std::span<std::uint8_t> records_;
  BundleMaker maker_;
  BookBundleStatus status_ = BookBundleStatus::kMisused;
  Stage stage_ = Stage::kIdle;

  const Package* package_ = nullptr;
  ZipArchive* archive_ = nullptr;
  core::BlockFile* entries_ = nullptr;
  ZipEntryReader* reader_ = nullptr;
  XmlParser* xml_ = nullptr;
  BundleBook book_;

  // The first document of the current page of the spine, or the first picture
  // of the current pass, and how many there are in it.
  std::size_t passFirst_ = 0;
  std::size_t passCount_ = 0;
  // The page has every entry whose record in the directory begins before this
  // offset.
  std::uint32_t nextRecord_ = 0;
  PackageDigest packageDigest_;  // Of the pages of the spine written so far.
  // How far into the directory the pass has read.
  ZipArchive::Cursor cursor_;
  std::uint32_t picturesPresent_ = 0;
  std::uint32_t passes_ = 0;

  ZipDirectorySum sum_;
  TocReader toc_;
  bool tocBegun_ = false;
  bool entriesWereSound_ = true;  // Whether `entries_` had no failure when the contents began.
  bool writeFailed_ = false;
  std::uint32_t contents_ = 0;
  std::size_t pathsWritten_ = 0;  // How many bytes of the paths table.
};

}  // namespace bn::epub

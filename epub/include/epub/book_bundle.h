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

// Building a book's bundle from its EPUB: what BookBundler writes once,
// before any chapter is imported. It fills the bundle's five tables from
// the book, and records in the header page which EPUB the bundle was built
// from.
//
//   The strings   The title, the first author, the language and the
//                 identifier, as the package provides them, in that order:
//                 each a two-byte length followed by its bytes.
//   The spine     A record for each document of the spine, in the spine's
//                 order: where the file is in the EPUB, its kind (the
//                 package's MediaType, as a number), and the bits
//                 kBundleFileInRun and kBundleFilePresent.
//   The pictures  A record for each file of the manifest that is a
//                 picture, in the manifest's order, so that a picture is
//                 identified by the index Package::PictureOf() returns for
//                 it: where the file is, its kind where the EPUB has the
//                 file, and the bits kBundleFilePresent and kBundleFileCover.
//   The contents  The entries of the table of contents that the book uses,
//                 one after another: the entry's depth (one byte, held at
//                 255), the length of its fragment (one byte), the document
//                 it points into (two bytes: its index in the spine, or
//                 kBundleNoChapter), the length of its label (two bytes),
//                 the fragment, and the label.
//   The paths     Which document of the spine and which picture each path
//                 is, as the importer looks them up while it imports a
//                 chapter (BookPaths, epub/import_sources.h).
//
// BookBundler leaves every chapter not imported.
//
// The package reader keeps where the EPUB's directory describes each document
// of the spine, and not the document's entry. So BookBundler reads the entries
// again for kDocumentsPerPage documents at a time, assembles a page of their
// records in memory, and then writes it. It reads a page's entries in the
// directory's order, whatever the spine's order is, so a page costs at most
// one read through the directory, and a few reads of storage where the two
// orders agree.
//
// The EPUB lists its files in its own order, and the pictures' table is in
// the manifest's order. Looking up each picture by name would read through
// the EPUB's directory once per picture, and writing each record where it
// belongs would write part of a sector once per picture. So BookBundler
// reads through the directory once for every kPicturesPerPass pictures,
// assembles a page of their records in memory, and then writes it: one
// pass for a book of up to 170 pictures.
//
// A book with no table of contents has no contents, and neither does a
// book whose table cannot be read at all. A book whose table fails partway
// has the entries that came before the failure, and a book with more than
// kBundleMostOfEach entries has that many. BookBundler still builds the
// bundle, and `amiss` in its header page records that its contents are not
// all of the book's entries (kBundleContentsNotWhole).
//
// BookBundler works a piece at a time: Begin(), then Step() until it
// reports that there is no more to do. A step reads no more of the EPUB
// than a step of the package reader or of the table of contents reader
// does (five blocks of 4 KB), writes at most two pages of the bundle, and
// syncs at most once. The number of steps depends on the book.

namespace bn::epub {

// The bits of a file's record in a bundle that BookBundler builds.
inline constexpr std::uint8_t kBundleFileInRun = 1;    // A spine document in the book's linear reading order.
inline constexpr std::uint8_t kBundleFilePresent = 2;  // The file is in the EPUB, and the record holds where.
inline constexpr std::uint8_t kBundleFileCover = 4;    // A picture that is the book's cover.

// The bits of `amiss` in the header page of a bundle that BookBundler
// builds.
inline constexpr std::uint16_t kBundleContentsNotWhole =
    1;  // The table of contents was cut short, or could not be read.
inline constexpr std::uint16_t kBundlePackageCutShort = 2;  // The package file failed after its spine.

// The document that an entry of the contents holds when it points into no
// document.
inline constexpr std::uint16_t kBundleNoChapter = 0xFFFF;

// How building a book's bundle ended.
enum class BookBundleStatus : std::uint8_t {
  kOk = 0,
  kNoBook,       // The package has not been read, or could not be read.
  kUnreadable,   // The EPUB's directory could not be read, or storage failed while reading the EPUB.
  kStoreFailed,  // Storage failed while writing the bundle.
  kTooBig,       // The book has more documents or pictures than a bundle has room for.
  kMisused,      // Memory of the wrong size, or a file for the bundle that is not new and empty.
};

// The name of a status, for diagnostics: "ok", "no book", ...
const char* BookBundleStatusName(BookBundleStatus status) noexcept;

// Builds a book's bundle.
//
// Its memory is two pages that the caller provides, each kBundlePageBytes
// long and beginning at a multiple of four: one for the BundleMaker, and
// one in which BookBundler assembles the files' records and reads the
// EPUB's directory to compute its checksum. Besides those pages, the
// object is 1.4 KB in a desktop build, most of it the table of contents
// reader, and less on the device, where a pointer is half the size.
//
// Used by one task.
class BookBundler final : private TocHandler {
 public:
  // The most work one Step() does when it reads through the EPUB's
  // directory, the same limits as the package reader's; and how many
  // records it writes when it writes a page of the spine's records or a
  // pass's pictures.
  static constexpr std::uint32_t kEntriesPerStep = 16;
  static constexpr std::uint32_t kDirectoryBytesPerStep = 4096;
  static constexpr std::uint32_t kComparesPerStep = 16384;
  static constexpr std::size_t kPicturesPerPass = kBundlePageBytes / kBundleFileBytes;
  static constexpr std::size_t kDocumentsPerPage = kPicturesPerPass;

  // The caller owns both, and must keep them alive and unchanged for as
  // long as this object is in use.
  BookBundler(std::span<std::uint8_t> page, std::span<std::uint8_t> records) noexcept;

  BookBundler(const BookBundler&) = delete;
  BookBundler& operator=(const BookBundler&) = delete;
  ~BookBundler() = default;

  // Prepares to build the bundle of the book whose package `package` has
  // read. `archive` is the book's ZIP file, open; `entries` is the same
  // file open for reading entries, `reader` reads them and `xml` parses
  // them, as the package reader used them; `bundle` is a new, empty file,
  // opened for creation (OpenMode::kCreate). The caller owns them all,
  // BookBundler uses them until the build is over, and they must stay
  // alive that long.
  //
  // `about` holds what the book cannot provide: the versions of the
  // importer's rules, when the EPUB was last written, and what is building
  // the bundle. BookBundler fills in the rest.
  //
  // Returns kOk if there is work to do. It writes nothing yet.
  [[nodiscard]] BookBundleStatus Begin(const Package& package, ZipArchive& archive, core::BlockFile& entries,
                                       ZipEntryReader& reader, XmlParser& xml, core::BlockFile& bundle,
                                       const BundleBook& about) noexcept;

  // Does the next piece. Returns true if there is more to do, false once
  // the build is over: Status() reports how it ended. If it failed, the
  // file must be rebuilt: it is not a bundle, unless only the last sync
  // failed, and then it is a bundle that the card may not have kept.
  [[nodiscard]] bool Step() noexcept;

  // Begin(), and Step() until there is no more.
  [[nodiscard]] BookBundleStatus Make(const Package& package, ZipArchive& archive, core::BlockFile& entries,
                                      ZipEntryReader& reader, XmlParser& xml, core::BlockFile& bundle,
                                      const BundleBook& about) noexcept;

  BookBundleStatus Status() const noexcept { return status_; }

  // What the bundle's header page records about the book, once the bundle
  // is built.
  const BundleBook& Book() const noexcept { return book_; }
  // How many of the pictures have their file in the EPUB, and how many
  // passes BookBundler made through the EPUB's directory for them.
  std::uint32_t PicturesPresent() const noexcept { return picturesPresent_; }
  std::uint32_t Passes() const noexcept { return passes_; }

 private:
  enum class Stage : std::uint8_t {
    kIdle,
    kStrings,
    kSpine,      // Reading the entries of a page of the spine's documents.
    kPictures,   // Reading through the directory for some of the pictures,
    kDirectory,  // and through its bytes, for their checksum.
    kContents,
    kPaths,
    kFinish,
  };

  [[nodiscard]] bool OnEntry(const TocEntry& entry) noexcept override;

  // Ends the build with `status`.
  bool End(BookBundleStatus status) noexcept;
  // Converts the BundleMaker's status to this object's. True if it is kOk.
  bool Wrote(BundleStatus status) noexcept;
  void WriteStrings() noexcept;
  // Begins the next page of the spine's records, or moves on to the pictures.
  void BeginSpinePage() noexcept;
  // Reads some of the page's entries, or writes the page once it has them all.
  void ReadSpineEntries() noexcept;
  void WriteSpinePage() noexcept;
  // The record of file `index` of the page or the pass, in `records_`.
  std::span<std::uint8_t, kBundleFileBytes> RecordAt(std::size_t index) const noexcept {
    return records_.subspan(index * kBundleFileBytes).first<kBundleFileBytes>();
  }
  // Begins a pass over the directory for the next pictures, or moves on to
  // what follows them.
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

  // The document that the current page of the spine begins with, or the picture
  // that the current pass does, and how many it covers.
  std::size_t passFirst_ = 0;
  std::size_t passCount_ = 0;
  // The page has every entry whose record begins before this one; and the
  // checksum of the package, as far as the pages written go.
  std::uint32_t nextRecord_ = 0;
  PackageDigest packageDigest_;
  // How far into the directory the pass has read.
  ZipArchive::Cursor cursor_;
  std::uint32_t picturesPresent_ = 0;
  std::uint32_t passes_ = 0;

  ZipDirectorySum sum_;
  TocReader toc_;
  bool tocBegun_ = false;
  bool entriesWereSound_ = true;  // Storage had not failed on the EPUB when the contents began.
  bool writeFailed_ = false;
  std::uint32_t contents_ = 0;
  std::size_t pathsWritten_ = 0;  // How many bytes of the paths table.
};

}  // namespace bn::epub

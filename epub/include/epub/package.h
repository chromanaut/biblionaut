#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

#include "core/block_file.h"
#include "core/fixed_text.h"
#include "epub/book_path.h"
#include "epub/xml.h"
#include "epub/zip.h"

// What a book records about itself: its title and author, the documents
// that it consists of and the order in which they are read, and where its
// cover and its table of contents are. In an EPUB this is the "package"
// file, an XML file whose name ends in .opf, which META-INF/container.xml
// points to.

namespace bn::epub {

// How reading a book's package ended.
enum class PackageStatus : std::uint8_t {
  kOk = 0,       // Nothing has gone wrong so far; at the end, Package read the package.
  kNoContainer,  // No META-INF/container.xml, or it does not name a package file.
  kNoPackage,    // The package file that container.xml names is not in the book.
  kNotPackage,   // The package file is not XML, or lists nothing to read.
  kNoMemory,     // The book lists more documents than the memory can hold, or the parser ran out of memory.
  kUnreadable,   // The ZIP file is damaged where one of these files is, or storage failed.
};

// How much of a package Package reads.
enum class PackageExtent : std::uint8_t {
  kAll = 0,
  // The title, the author and the cover, and how many pictures the package
  // lists. It needs no memory for the book's files, and says nothing else of
  // them.
  kNamesAndCover,
};

// The version of the rules by which Package chooses a book's cover. A change by
// which it finds a cover in a book where it found none raises this, and
// kImportVersion (epub/chapter_import.h) too, because a bundle records the cover.
// The library's index records this version with a book that has no cover
// (books/library_index.h), and looks for the cover again where it is another.
inline constexpr std::uint8_t kCoverRules = 1;

// The name of a status, for diagnostics: "ok", "no container", ...
const char* PackageStatusName(PackageStatus status) noexcept;

// The kind of a file of the book, according to the media type that the
// package declares for it.
enum class MediaType : std::uint8_t {
  kOther = 0,
  kXhtml,
  kCss,
  kNcx,
  kJpeg,
  kPng,
  kGif,
  kSvg,
  kFont,
};

// The kind that a media type's name stands for: "application/xhtml+xml",
// "image/jpeg" and the rest, including the misspellings that books use and
// the types of the Open eBook Publication Structure ("text/x-oeb1-document").
// Letter case, spaces around the name and parameters after it ("; charset=
// utf-8") make no difference.
MediaType MediaTypeOf(std::string_view name) noexcept;

// The kind that the ending of a file's name stands for (".xhtml", ".html",
// ".htm", ".css", ".ncx", ".jpg", ".jpeg", ".png", ".gif", in any letter
// case), and kOther for any other name. The package gives this kind to a
// manifest item that declares no media type, so that a chapter of such a
// book is still read.
MediaType MediaTypeOfPath(std::string_view path) noexcept;
const char* MediaTypeName(MediaType type) noexcept;

// One document of the book's text, at its place in the reading order.
//
// It is eight bytes. It holds where the ZIP file's directory describes the
// document, not the entry itself, which is three times as long: a book of
// thousands of chapters has to fit beside its manifest in a small block, and
// whoever needs the entry reads it again with ZipArchive::ReadEntry().
struct SpineItem {
  // Where the document's record begins in the ZIP file's directory. Valid
  // only if `present`.
  std::uint32_t record = 0;
  // For Package alone, while it reads.
  std::uint16_t whileReading = 0;
  MediaType type = MediaType::kOther;
  // The file is in the book. A package can list a file that is not.
  bool present : 1 = false;
  // The document is part of the book's main flow from front to back. A
  // document that is not is one set aside, such as a page of notes that
  // only a link leads to.
  bool linear : 1 = true;
};
static_assert(sizeof(SpineItem) == 8);

// Reads a book's package and holds what the package records.
//
// The reading has three steps. First, Package reads container.xml to find
// the package file. Second, it parses the package file: it keeps the title,
// author and language, and records every file that the manifest lists by
// two numbers that stand for the file's id and its path (NameHash() and
// PathHash()), not by the text of either. It matches the spine, which lists
// ids, against those numbers. Third, it walks the ZIP file's directory once,
// and keeps where the directory describes each document of the spine, and the
// entries of the cover and the tables of contents. So however the files are
// ordered in the ZIP file, and however many the book has, finding them costs
// one read of the directory.
//
// Memory: the caller provides a block. Package builds the spine at the
// block's front, 8 bytes a document, and the manifest at its back, 16 bytes a
// file. Both stay, because SpineIndexOf() looks a path up in the manifest,
// until the caller has the Package forget them (ForgetFiles()). A book of 80
// files and 50 documents needs under 2 KB, and one of 2,000 files and as many
// documents 48 KB. Package rejects a book that needs more than it has.
//
// The caller may lend Package a second block, which no heap needs to have next
// to the first: Package then puts the manifest's first files there, and only
// the files past them in the first block. The spine is always in the first.
//
// Since Package keeps no name, it checks none: it would mistake two
// different names that hash to the same number for each other. NameHash()
// documents how rarely that happens. A caller that must be sure can read an
// entry's name back with ReadZipEntryName().
//
// Package works a piece at a time: call Begin(), then Step() until it
// returns false. The book decides how long the whole reading takes, and a
// book can be built to make it long: a package file of megabytes, or a ZIP
// file of tens of thousands of entries. The book does not decide how long a
// step takes. A step does one of these and no more: looks at
// kEntriesPerStep entries of the ZIP file's directory, or at as many as lie
// in kDirectoryBytesPerStep bytes of it; parses 1 KB of a file; makes
// kComparesPerStep comparisons among the manifest's files or the spine's
// documents; or walks the manifest a few times, which the block's size
// bounds. Where files are read 4 KB at a time, a step reads at most five
// blocks from storage, and usually one or none.
//
// Used by one task.
class Package final : private XmlHandler {
 public:
  // What one Step() does at the most (see above).
  static constexpr std::uint32_t kEntriesPerStep = 16;
  static constexpr std::uint32_t kDirectoryBytesPerStep = 4096;
  static constexpr std::uint32_t kComparesPerStep = 16384;
  // The memory that each file of the manifest uses. Each document of the spine
  // uses a SpineItem besides.
  static constexpr std::size_t kBytesPerFile = 16;

  // `memory` must stay alive, and nothing else may use it, for as long as
  // the Package uses it: until UseMemory() gives it other memory,
  // ForgetFiles() gives it none, or the Package is destroyed.
  // The same holds for `lent`, the second block, which may be empty.
  explicit Package(std::span<std::uint8_t> memory, std::span<std::uint8_t> lent = {}) noexcept;
  // Uses `memory` and `lent` in place of the memory it had, and drops whatever
  // it read: the old memory is free for another use from then on.
  void UseMemory(std::span<std::uint8_t> memory, std::span<std::uint8_t> lent = {}) noexcept;
  // Once the reading is over, drops the spine and the manifest, and stops
  // using the memory that they are in, so that the caller can use it. Package
  // keeps the rest of what it read, in itself: the title, the author, the
  // language, the identifier, the cover and the tables of contents. Spine()
  // is then empty, no path is a document or a picture of the book, and
  // Package reads nothing more until UseMemory() gives it memory. A reading
  // in progress ends, and Package drops everything.
  void ForgetFiles() noexcept;

  Package(const Package&) = delete;
  Package& operator=(const Package&) = delete;
  ~Package() = default;

  // Prepares to read the package of the book that `archive` has open, and
  // drops whatever it read before. `entries` is the same file opened a
  // second time, `reader` reads an entry from it, and `xml` parses. All four
  // belong to the caller, stay in use until the reading is over, and must
  // stay alive that long. Reads nothing yet.
  //
  // For PackageExtent::kNamesAndCover, `entries` may be the file that `archive`
  // has open: the reading goes from one to the other only a few times. It ends
  // with kOk where the package names no title, no author and no cover, and with
  // kNotPackage where the XML goes wrong before the end of the metadata. Where
  // the book is damaged past that, it ends with kOk, and may have no cover. It
  // also has none where the metadata names the cover after a picture of the
  // manifest, which the format does not allow, and the manifest marks none:
  // the reading has kept nothing of that picture. Otherwise the cover is the one
  // that a reading of the whole package finds.
  //
  // Returns kOk if there is anything to do.
  [[nodiscard]] PackageStatus Begin(ZipArchive& archive, core::BlockFile& entries, ZipEntryReader& reader,
                                    XmlParser& xml, PackageExtent extent = PackageExtent::kAll) noexcept;

  // Does the next piece of the reading. Returns true if there is more to
  // do, false once the reading is over: Status() reports how it ended.
  [[nodiscard]] bool Step() noexcept;

  // Calls Begin(), then Step() until it returns false: the whole reading in
  // one call, for a tool or a test, where nothing else is waiting.
  [[nodiscard]] PackageStatus Read(ZipArchive& archive, core::BlockFile& entries, ZipEntryReader& reader,
                                   XmlParser& xml) noexcept;

  // How the reading ended, or, while it is in progress, kOk for as long as
  // nothing has gone wrong. Until the reading is over, the book's documents,
  // cover and tables of contents are not available: Spine() is empty, and
  // the other accessors return none.
  PackageStatus Status() const noexcept { return status_; }

  // The book's title, the author it names, and its language as a code
  // ("en", "pt-BR"): the first of each that the book declares, with each run
  // of spaces and line ends collapsed to one space. Empty if the book declares
  // none.
  std::string_view Title() const noexcept { return title_.View(); }
  std::string_view Author() const noexcept { return author_.View(); }
  std::string_view Language() const noexcept { return language_.View(); }
  // The identifier that the world knows the book by, such as an ISBN or a
  // UUID: the identifier that the package names as its unique one, if that
  // one is not empty, and otherwise the first one that is not empty. Package
  // collapses its spaces as in the title, and keeps at most kMaxIdentifier
  // bytes of it. Empty if the book declares none. Two books can declare the
  // same one, and a book need not declare one.
  static constexpr std::size_t kMaxIdentifier = 128;
  std::string_view Identifier() const noexcept {
    return uniqueIdentifier_.Empty() ? identifier_.View() : uniqueIdentifier_.View();
  }

  // The path of the package file within the book.
  std::string_view PackagePath() const noexcept { return packagePath_.View(); }

  // The documents of the book, in reading order.
  std::span<const SpineItem> Spine() const noexcept { return {spine_, Reading() ? 0 : spineCount_}; }

  // What SpineIndexOf() returns for a file that is not a document of the spine.
  static constexpr std::size_t kNotInSpine = static_cast<std::size_t>(-1);
  // Which document of the spine the file at `path` is: its index in
  // Spine(). `path` is a path within the book, as ResolveBookPath() returns
  // one, which is how code follows a link in the book to one of its
  // documents. `path` names the file in any case of its ASCII letters
  // (PathHash()). If the spine lists the file more than once, returns its
  // first index. Returns kNotInSpine if the spine does not list the file, or
  // if no book has been read.
  std::size_t SpineIndexOf(std::string_view path) const noexcept;

  // How many of the manifest's files are pictures: JPEG, PNG, GIF or SVG, by
  // the media type that the manifest declares for them. Package identifies a
  // picture by its index among the pictures, in the manifest's order, from
  // 0. It stores nothing more for a picture: PictureOf() counts the index
  // when a caller requests it.
  std::uint32_t Pictures() const noexcept { return Reading() ? 0 : pictureCount_; }

  // What PictureOf() returns for a file.
  static constexpr std::size_t kNotPicture = static_cast<std::size_t>(-1);
  struct Picture {
    std::size_t index = kNotPicture;  // Its index among the pictures, or kNotPicture.
    MediaType type = MediaType::kOther;
    bool isCover = false;  // It is the picture that Cover() returns.
  };
  // Which picture the file at `path` is. `path` is a path within the book,
  // as ResolveBookPath() returns one, or the name of an entry of the ZIP
  // file, in any case of its ASCII letters (PathHash()). Where the manifest
  // lists the file more than once, PictureOf() returns the first of those
  // entries that is a picture. It returns no picture if the manifest does not
  // list the file as one, or if no book has been read.
  Picture PictureOf(std::string_view path) const noexcept;

  // What CopyPathHashes() writes for a path: its PathHash(), low byte first.
  static constexpr std::size_t kPathHashBytes = 6;
  // Copies the hash of the path of each document of the spine, in its order,
  // and then of each of the manifest's pictures, in the manifest's order, so
  // that a caller can look a path up without the package (BookPaths,
  // epub/import_sources.h). The first match from the front is the document
  // that SpineIndexOf() returns and the picture that PictureOf() returns.
  // Where the spine lists a file again, the later document has the hash of the
  // spine's first one, which no search from the front stops at.
  // Writes the hashes of as many documents and pictures as `out` holds,
  // beginning with number `first` of them all. `out` is a whole number of
  // hashes. Returns false, and writes nothing, if it is not, if there are
  // fewer hashes from `first` on, or if no book has been read.
  [[nodiscard]] bool CopyPathHashes(std::size_t first, std::span<std::uint8_t> out) const noexcept;

  // The cover picture; the EPUB 3 table of contents, which is a document of
  // its own (the "nav"); and the EPUB 2 table of contents (the "NCX"). Each
  // is null if the package names none, or names a file that the book lacks.
  // The cover is the file that the strongest CoverClue points to.
  const ZipEntry* Cover() const noexcept { return Present(cover_) ? &cover_.entry : nullptr; }
  MediaType CoverType() const noexcept { return cover_.type; }
  // The cover's index among the pictures, as PictureOf() counts them, or
  // kNotPicture where there is no cover or the package gives it another type.
  std::size_t CoverPicture() const noexcept { return Present(cover_) ? coverPicture_ : kNotPicture; }
  const ZipEntry* Nav() const noexcept { return Present(nav_) ? &nav_.entry : nullptr; }
  const ZipEntry* Ncx() const noexcept { return Present(ncx_) ? &ncx_.entry : nullptr; }

  // How many files the manifest lists, and how many documents the spine
  // names that the manifest does not list (Spine() leaves those out).
  std::uint32_t ManifestItems() const noexcept { return itemCount_; }
  std::uint32_t UnknownSpineItems() const noexcept { return unknownSpineItems_; }
  // The parser reported an error partway through the package file, after its
  // spine: Package kept what came before the error.
  bool CutShort() const noexcept { return cutShort_; }
  // The most of its memory that was in use at once, in bytes: of both blocks
  // together, where it has two.
  std::size_t MemoryUsed() const noexcept { return memoryUsed_; }
  // The comparisons that the last Step() made among the manifest's files or
  // the spine's documents. That is at most kComparesPerStep, except where one
  // document of the spine, or one entry of the directory, needs more by
  // itself, which takes a spine of more than 16,381 documents, or a manifest
  // of more than 16,383 files: over 128 KB of memory, or 256 KB. A step that
  // walks the manifest a few times instead, the last kind of step in the
  // class comment, counts none.
  std::uint32_t Compares() const noexcept { return compares_; }

 private:
  // A file the manifest lists.
  struct Item {
    std::uint32_t idLow;
    std::uint32_t pathLow;
    std::uint16_t idHigh;
    std::uint16_t pathHigh;
    MediaType type;
    std::uint8_t flags;
    // The first document of the spine that is this file, or kNoSpineIndex.
    std::uint16_t spineIndex;
  };
  static_assert(sizeof(Item) == kBytesPerFile);
  static constexpr std::uint16_t kNoSpineIndex = 0xFFFF;

  // A file that the book names for a particular purpose.
  struct Found {
    ZipEntry entry;
    bool present = false;
    MediaType type = MediaType::kOther;
    std::uint32_t item = 0xFFFFFFFFU;  // Its index in the manifest: kNoItem until Package knows it.
  };

  // What tells Package that a file of the manifest is the cover, the weakest
  // first. The cover is the file with the strongest clue, and the first of those
  // that have it. All but the mark count only for a picture.
  enum class CoverClue : std::uint8_t {
    kNone = 0,
    kName,  // Its id or its file's name says so, and it is not a drawing (IsNamedAsCover()).
    kPath,  // EPUB 2's <meta name="cover"> gives its path, where the standard asks for its id.
    kId,    // EPUB 2's <meta name="cover"> gives its id.
    kMark,  // The manifest marks it, in EPUB 3's way: properties="cover-image".
  };

  // Which piece of the reading comes next.
  enum class Stage : std::uint8_t {
    kIdle,  // None: nothing has begun, or it is over.
    kFindContainer,
    kReadContainer,
    kFindPackage,
    kReadPackage,
    kResolveSpine,
    kResolveRest,
    kFindFiles,
  };
  // The parts of a package file, and which text of its metadata Package is
  // capturing.
  enum class Section : std::uint8_t { kOther, kMetadata, kManifest, kSpine };
  enum class Capture : std::uint8_t { kNone, kTitle, kAuthor, kLanguage, kIdentifier, kUniqueIdentifier };
  // The result of searching part of the directory for a name.
  enum class Looked : std::uint8_t { kFound, kMore, kMissing, kUnreadable };

  static constexpr std::uint32_t kNoItem = 0xFFFFFFFFU;
  // The hash of no path: PathHash() has 48 bits.
  static constexpr std::uint64_t kNoHash = ~std::uint64_t{0};

  bool Reading() const noexcept { return stage_ != Stage::kIdle; }
  bool KeepsFiles() const noexcept { return extent_ == PackageExtent::kAll; }
  bool Present(const Found& found) const noexcept { return !Reading() && found.present; }

  // The handlers that pick out what Package needs from container.xml and
  // from the package file, as the parser reads each one.
  void OnStartElement(std::string_view name, const XmlAttributes& attributes) noexcept override;
  void OnEndElement(std::string_view name) noexcept override;
  void OnText(std::string_view text) noexcept override;
  void OnEntity(std::string_view name) noexcept override;
  void StartInContainer(std::string_view local, const XmlAttributes& attributes) noexcept;
  void StartInMetadata(std::string_view local, const XmlAttributes& attributes) noexcept;
  void ManifestItem(const XmlAttributes& attributes) noexcept;
  // The strongest clue that this file of the manifest is the cover.
  CoverClue ClueOf(std::uint64_t idHash, std::uint64_t pathHash, MediaType type, std::uint8_t flags) const noexcept;
  // For kNamesAndCover: counts a file of the manifest if it is a picture, and
  // keeps its path if it is the cover, as far as the manifest has been read.
  void NoteCover(std::uint64_t idHash, std::uint64_t pathHash, MediaType type, std::uint8_t flags) noexcept;
  void SpineReference(const XmlAttributes& attributes) noexcept;
  void OutOfMemory() noexcept;

  void Clear() noexcept;
  // The part of `memory` that holds records: where it begins, aligned for
  // either kind of record, and how many bytes it has. None if `memory` is
  // too small to hold any.
  static std::span<std::uint8_t> UsablePart(std::span<std::uint8_t> memory) noexcept;
  // Ends the reading with `status`, and returns it.
  PackageStatus End(PackageStatus status) noexcept;
  // Moves on to another stage, and records the part of the reading that has
  // ended, if one has, in the trace.
  void MoveTo(Stage stage) noexcept;
  void EndPart() noexcept;
  // Adds a file to the manifest, or a document to the spine. Returns false
  // if there is no room.
  bool AddItem(std::uint64_t idHash, std::uint64_t pathHash, MediaType type, std::uint8_t flags) noexcept;
  bool AddSpine(std::uint64_t idHash, bool linear) noexcept;
  // How many bytes of the first block are in use.
  std::size_t UsedOfBlock() const noexcept;
  // The item with this id, or kNoItem.
  std::uint32_t ItemWithId(std::uint64_t idHash) const noexcept;
  // The first items fill the lent block from its front, and the others the
  // first block from its back.
  const Item& ItemAt(std::uint32_t index) const noexcept {
    return index < lentItems_ ? lent_[index] : itemsEnd_[-static_cast<std::ptrdiff_t>(index - lentItems_) - 1];
  }
  Item& ItemAt(std::uint32_t index) noexcept {
    return index < lentItems_ ? lent_[index] : itemsEnd_[-static_cast<std::ptrdiff_t>(index - lentItems_) - 1];
  }

  // Reads the next entry of the ZIP file's directory, after the last one,
  // and adds to `gone` the bytes of the directory that it moved past.
  ZipStatus NextEntry(ZipEntry& entry, std::span<char> name, std::uint32_t& gone) noexcept;
  // Searches the next piece of the directory for the entry called `name`,
  // wrapping around from the directory's end to its start once.
  Looked LookFor(std::string_view name, ZipEntry& entry) noexcept;
  // Opens `entry` and prepares the parser to read it. Returns false, and
  // ends the reading, if it cannot.
  bool BeginParsing(const ZipEntry& entry) noexcept;

  // The pieces of the reading, one for each stage.
  void FindContainer() noexcept;
  void ReadContainer() noexcept;
  void FindPackage() noexcept;
  void ReadPackageFile() noexcept;
  // Matches the spine to the items of the manifest, some documents at a
  // time; then the cover and the tables of contents.
  void ResolveSpine() noexcept;
  void ResolveRest() noexcept;
  // Searches some more of the ZIP file's directory for the files that
  // Package wants.
  void FindFiles() noexcept;
  // The same for the cover alone, for kNamesAndCover.
  void FindCover() noexcept;

  // The first block: the spine from its front, and from its back the manifest's
  // files that the lent block has no room for. And the lent block, with how
  // many files it has room for.
  SpineItem* spine_ = nullptr;
  Item* itemsEnd_ = nullptr;
  std::size_t capacityBytes_ = 0;
  Item* lent_ = nullptr;
  std::uint32_t lentItems_ = 0;
  std::size_t spineCount_ = 0;
  std::uint32_t itemCount_ = 0;
  std::size_t memoryUsed_ = 0;
  std::uint32_t compares_ = 0;  // Compares().

  PackageStatus status_ = PackageStatus::kNoContainer;
  bool cutShort_ = false;
  bool outOfMemory_ = false;
  std::uint32_t unknownSpineItems_ = 0;

  // What the reading uses, from Begin() until it is over, and how far it
  // has progressed.
  ZipArchive* archive_ = nullptr;
  core::BlockFile* entries_ = nullptr;
  ZipEntryReader* reader_ = nullptr;
  XmlParser* xml_ = nullptr;
  Stage stage_ = Stage::kIdle;
  PackageExtent extent_ = PackageExtent::kAll;

  ZipArchive::Cursor cursor_;       // Where the reading is in the ZIP file's directory,
  std::uint32_t looked_ = 0;        // and how many entries the current search has looked at.
  bool triedDecoded_ = false;       // Package has searched for the package file with its name's %XX decoded.
  std::size_t resolved_ = 0;        // Documents of the spine matched to the manifest so far,
  std::size_t kept_ = 0;            // and how many of them the manifest lists.
  std::uint32_t pictureCount_ = 0;  // How many of the manifest's files are pictures.
  std::uint32_t wanted_ = 0;        // Files still to be found in the directory.
  std::uint32_t began_ = 0;         // When the reading began, and when its current part began:
  std::uint32_t partBegan_ = 0;     // for the trace.

  // Where the parser is in the file that it is parsing. Depths count
  // elements, and the root element's depth is 1.
  int depth_ = 0;
  Section section_ = Section::kOther;
  Capture capture_ = Capture::kNone;
  int captureDepth_ = 0;
  std::string_view base_;      // The directory the package file is in.
  bool foundPackage_ = false;  // container.xml has named a file whose media type marks it as a package.

  core::FixedText<256> title_;
  core::FixedText<128> author_;
  core::FixedText<16> language_;
  // The first identifier that is not empty, and the one that the package
  // names as its unique identifier, by the id that the package assigns it.
  core::FixedText<kMaxIdentifier> identifier_;
  core::FixedText<kMaxIdentifier> uniqueIdentifier_;
  std::uint64_t uniqueId_ = 0;
  bool hasUniqueId_ = false;
  core::FixedText<kMaxBookPath> packagePath_;

  Found cover_;
  Found nav_;
  Found ncx_;
  std::size_t coverPicture_ = kNotPicture;  // CoverPicture().
  CoverClue coverClue_ = CoverClue::kNone;  // What tells Package that cover_ is the cover.
  // For kNamesAndCover, which keeps no file of the manifest: whether the
  // metadata named the cover after a picture of the manifest, so that only a mark
  // counts; the hash of the cover's path; and whether the reading has all that it
  // will have of the title and the author.
  bool coverNamedLate_ = false;
  bool namesRead_ = false;
  std::optional<std::uint64_t> coverPath_;
  // What the metadata gives for the cover, as an id and as a path, and the id
  // that the package names for the NCX, kept until Package matches them.
  std::uint64_t coverId_ = 0;
  std::uint64_t coverIdAsPath_ = kNoHash;
  std::uint64_t ncxId_ = 0;
  bool hasCoverId_ = false;
  bool hasNcxId_ = false;
};

}  // namespace bn::epub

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

namespace bn::epub {

// The outcome of a read.
enum class PackageStatus : std::uint8_t {
  kOk = 0,       // No error so far. At the end: Package has read the package.
  kNoContainer,  // The book has no META-INF/container.xml, or that file names no package file.
  kNoPackage,    // The book does not have the package file that container.xml names.
  kNotPackage,   // The package file is not XML, or its spine has no documents of the manifest.
  kNoMemory,     // The caller's memory is too small for the book's files, or the parser's for the XML.
  kUnreadable,   // The ZIP file is damaged, or storage failed.
};

// How much of a package to read.
enum class PackageExtent : std::uint8_t {
  kAll = 0,
  // Only the title, the author, the cover, and the number of pictures. Package
  // then needs no memory for the book's files. Its other values are incomplete.
  kNamesAndCover,
};

// The version of the rules by which Package chooses a book's cover. If you
// change the rules so that Package finds a cover in a book where it found none,
// raise this version and kImportVersion (epub/chapter_import.h). The library
// then looks for a cover again in books that its index records without one
// (docs/package.md, Which file is the cover).
inline constexpr std::uint8_t kCoverRules = 1;

// Returns the name of a status for diagnostics, such as "no container".
const char* PackageStatusName(PackageStatus status) noexcept;

// The kind of a file of the book.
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

// Returns the kind that a media type describes, such as
// "application/xhtml+xml". Also recognizes misspellings that books use, and the
// Open eBook types that EPUB 2 allows ("text/x-oeb1-document"). Ignores letter
// case, spaces around the type, and parameters after it ("; charset=utf-8").
MediaType MediaTypeOf(std::string_view name) noexcept;

// Returns the kind that the ending of a file's name describes, such as
// ".xhtml" or ".jpg", in any letter case, and kOther for any other name.
// Package uses this for a manifest item that has no media type.
MediaType MediaTypeOfPath(std::string_view path) noexcept;
const char* MediaTypeName(MediaType type) noexcept;

// One document of the spine.
//
// SpineItem holds the position of the document's directory record instead of
// the ZipEntry, which is three times as large. A book of thousands of chapters
// therefore fits in a small block. ZipArchive::ReadEntry() reads the entry.
struct SpineItem {
  // The offset of the document's record in the ZIP file's directory. Valid only
  // if `present`.
  std::uint32_t record = 0;
  // Package uses this during a read.
  std::uint16_t whileReading = 0;
  MediaType type = MediaType::kOther;
  // Whether the ZIP file has the document. A package can list a missing file.
  bool present : 1 = false;
  // Whether the document belongs to the main flow of the text. A page of notes
  // that the reader opens only from a link, for example, does not.
  bool linear : 1 = true;
};
static_assert(sizeof(SpineItem) == 8);

// Reads a book's package: the title, the author, the documents in reading
// order, the cover, and the tables of contents. docs/package.md explains the
// design.
//
// The caller provides a block of memory. Package stores the spine at its front,
// and the manifest at its back. The caller can also lend a second block,
// anywhere in memory, and Package then puts the first files of the manifest
// there. A book needs kBytesPerFile for each file of the manifest and
// sizeof(SpineItem) for each document of the spine. If the blocks are too
// small, the read ends with kNoMemory.
//
// Call Begin(), and then Step() until it returns false. The limits below bound
// the work of a step, even for a book that someone built to be slow. If the
// caller's files have blocks of 4 KB, a step reads at most five blocks from
// storage.
//
// Package stores a hash of each id and path instead of the text, and would
// mistake two names with the same hash for each other (NameHash()).
//
// Used by one task.
class Package final : private XmlHandler {
 public:
  // A step examines at most kEntriesPerStep entries of the ZIP directory, and
  // stops earlier once it has passed kDirectoryBytesPerStep bytes of it. A step
  // makes at most kComparesPerStep comparisons (see Compares() for the
  // exception).
  static constexpr std::uint32_t kEntriesPerStep = 16;
  static constexpr std::uint32_t kDirectoryBytesPerStep = 4096;
  static constexpr std::uint32_t kComparesPerStep = 16384;
  // The memory for each file of the manifest.
  static constexpr std::size_t kBytesPerFile = 16;

  // `memory` and `lent` must stay valid, and nothing else may use them, until
  // UseMemory() replaces them, ForgetFiles() releases them, or the Package is
  // destroyed. `lent` may be empty.
  explicit Package(std::span<std::uint8_t> memory, std::span<std::uint8_t> lent = {}) noexcept;
  // Discards everything that Package has read, and replaces its memory. The
  // caller can then use the old blocks for something else.
  void UseMemory(std::span<std::uint8_t> memory, std::span<std::uint8_t> lent = {}) noexcept;
  // Discards the spine and the manifest, and stops using the caller's memory.
  // Package keeps the title, the author, the language, the identifier, the
  // cover, and the tables of contents. Spine() is then empty, and
  // SpineIndexOf() and PictureOf() find nothing. Call UseMemory() before the
  // next full read. During a read, ForgetFiles() ends the read and discards
  // everything.
  void ForgetFiles() noexcept;

  Package(const Package&) = delete;
  Package& operator=(const Package&) = delete;
  ~Package() = default;

  // Prepares to read the package of the book that `archive` has open, and
  // discards what Package read before. Begin() reads nothing from the book.
  // `entries` is the same file, opened a second time. All four objects must
  // outlast the read, and nothing else may use them until the read ends.
  //
  // For PackageExtent::kNamesAndCover, `entries` may be the file that `archive`
  // uses. Such a read ends with kOk even if the package names no title, author,
  // or cover, or if the book is damaged after the metadata. docs/package.md
  // (The title, the author, and the cover alone) states when it finds no cover.
  //
  // Returns kNoMemory if Package has no memory for a full read.
  [[nodiscard]] PackageStatus Begin(ZipArchive& archive, core::BlockFile& entries, ZipEntryReader& reader,
                                    XmlParser& xml, PackageExtent extent = PackageExtent::kAll) noexcept;

  // Does the next step of the read. Returns true if more work remains. Once it
  // returns false, Status() is the outcome.
  [[nodiscard]] bool Step() noexcept;

  // Calls Begin(), and then Step() until it returns false. For tools and tests.
  [[nodiscard]] PackageStatus Read(ZipArchive& archive, core::BlockFile& entries, ZipEntryReader& reader,
                                   XmlParser& xml) noexcept;

  // The outcome of the read. During a read, it is kOk, and the spine, the
  // pictures, the cover, and the tables of contents are not available yet.
  PackageStatus Status() const noexcept { return status_; }

  // The first title, author, and language (such as "pt-BR") that are not empty,
  // or an empty text. Package collapses each run of white space to one space,
  // and truncates a long value at the end of a character.
  std::string_view Title() const noexcept { return title_.View(); }
  std::string_view Author() const noexcept { return author_.View(); }
  std::string_view Language() const noexcept { return language_.View(); }
  // The book's identifier, such as an ISBN or a UUID. This is the identifier
  // that the package marks as unique, or the first that is not empty if the
  // unique identifier is empty or missing. Empty if the book has none. Two
  // books can have the same identifier. Package collapses its white space, and
  // keeps at most kMaxIdentifier bytes.
  static constexpr std::size_t kMaxIdentifier = 128;
  std::string_view Identifier() const noexcept {
    return uniqueIdentifier_.Empty() ? identifier_.View() : uniqueIdentifier_.View();
  }

  // The path of the package file in the book.
  std::string_view PackagePath() const noexcept { return packagePath_.View(); }

  // The book's documents in reading order.
  std::span<const SpineItem> Spine() const noexcept { return {spine_, Reading() ? 0 : spineCount_}; }

  // SpineIndexOf() returns this for a file that is not in the spine.
  static constexpr std::size_t kNotInSpine = static_cast<std::size_t>(-1);
  // Returns the index in Spine() of the file at `path`, or kNotInSpine. If the
  // spine lists the file more than once, returns the first index. `path` is a
  // path within the book, as from ResolveBookPath(). The case of its ASCII
  // letters does not matter.
  std::size_t SpineIndexOf(std::string_view path) const noexcept;

  // The number of pictures in the manifest: JPEG, PNG, GIF, and SVG files.
  // Package numbers them from 0, in the manifest's order.
  std::uint32_t Pictures() const noexcept { return Reading() ? 0 : pictureCount_; }

  // The index of a file that is not a picture.
  static constexpr std::size_t kNotPicture = static_cast<std::size_t>(-1);
  struct Picture {
    std::size_t index = kNotPicture;  // Its number among the pictures.
    MediaType type = MediaType::kOther;
    bool isCover = false;  // Whether Package chose it as the cover.
  };
  // Returns the picture at `path`, a path as for SpineIndexOf(). The index is
  // kNotPicture if the manifest has no picture at that path. If the manifest
  // lists the file more than once, returns the first item that is a picture.
  // Walks the manifest.
  Picture PictureOf(std::string_view path) const noexcept;

  // The bytes of a hash that CopyPathHashes() writes, lowest byte first.
  static constexpr std::size_t kPathHashBytes = 6;
  // Copies path hashes (PathHash()), so that a caller can look up paths after
  // ForgetFiles() (BookPaths, epub/import_sources.h). The hashes form a
  // sequence: one for each document of the spine, and then one for each
  // picture. CopyPathHashes() writes as many as `out` holds, from number
  // `first` on.
  //
  // The first match in the sequence is the document that SpineIndexOf()
  // returns, or the picture that PictureOf() returns. If the spine lists a file
  // again, the later document has the hash of the spine's first document, so a
  // search never stops at the later document.
  //
  // Returns false and writes nothing if the size of `out` is not a multiple of
  // kPathHashBytes, if fewer hashes remain, or if Package has no spine.
  [[nodiscard]] bool CopyPathHashes(std::size_t first, std::span<std::uint8_t> out) const noexcept;

  // The cover, the EPUB 3 table of contents (the "nav"), and the EPUB 2 table
  // of contents (the "NCX"). Null if the package names none, or if the ZIP file
  // does not have the file.
  const ZipEntry* Cover() const noexcept { return Present(cover_) ? &cover_.entry : nullptr; }
  MediaType CoverType() const noexcept { return cover_.type; }
  // The cover's number among the pictures, or kNotPicture if the book has no
  // cover or the cover's media type is not a picture's.
  std::size_t CoverPicture() const noexcept { return Present(cover_) ? coverPicture_ : kNotPicture; }
  const ZipEntry* Nav() const noexcept { return Present(nav_) ? &nav_.entry : nullptr; }
  const ZipEntry* Ncx() const noexcept { return Present(ncx_) ? &ncx_.entry : nullptr; }

  // The number of files in the manifest, and the number of ids in the spine
  // that the manifest does not have. Spine() leaves those out.
  std::uint32_t ManifestItems() const noexcept { return itemCount_; }
  std::uint32_t UnknownSpineItems() const noexcept { return unknownSpineItems_; }
  // Whether the package file has an XML error after it lists a document of the
  // spine. Package keeps what comes before the error.
  bool CutShort() const noexcept { return cutShort_; }
  // The number of bytes of the caller's memory that the read used, in both
  // blocks together.
  std::size_t MemoryUsed() const noexcept { return memoryUsed_; }
  // The number of comparisons with files of the manifest or documents of the
  // spine that the last Step() made. It exceeds kComparesPerStep only if one
  // document or one ZIP entry needs more, which requires a manifest or a spine
  // of more than 16,000 items. Package does not count the walks over the
  // manifest by which it chooses the cover and the tables of contents.
  std::uint32_t Compares() const noexcept { return compares_; }

 private:
  // A file of the manifest. Each hash is in two parts: the low 32 bits, and the
  // high 16.
  struct Item {
    std::uint32_t idLow;
    std::uint32_t pathLow;
    std::uint16_t idHigh;
    std::uint16_t pathHigh;
    MediaType type;
    std::uint8_t flags;
    // The file's first index in the spine, or kNoSpineIndex.
    std::uint16_t spineIndex;
  };
  static_assert(sizeof(Item) == kBytesPerFile);
  static constexpr std::uint16_t kNoSpineIndex = 0xFFFF;

  // The cover or a table of contents.
  struct Found {
    ZipEntry entry;
    bool present = false;
    MediaType type = MediaType::kOther;
    std::uint32_t item = 0xFFFFFFFFU;  // Its index in the manifest, or kNoItem.
  };

  // The reasons to choose a file of the manifest as the cover, the weakest
  // first. All except kMark apply only to a picture.
  enum class CoverClue : std::uint8_t {
    kNone = 0,
    kName,  // Its id or its file's name suggests it, and it is not an SVG file (IsNamedAsCover()).
    kPath,  // <meta name="cover"> gives its path, although EPUB 2 requires the id.
    kId,    // <meta name="cover"> gives its id, as EPUB 2 requires.
    kMark,  // The manifest marks it with properties="cover-image", as EPUB 3 requires.
  };

  // What the next step does.
  enum class Stage : std::uint8_t {
    kIdle,  // Nothing: no read is in progress.
    kFindContainer,
    kReadContainer,
    kFindPackage,
    kReadPackage,
    kResolveSpine,
    kResolveRest,
    kFindFiles,
  };
  // The part of the package file that the parser is in, and the value that
  // OnText() appends to.
  enum class Section : std::uint8_t { kOther, kMetadata, kManifest, kSpine };
  enum class Capture : std::uint8_t { kNone, kTitle, kAuthor, kLanguage, kIdentifier, kUniqueIdentifier };
  // The result of one step of a search for a name in the directory.
  enum class Looked : std::uint8_t { kFound, kMore, kMissing, kUnreadable };

  static constexpr std::uint32_t kNoItem = 0xFFFFFFFFU;
  // A value that no path's hash has, because PathHash() returns 48 bits.
  static constexpr std::uint64_t kNoHash = ~std::uint64_t{0};

  bool Reading() const noexcept { return stage_ != Stage::kIdle; }
  bool KeepsFiles() const noexcept { return extent_ == PackageExtent::kAll; }
  bool Present(const Found& found) const noexcept { return !Reading() && found.present; }

  // The parser's callbacks for container.xml and the package file.
  void OnStartElement(std::string_view name, const XmlAttributes& attributes) noexcept override;
  void OnEndElement(std::string_view name) noexcept override;
  void OnText(std::string_view text) noexcept override;
  void OnEntity(std::string_view name) noexcept override;
  void StartInContainer(std::string_view local, const XmlAttributes& attributes) noexcept;
  void StartInMetadata(std::string_view local, const XmlAttributes& attributes) noexcept;
  void ManifestItem(const XmlAttributes& attributes) noexcept;
  // Returns the strongest clue that this file is the cover.
  CoverClue ClueOf(std::uint64_t idHash, std::uint64_t pathHash, MediaType type, std::uint8_t flags) const noexcept;
  // Handles a file of the manifest for kNamesAndCover: counts it if it is a
  // picture, and records it if its clue is stronger than the current cover's.
  void NoteCover(std::uint64_t idHash, std::uint64_t pathHash, MediaType type, std::uint8_t flags) noexcept;
  void SpineReference(const XmlAttributes& attributes) noexcept;
  void OutOfMemory() noexcept;

  void Clear() noexcept;
  // Returns the part of `memory` that is aligned for records, or an empty span
  // if `memory` is too small.
  static std::span<std::uint8_t> UsablePart(std::span<std::uint8_t> memory) noexcept;
  // Ends the read with `status`, and returns it.
  PackageStatus End(PackageStatus status) noexcept;
  // MoveTo() sets the next stage. It calls EndPart() if the new stage begins
  // another part of the trace, and EndPart() records the part that has ended.
  void MoveTo(Stage stage) noexcept;
  void EndPart() noexcept;
  // Adds a file to the manifest, or a document to the spine. Returns false if
  // the memory is full.
  bool AddItem(std::uint64_t idHash, std::uint64_t pathHash, MediaType type, std::uint8_t flags) noexcept;
  bool AddSpine(std::uint64_t idHash, bool linear) noexcept;
  // Returns how many bytes of the caller's own block are in use.
  std::size_t UsedOfBlock() const noexcept;
  // Returns the index of the item with this id, or kNoItem.
  std::uint32_t ItemWithId(std::uint64_t idHash) const noexcept;
  // The first items fill the lent block from its front. The rest fill the
  // caller's own block from its back.
  const Item& ItemAt(std::uint32_t index) const noexcept {
    return index < lentItems_ ? lent_[index] : itemsEnd_[-static_cast<std::ptrdiff_t>(index - lentItems_) - 1];
  }
  Item& ItemAt(std::uint32_t index) noexcept {
    return index < lentItems_ ? lent_[index] : itemsEnd_[-static_cast<std::ptrdiff_t>(index - lentItems_) - 1];
  }

  // Reads the next entry of the ZIP directory, and adds the size of its record
  // to `gone`.
  ZipStatus NextEntry(ZipEntry& entry, std::span<char> name, std::uint32_t& gone) noexcept;
  // Does one step of a search for the entry with this name. At the end of the
  // directory, the search continues from the start, until it has examined every
  // entry.
  Looked LookFor(std::string_view name, ZipEntry& entry) noexcept;
  // Opens `entry` and starts the parser. If it cannot, ends the read and
  // returns false.
  bool BeginParsing(const ZipEntry& entry) noexcept;

  // One step of each stage.
  void FindContainer() noexcept;
  void ReadContainer() noexcept;
  void FindPackage() noexcept;
  void ReadPackageFile() noexcept;
  // Match the spine to the manifest, and then choose the cover and the tables
  // of contents.
  void ResolveSpine() noexcept;
  void ResolveRest() noexcept;
  // Searches the ZIP directory for the documents, the cover, and the tables of
  // contents.
  void FindFiles() noexcept;
  // Searches the ZIP directory for the cover only, for kNamesAndCover.
  void FindCover() noexcept;

  // The caller's own block: the spine from its front, and the items that do not
  // fit in the lent block from its back. Then the lent block, and how many
  // items it can hold.
  SpineItem* spine_ = nullptr;
  Item* itemsEnd_ = nullptr;
  std::size_t capacityBytes_ = 0;
  Item* lent_ = nullptr;
  std::uint32_t lentItems_ = 0;
  std::size_t spineCount_ = 0;
  std::uint32_t itemCount_ = 0;
  std::size_t memoryUsed_ = 0;
  std::uint32_t compares_ = 0;

  PackageStatus status_ = PackageStatus::kNoContainer;
  bool cutShort_ = false;
  bool outOfMemory_ = false;
  std::uint32_t unknownSpineItems_ = 0;

  // The caller's objects, valid from Begin() to the end of the read, and the
  // progress of the read.
  ZipArchive* archive_ = nullptr;
  core::BlockFile* entries_ = nullptr;
  ZipEntryReader* reader_ = nullptr;
  XmlParser* xml_ = nullptr;
  Stage stage_ = Stage::kIdle;
  PackageExtent extent_ = PackageExtent::kAll;

  ZipArchive::Cursor cursor_;  // The next entry of the ZIP directory to read.
  std::uint32_t looked_ = 0;   // How many entries the current search has examined.
  bool triedDecoded_ = false;  // Whether the search for the package file has decoded the path's percent escapes.
  std::size_t resolved_ = 0;   // How many documents of the spine Package has looked up in the manifest,
  std::size_t kept_ = 0;       // and how many of them it found there.
  std::uint32_t pictureCount_ = 0;
  std::uint32_t wanted_ = 0;     // How many files the search of the directory has not found yet.
  std::uint32_t began_ = 0;      // When the read began, and when its current part began,
  std::uint32_t partBegan_ = 0;  // for the trace.

  // The parser's position. The root element has depth 1.
  int depth_ = 0;
  Section section_ = Section::kOther;
  Capture capture_ = Capture::kNone;
  int captureDepth_ = 0;
  std::string_view base_;      // The folder of the package file.
  bool foundPackage_ = false;  // Whether packagePath_ comes from an element with the media type of a package.

  core::FixedText<256> title_;
  core::FixedText<128> author_;
  core::FixedText<16> language_;
  // The first identifier that is not empty, and the identifier that the package
  // marks as unique. uniqueId_ is the hash of the unique identifier's XML id.
  core::FixedText<kMaxIdentifier> identifier_;
  core::FixedText<kMaxIdentifier> uniqueIdentifier_;
  std::uint64_t uniqueId_ = 0;
  bool hasUniqueId_ = false;
  core::FixedText<kMaxBookPath> packagePath_;

  Found cover_;
  Found nav_;
  Found ncx_;
  std::size_t coverPicture_ = kNotPicture;
  CoverClue coverClue_ = CoverClue::kNone;  // The clue that made cover_ the cover.
  // Package uses these three members only for kNamesAndCover.
  //
  // Whether the metadata named the cover after the manifest listed a picture.
  // If so, kMark is the only clue that counts.
  bool coverNamedLate_ = false;
  // Whether Package has finished reading the title and the author.
  bool namesRead_ = false;
  // The hash of the cover's path.
  std::optional<std::uint64_t> coverPath_;
  // The hashes of the cover's id from <meta name="cover">, of the same text as
  // a path, and of the NCX's id from the spine element.
  std::uint64_t coverId_ = 0;
  std::uint64_t coverIdAsPath_ = kNoHash;
  std::uint64_t ncxId_ = 0;
  bool hasCoverId_ = false;
  bool hasNcxId_ = false;
};

}  // namespace bn::epub

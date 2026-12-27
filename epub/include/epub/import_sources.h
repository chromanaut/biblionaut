#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "core/byte_source.h"
#include "core/picture_size.h"
#include "epub/book_files.h"
#include "epub/book_path.h"
#include "epub/bundle.h"
#include "epub/package.h"
#include "epub/zip.h"

// What a caller passes the importer for a book (ChapterImporter::Begin(),
// epub/chapter_import.h): the document that a chapter is imported from, which
// chapter of the book a file is, and which of the book's pictures a file is.
// Each is an interface, followed here by what implements it for a book that is
// a ZIP file with a package (epub/package.h) and a bundle (epub/bundle.h).

namespace bn::epub {

// The document a chapter is imported from.
class ChapterDocument {
 public:
  // Opens the document for reading from its first byte, and writes the path of
  // the file in the book into `path`, as ZipBookFiles::OpenAt() does, with its
  // length in `length`. Returns null if the document cannot be opened. The
  // importer opens the document twice, for its head and its content. When
  // the rules first overflow the table, it also opens it for its names and
  // again for its head. Later chapters need only the extra opening for their
  // names. A reversed list can add one more opening (ChapterImporter::ReadAgain()).
  // The source stays valid until the next call, or until a sheet of the book
  // is opened.
  [[nodiscard]] virtual core::ByteSource* Open(std::span<char> path, std::size_t& length) noexcept = 0;

 protected:
  ~ChapterDocument() = default;  // Never destroyed through the interface.
};

// A document of a book that is a ZIP file, found by its position in the file,
// as a bundle's table of the spine records it.
class ZipChapterDocument final : public ChapterDocument {
 public:
  ZipChapterDocument(ZipBookFiles& files, const ZipEntry& entry) noexcept : files_(files), entry_(entry) {}

  [[nodiscard]] core::ByteSource* Open(std::span<char> path, std::size_t& length) noexcept override {
    return files_.OpenAt(entry_, path, length);
  }

 private:
  ZipBookFiles& files_;
  ZipEntry entry_;
};

// Which chapter of the book a file is, for the importer's links.
class BookChapters {
 public:
  // Returns which chapter the file at `path` is, where `path` is a path within
  // the book as ResolveBookPath() returns one: its position in the book's
  // spine, the first one if the spine lists it twice. Returns kNoChapterNumber
  // if the file is not a document of the spine. Sets `linear` to false for a
  // chapter that the spine marks as not linear.
  [[nodiscard]] virtual std::uint16_t ChapterNumber(std::string_view path, bool& linear) const noexcept = 0;

 protected:
  ~BookChapters() = default;  // Never destroyed through the interface.
};

// What ChapterNumber() returns for a file that is not a chapter.
inline constexpr std::uint16_t kNoChapterNumber = 0xFFFF;

// Which chapter and which picture of a book each path is: the numbers that a
// bundle made from the book's package uses for them, which are those of the
// package (Package::SpineIndexOf(), Package::PictureOf()). It reads them from
// the bundle's paths table (BundleTable::kPaths), which BookBundler copies out
// of the package (CopyTable()). So importing a chapter needs no package, and
// the memory of a package that has just been read is free meanwhile
// (Package::ForgetFiles()).
//
// The table, and its memory, which is the caller's: the hash of the path of
// each chapter and then of each picture, 6 bytes each
// (Package::CopyPathHashes()), and then a bit for each chapter, from the lowest
// bit of the first byte, set for a chapter that is not linear. The package
// needs 24 bytes for a chapter and 16 for a picture. A lookup walks the
// chapters, or the pictures, once.
//
// Used by one task.
class BookPaths final : public BookChapters {
 public:
  BookPaths() noexcept = default;

  // The most bytes that the table (BundlePathsBytes()) has for a package whose
  // records fit in `packageBytes`, where the spine lists no file twice and none
  // of the pictures. A picture uses the least of the package's memory for each
  // byte here, so that is the table of a book of one chapter whose other files
  // are all pictures. A file that is both a chapter and a picture, and a chapter
  // that the spine lists again, need more here for the memory they use there.
  static constexpr std::size_t MostBytesFor(std::size_t packageBytes) noexcept {
    constexpr std::size_t kChapterBytes = Package::kBytesPerFile + sizeof(SpineItem);
    return packageBytes < kChapterBytes ? 0
                                        : BundlePathsBytes(1, (packageBytes - kChapterBytes) / Package::kBytesPerFile);
  }
  // Writes the table of the book that `package` has read, a part at a time: as
  // much of it as `out` holds, in whole hashes, from `at` on, where `at` counts
  // the bytes that the calls before wrote. Returns how many bytes it wrote: 0
  // at the table's end, or if `package` has read no book.
  static std::size_t CopyTable(const Package& package, std::size_t at, std::span<std::uint8_t> out) noexcept;

  // Looks paths up in `table`, at any alignment, in place of any book's before:
  // the table of a book of so many chapters and pictures. `table` must stay
  // alive and unchanged until the next Use() or Clear(). Returns false, and then
  // no path is a chapter or a picture, if `table` is not BundlePathsBytes()
  // long. Any bytes are safe to look a path up in.
  [[nodiscard]] bool Use(std::size_t chapters, std::size_t pictures, std::span<const std::uint8_t> table) noexcept;
  // Forgets the book, and stops using the memory.
  void Clear() noexcept;

  [[nodiscard]] std::uint16_t ChapterNumber(std::string_view path, bool& linear) const noexcept override;
  // The number among the book's pictures of the file at `path`, as
  // BookPictures::PictureNumber() returns it.
  [[nodiscard]] std::uint16_t PictureNumber(std::string_view path) const noexcept;

 private:
  static_assert(kBundlePathBytes == Package::kPathHashBytes);

  // The parts of the table: the hashes, and the bits of the chapters that are
  // not linear.
  std::span<const std::uint8_t> chapters_;
  std::span<const std::uint8_t> pictures_;
  std::span<const std::uint8_t> aside_;
};

// Which of the book's pictures a file is, for the importer.
class BookPictures {
 public:
  // Returns the number among the book's pictures of the file at `path`, where
  // `path` is a path within the book as ResolveBookPath() returns one. Returns
  // kSegmentNoPicture if the file is not one of the book's pictures.
  [[nodiscard]] virtual std::uint16_t PictureNumber(std::string_view path) const noexcept = 0;
  // Opens the file of the book's picture `number` for reading from its first
  // byte, and sets `kind` to the kind of picture it is. Returns null if the
  // file cannot be opened, because the book has no such picture or no such
  // file. The source stays valid until the next call.
  [[nodiscard]] virtual core::ByteSource* OpenPicture(std::uint16_t number, core::PictureKind& kind) noexcept = 0;

 protected:
  ~BookPictures() = default;  // Never destroyed through the interface.
};

// A book's pictures by their paths (BookPaths), each opened where the bundle
// made from the book locates its file (Bundle::ReadPicture()), through the
// book's files. The caller owns all three, and they outlast this: the bundle
// must be open on the bundle that the import adds to, and the files on its
// book.
class BundlePictures final : public BookPictures {
 public:
  BundlePictures(const BookPaths& paths, Bundle& bundle, ZipBookFiles& files) noexcept
      : paths_(paths), bundle_(bundle), files_(files) {}

  [[nodiscard]] std::uint16_t PictureNumber(std::string_view path) const noexcept override {
    return paths_.PictureNumber(path);
  }
  [[nodiscard]] core::ByteSource* OpenPicture(std::uint16_t number, core::PictureKind& kind) noexcept override;

 private:
  const BookPaths& paths_;
  Bundle& bundle_;
  ZipBookFiles& files_;
  std::array<char, kMaxBookPath> path_{};
};

}  // namespace bn::epub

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

// The interfaces through which the importer reads a book
// (ChapterImporter::Begin(), epub/chapter_import.h). One opens the document to
// import, and the others find the book's chapters and pictures by their paths.
// After each interface comes its implementation for a book that is a ZIP file
// with a package (epub/package.h) and a bundle (epub/bundle.h).

namespace bn::epub {

// The document from which the importer makes a chapter.
class ChapterDocument {
 public:
  // Opens the document for reading from its first byte. Writes the document's
  // path in the book to `path`, and the path's length to `length`, as
  // ZipBookFiles::OpenAt() does. Returns null if it cannot open the document.
  //
  // The importer calls this for each pass over the document
  // (docs/chapter-import.md). The source must stay valid until the next call,
  // or until the importer opens a style sheet of the book.
  [[nodiscard]] virtual core::ByteSource* Open(std::span<char> path, std::size_t& length) noexcept = 0;

 protected:
  ~ChapterDocument() = default;  // Never destroyed through the interface.
};

// A document of a book that is a ZIP file. `entry` is the document's position
// in that file, which the bundle's table of the spine records.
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

// Finds the book's chapters by their paths, for the importer's links.
class BookChapters {
 public:
  // Returns the position in the book's spine of the file at `path`, a path in
  // the form that ResolveBookPath() returns. Returns the first position if the
  // spine lists the file twice, and kNoChapterNumber if the spine does not list
  // it. Sets `linear` to false for a chapter that the spine marks as not
  // linear.
  [[nodiscard]] virtual std::uint16_t ChapterNumber(std::string_view path, bool& linear) const noexcept = 0;

 protected:
  ~BookChapters() = default;  // Never destroyed through the interface.
};

// The value that ChapterNumber() returns for a file that is not a chapter.
inline constexpr std::uint16_t kNoChapterNumber = 0xFFFF;

// Finds a book's chapters and pictures by their paths, and returns the numbers
// that the book's package and bundle use for them (Package::SpineIndexOf(),
// Package::PictureOf()). BookPaths looks each path up in a table of the bundle
// (BundleTable::kPaths), so an import does not need the package or its memory
// (Package::ForgetFiles()).
//
// The table holds the hash of each chapter's path, and then the hash of each
// picture's path (Package::CopyPathHashes()). After the hashes, it holds a bit
// for each chapter, which is set if the chapter is not linear. The first
// chapter has the lowest bit of the first byte. docs/chapter-import.md (Where a
// path leads) explains the design.
//
// Only one task may use a BookPaths.
class BookPaths final : public BookChapters {
 public:
  BookPaths() noexcept = default;

  // Returns the most bytes that the table (BundlePathsBytes()) needs for a
  // package whose records fit in `packageBytes`. The largest table belongs to a
  // book with one chapter and otherwise only pictures, because a picture uses
  // less of the package's memory than a chapter for each byte of the table. A
  // book whose spine lists a file twice, or lists a picture, may need more.
  static constexpr std::size_t MostBytesFor(std::size_t packageBytes) noexcept {
    constexpr std::size_t kChapterBytes = Package::kBytesPerFile + sizeof(SpineItem);
    return packageBytes < kChapterBytes ? 0
                                        : BundlePathsBytes(1, (packageBytes - kChapterBytes) / Package::kBytesPerFile);
  }
  // Writes to `out` the next part of the table for the book in `package`. `at`
  // is the number of bytes that the previous calls wrote. CopyTable() writes as
  // much as fits, but never part of a hash, so `out` needs room for at least
  // one hash. Returns the number of bytes that it wrote: 0 at the table's end,
  // or if `package` has not read a book.
  static std::size_t CopyTable(const Package& package, std::size_t at, std::span<std::uint8_t> out) noexcept;

  // Uses `table` for the lookups that follow. `table` belongs to a book with
  // `chapters` chapters and `pictures` pictures, and may have any alignment. It
  // must stay alive and unchanged until the next Use() or Clear(). Returns
  // false if the length of `table` is not BundlePathsBytes(): every lookup then
  // finds nothing. A damaged table can make a lookup return a wrong number, but
  // cannot make it read outside the table.
  [[nodiscard]] bool Use(std::size_t chapters, std::size_t pictures, std::span<const std::uint8_t> table) noexcept;
  // Forgets the book, and stops using the table's memory.
  void Clear() noexcept;

  [[nodiscard]] std::uint16_t ChapterNumber(std::string_view path, bool& linear) const noexcept override;
  // Returns the number of the picture at `path`, as
  // BookPictures::PictureNumber() does.
  [[nodiscard]] std::uint16_t PictureNumber(std::string_view path) const noexcept;

 private:
  static_assert(kBundlePathBytes == Package::kPathHashBytes);

  // The parts of the table: the chapters' hashes, the pictures' hashes, and the
  // bits of the chapters that are not linear.
  std::span<const std::uint8_t> chapters_;
  std::span<const std::uint8_t> pictures_;
  std::span<const std::uint8_t> aside_;
};

// Finds the book's pictures by their paths, and opens them, for the importer.
class BookPictures {
 public:
  // Returns the number among the book's pictures of the file at `path`, a path
  // that ResolveBookPath() returned. Returns kSegmentNoPicture if the file is
  // not one of the book's pictures.
  [[nodiscard]] virtual std::uint16_t PictureNumber(std::string_view path) const noexcept = 0;
  // Opens the file of picture `number` for reading from its first byte, and
  // sets `kind` to the picture's format. Returns null if the book has no such
  // picture, or if it cannot open the file. The source stays valid until the
  // next call.
  [[nodiscard]] virtual core::ByteSource* OpenPicture(std::uint16_t number, core::PictureKind& kind) noexcept = 0;

 protected:
  ~BookPictures() = default;  // Never destroyed through the interface.
};

// The pictures of a book that has a bundle. BundlePictures finds a picture with
// BookPaths, and opens its file at the position that the bundle records
// (Bundle::ReadPicture()). The three objects that the constructor receives must
// outlast the BundlePictures. `bundle` must be the open bundle to which
// the importer adds a chapter, and `files` must read the same book's EPUB.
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

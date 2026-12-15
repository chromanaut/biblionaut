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
  // importer calls this twice for each chapter, or three times for a chapter
  // that it reads again (ChapterImporter::ReadAgain()). The source stays
  // valid until the next call, or until a sheet of the book is opened.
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

// A book's chapters as its package lists them (Package::SpineIndexOf()): the
// numbers that a bundle made from the package uses for them.
class PackageChapters final : public BookChapters {
 public:
  explicit PackageChapters(const Package& package) noexcept : package_(package) {}

  [[nodiscard]] std::uint16_t ChapterNumber(std::string_view path, bool& linear) const noexcept override;

 private:
  const Package& package_;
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

// A book's pictures as its package lists them (Package::PictureOf()): the
// numbers that a bundle made from the package uses for them. It opens no file.
class PackagePictures final : public BookPictures {
 public:
  explicit PackagePictures(const Package& package) noexcept : package_(package) {}

  [[nodiscard]] std::uint16_t PictureNumber(std::string_view path) const noexcept override;
  [[nodiscard]] core::ByteSource* OpenPicture(std::uint16_t number, core::PictureKind& kind) noexcept override;

 private:
  const Package& package_;
};

// The same numbers, but this class opens each picture's file where the bundle
// made from the book locates it (Bundle::ReadPicture()), through the book's
// files. The caller owns the bundle and the files: the bundle must be open on
// the bundle that the import adds to, and the files on its book.
class BundlePictures final : public BookPictures {
 public:
  BundlePictures(const Package& package, Bundle& bundle, ZipBookFiles& files) noexcept
      : numbers_(package), bundle_(bundle), files_(files) {}

  [[nodiscard]] std::uint16_t PictureNumber(std::string_view path) const noexcept override {
    return numbers_.PictureNumber(path);
  }
  [[nodiscard]] core::ByteSource* OpenPicture(std::uint16_t number, core::PictureKind& kind) noexcept override;

 private:
  PackagePictures numbers_;
  Bundle& bundle_;
  ZipBookFiles& files_;
  std::array<char, kMaxBookPath> path_{};
};

}  // namespace bn::epub

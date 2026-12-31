#pragma once

#include <array>
#include <cstdint>
#include <expected>
#include <string>
#include <utility>
#include <vector>

#include "bundle_builder.h"
#include "core/block_file.h"
#include "core/storage.h"
#include "epub/book_bundle.h"
#include "epub/bundle.h"
#include "epub/package.h"
#include "epub/zip.h"
#include "storage_fakes.h"
#include "zip_builder.h"

// Books with pictures for a test: an EPUB that holds picture files, and a
// bundle of chapters described as blocks. The bundle's pictures table records
// where each file is in that EPUB, and its header page records which EPUB the
// bundle was built from.

namespace bn::test {

// A picture file of the book: its name in the ZIP file, its bytes, its kind
// as the package would record it, and whether the package names it as the
// book's cover.
struct PictureFile {
  std::string name;
  std::vector<std::uint8_t> bytes;
  epub::MediaType kind = epub::MediaType::kPng;
  bool cover = false;
};

// The EPUB that holds a `mimetype` entry followed by `files`, each compressed
// if `deflate` is true.
inline std::vector<std::uint8_t> PictureEpub(const std::vector<PictureFile>& files, bool deflate = true) {
  ZipBuilder builder;
  const std::string mimetype = "application/epub+zip";
  builder.Add("mimetype", {mimetype.begin(), mimetype.end()}, {.deflate = false});
  for (const PictureFile& file : files) {
    builder.Add(file.name, file.bytes, {.deflate = deflate});
  }
  return builder.Finish();
}

// The same EPUB with a package, which names the title and the author, lists `files`
// and marks the cover among them, and has nothing to read.
inline std::vector<std::uint8_t> PackagedEpub(const std::string& title, const std::string& author,
                                              const std::vector<PictureFile>& files) {
  std::string items;
  for (const PictureFile& file : files) {
    const char* const type = file.kind == epub::MediaType::kSvg    ? "image/svg+xml"
                             : file.kind == epub::MediaType::kJpeg ? "image/jpeg"
                             : file.kind == epub::MediaType::kGif  ? "image/gif"
                                                                   : "image/png";
    items.append("<item href=\"").append(file.name).append("\" media-type=\"").append(type).append("\"");
    items.append(file.cover ? " properties=\"cover-image\"/>" : "/>");
  }
  const std::string container =
      "<container><rootfiles><rootfile full-path=\"content.opf\" "
      "media-type=\"application/oebps-package+xml\"/></rootfiles></container>";
  std::string package = "<package><metadata><title>";
  package.append(title).append("</title><creator>").append(author).append("</creator></metadata><manifest>");
  package.append(items).append("</manifest></package>");
  std::vector<PictureFile> all = {{.name = "META-INF/container.xml", .bytes = {container.begin(), container.end()}},
                                  {.name = "content.opf", .bytes = {package.begin(), package.end()}}};
  all.insert(all.end(), files.begin(), files.end());
  return PictureEpub(all);
}

// Fills `book` with what a bundle built from the EPUB at `path` in `storage`
// records about the EPUB and about the importer's rules, and `records` with
// the records of its pictures, one
// for each of `files` in that order, found by name in the EPUB's directory.
// Returns false if the EPUB cannot be read.
inline bool DescribeEpub(core::Storage& storage, const std::string& path, const std::vector<PictureFile>& files,
                         epub::BundleBook& book, std::vector<epub::BundleFile>& records) {
  std::array<std::uint8_t, 4096> buffer{};
  core::BlockFile file(buffer);
  const std::expected<core::FileInfo, core::StorageStatus> info = storage.Stat(path);
  if (!info || file.Open(storage, path, core::OpenMode::kRead) != core::StorageStatus::kOk) {
    return false;
  }
  epub::ZipArchive archive;
  if (archive.Open(file) != epub::ZipStatus::kOk) {
    return false;
  }
  std::array<std::uint8_t, 4096> page{};
  epub::ZipDirectorySum sum;
  sum.Begin(archive, file, page);
  while (sum.Step()) {
  }
  if (sum.Status() != epub::ZipStatus::kOk) {
    return false;
  }
  book.textRules = epub::kImportTextRules;
  book.importer = epub::kImportVersion;
  book.epubBytes = info->size;
  book.epubModified = info->modified;
  book.epubDirectoryChecksum = sum.Checksum();
  records.clear();
  for (const PictureFile& picture : files) {
    const std::expected<epub::ZipEntry, epub::ZipStatus> entry = archive.Find(picture.name);
    if (!entry) {
      return false;
    }
    epub::BundleFile record;
    record.entry = *entry;
    record.kind = std::to_underlying(picture.kind);
    record.flags = static_cast<std::uint8_t>(unsigned{epub::kBundleFilePresent} |
                                             (picture.cover ? unsigned{epub::kBundleFileCover} : 0U));
    records.push_back(record);
  }
  return true;
}

// Writes a bundle of `chapters` at `bundlePath` for the EPUB at `epubPath`, which
// holds `files`. `tables` holds the book's title and its contents. Returns false
// if any call fails.
inline bool PutBundleFor(FakeStorage& storage, const std::string& epubPath, const std::string& bundlePath,
                         const std::vector<PictureFile>& files, const std::vector<BookChapter>& chapters,
                         const BookTables& tables = {}) {
  epub::BundleBook book;
  std::vector<epub::BundleFile> records;
  return DescribeEpub(storage, epubPath, files, book, records) &&
         WriteBundle(storage, bundlePath, chapters, 700, book, records, {}, tables);
}

// Stores the EPUB of `files` at `epubPath`, and writes a bundle of `chapters`
// for it at `bundlePath`. Returns false if any call fails.
inline bool PutPictureBook(FakeStorage& storage, const std::string& epubPath, const std::string& bundlePath,
                           const std::vector<PictureFile>& files, const std::vector<BookChapter>& chapters,
                           bool deflate = true, const BookTables& tables = {}) {
  storage.Put(epubPath, PictureEpub(files, deflate));
  return PutBundleFor(storage, epubPath, bundlePath, files, chapters, tables);
}

}  // namespace bn::test

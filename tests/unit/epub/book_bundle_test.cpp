#include "epub/book_bundle.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "book_paths.h"
#include "core/block_file.h"
#include "core/checksum.h"
#include "core/inflate.h"
#include "core/storage.h"
#include "epub/bundle.h"
#include "epub/import_sources.h"
#include "epub/package.h"
#include "epub/package_digest.h"
#include "epub/segment.h"
#include "epub/xml.h"
#include "epub/zip.h"
#include "storage_fakes.h"
#include "zip_builder.h"

namespace {

using bn::core::BlockFile;
using bn::core::OpenMode;
using bn::core::StorageStatus;
using bn::epub::BookBundler;
using bn::epub::BookBundleStatus;
using bn::epub::Bundle;
using bn::epub::BundleBook;
using bn::epub::BundleChapter;
using bn::epub::BundleFile;
using bn::epub::BundleStatus;
using bn::epub::BundleTable;
using bn::epub::MediaType;
using bn::epub::Package;
using bn::epub::PackageStatus;
using bn::test::FakeStorage;
using bn::test::ZipBuilder;
using Bytes = std::vector<std::uint8_t>;

// The files of a book, as (path, contents), in their order in the ZIP file.
using Files = std::vector<std::pair<std::string, std::string>>;

Bytes BytesOf(const std::string& text) { return {text.begin(), text.end()}; }

std::uint32_t U16(const Bytes& bytes, std::size_t at) { return bytes.at(at) | (std::uint32_t{bytes.at(at + 1)} << 8U); }
std::uint32_t U32(const Bytes& bytes, std::size_t at) { return U16(bytes, at) | (U16(bytes, at + 2) << 16U); }

const std::string kContainer =
    "<?xml version=\"1.0\"?>\n<container version=\"1.0\" xmlns=\"urn:oasis:names:tc:opendocument:xmlns:container\">\n"
    "<rootfiles><rootfile full-path=\"OPS/content.opf\" media-type=\"application/oebps-package+xml\"/></rootfiles>\n"
    "</container>\n";

// Returns a package file with these three parts. It names the identifier whose
// id is "id" as the book's identifier.
std::string Opf(const std::string& metadata, const std::string& manifest, const std::string& spine) {
  return "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
         "<package xmlns=\"http://www.idpf.org/2007/opf\" version=\"2.0\" unique-identifier=\"id\">\n"
         "<metadata xmlns:dc=\"http://purl.org/dc/elements/1.1/\">\n" +
         metadata + "</metadata>\n<manifest>\n" + manifest + "</manifest>\n<spine toc=\"ncx\">\n" + spine +
         "</spine>\n</package>\n";
}

// An entry of an EPUB 2 table of contents. `source` is what it links to.
struct Entry {
  int depth;
  std::string source;
  std::string label;
};
std::string Ncx(const std::vector<Entry>& entries) {
  std::string out = "<?xml version=\"1.0\"?>\n<ncx xmlns=\"http://www.daisy.org/z3986/2005/ncx/\"><navMap>\n";
  int open = 0;
  for (const Entry& entry : entries) {
    for (; open > entry.depth; --open) {
      out += "</navPoint>\n";
    }
    out += "<navPoint><navLabel><text>" + entry.label + "</text></navLabel><content src=\"" + entry.source + "\"/>";
    ++open;
  }
  for (; open > 0; --open) {
    out += "</navPoint>\n";
  }
  return out + "</navMap></ncx>\n";
}

const std::string kMetadata =
    "<dc:title>The Book</dc:title><dc:creator>A. Writer</dc:creator><dc:language>en-GB</dc:language>\n"
    "<dc:identifier id=\"id\">urn:uuid:0123</dc:identifier><meta name=\"cover\" content=\"cover-image\"/>\n";

// Returns a small book:
// - four documents, one of which is not in the ZIP file, and one of which is
//   outside the book's linear reading order;
// - three pictures, one of which is the cover, and one of which is not in the
//   ZIP file;
// - a table of contents with four entries.
Files SmallBook() {
  const std::string manifest =
      "<item id=\"ncx\" href=\"toc.ncx\" media-type=\"application/x-dtbncx+xml\"/>\n"
      "<item id=\"ch1\" href=\"text/one.xhtml\" media-type=\"application/xhtml+xml\"/>\n"
      "<item id=\"plate\" href=\"images/plate.png\" media-type=\"image/png\"/>\n"
      "<item id=\"gone\" href=\"text/gone.xhtml\" media-type=\"application/xhtml+xml\"/>\n"
      "<item id=\"cover-image\" href=\"images/cover.jpg\" media-type=\"image/jpeg\"/>\n"
      "<item id=\"ch2\" href=\"text/two.xhtml\" media-type=\"application/xhtml+xml\"/>\n"
      "<item id=\"lost\" href=\"images/lost.gif\" media-type=\"image/gif\"/>\n"
      "<item id=\"notes\" href=\"text/notes.xhtml\" media-type=\"application/xhtml+xml\"/>\n";
  const std::string spine =
      "<itemref idref=\"ch1\"/><itemref idref=\"gone\"/><itemref idref=\"ch2\"/>"
      "<itemref idref=\"notes\" linear=\"no\"/>\n";
  return {
      {"mimetype", "application/epub+zip"},
      {"OPS/images/cover.jpg", "the cover's bytes"},
      {"META-INF/container.xml", kContainer},
      {"OPS/text/two.xhtml", "<html>two</html>"},
      {"OPS/content.opf", Opf(kMetadata, manifest, spine)},
      {"OPS/toc.ncx", Ncx({{0, "text/one.xhtml", "One"},
                           {1, "text/one.xhtml#part-2", "A part of it"},
                           {0, "", "A heading with no link"},
                           {0, "text/two.xhtml#fin", "Two &amp; the end"}})},
      {"OPS/images/plate.png", "the plate's bytes"},
      {"OPS/text/one.xhtml", "<html>one</html>"},
      {"OPS/text/notes.xhtml", "<html>notes</html>"},
  };
}

// An entry of a bundle's contents table, decoded from its bytes.
struct Kept {
  unsigned depth = 0;
  unsigned chapter = 0;
  std::string fragment;
  std::string label;

  bool operator==(const Kept& other) const = default;
};

// A book in storage, read as the device reads a book, and the bundle that the
// test makes from it.
struct BookFixture {
  BookFixture() { EXPECT_EQ(storage.Start(), StorageStatus::kOk); }

  // Compresses `files` into a ZIP file in storage, and reads its package.
  PackageStatus ReadBook(const Files& files, std::size_t packageBytes = 65'536) {
    ZipBuilder builder;
    for (const auto& [path, contents] : files) {
      builder.Add(path, BytesOf(contents), {.deflate = true});
    }
    return ReadZip(builder.Finish(), packageBytes);
  }

  PackageStatus ReadZip(const Bytes& bytes, std::size_t packageBytes = 65'536) {
    bundle.Close();
    bundleFile.Close();
    directory.Close();
    entries.Close();
    zip = bytes;
    storage.Put("/book.epub", zip);
    EXPECT_EQ(directory.Open(storage, "/book.epub", OpenMode::kRead), StorageStatus::kOk);
    EXPECT_EQ(entries.Open(storage, "/book.epub", OpenMode::kRead), StorageStatus::kOk);
    EXPECT_EQ(archive.Open(directory), bn::epub::ZipStatus::kOk);
    memory.assign(packageBytes, 0xEE);
    package = std::make_unique<Package>(memory);
    return package->Read(archive, entries, reader, xml);
  }

  static BundleBook About() {
    BundleBook about;
    about.textRules = 3;
    about.importer = 7;
    about.epubModified = 0x5B7A1234;
    const std::string madeBy = "tests";
    std::ranges::copy(madeBy, about.madeBy.begin());
    return about;
  }

  // Makes the bundle of the book that ReadBook() read, a step at a time, and
  // checks every step against the limits of what a step may read and write.
  // Leaves the bundle's file closed.
  BookBundleStatus Make() {
    bundle.Close();
    bundleFile.Close();
    EXPECT_EQ(bundleFile.Open(storage, "/book.bundle", OpenMode::kCreate), StorageStatus::kOk);
    steps = 0;
    stepsWithReadsAndWrites = 0;
    bool more = bundler.Begin(*package, archive, entries, reader, xml, bundleFile, About()) == BookBundleStatus::kOk;
    while (more) {
      const std::size_t reads = storage.reads.size();
      const std::size_t writes = storage.written.size();
      const int syncs = storage.syncs;
      more = bundler.Step();
      ++steps;
      if (storage.reads.size() != reads && storage.written.size() != writes) {
        ++stepsWithReadsAndWrites;
      }
      std::size_t readBytes = 0;
      for (std::size_t i = reads; i < storage.reads.size(); ++i) {
        readBytes += storage.reads[i].size;
      }
      EXPECT_LE(readBytes, 5u * 4096u) << "step " << steps << " read more of the book than a step may";
      EXPECT_LE(storage.written.size(), writes + 2) << "step " << steps << " wrote more than two pages";
      for (std::size_t i = writes; i < storage.written.size(); ++i) {
        EXPECT_EQ(storage.written[i].size, 4096u) << "step " << steps;
        EXPECT_EQ(storage.written[i].offset % 4096, 0u) << "step " << steps;
      }
      EXPECT_LE(storage.syncs, syncs + 1) << "step " << steps;
    }
    bundleFile.Close();
    return bundler.Status();
  }

  BundleStatus Open() {
    bundle.Close();
    if (bundleFile.Open(storage, "/book.bundle", OpenMode::kRead) != StorageStatus::kOk) {
      return BundleStatus::kStoreFailed;
    }
    return bundle.Open(bundleFile);
  }

  // Returns all the bytes of one of the bundle's tables.
  Bytes Table(BundleTable table) {
    Bytes bytes(bundle.Table(table).bytes);
    EXPECT_EQ(bundle.ReadTable(table, 0, bytes), BundleStatus::kOk);
    return bytes;
  }

  std::vector<std::string> Strings() {
    const Bytes bytes = Table(BundleTable::kStrings);
    std::vector<std::string> strings;
    for (std::size_t at = 0; at + 2 <= bytes.size();) {
      const std::size_t length = U16(bytes, at);
      strings.emplace_back(bytes.begin() + static_cast<std::ptrdiff_t>(at + 2),
                           bytes.begin() + static_cast<std::ptrdiff_t>(at + 2 + length));
      at += 2 + length;
    }
    return strings;
  }

  std::vector<Kept> Contents() {
    const Bytes bytes = Table(BundleTable::kContents);
    std::vector<Kept> all;
    for (std::size_t at = 0; at + 6 <= bytes.size();) {
      Kept kept;
      kept.depth = bytes[at];
      const std::size_t fragment = bytes[at + 1];
      kept.chapter = U16(bytes, at + 2);
      const std::size_t label = U16(bytes, at + 4);
      const auto from = bytes.begin() + static_cast<std::ptrdiff_t>(at + 6);
      kept.fragment.assign(from, from + static_cast<std::ptrdiff_t>(fragment));
      kept.label.assign(from + static_cast<std::ptrdiff_t>(fragment),
                        from + static_cast<std::ptrdiff_t>(fragment + label));
      all.push_back(kept);
      at += 6 + fragment + label;
    }
    return all;
  }

  // Returns the contents of the file that a record points to, read from the
  // EPUB using only the record.
  std::string Holds(const BundleFile& file) {
    if (reader.Open(entries, file.entry) != bn::epub::ZipStatus::kOk) {
      return "(cannot be opened)";
    }
    std::string out;
    std::array<std::uint8_t, 256> piece{};
    for (;;) {
      const std::ptrdiff_t got = reader.Read(piece);
      if (got <= 0) {
        return got == 0 ? out : "(cannot be read)";
      }
      out.append(piece.begin(), piece.begin() + got);
    }
  }

  // Returns the checksum of the ZIP file's directory, which it finds through
  // the file's end record.
  std::uint32_t DirectoryChecksum() const {
    const std::size_t end = zip.size() - 22;
    const std::size_t bytes = U32(zip, end + 12);
    const std::size_t offset = U32(zip, end + 16);
    return bn::core::Crc32(std::span(zip).subspan(offset, bytes));
  }

  FakeStorage storage;
  Bytes zip;
  alignas(4) std::array<std::uint8_t, 4096> directoryBuffer{};
  alignas(4) std::array<std::uint8_t, 4096> entryBuffer{};
  alignas(4) std::array<std::uint8_t, 4096> bundleBuffer{};
  alignas(4) std::array<std::uint8_t, 4096> page{};
  alignas(4) std::array<std::uint8_t, 4096> records{};
  alignas(4) std::array<std::uint8_t, 4096> openPage{};
  BlockFile directory{directoryBuffer};
  BlockFile entries{entryBuffer};
  BlockFile bundleFile{bundleBuffer};
  bn::epub::ZipArchive archive;
  std::vector<std::uint8_t> window = std::vector<std::uint8_t>(bn::core::Inflater::kWindowBytes);
  bn::epub::ZipEntryReader reader{window};
  std::vector<std::uint8_t> xmlMemory = std::vector<std::uint8_t>(65'536);
  bn::epub::XmlParser xml{xmlMemory};
  std::vector<std::uint8_t> memory;
  std::unique_ptr<Package> package;
  BookBundler bundler{page, records};
  Bundle bundle{openPage};
  int steps = 0;
  int stepsWithReadsAndWrites = 0;
};

TEST(BookBundler, MakesABundleOfWhatTheBookStatesAboutItself) {
  BookFixture f;
  ASSERT_EQ(f.ReadBook(SmallBook()), PackageStatus::kOk);
  ASSERT_EQ(f.Make(), BookBundleStatus::kOk);
  ASSERT_EQ(f.Open(), BundleStatus::kOk);

  // The header page's record of the book.
  const BundleBook& book = f.bundle.Book();
  EXPECT_EQ(book, f.bundler.Book());
  EXPECT_EQ(book.textRules, 3u);
  EXPECT_EQ(book.importer, 7u);
  EXPECT_EQ(book.epubBytes, f.zip.size());
  EXPECT_EQ(book.epubModified, 0x5B7A1234u);
  EXPECT_EQ(book.epubDirectoryChecksum, f.DirectoryChecksum());
  EXPECT_EQ(bn::epub::PackageChecksum(*f.package, f.archive), book.packageChecksum);
  EXPECT_EQ(book.documents, 4u);
  EXPECT_EQ(book.pictures, 3u);
  EXPECT_EQ(book.contents, 4u);
  EXPECT_EQ(book.amiss, 0u);
  EXPECT_EQ(std::string(book.madeBy.data()), "tests");
  EXPECT_TRUE(f.bundle.IsOf(static_cast<std::uint32_t>(f.zip.size()), 0x5B7A1234, f.DirectoryChecksum()));

  EXPECT_EQ(f.Strings(), (std::vector<std::string>{"The Book", "A. Writer", "en-GB", "urn:uuid:0123"}));

  // The spine: each document's record opens that document.
  const std::array<std::string, 4> documents = {"<html>one</html>", "", "<html>two</html>", "<html>notes</html>"};
  for (std::size_t i = 0; i < 4; ++i) {
    const std::expected<BundleFile, BundleStatus> file = f.bundle.ReadSpine(i);
    ASSERT_TRUE(file.has_value());
    EXPECT_EQ(file->kind, std::to_underlying(MediaType::kXhtml)) << i;
    const bool present = i != 1;
    const bool inRun = i != 3;
    EXPECT_EQ(file->flags, (inRun ? bn::epub::kBundleFileInRun : 0U) | (present ? bn::epub::kBundleFilePresent : 0U))
        << i;
    if (present) {
      EXPECT_EQ(f.Holds(*file), documents[i]) << i;
    } else {
      EXPECT_EQ(file->entry.headerOffset, 0u);
      EXPECT_EQ(file->entry.size, 0u);
    }
  }

  // The pictures, in the manifest's order, which differs from the ZIP file's.
  std::expected<BundleFile, BundleStatus> picture = f.bundle.ReadPicture(0);
  ASSERT_TRUE(picture.has_value());
  EXPECT_EQ(picture->kind, std::to_underlying(MediaType::kPng));
  EXPECT_EQ(picture->flags, bn::epub::kBundleFilePresent);
  EXPECT_EQ(f.Holds(*picture), "the plate's bytes");
  picture = f.bundle.ReadPicture(1);
  ASSERT_TRUE(picture.has_value());
  EXPECT_EQ(picture->kind, std::to_underlying(MediaType::kJpeg));
  EXPECT_EQ(picture->flags, bn::epub::kBundleFilePresent | bn::epub::kBundleFileCover);
  EXPECT_EQ(f.Holds(*picture), "the cover's bytes");
  picture = f.bundle.ReadPicture(2);
  ASSERT_TRUE(picture.has_value());
  EXPECT_EQ(picture->flags, 0u) << "a picture the EPUB does not have";
  EXPECT_EQ(picture->kind, 0u);
  EXPECT_EQ(picture->entry.size, 0u);
  EXPECT_EQ(f.bundler.PicturesPresent(), 2u);
  EXPECT_EQ(f.bundler.Passes(), 1u);

  EXPECT_EQ(f.Contents(), (std::vector<Kept>{{0, 0, "", "One"},
                                             {1, 0, "part-2", "A part of it"},
                                             {0, bn::epub::kBundleNoChapter, "", "A heading with no link"},
                                             {0, 2, "fin", "Two & the end"}}));

  EXPECT_EQ(f.bundle.Totals().notImported, 4u);
  for (std::size_t chapter = 0; chapter < 4; ++chapter) {
    const std::expected<BundleChapter, BundleStatus> record = f.bundle.ReadChapter(chapter);
    ASSERT_TRUE(record.has_value());
    EXPECT_EQ(*record, BundleChapter{});
  }
  for (const BundleTable table : {BundleTable::kStrings, BundleTable::kSpine, BundleTable::kPictures,
                                  BundleTable::kContents, BundleTable::kPaths}) {
    EXPECT_EQ(f.bundle.Check(table), BundleStatus::kOk);
  }
}

TEST(BookBundler, WritesTheStringsAndTheContentsAsTheirLengthsAndTheirBytes) {
  BookFixture f;
  ASSERT_EQ(f.ReadBook(SmallBook()), PackageStatus::kOk);
  ASSERT_EQ(f.Make(), BookBundleStatus::kOk);
  ASSERT_EQ(f.Open(), BundleStatus::kOk);
  const std::string strings = std::string("\x08\x00The Book", 10) +
                              std::string(
                                  "\x09\x00"
                                  "A. Writer",
                                  11) +
                              std::string(
                                  "\x05\x00"
                                  "en-GB",
                                  7) +
                              std::string("\x0d\x00urn:uuid:0123", 15);
  EXPECT_EQ(f.Table(BundleTable::kStrings), BytesOf(strings));
  // Each entry is its depth, the fragment's length, the document, the label's
  // length, the fragment, and the label.
  const std::string contents = std::string("\x00\x00\x00\x00\x03\x00One", 9) +
                               std::string("\x01\x06\x00\x00\x0c\x00part-2A part of it", 24) +
                               std::string(
                                   "\x00\x00\xff\xff\x16\x00"
                                   "A heading with no link",
                                   28) +
                               std::string(
                                   "\x00\x03\x02\x00\x0d\x00"
                                   "finTwo & the end",
                                   22);
  EXPECT_EQ(f.Table(BundleTable::kContents), BytesOf(contents));
}

// Returns a book with the given numbers of documents, pictures, and entries in
// its table of contents. The ZIP file holds the pictures in reverse order.
Files BigBook(int documents, int pictures, int entries) {
  std::string manifest = "<item id=\"ncx\" href=\"toc.ncx\" media-type=\"application/x-dtbncx+xml\"/>\n";
  std::string spine;
  Files files = {{"META-INF/container.xml", kContainer}};
  for (int i = 0; i < documents; ++i) {
    const std::string n = std::to_string(i);
    manifest.append("<item id=\"d").append(n).append("\" href=\"d").append(n);
    manifest.append(".xhtml\" media-type=\"application/xhtml+xml\"/>\n");
    spine += "<itemref idref=\"d" + n + "\"/>";
    files.emplace_back("OPS/d" + n + ".xhtml", "document " + n);
  }
  for (int i = 0; i < pictures; ++i) {
    const std::string n = std::to_string(i);
    manifest.append("<item id=\"p").append(n).append("\" href=\"img/p").append(n);
    manifest.append(".jpg\" media-type=\"image/jpeg\"/>\n");
  }
  for (int i = pictures - 1; i >= 0; --i) {
    if (i % 7 != 3) {  // One in seven is not in the ZIP file.
      files.emplace_back("OPS/img/p" + std::to_string(i) + ".jpg", "picture " + std::to_string(i));
    }
  }
  std::vector<Entry> toc;
  toc.reserve(static_cast<std::size_t>(entries));
  for (int i = 0; i < entries; ++i) {
    toc.push_back({i % 3 == 2 ? 1 : 0, "d" + std::to_string(i % documents) + ".xhtml#at-" + std::to_string(i),
                   "Entry number " + std::to_string(i)});
  }
  files.emplace_back("OPS/toc.ncx", Ncx(toc));
  files.emplace_back("OPS/content.opf", Opf(kMetadata, manifest, spine));
  return files;
}

TEST(BookBundler, FillsInThePicturesInManifestOrderRegardlessOfTheZipFilesOrder) {
  BookFixture f;
  // The manifest lists 401 pictures, which need three passes over the
  // directory, for 170, 170, and 61 pictures.
  Files files = BigBook(3, 400, 5);
  // The ZIP file has two entries with the same picture's name, and the first is
  // the picture. The manifest lists another picture's path twice. The record of
  // the second item marks the file as missing.
  files.emplace_back("OPS/img/p11.jpg", "another of that name");
  std::string& opf = files.back().first == "OPS/content.opf" ? files.back().second : files[files.size() - 2].second;
  const std::string before = "</manifest>";
  opf.insert(opf.find(before), "<item id=\"again\" href=\"img/p20.jpg\" media-type=\"image/jpeg\"/>\n");
  ASSERT_EQ(f.ReadBook(files, 131'072), PackageStatus::kOk);
  ASSERT_EQ(f.package->Pictures(), 401u);
  ASSERT_EQ(f.Make(), BookBundleStatus::kOk);
  EXPECT_EQ(f.bundler.Passes(), 3u);
  ASSERT_EQ(f.Open(), BundleStatus::kOk);
  ASSERT_EQ(f.bundle.Book().pictures, 401u);
  std::uint32_t present = 0;
  for (std::size_t i = 0; i < 400; ++i) {
    const std::expected<BundleFile, BundleStatus> file = f.bundle.ReadPicture(i);
    ASSERT_TRUE(file.has_value());
    if (i % 7 == 3) {
      ASSERT_EQ(file->flags, 0u) << i;
      continue;
    }
    ++present;
    ASSERT_EQ(file->flags, bn::epub::kBundleFilePresent) << i;
    ASSERT_EQ(file->kind, std::to_underlying(MediaType::kJpeg)) << i;
    ASSERT_EQ(f.Holds(*file), "picture " + std::to_string(i)) << i;
  }
  const std::expected<BundleFile, BundleStatus> again = f.bundle.ReadPicture(400);
  ASSERT_TRUE(again.has_value());
  EXPECT_EQ(again->flags, 0u);
  EXPECT_EQ(f.bundler.PicturesPresent(), present);
  EXPECT_EQ(f.bundle.Check(BundleTable::kPictures), BundleStatus::kOk);

  // The bundler makes no pass over the directory for a book without pictures.
  ASSERT_EQ(f.ReadBook(BigBook(2, 0, 1)), PackageStatus::kOk);
  ASSERT_EQ(f.Make(), BookBundleStatus::kOk);
  EXPECT_EQ(f.bundler.Passes(), 0u);
  ASSERT_EQ(f.Open(), BundleStatus::kOk);
  EXPECT_EQ(f.bundle.Book().pictures, 0u);
  EXPECT_EQ(f.bundle.Table(BundleTable::kPictures).bytes, 0u);
  // One pass finds up to 170 pictures.
  ASSERT_EQ(f.ReadBook(BigBook(2, 170, 1)), PackageStatus::kOk);
  ASSERT_EQ(f.Make(), BookBundleStatus::kOk);
  EXPECT_EQ(f.bundler.Passes(), 1u);
  ASSERT_EQ(f.ReadBook(BigBook(2, 171, 1)), PackageStatus::kOk);
  ASSERT_EQ(f.Make(), BookBundleStatus::kOk);
  EXPECT_EQ(f.bundler.Passes(), 2u);
}

// Returns a book of `documents` documents. In the ZIP file, the number of each
// document is `step` more than the previous one's, modulo `documents`, so
// `step` and `documents` must have no common factor. The spine also lists
// document 5 two more times, and a document that the EPUB does not contain.
Files BookInAnotherOrder(std::size_t documents, std::size_t step) {
  std::string manifest = "<item id=\"gone\" href=\"gone.xhtml\" media-type=\"application/xhtml+xml\"/>\n";
  std::string spine = "<itemref idref=\"gone\"/>\n";
  for (std::size_t i = 0; i < documents; ++i) {
    const std::string id = "d" + std::to_string(i);
    manifest.append("<item id=\"").append(id).append("\" href=\"").append(id);
    manifest.append(".xhtml\" media-type=\"application/xhtml+xml\"/>\n");
    spine.append("<itemref idref=\"").append(id).append(i % 3 == 1 ? "\" linear=\"no\"/>\n" : "\"/>\n");
  }
  spine += "<itemref idref=\"d5\" linear=\"no\"/><itemref idref=\"d5\"/>\n";
  Files files = {{"META-INF/container.xml", kContainer}, {"OPS/content.opf", Opf(kMetadata, manifest, spine)}};
  for (std::size_t i = 0; i < documents; ++i) {
    const std::string number = std::to_string((i * step) % documents);
    files.emplace_back("OPS/d" + number + ".xhtml", "document " + number);
  }
  return files;
}

TEST(BookBundler, RecordsWhereEachDocumentIsWhateverOrderTheZipFileHasThemIn) {
  // BookBundler writes the spine's table in pages of 170 records. The spine has
  // three items more than `documents`. These books therefore have less than a
  // page of records, exactly one or two pages, one record more than one or two
  // pages, and more than three pages.
  for (const std::size_t documents : {20U, 167U, 168U, 337U, 338U, 601U}) {
    for (const std::size_t step : {std::size_t{1}, std::size_t{101}, documents - 1}) {
      BookFixture f;
      ASSERT_EQ(f.ReadBook(BookInAnotherOrder(documents, step), 131'072), PackageStatus::kOk);
      ASSERT_EQ(f.Make(), BookBundleStatus::kOk) << documents << " " << step;
      ASSERT_EQ(f.Open(), BundleStatus::kOk);
      ASSERT_EQ(f.bundle.Book().documents, documents + 3);
      EXPECT_EQ(f.bundle.Check(BundleTable::kSpine), BundleStatus::kOk);
      EXPECT_EQ(bn::epub::PackageChecksum(*f.package, f.archive), f.bundle.Book().packageChecksum);
      std::expected<BundleFile, BundleStatus> file = f.bundle.ReadSpine(0);
      ASSERT_TRUE(file.has_value());
      EXPECT_EQ(file->flags, bn::epub::kBundleFileInRun) << "the document that the EPUB lacks";
      EXPECT_EQ(file->entry.headerOffset, 0u);
      EXPECT_EQ(file->entry.nameLength, 0u);
      for (std::size_t i = 1; i < documents + 3; ++i) {
        const std::size_t document = i <= documents ? i - 1 : 5;
        const bool inRun = i <= documents ? document % 3 != 1 : i == documents + 2;
        file = f.bundle.ReadSpine(i);
        ASSERT_TRUE(file.has_value());
        ASSERT_EQ(file->kind, std::to_underlying(MediaType::kXhtml)) << i;
        ASSERT_EQ(file->flags, bn::epub::kBundleFilePresent | (inRun ? bn::epub::kBundleFileInRun : 0U)) << i;
        ASSERT_EQ(f.Holds(*file), "document " + std::to_string(document)) << i;
      }
    }
  }
}

TEST(BookBundler, YieldsBetweenDirectoryBlocksAndBeforeOpeningTheContents) {
  // Put the last two spine records in a fresh block. The spine, the
  // picture pass, and the checksum each need both directory blocks.
  // The table of contents is in the first block of the file.
  const Files files = SmallBook();
  ZipBuilder builder;
  std::size_t before = 0;
  for (std::size_t i = 0; i < files.size(); ++i) {
    const auto& [path, contents] = files[i];
    builder.Add(path, BytesOf(contents));
    if (i < files.size() - 2) {
      before += bn::test::zip_field::kRecordName + path.size();
    }
  }
  const auto last = builder.At(files.size() - 1);
  ASSERT_LT(last.data + last.dataSize, 4096U);
  builder.Loose(Bytes(8192 - before - last.data - last.dataSize));
  BookFixture f;
  ASSERT_EQ(f.ReadZip(builder.Finish()), PackageStatus::kOk);
  ASSERT_EQ(builder.At(files.size() - 2).record, 8192U);

  ASSERT_EQ(f.bundleFile.Open(f.storage, "/book.bundle", OpenMode::kCreate), StorageStatus::kOk);
  ASSERT_EQ(f.bundler.Begin(*f.package, f.archive, f.entries, f.reader, f.xml, f.bundleFile, BookFixture::About()),
            BookBundleStatus::kOk);
  f.storage.reads.clear();
  bool more = true;
  while (more) {
    const auto reads = f.storage.reads.size();
    more = f.bundler.Step();
    EXPECT_LE(f.storage.reads.size() - reads, 1U);
  }
  ASSERT_EQ(f.bundler.Status(), BookBundleStatus::kOk);
  ASSERT_EQ(f.storage.reads.size(), 7U);
  for (std::size_t i = 0; i < 6; ++i) {
    EXPECT_EQ(f.storage.reads[i].offset, i % 2 == 0 ? 4096U : 8192U);
  }
  EXPECT_EQ(f.storage.reads.back().offset, 0U);
  EXPECT_EQ(f.bundler.Book().contents, 4U);
  EXPECT_EQ(f.bundler.PicturesPresent(), 2U);
  EXPECT_EQ(f.bundler.Book().epubDirectoryChecksum, f.DirectoryChecksum());
}

TEST(BookBundler, BoundsEachStepsWorkWhereTheDocumentsAreFarApartInTheDirectory) {
  // Between every two documents, the directory has three files whose names are
  // nearly as long as a name can be. The records of sixteen documents, the most
  // that a step reads, therefore span seven blocks.
  Files files;
  for (const auto& file : BookInAnotherOrder(40, 7)) {
    files.push_back(file);
    for (int i = 0; i < 3; ++i) {
      files.emplace_back("OPS/" + std::string(480, 'x') + std::to_string(files.size()), "x");
    }
  }
  BookFixture f;
  ASSERT_EQ(f.ReadBook(files), PackageStatus::kOk);
  ASSERT_GT(f.archive.DirectoryBytes(), 16u * 4096u);
  ASSERT_EQ(f.Make(), BookBundleStatus::kOk) << "Make() checks each step against its bounds";
  ASSERT_EQ(f.Open(), BundleStatus::kOk);
  for (std::size_t i = 0; i < 40; ++i) {
    const std::expected<BundleFile, BundleStatus> file = f.bundle.ReadSpine(i + 1);
    ASSERT_TRUE(file.has_value());
    EXPECT_EQ(f.Holds(*file), "document " + std::to_string(i));
  }
}

TEST(BookBundler, ReadsTheDirectoryAtMostOnceForEachPageOfTheSpine) {
  BookFixture f;
  // The spine's 604 records need four pages. In this book, the directory entry
  // of each document is far from the previous document's, which is the worst
  // case.
  ASSERT_EQ(f.ReadBook(BookInAnotherOrder(601, 101), 131'072), PackageStatus::kOk);
  const std::size_t blocks = (f.archive.DirectoryBytes() / 4096) + 2;
  ASSERT_GE(blocks, 8u);
  const std::size_t before = f.storage.reads.size();
  ASSERT_EQ(f.Make(), BookBundleStatus::kOk);
  // The bundler reads the directory four times for the entries, and once for
  // its checksum.
  EXPECT_LE(f.storage.reads.size() - before, 5 * blocks);
}

TEST(BookBundler, YieldsBeforeWritingAFullPageOfSpineOrPictureRecords) {
  // Leave the final record of each pass in a block of its own. Both
  // tables fill a page, and the small contents table fits in memory.
  for (const bool pictures : {false, true}) {
    const Files files = pictures ? BigBook(2, 170, 1) : BookInAnotherOrder(167, 1);
    ZipBuilder builder;
    for (std::size_t i = 0; i < files.size(); ++i) {
      const auto& [path, contents] = files[i];
      builder.Add(path, BytesOf(contents), {.recordExtra = Bytes(i + 2 == files.size() ? 4096 : 0)});
    }
    BookFixture f;
    ASSERT_EQ(f.ReadZip(builder.Finish()), PackageStatus::kOk);
    ASSERT_EQ(f.Make(), BookBundleStatus::kOk);
    EXPECT_EQ(f.stepsWithReadsAndWrites, 0);
    ASSERT_EQ(f.Open(), BundleStatus::kOk);
    EXPECT_EQ(f.bundle.Check(pictures ? BundleTable::kPictures : BundleTable::kSpine), BundleStatus::kOk);
  }
}

TEST(BookBundler, RecordsWhichDocumentAndWhichPictureEachPathIs) {
  BookFixture f;
  ASSERT_EQ(f.ReadBook(SmallBook()), PackageStatus::kOk);
  ASSERT_EQ(f.Make(), BookBundleStatus::kOk);
  ASSERT_EQ(f.Open(), BundleStatus::kOk);
  const Bytes table = f.Table(BundleTable::kPaths);
  ASSERT_EQ(table.size(), (7u * 6u) + 1u) << "a hash for each of 4 documents and 3 pictures, and 4 bits";
  bn::epub::BookPaths paths;
  EXPECT_FALSE(paths.Use(4, 4, table)) << "of a book with another picture";
  ASSERT_TRUE(paths.Use(4, 3, table));
  const std::array<std::string_view, 4> documents = {"OPS/text/one.xhtml", "OPS/text/gone.xhtml", "OPS/text/two.xhtml",
                                                     "OPS/text/notes.xhtml"};
  bool linear = true;
  for (std::uint16_t i = 0; i < 4; ++i) {
    linear = true;
    EXPECT_EQ(paths.ChapterNumber(documents.at(i), linear), i);
    EXPECT_EQ(linear, i != 3) << i;
    EXPECT_EQ(paths.PictureNumber(documents.at(i)), bn::epub::kSegmentNoPicture) << i;
  }
  const std::array<std::string_view, 3> pictures = {"OPS/images/plate.png", "OPS/images/cover.jpg",
                                                    "OPS/images/lost.gif"};
  for (std::uint16_t i = 0; i < 3; ++i) {
    EXPECT_EQ(paths.PictureNumber(pictures.at(i)), i);
    EXPECT_EQ(paths.ChapterNumber(pictures.at(i), linear), bn::epub::kNoChapterNumber) << i;
  }
  EXPECT_EQ(paths.ChapterNumber("OPS/toc.ncx", linear), bn::epub::kNoChapterNumber);

  // This book's table has more than one page.
  ASSERT_EQ(f.ReadBook(BigBook(600, 400, 1), 131'072), PackageStatus::kOk);
  ASSERT_EQ(f.Make(), BookBundleStatus::kOk);
  ASSERT_EQ(f.Open(), BundleStatus::kOk);
  const Bytes big = f.Table(BundleTable::kPaths);
  ASSERT_EQ(big.size(), (1000u * 6u) + 75u);
  EXPECT_EQ(big, bn::test::PathsOf(*f.package, 6));
}

TEST(BookBundler, BoundsEachStepsWorkHoweverLargeTheBook) {
  BookFixture f;
  ASSERT_EQ(f.ReadBook(BigBook(600, 400, 900), 131'072), PackageStatus::kOk);
  ASSERT_EQ(f.Make(), BookBundleStatus::kOk) << "Make() checks each step against its bounds";
  EXPECT_GT(f.steps, 100);
  ASSERT_EQ(f.Open(), BundleStatus::kOk);
  EXPECT_EQ(f.bundle.Book().documents, 600u);
  EXPECT_EQ(f.bundle.Book().contents, 900u);
  const std::vector<Kept> contents = f.Contents();
  ASSERT_EQ(contents.size(), 900u);
  EXPECT_EQ(contents[899], (Kept{1, 899 % 600, "at-899", "Entry number 899"}));
  const std::expected<BundleFile, BundleStatus> file = f.bundle.ReadSpine(599);
  ASSERT_TRUE(file.has_value());
  EXPECT_EQ(f.Holds(*file), "document 599");
  for (const BundleTable table : {BundleTable::kStrings, BundleTable::kSpine, BundleTable::kPictures,
                                  BundleTable::kContents, BundleTable::kPaths}) {
    EXPECT_EQ(f.bundle.Check(table), BundleStatus::kOk);
  }
}

TEST(BookBundler, MakesABundleOfABookWhoseContentsAreMissingOrDamaged) {
  const auto with = [](const std::string& ncx, bool listed = true) {
    Files files = SmallBook();
    for (auto& [path, contents] : files) {
      if (path == "OPS/toc.ncx") {
        contents = ncx;
      }
      if (path == "OPS/content.opf" && !listed) {
        const std::size_t item = contents.find("<item id=\"ncx\"");
        contents.erase(item, contents.find("/>\n", item) + 3 - item);
      }
    }
    return files;
  };
  BookFixture f;
  // If the book has no table of contents, the header records no fault.
  ASSERT_EQ(f.ReadBook(with("", false)), PackageStatus::kOk);
  ASSERT_EQ(f.Make(), BookBundleStatus::kOk);
  ASSERT_EQ(f.Open(), BundleStatus::kOk);
  EXPECT_EQ(f.bundle.Book().contents, 0u);
  EXPECT_EQ(f.bundle.Book().amiss, 0u);
  EXPECT_EQ(f.bundle.Table(BundleTable::kContents).bytes, 0u);

  // If the table of contents is not XML, the header records the fault.
  ASSERT_EQ(f.ReadBook(with("this is not XML")), PackageStatus::kOk);
  ASSERT_EQ(f.Make(), BookBundleStatus::kOk);
  ASSERT_EQ(f.Open(), BundleStatus::kOk);
  EXPECT_EQ(f.bundle.Book().contents, 0u);
  EXPECT_EQ(f.bundle.Book().amiss, bn::epub::kBundleContentsNotWhole);

  // If the table of contents is damaged partway, the bundle holds the entries
  // before the damage.
  std::string cut = Ncx({{0, "text/one.xhtml", "One"}, {0, "text/two.xhtml", "Two"}, {0, "text/two.xhtml", "Three"}});
  cut.insert(cut.find("<navPoint><navLabel><text>Three"), "<<<");
  ASSERT_EQ(f.ReadBook(with(cut)), PackageStatus::kOk);
  ASSERT_EQ(f.Make(), BookBundleStatus::kOk);
  ASSERT_EQ(f.Open(), BundleStatus::kOk);
  EXPECT_EQ(f.bundle.Book().amiss, bn::epub::kBundleContentsNotWhole);
  EXPECT_EQ(f.Contents(), (std::vector<Kept>{{0, 0, "", "One"}, {0, 2, "", "Two"}}));
  EXPECT_EQ(f.bundle.Check(BundleTable::kContents), BundleStatus::kOk);

  // The package file is damaged only after its spine, so the book gets a
  // bundle.
  Files files = SmallBook();
  for (auto& [path, contents] : files) {
    if (path == "OPS/content.opf") {
      contents.insert(contents.find("</package>"), "<guide><<<");
    }
  }
  ASSERT_EQ(f.ReadBook(files), PackageStatus::kOk);
  ASSERT_TRUE(f.package->CutShort());
  ASSERT_EQ(f.Make(), BookBundleStatus::kOk);
  ASSERT_EQ(f.Open(), BundleStatus::kOk);
  EXPECT_EQ(f.bundle.Book().amiss, bn::epub::kBundlePackageCutShort);
  EXPECT_EQ(f.bundle.Book().contents, 4u);
}

TEST(BookBundler, KeepsNoMoreEntriesOfTheContentsThanABundleHasRoomFor) {
  BookFixture f;
  ASSERT_EQ(f.ReadBook(BigBook(2, 0, 65'540)), PackageStatus::kOk);
  ASSERT_EQ(f.Make(), BookBundleStatus::kOk);
  ASSERT_EQ(f.Open(), BundleStatus::kOk);
  EXPECT_EQ(f.bundle.Book().contents, 65'535u);
  EXPECT_EQ(f.bundle.Book().amiss, bn::epub::kBundleContentsNotWhole);
  EXPECT_EQ(f.bundle.Check(BundleTable::kContents), BundleStatus::kOk);
}

TEST(BookBundler, RejectsWhatItCannotMakeABundleOf) {
  BookFixture f;
  ASSERT_EQ(f.ReadBook(SmallBook()), PackageStatus::kOk);
  // The bundle's file is not empty.
  f.storage.Put("/book.bundle", BytesOf("something"));
  ASSERT_EQ(f.bundleFile.Open(f.storage, "/book.bundle", OpenMode::kUpdate), StorageStatus::kOk);
  EXPECT_EQ(f.bundler.Begin(*f.package, f.archive, f.entries, f.reader, f.xml, f.bundleFile, BookFixture::About()),
            BookBundleStatus::kMisused);
  EXPECT_FALSE(f.bundler.Step());
  EXPECT_EQ(f.storage.Contents("/book.bundle"), BytesOf("something"));
  f.bundleFile.Close();

  // The memory is smaller than a page.
  std::array<std::uint8_t, 4092> small{};
  BookBundler cramped(f.page, small);
  ASSERT_EQ(f.bundleFile.Open(f.storage, "/book.bundle", OpenMode::kCreate), StorageStatus::kOk);
  EXPECT_EQ(cramped.Make(*f.package, f.archive, f.entries, f.reader, f.xml, f.bundleFile, BookFixture::About()),
            BookBundleStatus::kMisused);
  BookBundler crampedMaker(small, f.records);
  EXPECT_EQ(crampedMaker.Make(*f.package, f.archive, f.entries, f.reader, f.xml, f.bundleFile, BookFixture::About()),
            BookBundleStatus::kMisused);

  // The package has not been read, or is invalid.
  Package unread(f.memory);
  EXPECT_EQ(f.bundler.Make(unread, f.archive, f.entries, f.reader, f.xml, f.bundleFile, BookFixture::About()),
            BookBundleStatus::kNoBook);
  ASSERT_NE(f.ReadBook({{"META-INF/container.xml", kContainer}, {"OPS/content.opf", "not a package"}}),
            PackageStatus::kOk);
  ASSERT_EQ(f.bundleFile.Open(f.storage, "/book.bundle", OpenMode::kCreate), StorageStatus::kOk);
  EXPECT_EQ(f.bundler.Make(*f.package, f.archive, f.entries, f.reader, f.xml, f.bundleFile, BookFixture::About()),
            BookBundleStatus::kNoBook);
  EXPECT_EQ(f.bundleFile.Size(), 0u) << "and the bundler wrote nothing";
}

TEST(BookBundler, ReportsAStorageFailureAndLeavesNoBundleUnlessOnlyTheSyncFailed) {
  // The test counts the steps that the bundler needs to make a bundle. Then,
  // beginning at each of those steps, it makes storage fail every read, every
  // write, or every sync (faults 0, 1, and 2). Fault 3 fails only the reads in
  // that step, because a card can fail one read and succeed at the next.
  //
  // The bundler must read the table of contents from storage in several steps,
  // and not from a block that the file already holds. The table is therefore
  // the first file of the ZIP file, blocks away from the package and from the
  // directory. Its random labels do not compress, so it is several blocks long.
  Files book = BigBook(40, 200, 0);
  std::rotate(book.begin(), book.end() - 2, book.end() - 1);
  ASSERT_EQ(book.front().first, "OPS/toc.ncx");
  std::vector<Entry> toc;
  toc.reserve(400);
  std::uint32_t random = 12345;
  for (int i = 0; i < 400; ++i) {
    std::string label;
    for (int letter = 0; letter < 24; ++letter) {
      random = (random * 1664525U) + 1013904223U;
      label += static_cast<char>('a' + ((random >> 24U) % 26U));
    }
    toc.push_back({0, "d" + std::to_string(i % 40) + ".xhtml", label});
  }
  book.front().second = Ncx(toc);
  int all = 0;
  Bytes whole;
  {
    BookFixture f;
    ASSERT_EQ(f.ReadBook(book, 131072), PackageStatus::kOk);
    ASSERT_EQ(f.Make(), BookBundleStatus::kOk);
    all = f.steps;
    whole = f.storage.Contents("/book.bundle");
  }
  int failedReading = 0;
  int failedWriting = 0;
  for (const int fault : {0, 1, 2, 3}) {
    for (int before = 0; before < all; ++before) {
      BookFixture f;
      ASSERT_EQ(f.ReadBook(book, 131072), PackageStatus::kOk);
      ASSERT_EQ(f.bundleFile.Open(f.storage, "/book.bundle", OpenMode::kCreate), StorageStatus::kOk);
      ASSERT_EQ(f.bundler.Begin(*f.package, f.archive, f.entries, f.reader, f.xml, f.bundleFile, BookFixture::About()),
                BookBundleStatus::kOk);
      bool more = true;
      for (int step = 0; step < before && more; ++step) {
        more = f.bundler.Step();
      }
      ASSERT_TRUE(more);
      f.storage.failReads = fault == 0 || fault == 3;
      f.storage.failWrites = fault == 1 ? StorageStatus::kNoSpace : StorageStatus::kOk;
      f.storage.failSyncs = fault == 2;
      if (fault == 3) {
        (void)f.bundler.Step();
        f.storage.failReads = false;
      }
      while (f.bundler.Step()) {
      }
      f.storage.failReads = false;
      f.storage.failWrites = StorageStatus::kOk;
      f.storage.failSyncs = false;
      f.bundleFile.Close();
      const BookBundleStatus status = f.bundler.Status();
      if (status == BookBundleStatus::kOk) {
        // The remaining steps did not use the operation that fails, so the
        // bundle must be complete.
        EXPECT_EQ(f.Open(), BundleStatus::kOk) << fault << " " << before;
        EXPECT_TRUE(f.storage.Contents("/book.bundle") == whole)
            << "storage failed and the bundler made a different bundle: " << fault << " before step " << before;
        continue;
      }
      const bool reading = fault == 0 || fault == 3;
      EXPECT_EQ(status, reading ? BookBundleStatus::kUnreadable : BookBundleStatus::kStoreFailed)
          << fault << " before step " << before;
      failedReading += reading ? 1 : 0;
      failedWriting += reading ? 0 : 1;
      if (fault == 2) {
        // The power has not failed, so the card still holds every write, and
        // only the status shows that the bundle must be made again.
        EXPECT_EQ(f.Open(), BundleStatus::kOk) << "before step " << before;
        EXPECT_TRUE(f.storage.Contents("/book.bundle") == whole) << "before step " << before;
      } else {
        EXPECT_NE(f.Open(), BundleStatus::kOk) << "the bundler failed and left a bundle: " << fault << " " << before;
      }
    }
  }
  EXPECT_GT(failedReading, 2);
  EXPECT_GT(failedWriting, 4);
}

TEST(BookBundler, MakesTheSameBundleOfTheSameBookEveryTime) {
  BookFixture f;
  ASSERT_EQ(f.ReadBook(BigBook(60, 200, 80), 131'072), PackageStatus::kOk);
  ASSERT_EQ(f.Make(), BookBundleStatus::kOk);
  const Bytes first = f.storage.Contents("/book.bundle");
  ASSERT_EQ(f.Make(), BookBundleStatus::kOk);
  EXPECT_EQ(f.storage.Contents("/book.bundle"), first);
}

}  // namespace

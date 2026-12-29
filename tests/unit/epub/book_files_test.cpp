#include "epub/book_files.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <string>
#include <string_view>
#include <vector>

#include "core/block_file.h"
#include "core/inflate.h"
#include "epub/book_path.h"
#include "epub/css.h"
#include "epub/css_rules.h"
#include "epub/document_sheets.h"
#include "epub/xml.h"
#include "storage_fakes.h"
#include "zip_builder.h"

namespace {

using bn::core::OpenMode;
using bn::core::StorageStatus;
using bn::epub::ZipStatus;
using Bytes = std::vector<std::uint8_t>;

Bytes BytesOf(std::string_view text) { return {text.begin(), text.end()}; }

// A ZIP file on a started storage, opened twice to serve as a book's files.
struct BookFixture {
  explicit BookFixture(const Bytes& zip) {
    storage.Put("/book.epub", zip);
    EXPECT_EQ(storage.Start(), StorageStatus::kOk);
    EXPECT_EQ(directory.Open(storage, "/book.epub", OpenMode::kRead), StorageStatus::kOk);
    EXPECT_EQ(entries.Open(storage, "/book.epub", OpenMode::kRead), StorageStatus::kOk);
    EXPECT_EQ(archive.Open(directory), ZipStatus::kOk);
  }

  // Returns everything the file at `path` holds, or "(none)" if it cannot be
  // opened. If reading fails part way, returns what was read followed by
  // "(failed)".
  std::string Read(std::string_view path) { return ReadFrom(files.Open(path)); }

  // Returns the entry of that name, as the directory records it.
  bn::epub::ZipEntry EntryOf(std::string_view name) {
    const std::expected<bn::epub::ZipEntry, ZipStatus> entry = archive.Find(name);
    EXPECT_TRUE(entry.has_value()) << name;
    return entry.value_or(bn::epub::ZipEntry{});
  }

  static std::string ReadFrom(bn::core::ByteSource* source) {
    if (source == nullptr) {
      return "(none)";
    }
    std::string out;
    Bytes piece(300);
    for (;;) {
      const std::ptrdiff_t read = source->Read(piece);
      if (read < 0) {
        return out + "(failed)";
      }
      if (read == 0) {
        return out;
      }
      out.append(piece.begin(), piece.begin() + read);
    }
  }

  bn::test::FakeStorage storage;
  Bytes directoryBuffer = Bytes(4096);
  Bytes entryBuffer = Bytes(4096);
  bn::core::BlockFile directory{directoryBuffer};
  bn::core::BlockFile entries{entryBuffer};
  bn::epub::ZipArchive archive;
  Bytes window = Bytes(bn::core::Inflater::kWindowBytes);
  bn::epub::ZipEntryReader reader{window};
  bn::epub::ZipBookFiles files{archive, entries, reader};
};

TEST(ZipBookFiles, OpensTheEntriesOfAZipFileByTheirPaths) {
  const std::string chapter = "<html><body>" + std::string(5000, 'x') + "</body></html>";
  bn::test::ZipBuilder zip;
  zip.Add("mimetype", BytesOf("application/epub+zip"));
  zip.Add("OEBPS/css/book.css", BytesOf("p { margin: 0 }"), {.deflate = true});
  zip.Add("OEBPS/text/one.xhtml", BytesOf(chapter), {.deflate = true});
  BookFixture book(zip.Finish());

  EXPECT_EQ(book.Read("OEBPS/text/one.xhtml"), chapter);
  EXPECT_EQ(book.files.Status(), ZipStatus::kOk);
  // Files open in any order, one after another, through one ZipEntryReader.
  EXPECT_EQ(book.Read("mimetype"), "application/epub+zip");
  EXPECT_EQ(book.Read("OEBPS/css/book.css"), "p { margin: 0 }");
  EXPECT_EQ(book.Read("OEBPS/text/one.xhtml"), chapter);
}

TEST(ZipBookFiles, ReportsNotFoundForAMissingFile) {
  bn::test::ZipBuilder zip;
  zip.Add("a.css", BytesOf("p { margin: 0 }"));
  BookFixture book(zip.Finish());
  EXPECT_EQ(book.Read("b.css"), "(none)");
  EXPECT_EQ(book.files.Status(), ZipStatus::kNotFound);
  // A name must match the entry's name byte for byte, but for the case of
  // ASCII letters.
  EXPECT_EQ(book.Read("A.CSS"), "p { margin: 0 }");
  EXPECT_EQ(book.Read("/a.css"), "(none)");
  EXPECT_EQ(book.Read("a.css "), "(none)");
  EXPECT_EQ(book.Read("a.css"), "p { margin: 0 }");
  EXPECT_EQ(book.files.Status(), ZipStatus::kOk);
}

TEST(ZipBookFiles, EndsADamagedEntryInTheSourcesError) {
  bn::test::ZipBuilder zip;
  zip.Add("a.css", BytesOf("p { margin: 0 } h1 { margin: 0 }"));
  Bytes bytes = zip.Finish();
  // Changes one byte of the entry's data, so that its checksum fails.
  const std::string text = "h1 { margin";
  const auto at = std::search(bytes.begin(), bytes.end(), text.begin(), text.end());
  ASSERT_NE(at, bytes.end());
  *at = 'H';
  BookFixture book(bytes);
  EXPECT_EQ(book.Read("a.css"), "p { margin: 0 } H1 { margin: 0 }(failed)");
}

TEST(ZipBookFiles, OpensAFileFromItsPlaceAndReadsItsPath) {
  const std::string chapter = "<html><body>" + std::string(5000, 'x') + "</body></html>";
  bn::test::ZipBuilder zip;
  zip.Add("mimetype", BytesOf("application/epub+zip"));
  zip.Add("OEBPS/css/book.css", BytesOf("p { margin: 0 }"), {.deflate = true});
  zip.Add("OEBPS/text/one.xhtml", BytesOf(chapter), {.deflate = true});
  BookFixture book(zip.Finish());
  const bn::epub::ZipEntry one = book.EntryOf("OEBPS/text/one.xhtml");
  const bn::epub::ZipEntry sheet = book.EntryOf("OEBPS/css/book.css");

  std::array<char, bn::epub::kMaxBookPath> path{};
  std::size_t length = 0;
  bn::core::ByteSource* source = book.files.OpenAt(one, path, length);
  ASSERT_NE(source, nullptr);
  EXPECT_EQ(std::string_view(path.data(), length), "OEBPS/text/one.xhtml");
  EXPECT_EQ(BookFixture::ReadFrom(source), chapter);
  EXPECT_EQ(book.files.Status(), ZipStatus::kOk);
  // Files open from their places in any order, and with files found by
  // their names in between.
  source = book.files.OpenAt(sheet, path, length);
  EXPECT_EQ(std::string_view(path.data(), length), "OEBPS/css/book.css");
  EXPECT_EQ(BookFixture::ReadFrom(source), "p { margin: 0 }");
  EXPECT_EQ(book.Read("mimetype"), "application/epub+zip");
  EXPECT_EQ(BookFixture::ReadFrom(book.files.OpenAt(one, path, length)), chapter);
}

TEST(ZipBookFiles, OpensAFileFromItsPlaceWithoutReadingTheDirectory) {
  // A directory of several blocks, and its last entry. Finding that entry by
  // its name, with a search that starts at the first entry, reads the whole
  // directory. Opening it from its place reads none of the directory.
  bn::test::ZipBuilder zip;
  for (int number = 0; number < 300; ++number) {
    zip.Add("OEBPS/text/a-chapter-with-quite-a-long-name-" + std::to_string(number) + ".xhtml", BytesOf("<html/>"));
  }
  const std::string last = "OEBPS/text/a-chapter-with-quite-a-long-name-299.xhtml";
  BookFixture book(zip.Finish());
  const bn::epub::ZipEntry entry = book.EntryOf(last);
  // A search for a name that is not there goes all the way around the
  // directory, and leaves the search back at the start.
  EXPECT_EQ(book.archive.Find("no such file"), std::unexpected(ZipStatus::kNotFound));

  const std::size_t before = book.storage.reads.size();
  EXPECT_EQ(book.Read(last), "<html/>");
  const std::size_t byName = book.storage.reads.size() - before;
  EXPECT_EQ(book.archive.Find("no such file"), std::unexpected(ZipStatus::kNotFound));
  // Reading another entry evicts what reading the entry itself left in the
  // entries' buffer, so that opening it again has to read it again.
  EXPECT_EQ(book.Read("OEBPS/text/a-chapter-with-quite-a-long-name-0.xhtml"), "<html/>");
  EXPECT_EQ(book.archive.Find("no such file"), std::unexpected(ZipStatus::kNotFound));
  // With the directory's file closed, any read of the directory fails, and
  // opening the entry from its place still succeeds.
  book.directory.Close();
  const std::size_t between = book.storage.reads.size();
  std::array<char, bn::epub::kMaxBookPath> path{};
  std::size_t length = 0;
  EXPECT_EQ(BookFixture::ReadFrom(book.files.OpenAt(entry, path, length)), "<html/>");
  EXPECT_EQ(book.files.Status(), ZipStatus::kOk);
  const std::size_t byPlace = book.storage.reads.size() - between;
  EXPECT_EQ(std::string_view(path.data(), length), last);
  EXPECT_LE(byPlace, 2U);
  EXPECT_GT(byName, byPlace + 3);
}

TEST(ZipBookFiles, ReportsAFileItCannotOpenFromItsPlaceAndWhichFileItIs) {
  bn::test::ZipBuilder zip;
  zip.Add("a-name-of-twenty-two.x", BytesOf("p { margin: 0 }"));
  zip.Add("locked.xhtml", BytesOf("<html/>"), {.flags = 1});
  BookFixture book(zip.Finish());

  // For a path longer than there is room for, OpenAt() writes as much as
  // fits and opens no file.
  std::array<char, 10> little{};
  std::size_t length = 99;
  EXPECT_EQ(book.files.OpenAt(book.EntryOf("a-name-of-twenty-two.x"), little, length), nullptr);
  EXPECT_EQ(std::string_view(little.data(), length), "a-name-of-");
  EXPECT_EQ(book.files.Status(), ZipStatus::kUnsupported);
  // Exactly enough room for the path is enough.
  std::array<char, 22> exact{};
  EXPECT_NE(book.files.OpenAt(book.EntryOf("a-name-of-twenty-two.x"), exact, length), nullptr);
  EXPECT_EQ(length, 22U);

  // OpenAt() cannot open an entry that is marked as encrypted, but it still
  // reads the entry's path.
  std::array<char, bn::epub::kMaxBookPath> path{};
  EXPECT_EQ(book.files.OpenAt(book.EntryOf("locked.xhtml"), path, length), nullptr);
  EXPECT_EQ(std::string_view(path.data(), length), "locked.xhtml");
  EXPECT_EQ(book.files.Status(), ZipStatus::kUnsupported);

  // At a place where no entry starts, OpenAt() opens no file and reads
  // no path.
  bn::epub::ZipEntry nowhere = book.EntryOf("locked.xhtml");
  nowhere.headerOffset += 3;
  length = 99;
  EXPECT_EQ(book.files.OpenAt(nowhere, path, length), nullptr);
  EXPECT_EQ(length, 0U);
  EXPECT_EQ(book.files.Status(), ZipStatus::kDamaged);
  nowhere.headerOffset = 0x7FFFFFFF;
  EXPECT_EQ(book.files.OpenAt(nowhere, path, length), nullptr);
  EXPECT_EQ(length, 0U);
  // And the files still open as before.
  EXPECT_EQ(book.Read("a-name-of-twenty-two.x"), "p { margin: 0 }");
}

TEST(ZipBookFiles, OpensTheSheetsOfADocumentItOpenedFromItsPlace) {
  bn::test::ZipBuilder zip;
  zip.Add("OEBPS/css/fonts.css", BytesOf("body { font-family: serif }"));
  zip.Add("OEBPS/text/one.xhtml",
          BytesOf("<html><head><link rel='stylesheet' href='../css/book.css'/></head><body/></html>"),
          {.deflate = true});
  zip.Add("OEBPS/css/book.css", BytesOf("@import 'fonts.css'; p { text-indent: 1em }"), {.deflate = true});
  BookFixture book(zip.Finish());
  const bn::epub::ZipEntry one = book.EntryOf("OEBPS/text/one.xhtml");

  Bytes parserMemory(262144);
  bn::epub::XmlParser parser(parserMemory);
  bn::epub::CssReader reader;
  Bytes tableMemory(4096);
  bn::epub::CssRules rules(tableMemory);
  std::vector<char> names(bn::epub::DocumentSheets::kNamesBytes);
  Bytes style(bn::epub::DocumentSheets::kStyleBytes);
  bn::epub::DocumentSheets sheets(book.files, parser, reader, rules, names, style);
  sheets.BeginBook();
  // The document comes from the same ZipEntryReader that then opens its
  // sheets: DocumentSheets has read the document's head by the time it
  // opens the first sheet.
  std::array<char, bn::epub::kMaxBookPath> path{};
  std::size_t length = 0;
  bn::core::ByteSource* const document = book.files.OpenAt(one, path, length);
  ASSERT_NE(document, nullptr);
  ASSERT_EQ(sheets.Find(std::string_view(path.data(), length), *document), bn::epub::SheetsStatus::kOk);
  const std::span<const std::uint8_t> list = sheets.Sheets();
  ASSERT_EQ(list.size(), 2U);
  EXPECT_EQ(sheets.PathOf(list[0]), "OEBPS/css/fonts.css");
  EXPECT_EQ(sheets.PathOf(list[1]), "OEBPS/css/book.css");
  EXPECT_EQ(rules.Rules(), 2U);
}

TEST(ZipBookFiles, OpensADocumentAndItsSheetsByTheirPaths) {
  bn::test::ZipBuilder zip;
  zip.Add("OEBPS/css/fonts.css", BytesOf("body { font-family: serif }"));
  zip.Add("OEBPS/text/one.xhtml",
          BytesOf("<html><head><link rel='stylesheet' href='../css/book.css'/><link rel='stylesheet' "
                  "href='gone.css'/><style>p.first { text-indent: 0 }</style></head><body/></html>"),
          {.deflate = true});
  zip.Add("OEBPS/css/book.css", BytesOf("@import 'fonts.css'; p { text-indent: 1em }"), {.deflate = true});
  BookFixture book(zip.Finish());

  Bytes parserMemory(262144);
  bn::epub::XmlParser parser(parserMemory);
  bn::epub::CssReader reader;
  Bytes tableMemory(4096);
  bn::epub::CssRules rules(tableMemory);
  std::vector<char> names(bn::epub::DocumentSheets::kNamesBytes);
  Bytes style(bn::epub::DocumentSheets::kStyleBytes);
  bn::epub::DocumentSheets sheets(book.files, parser, reader, rules, names, style);
  sheets.BeginBook();
  ASSERT_EQ(sheets.Find("OEBPS/text/one.xhtml"), bn::epub::SheetsStatus::kOk);
  const std::span<const std::uint8_t> list = sheets.Sheets();
  ASSERT_EQ(list.size(), 3U);
  EXPECT_EQ(sheets.PathOf(list[0]), "OEBPS/css/fonts.css");
  EXPECT_EQ(sheets.PathOf(list[1]), "OEBPS/css/book.css");
  EXPECT_TRUE(sheets.HasOwnStyle());
  EXPECT_EQ(rules.Rules(), 3U);
  EXPECT_EQ(sheets.LeftOut(bn::epub::SheetLeftOut::kLinkNotInBook), 1U);
}

// A ZIP file of 3,000 pictures between a sheet and the document that links it,
// so that a search for either from the other's place examines most of the
// directory.
bn::test::ZipBuilder BookOfManyFiles() {
  bn::test::ZipBuilder zip;
  zip.Add("OEBPS/css/book.css", BytesOf("p { text-indent: 1em }"), {.deflate = true});
  for (int i = 0; i < 3'000; ++i) {
    zip.Add("OEBPS/images/picture-" + std::to_string(10'000 + i) + ".png", BytesOf("x"));
  }
  zip.Add("OEBPS/text/one.xhtml",
          BytesOf("<html><head><link rel='stylesheet' href='../css/book.css'/><link rel='stylesheet' "
                  "href='../css/gone.css'/></head><body/></html>"),
          {.deflate = true});
  return zip;
}

TEST(ZipBookFiles, FindsAFileAmongThousandsInStepsOfBoundedWork) {
  BookFixture book(BookOfManyFiles().Finish());
  // Opens the file at `path` a step at a time, and checks every step against
  // its bound: three reads of storage for the directory, and two for the
  // entry. Returns the steps it took.
  const auto open = [&](std::string_view path, bn::core::ByteSource*& source) {
    book.files.BeginOpen(path);
    EXPECT_EQ(book.files.Status(), ZipStatus::kMore);
    int steps = 0;
    bool more = true;
    while (more && steps < 10'000) {
      const std::size_t before = book.storage.reads.size();
      more = book.files.StepOpen(source);
      ++steps;
      EXPECT_LE(book.storage.reads.size() - before, 5U) << path << " step " << steps;
      EXPECT_EQ(book.files.Status() == ZipStatus::kMore, more);
      EXPECT_TRUE(!more || source == nullptr);
    }
    EXPECT_FALSE(more) << path;
    return steps;
  };

  bn::core::ByteSource* source = nullptr;
  // The last file, from the start of the directory: 3,001 records away.
  EXPECT_GE(open("OEBPS/text/one.xhtml", source), 3'000 / 16);
  ASSERT_NE(source, nullptr);
  EXPECT_EQ(book.files.Status(), ZipStatus::kOk);
  EXPECT_EQ(BookFixture::ReadFrom(source).substr(0, 12), "<html><head>");
  // The first file is the next record: the search wraps around to it.
  EXPECT_LE(open("OEBPS/css/book.css", source), 2);
  EXPECT_EQ(BookFixture::ReadFrom(source), "p { text-indent: 1em }");
  // A file that the book does not have costs a search of the whole directory.
  EXPECT_GE(open("OEBPS/css/gone.css", source), 3'000 / 16);
  EXPECT_EQ(source, nullptr);
  EXPECT_EQ(book.files.Status(), ZipStatus::kNotFound);

  // With no opening in progress, a step does nothing.
  const std::size_t reads = book.storage.reads.size();
  EXPECT_FALSE(book.files.StepOpen(source));
  EXPECT_EQ(source, nullptr);
  EXPECT_EQ(book.storage.reads.size(), reads);

  // BeginOpen() drops an opening that is still in progress. The file found
  // last is the furthest away for the next search.
  book.files.BeginOpen("OEBPS/css/gone.css");
  ASSERT_TRUE(book.files.StepOpen(source));
  EXPECT_GE(open("OEBPS/css/book.css", source), 3'000 / 16);
  EXPECT_EQ(BookFixture::ReadFrom(source), "p { text-indent: 1em }");
  // Open() does the same in one call.
  EXPECT_EQ(book.Read("OEBPS/css/book.css"), "p { text-indent: 1em }");
  EXPECT_EQ(book.Read("OEBPS/css/gone.css"), "(none)");
}

TEST(ZipBookFiles, KeepsEachStepOfFindingADocumentsSheetsWithinTheBound) {
  BookFixture book(BookOfManyFiles().Finish());
  Bytes parserMemory(262144);
  bn::epub::XmlParser parser(parserMemory);
  bn::epub::CssReader reader;
  Bytes tableMemory(4096);
  bn::epub::CssRules rules(tableMemory);
  std::vector<char> names(bn::epub::DocumentSheets::kNamesBytes);
  Bytes style(bn::epub::DocumentSheets::kStyleBytes);
  bn::epub::DocumentSheets sheets(book.files, parser, reader, rules, names, style);
  sheets.BeginBook();
  // The document, then a sheet that lies before it in the directory, then a
  // sheet that the book does not have: three searches of most of the
  // directory, of which no step reads more than five blocks from storage.
  sheets.Begin("OEBPS/text/one.xhtml");
  int steps = 0;
  bool more = true;
  while (more && steps < 10'000) {
    const std::size_t reads = book.storage.reads.size();
    more = sheets.Step();
    ++steps;
    ASSERT_LE(book.storage.reads.size() - reads, 5U) << "step " << steps;
  }
  ASSERT_FALSE(more);
  EXPECT_GE(steps, 2 * 3'000 / 16);
  ASSERT_EQ(sheets.Status(), bn::epub::SheetsStatus::kOk);
  const std::span<const std::uint8_t> list = sheets.Sheets();
  ASSERT_EQ(list.size(), 1U);
  EXPECT_EQ(sheets.PathOf(list[0]), "OEBPS/css/book.css");
  EXPECT_EQ(rules.Rules(), 1U);
  EXPECT_EQ(sheets.LeftOut(bn::epub::SheetLeftOut::kLinkNotInBook), 1U);
}

}  // namespace

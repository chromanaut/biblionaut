#include "checks/book_check.h"

#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <expected>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "books/trace_ids.h"
#include "check_fixture.h"
#include "core/block_file.h"
#include "core/checksum.h"
#include "core/inflate.h"
#include "core/metrics.h"
#include "epub/book_files.h"
#include "epub/css.h"
#include "epub/css_rules.h"
#include "epub/document_sheets.h"
#include "epub/package.h"
#include "epub/package_digest.h"
#include "epub/sheets_digest.h"
#include "epub/toc.h"
#include "epub/toc_digest.h"
#include "epub/xml.h"
#include "epub/xml_digest.h"
#include "epub/zip.h"
#include "storage_fakes.h"
#include "zip_builder.h"

namespace {

using bn::checks::BookCheck;
using bn::core::StorageStatus;
using bn::test::FakeStorage;
using bn::test::ZipBuilder;
using Bytes = std::vector<std::uint8_t>;
using State = bn::checks::BookCheck::State;

Bytes BytesOf(const std::string& text) { return {text.begin(), text.end()}; }

// Returns `size` bytes of text that compresses well.
Bytes Prose(std::size_t size, unsigned seed = 1) {
  static const std::array<std::string, 6> kWords = {"the ", "reader ", "turned ", "a ", "page ", "quietly.\n"};
  Bytes out;
  unsigned state = seed;
  while (out.size() < size) {
    state = (state * 1103515245U) + 12345U;
    const std::string& word = kWords.at((state >> 16U) % kWords.size());
    out.insert(out.end(), word.begin(), word.end());
  }
  out.resize(size);
  return out;
}

// Returns a chapter of XHTML that is exactly `size` bytes long.
Bytes Xhtml(std::size_t size, unsigned seed = 1) {
  const std::string open = "<html><body><p class=\"text\">";
  const std::string close = "</p></body></html>";
  Bytes out(open.begin(), open.end());
  const Bytes words = Prose(size - open.size() - close.size(), seed);
  out.insert(out.end(), words.begin(), words.end());
  out.insert(out.end(), close.begin(), close.end());
  return out;
}

// Returns the number and the checksum of the events that the parser finds in
// `documents`, parsed one after another.
std::pair<std::uint32_t, std::uint32_t> EventsOf(const std::vector<Bytes>& documents) {
  std::vector<std::uint8_t> memory(65'536);
  bn::epub::XmlParser parser(memory);
  bn::epub::XmlEventDigest digest;
  for (const Bytes& document : documents) {
    bn::core::MemoryByteSource source(document);
    (void)parser.Parse(source, digest);
    digest.EndDocument();
  }
  return {digest.Events(), digest.Checksum()};
}

std::string Hex8(std::uint32_t value) {
  std::array<char, 9> text{};
  std::snprintf(text.data(), text.size(), "%08x", static_cast<unsigned>(value));
  return text.data();
}

// A small book with five entries. The three compressed entries are XML.
struct Book {
  explicit Book(unsigned seed = 1) : xml{Xhtml(300, seed), Xhtml(30'000, seed + 1), Xhtml(9'000, seed + 2)} {
    ZipBuilder builder;
    builder.Add("mimetype", BytesOf("application/epub+zip"));
    builder.Add("META-INF/container.xml", xml[0], {.deflate = true});
    builder.Add("OEBPS/chapter1.xhtml", xml[1], {.deflate = true});
    builder.Add("OEBPS/chapter2.xhtml", xml[2], {.deflate = true, .descriptor = true});
    builder.Add("OEBPS/cover.jpg", Prose(5'000, seed + 3));
    file = builder.Finish();
    chapterData = builder.At(2).data;
    inflatedIn = builder.At(1).dataSize + builder.At(2).dataSize + builder.At(3).dataSize;
  }
  // The size of the entries in the file: the three compressed entries, and the
  // two that the file stores uncompressed.
  std::uint64_t BytesIn() const { return inflatedIn + 20 + 5'000; }
  static constexpr std::uint32_t kEntries = 5;
  static constexpr std::uint64_t kBytesOut = 20 + 300 + 30'000 + 9'000 + 5'000;
  static constexpr std::uint64_t kInflatedOut = 300 + 30'000 + 9'000;
  static constexpr std::uint32_t kXmlDocuments = 3;
  static constexpr std::uint64_t kXmlBytes = 300 + 30'000 + 9'000;
  std::vector<Bytes> xml;  // The XML documents, in the order of the file.
  Bytes file;
  std::size_t chapterData = 0;  // The offset of the first chapter's compressed bytes.
  std::uint64_t inflatedIn = 0;
};

using CheckFixture = bn::test::CheckFixture<BookCheck>;

// Returns how many reads of storage the ZIP file at `path` needs if the code
// reads it straight through, as `bn-zip check` does. That code reads each entry
// 4 KB at a time and then looks up its name, through two files with 4 KB
// buffers.
std::size_t ReadsOfAStraightCheck(FakeStorage& storage, const std::string& path) {
  const std::size_t before = storage.reads.size();
  std::array<std::uint8_t, 4096> directoryBuffer{};
  std::array<std::uint8_t, 4096> entriesBuffer{};
  bn::core::BlockFile directory(directoryBuffer);
  bn::core::BlockFile entries(entriesBuffer);
  EXPECT_EQ(directory.Open(storage, path, bn::core::OpenMode::kRead), StorageStatus::kOk);
  EXPECT_EQ(entries.Open(storage, path, bn::core::OpenMode::kRead), StorageStatus::kOk);
  bn::epub::ZipArchive archive;
  EXPECT_EQ(archive.Open(directory), bn::epub::ZipStatus::kOk);
  std::vector<std::uint8_t> window(bn::core::Inflater::kWindowBytes);
  bn::epub::ZipEntryReader reader(window);
  bn::epub::ZipArchive::Cursor cursor;
  std::array<char, 256> name{};
  std::array<std::uint8_t, 4096> part{};
  for (;;) {
    bn::epub::ZipEntry entry;
    if (archive.Next(cursor, entry, name) != bn::epub::ZipStatus::kOk) {
      break;
    }
    EXPECT_EQ(reader.Open(entries, entry), bn::epub::ZipStatus::kOk);
    while (reader.Read(part) > 0) {
    }
    EXPECT_TRUE(archive.Find(std::string_view(name.data(), entry.nameLength)).has_value());
  }
  return storage.reads.size() - before;
}

TEST(BookCheck, DoesNothingUntilItIsBegun) {
  CheckFixture fixture;
  fixture.storage.Put("/books/a.epub", Book().file);
  EXPECT_EQ(fixture.check->CurrentState(), State::kIdle);
  fixture.check->Tick();
  fixture.check->Tick();
  EXPECT_EQ(fixture.check->CurrentState(), State::kIdle);
  EXPECT_EQ(fixture.storage.opens, 0);
  EXPECT_EQ(fixture.storage.directoryOpens, 0);
  EXPECT_TRUE(fixture.Lines().empty());
}

TEST(BookCheck, ReadsEveryBookAndLogsWhatItFound) {
  CheckFixture fixture;
  const Book first(1);
  const Book second(50);
  fixture.storage.Put("/books/Alpha.epub", first.file);
  fixture.storage.Put("/books/Beta, Volume 2.EPUB", second.file);
  // Files in /books that are not books.
  fixture.storage.Put("/books/notes.txt", BytesOf("not a book"));
  fixture.storage.Put("/books/._Alpha.epub", BytesOf("what a computer left beside the real one"));
  fixture.storage.Put("/books/.epub", BytesOf("a name that is all ending"));
  fixture.storage.Put("/books/folder.epub/inside.txt", BytesOf("a directory, whatever it is called"));
  // A book outside /books.
  fixture.storage.Put("/elsewhere.epub", first.file);

  fixture.check->Begin();
  EXPECT_EQ(fixture.check->CurrentState(), State::kRunning);
  EXPECT_EQ(fixture.storage.opens, 0) << "nothing happens until a turn";
  fixture.RunToTheEnd();

  EXPECT_EQ(fixture.check->CurrentState(), State::kPassed) << fixture.AllLines();
  EXPECT_EQ(fixture.check->Books(), 2u);
  EXPECT_EQ(fixture.check->FailedBooks(), 0u);
  const BookCheck::Figures& totals = fixture.check->Totals();
  EXPECT_EQ(totals.entries, 2 * Book::kEntries);
  EXPECT_EQ(totals.failedEntries, 0u);
  EXPECT_EQ(totals.bytesOut, 2 * Book::kBytesOut);
  EXPECT_EQ(totals.bytesIn, first.BytesIn() + second.BytesIn());
  EXPECT_EQ(totals.inflatedOut, 2 * Book::kInflatedOut);
  EXPECT_EQ(totals.inflatedIn, first.inflatedIn + second.inflatedIn);

  // The check changed nothing and left nothing open.
  EXPECT_EQ(fixture.storage.changes, 0);
  EXPECT_EQ(fixture.storage.OpenCount(), 0);
  EXPECT_EQ(fixture.storage.ListedCount(), 0);

  const std::string all = fixture.AllLines();
  EXPECT_NE(all.find("book check: checksumming 262144 bytes in memory took "), std::string::npos) << all;
  EXPECT_NE(all.find("book 1: " + std::to_string(first.file.size()) + " bytes, /books/Alpha.epub\n"), std::string::npos)
      << all;
  EXPECT_NE(all.find("book 2: " + std::to_string(second.file.size()) + " bytes, /books/Beta, Volume 2.EPUB\n"),
            std::string::npos)
      << all;
  const std::string sizes = "5 entries, " + std::to_string(Book::kBytesOut) + " bytes read from " +
                            std::to_string(first.BytesIn()) + " in the file.";
  EXPECT_NE(all.find("book 1: ok. " + sizes + " Finding the directory took 1 read, "), std::string::npos) << all;
  EXPECT_NE(fixture.LineWith("book 1: card ").find(" bytes in ("), std::string::npos) << all;
  EXPECT_NE(all.find("book check: passed. 2 books, 10 entries, " + std::to_string(2 * Book::kBytesOut) +
                     " bytes read from " + std::to_string(first.BytesIn() + second.BytesIn()) + " in the files.\n"),
            std::string::npos)
      << all;
  EXPECT_NE(all.find("book check: card "), std::string::npos) << all;
  EXPECT_EQ(all.find("FAILED"), std::string::npos) << all;
  EXPECT_EQ(all.find("elsewhere"), std::string::npos) << all;

  EXPECT_EQ(fixture.Recorded(bn::reader::kSpanBookCheckBook), (std::vector<std::uint32_t>{1, 1}));
  std::array<char, 2048> metrics{};
  bn::core::DefaultMetrics().FormatLine(metrics);
  const std::string line(metrics.data());
  EXPECT_NE(line.find("book_check=1["), std::string::npos) << line;
  EXPECT_NE(line.find("book_check_books=2["), std::string::npos) << line;
}

TEST(BookCheck, RecordsTheWholeRunInTheTrace) {
  CheckFixture fixture;
  fixture.storage.Put("/books/a.epub", Book().file);
  fixture.check->Begin();
  fixture.RunToTheEnd();
  EXPECT_EQ(fixture.Recorded(bn::reader::kSpanBookCheck), std::vector<std::uint32_t>{1});
}

TEST(BookCheck, MakesTheSameReadsAsACheckOnTheDesktopAndCountsEveryRead) {
  CheckFixture fixture;
  // The book is big enough that its directory and its entries are in different
  // blocks.
  ZipBuilder builder;
  builder.Add("mimetype", BytesOf("application/epub+zip"));
  for (int chapter = 0; chapter < 40; ++chapter) {
    // Every other chapter is XML, which the parser parses to its end. The
    // parser stops at the first byte of the others. In both cases the check
    // reads the entry exactly as it would without a parser.
    const std::size_t size = 3'000 + (static_cast<std::size_t>(chapter) * 700);
    const auto seed = static_cast<unsigned>(chapter);
    builder.Add("OEBPS/text/chapter-" + std::to_string(chapter) + ".xhtml",
                chapter % 2 == 0 ? Xhtml(size, seed) : Prose(size, seed), {.deflate = chapter % 5 != 0});
  }
  fixture.storage.Put("/books/long.epub", builder.Finish());

  fixture.check->Begin();
  fixture.RunToTheEnd();
  ASSERT_EQ(fixture.check->CurrentState(), State::kPassed) << fixture.AllLines();
  const BookCheck::Figures totals = fixture.check->Totals();
  const std::size_t readsOfTheCheck = fixture.storage.reads.size();
  EXPECT_EQ(totals.reads + totals.packageReads + totals.tocReads + totals.placeReads, readsOfTheCheck)
      << "the check counts every read of storage: toward reading the book, its package or its table of "
         "contents, or seeking to places in it";
  EXPECT_GT(totals.reads, 20u);
  EXPECT_GT(totals.packageReads, 0u);
  std::uint64_t bytes = 0;
  for (const FakeStorage::ReadCall& call : fixture.storage.reads) {
    bytes += std::min<std::uint64_t>(call.size, fixture.storage.Contents("/books/long.epub").size() - call.offset);
  }
  EXPECT_EQ(totals.readBytes + totals.packageReadBytes + totals.placeReadBytes, bytes);

  // The reads match although the check reads the package first.
  EXPECT_EQ(ReadsOfAStraightCheck(fixture.storage, "/books/long.epub"), totals.reads);
}

// The default for RealBook's `ncx`: the constructor makes an NCX for the book's
// chapters.
const std::string kMadeNcx = "(made)";

// A book whose package names its chapters, its cover, and its table of
// contents. The NCX has an entry for all the chapters, and one below it for
// each chapter. `ncx` replaces the content of the NCX, unless it is kMadeNcx.
// If `nav` is not empty, the book also has an EPUB 3 nav with that content.
struct RealBook {
  explicit RealBook(const std::string& metadata =
                        "<dc:title>The Book</dc:title><dc:creator>A. Writer</dc:creator>"
                        "<dc:language>en</dc:language>",
                    int chapters = 3, const std::string& moreInTheSpine = "", const std::string& after = "",
                    const std::string& ncx = kMadeNcx, const std::string& nav = "") {
    std::string manifest =
        "<item id=\"ncx\" href=\"toc.ncx\" media-type=\"application/x-dtbncx+xml\"/>"
        "<item id=\"cover\" href=\"cover.jpg\" media-type=\"image/jpeg\"/>";
    if (!nav.empty()) {
      manifest += "<item id=\"nav\" href=\"nav.xhtml\" media-type=\"application/xhtml+xml\" properties=\"nav\"/>";
    }
    std::string spine;
    std::string points;
    ZipBuilder builder;
    builder.Add("mimetype", BytesOf("application/epub+zip"));
    builder.Add("META-INF/container.xml",
                BytesOf("<container><rootfiles><rootfile full-path=\"OEBPS/content.opf\" "
                        "media-type=\"application/oebps-package+xml\"/></rootfiles></container>"),
                {.deflate = true});
    for (int chapter = 0; chapter < chapters; ++chapter) {
      const std::string name = "chapter" + std::to_string(chapter) + ".xhtml";
      manifest +=
          "<item id=\"c" + std::to_string(chapter) + "\" href=\"" + name + "\" media-type=\"application/xhtml+xml\"/>";
      spine += "<itemref idref=\"c" + std::to_string(chapter) + "\"/>";
      points += "<navPoint><navLabel><text>Chapter " + std::to_string(chapter) + "</text></navLabel><content src=\"" +
                name + "#top\"/></navPoint>\n";
    }
    builder.Add("OEBPS/content.opf",
                BytesOf("<package><metadata xmlns:dc=\"http://purl.org/dc/elements/1.1/\">" + metadata +
                        "<meta name=\"cover\" content=\"cover\"/></metadata><manifest>" + manifest +
                        "</manifest><spine toc=\"ncx\">" + spine + moreInTheSpine + "</spine></package>" + after),
                {.deflate = true});
    builder.Add("OEBPS/toc.ncx",
                BytesOf(ncx != kMadeNcx ? ncx
                                        : "<ncx><navMap><navPoint><navLabel><text>The Chapters</text></navLabel>"
                                          "<content src=\"chapter0.xhtml\"/>\n" +
                                              points + "</navPoint></navMap></ncx>"),
                {.deflate = true});
    if (!nav.empty()) {
      builder.Add("OEBPS/nav.xhtml", BytesOf(nav), {.deflate = true});
    }
    // The package names the chapters past the tenth, but the file does not
    // contain them. Their names are enough to give the book that many chapters.
    for (int chapter = 0; chapter < std::min(chapters, 10); ++chapter) {
      builder.Add("OEBPS/chapter" + std::to_string(chapter) + ".xhtml",
                  Xhtml(4'000, static_cast<unsigned>(chapter) + 1), {.deflate = true});
    }
    builder.Add("OEBPS/cover.jpg", Prose(5'000, 77));
    file = builder.Finish();
  }
  Bytes file;
};

// The result and the cost of opening a book as an application does. The
// application opens the file twice with 4 KB buffers, finds the directory, and
// reads the package.
struct Opened {
  bn::epub::PackageStatus status = bn::epub::PackageStatus::kUnreadable;
  std::uint32_t checksum = 0;
  std::size_t memory = 0;
  std::size_t reads = 0;
  std::uint64_t readBytes = 0;
  // The result and the cost of the table of contents, which the application
  // reads next from the open book.
  bn::epub::TocStatus tocStatus = bn::epub::TocStatus::kNotStarted;
  bn::epub::TocKind tocKind = bn::epub::TocKind::kBest;
  std::uint32_t tocEntries = 0;
  std::uint32_t tocChecksum = 0;
  std::size_t tocReads = 0;
  std::uint64_t tocReadBytes = 0;
};
Opened OpenAsAReaderWould(FakeStorage& storage, const std::string& path) {
  Opened opened;
  const std::size_t before = storage.reads.size();
  std::array<std::uint8_t, 4096> directoryBuffer{};
  std::array<std::uint8_t, 4096> entriesBuffer{};
  bn::core::BlockFile directory(directoryBuffer);
  bn::core::BlockFile entries(entriesBuffer);
  EXPECT_EQ(directory.Open(storage, path, bn::core::OpenMode::kRead), StorageStatus::kOk);
  EXPECT_EQ(entries.Open(storage, path, bn::core::OpenMode::kRead), StorageStatus::kOk);
  bn::epub::ZipArchive archive;
  EXPECT_EQ(archive.Open(directory), bn::epub::ZipStatus::kOk);
  std::vector<std::uint8_t> window(bn::core::Inflater::kWindowBytes);
  bn::epub::ZipEntryReader reader(window);
  std::vector<std::uint8_t> xmlMemory(65'536);
  bn::epub::XmlParser xml(xmlMemory);
  std::vector<std::uint8_t> memory(262'144);
  bn::epub::Package package(memory);
  opened.status = package.Read(archive, entries, reader, xml);
  opened.memory = package.MemoryUsed();
  opened.reads = storage.reads.size() - before;
  const std::uint64_t size = storage.Contents(path).size();
  for (std::size_t i = before; i < storage.reads.size(); ++i) {
    opened.readBytes += std::min<std::uint64_t>(storage.reads[i].size, size - storage.reads[i].offset);
  }
  if (opened.status != bn::epub::PackageStatus::kOk) {
    return opened;
  }
  opened.checksum = bn::epub::PackageChecksum(package, archive).value_or(0);
  const std::size_t beforeToc = storage.reads.size();
  bn::epub::TocReader toc;
  bn::epub::TocDigest digest;
  opened.tocStatus = toc.Read(package, entries, reader, xml, digest);
  opened.tocKind = toc.Kind();
  opened.tocEntries = digest.Entries();
  opened.tocChecksum = digest.Checksum();
  opened.tocReads = storage.reads.size() - beforeToc;
  for (std::size_t i = beforeToc; i < storage.reads.size(); ++i) {
    opened.tocReadBytes += std::min<std::uint64_t>(storage.reads[i].size, size - storage.reads[i].offset);
  }
  return opened;
}

TEST(BookCheck, ReadsThePackageOfEveryBookAndLogsWhatItFound) {
  CheckFixture fixture;
  fixture.storage.Put("/books/a.epub", RealBook().file);
  fixture.storage.Put(
      "/books/b.epub",
      RealBook("<dc:title>Another, with\n  a longer   title</dc:title><dc:language>pt-BR</dc:language>", 7).file);
  fixture.check->Begin();
  fixture.RunToTheEnd();
  ASSERT_EQ(fixture.check->CurrentState(), State::kPassed) << fixture.AllLines();

  const Opened first = OpenAsAReaderWould(fixture.storage, "/books/a.epub");
  const Opened second = OpenAsAReaderWould(fixture.storage, "/books/b.epub");
  ASSERT_EQ(first.status, bn::epub::PackageStatus::kOk);
  ASSERT_EQ(second.status, bn::epub::PackageStatus::kOk);
  EXPECT_EQ(first.memory, (5u * 16) + (3u * 8));
  EXPECT_NE(first.checksum, second.checksum);

  const std::string all = fixture.AllLines();
  EXPECT_NE(all.find("book 1: package: title \"The Book\", author \"A. Writer\", language \"en\".\n"),
            std::string::npos)
      << all;
  EXPECT_NE(all.find("book 1: package: 5 files, 3 documents, cover jpeg, no nav, ncx; memory 104; checksum " +
                     Hex8(first.checksum) + ".\n"),
            std::string::npos)
      << all;
  EXPECT_NE(
      all.find(" ms for " + std::to_string(first.reads) + " reads of " + std::to_string(first.readBytes) + " bytes.\n"),
      std::string::npos)
      << all;
  EXPECT_NE(all.find("book 2: package: title \"Another, with a longer title\", no author, language \"pt-BR\".\n"),
            std::string::npos)
      << all;
  EXPECT_NE(all.find("book 2: package: 9 files, 7 documents, cover jpeg, no nav, ncx; memory " +
                     std::to_string(second.memory) + "; checksum " + Hex8(second.checksum) + ".\n"),
            std::string::npos)
      << all;
  EXPECT_LT(all.find("book 1: package: title"), all.find("book 1: ok. ")) << all;
  EXPECT_LT(all.find("book 1: ok. "), all.find("book 2: package: title")) << all;
  EXPECT_EQ(fixture.check->PackageChecksum(), second.checksum) << "of the book last read";

  const BookCheck::Figures& totals = fixture.check->Totals();
  EXPECT_EQ(totals.packagesRead, 2u);
  EXPECT_EQ(totals.packagesNotRead, 0u);
  EXPECT_EQ(totals.packageReads, first.reads + second.reads);
  EXPECT_EQ(totals.packageReadBytes, first.readBytes + second.readBytes);
  EXPECT_EQ(totals.packageMostMemory, second.memory);
  const std::string last = fixture.LineWith("book check: packages: ");
  EXPECT_TRUE(last.starts_with("book check: packages: 2 read; ")) << last;
  EXPECT_NE(last.find(" ms for " + std::to_string(first.reads + second.reads) + " reads of " +
                      std::to_string(first.readBytes + second.readBytes) + " bytes; the slowest book "),
            std::string::npos)
      << last;
  EXPECT_TRUE(last.ends_with(" ms; the most memory for one book " + std::to_string(second.memory) + ".")) << last;
  EXPECT_EQ(all.find("NOT READ"), std::string::npos) << all;

  // Reading the package does not change the figures for the book's entries.
  EXPECT_EQ(totals.entries, (4u + 3 + 1) + (4u + 7 + 1));
  EXPECT_EQ(totals.failedEntries, 0u);
}

TEST(BookCheck, CountsTheTimeOfReadingAPackageSeparately) {
  CheckFixture fixture;
  fixture.storage.Put("/books/a.epub", RealBook().file);
  fixture.storage.Put("/books/b.epub", RealBook("<dc:title>B</dc:title>", 10).file);
  fixture.check->Begin();
  fixture.RunToTheEnd();
  ASSERT_EQ(fixture.check->CurrentState(), State::kPassed);
  const BookCheck::Figures& totals = fixture.check->Totals();
  // Each read of the clock advances it 50 us. The storage meter reads the clock
  // before and after each call that it forwards.
  EXPECT_GT(totals.packageUs, totals.packageStorageUs);
  EXPECT_EQ(totals.packageUs % 50, 0u);
  EXPECT_GE(totals.packageStorageUs, std::uint64_t{50} * totals.packageReads);
  EXPECT_GT(totals.packageLongestUs, totals.packageUs / 2 - 1) << "of two books, the longer took at least half";
  EXPECT_LT(totals.packageLongestUs, totals.packageUs);

  // With a clock that advances five milliseconds at each read, the check needs
  // many turns for the package. The package's time is the sum of its steps.
  CheckFixture slow;
  slow.storage.Put("/books/a.epub", RealBook().file);
  slow.clock.step = 5'000;
  slow.check->Begin();
  slow.RunToTheEnd();
  ASSERT_EQ(slow.check->CurrentState(), State::kPassed);
  const BookCheck::Figures& slowTotals = slow.check->Totals();
  EXPECT_GT(slowTotals.packageUs, BookCheck::kSliceUs);
  EXPECT_EQ(slowTotals.packagesRead, 1u);
  // The line reports the whole time first and then storage's share. With one
  // book, the line for the run has the same times.
  ASSERT_GT(slowTotals.packageUs / 1000, slowTotals.packageStorageUs / 1000);
  const std::string cost = std::to_string(slowTotals.packageUs / 1000) + " ms: card " +
                           std::to_string(slowTotals.packageStorageUs / 1000) + " ms for " +
                           std::to_string(slowTotals.packageReads) + " reads of " +
                           std::to_string(slowTotals.packageReadBytes) + " bytes";
  const std::string all = slow.AllLines();
  EXPECT_NE(all.find("book 1: package: " + cost + ".\n"), std::string::npos) << all;
  EXPECT_NE(all.find("book check: packages: 1 read; " + cost + "; the slowest book " +
                     std::to_string(slowTotals.packageUs / 1000) + " ms; the most memory for one book 104.\n"),
            std::string::npos)
      << all;
}

TEST(BookCheck, ReadsAPackageAStepAtATimeAndLogsWhichStepTookLongest) {
  // The package file is tens of kilobytes long, and nearly all of the chapters
  // are missing from the ZIP file, so the search for them reads the whole
  // directory. With a clock that advances a millisecond at each read, the
  // package takes several turns. A turn may exceed its time by only one step.
  CheckFixture fixture;
  fixture.storage.Put("/books/long.epub", RealBook("<dc:title>Long</dc:title>", 400).file);
  fixture.clock.step = 1'000;
  fixture.check->Begin();
  int turns = 0;
  while (fixture.check->CurrentState() == State::kRunning && turns < 100'000) {
    const std::uint64_t before = fixture.clock.now;
    fixture.check->Tick();
    EXPECT_LT(fixture.clock.now - before, BookCheck::kSliceUs + 40'000) << turns;
    ++turns;
  }
  ASSERT_EQ(fixture.check->CurrentState(), State::kPassed) << fixture.AllLines();
  const BookCheck::Figures& totals = fixture.check->Totals();
  EXPECT_EQ(totals.packagesRead, 1u);
  EXPECT_GT(totals.packageUs, 3 * BookCheck::kSliceUs);
  EXPECT_NE(fixture.AllLines().find("package: 402 files, 400 documents, "), std::string::npos) << fixture.AllLines();

  // No step reads the clock forty times.
  EXPECT_GT(fixture.check->LongestStepUs(), 0u);
  EXPECT_LT(fixture.check->LongestStepUs(), 40'000u);
  const std::vector<std::string> lines = fixture.Lines();
  ASSERT_FALSE(lines.empty());
  EXPECT_EQ(lines.back(), "book check: the longest step: " + std::to_string(fixture.check->LongestStepUs()) + " us, " +
                              fixture.check->LongestStepName() + ".");
}

TEST(BookCheck, ClosesTheBookOnceItHasReadItsPackageAndTableOfContents) {
  CheckFixture fixture;
  fixture.storage.Put("/books/a.epub", RealBook().file);
  // Each read of the clock uses up a turn, so every turn is one step.
  fixture.clock.step = BookCheck::kSliceUs;
  fixture.check->Begin();
  int turns = 0;
  while (fixture.LineWith("book 1: package: ").empty() && turns < 1'000) {
    fixture.check->Tick();
    ++turns;
  }
  ASSERT_FALSE(fixture.LineWith("book 1: package: ").empty());
  // The check has read the package and keeps the book open for the table of
  // contents.
  EXPECT_EQ(fixture.storage.OpenCount(), 2);
  EXPECT_TRUE(fixture.LineWith("book 1: contents: ").empty());
  while (fixture.LineWith("book 1: contents: ").empty() && turns < 1'000) {
    fixture.check->Tick();
    ++turns;
  }
  ASSERT_FALSE(fixture.LineWith("book 1: contents: ").empty());
  // The check has read the table of contents and keeps the book open for the
  // places.
  EXPECT_EQ(fixture.storage.OpenCount(), 2);
  while (fixture.LineWith("book 1: places: ").empty() && turns < 1'000) {
    fixture.check->Tick();
    ++turns;
  }
  ASSERT_FALSE(fixture.LineWith("book 1: places: ").empty());
  ASSERT_EQ(fixture.check->CurrentState(), State::kRunning);
  // The check has read the places and has not begun to read the entries. It has
  // closed the book, and has only its listing of /books open.
  EXPECT_EQ(fixture.storage.OpenCount(), 0);
  EXPECT_EQ(fixture.storage.ListedCount(), 1);
  EXPECT_EQ(fixture.storage.opens, 2);
  EXPECT_TRUE(fixture.LineWith("book 1: ok. ").empty());
  fixture.RunToTheEnd();
  EXPECT_EQ(fixture.check->CurrentState(), State::kPassed);
  EXPECT_EQ(fixture.storage.opens, 4);

  // The check also closes a book whose package it cannot read, after it has
  // read the places.
  CheckFixture unread;
  unread.storage.Put("/books/a.epub", Book().file);
  unread.clock.step = BookCheck::kSliceUs;
  unread.check->Begin();
  turns = 0;
  while (unread.LineWith("book 1: places: ").empty() && turns < 1'000) {
    unread.check->Tick();
    ++turns;
  }
  ASSERT_FALSE(unread.LineWith("book 1: package: NOT READ").empty());
  ASSERT_FALSE(unread.LineWith("book 1: places: ").empty());
  EXPECT_TRUE(unread.LineWith("book 1: contents: ").empty());
  EXPECT_EQ(unread.check->CurrentState(), State::kRunning);
  EXPECT_EQ(unread.storage.OpenCount(), 0);
  EXPECT_EQ(unread.storage.opens, 2);

  // The check also closes a file that is not a ZIP file.
  CheckFixture other;
  other.storage.Put("/books/a.epub", Prose(5'000));
  other.clock.step = BookCheck::kSliceUs;
  other.check->Begin();
  turns = 0;
  while (other.storage.opens < 2 && turns < 1'000) {
    other.check->Tick();
    ++turns;
  }
  ASSERT_EQ(other.storage.opens, 2);
  EXPECT_EQ(other.check->CurrentState(), State::kRunning);
  EXPECT_EQ(other.storage.OpenCount(), 0);
}

TEST(BookCheck, ReportsAPackageItCannotReadAndStillReadsTheBook) {
  CheckFixture fixture;
  // The container.xml of this book is a page of text, which names no package.
  fixture.storage.Put("/books/a.epub", Book().file);
  // This book's package lists more files than the check has memory for.
  fixture.storage.Put("/books/b.epub", RealBook("<dc:title>Vast</dc:title>", 1'600).file);
  fixture.check->Begin();
  fixture.RunToTheEnd();
  EXPECT_EQ(fixture.check->CurrentState(), State::kPassed) << "a book passes if the check can read it";
  const std::string all = fixture.AllLines();
  const std::string line = fixture.LineWith("book 1: package: ");
  EXPECT_TRUE(line.starts_with("book 1: package: NOT READ: no container. ")) << all;
  EXPECT_TRUE(line.ends_with(" bytes.")) << line;
  EXPECT_NE(line.find(" ms: card "), std::string::npos) << line;
  EXPECT_NE(all.find("book 1: ok. 5 entries, "), std::string::npos) << all;
  EXPECT_TRUE(fixture.LineWith("book 2: package: ").starts_with("book 2: package: NOT READ: no memory. ")) << all;
  EXPECT_EQ(all.find("package: title"), std::string::npos) << all;
  EXPECT_EQ(fixture.check->PackageChecksum(), 0u);
  EXPECT_EQ(fixture.check->Totals().packagesRead, 0u);
  EXPECT_EQ(fixture.check->Totals().packagesNotRead, 2u);
  EXPECT_GT(fixture.check->Totals().packageReads, 0u);
  EXPECT_EQ(fixture.check->Totals().packageMostMemory, 0u);
  const std::string last = fixture.LineWith("book check: packages: ");
  EXPECT_TRUE(last.starts_with("book check: packages: 0 read; ")) << last;
  EXPECT_TRUE(last.ends_with(" ms; the most memory for one book 0. Not read: 2.")) << last;

  // If the check cannot read the second book's package, the first book's
  // package must not appear in its place.
  CheckFixture after;
  after.storage.Put("/books/a.epub", RealBook().file);
  after.storage.Put("/books/b.epub", Book().file);
  after.check->Begin();
  after.RunToTheEnd();
  EXPECT_EQ(after.check->CurrentState(), State::kPassed);
  EXPECT_EQ(after.check->Totals().packagesRead, 1u);
  EXPECT_EQ(after.check->Totals().packagesNotRead, 1u);
  EXPECT_EQ(after.check->PackageChecksum(), 0u);
  EXPECT_TRUE(after.LineWith("book check: packages: ").starts_with("book check: packages: 1 read; "))
      << after.AllLines();
  EXPECT_TRUE(after.LineWith("book check: packages: ").ends_with(" Not read: 1.")) << after.AllLines();
}

// Returns a nav for a RealBook with these items in its list.
std::string NavOf(const std::string& items) {
  return "<html xmlns:epub=\"http://www.idpf.org/2007/ops\"><body><nav epub:type=\"toc\"><ol>" + items +
         "</ol></nav></body></html>";
}

TEST(BookCheck, ReadsTheTableOfContentsOfEveryBookAndLogsWhatItFound) {
  CheckFixture fixture;
  // The second book also has a nav, which the check reads instead of the NCX.
  fixture.storage.Put("/books/a.epub", RealBook().file);
  fixture.storage.Put(
      "/books/b.epub",
      RealBook("<dc:title>B</dc:title>", 7, "", "", kMadeNcx,
               NavOf("<li><a href=\"chapter0.xhtml\">One</a></li><li><span>A heading</span><ol>"
                     "<li><a href=\"chapter1.xhtml#x\">Two</a><ol><li><a href=\"chapter6.xhtml\">Under</a></li></ol>"
                     "</li></ol></li>"))
          .file);
  fixture.check->Begin();
  fixture.RunToTheEnd();
  ASSERT_EQ(fixture.check->CurrentState(), State::kPassed) << fixture.AllLines();

  const Opened first = OpenAsAReaderWould(fixture.storage, "/books/a.epub");
  const Opened second = OpenAsAReaderWould(fixture.storage, "/books/b.epub");
  ASSERT_EQ(first.tocStatus, bn::epub::TocStatus::kOk);
  ASSERT_EQ(second.tocStatus, bn::epub::TocStatus::kOk);
  ASSERT_EQ(first.tocKind, bn::epub::TocKind::kNcx);
  ASSERT_EQ(second.tocKind, bn::epub::TocKind::kNav);
  ASSERT_EQ(first.tocEntries, 4u);
  ASSERT_EQ(second.tocEntries, 4u);

  // The line follows the package's lines and precedes the lines about the
  // entries.
  const std::string all = fixture.AllLines();
  const std::string one = fixture.LineWith("book 1: contents: ");
  EXPECT_TRUE(one.starts_with("book 1: contents: ncx, 4 entries, 2 levels; checksum " + Hex8(first.tocChecksum) + "; "))
      << all;
  EXPECT_TRUE(one.ends_with(" ms for " + std::to_string(first.tocReads) + " reads of " +
                            std::to_string(first.tocReadBytes) + " bytes."))
      << one;
  const std::string two = fixture.LineWith("book 2: contents: ");
  EXPECT_TRUE(
      two.starts_with("book 2: contents: nav, 4 entries, 3 levels; checksum " + Hex8(second.tocChecksum) + "; "))
      << all;
  EXPECT_TRUE(two.ends_with(" bytes. Entries with no document: 1.")) << two;
  EXPECT_LT(all.find("book 1: package: title"), all.find("book 1: contents: ")) << all;
  EXPECT_LT(all.find("book 1: contents: "), all.find("book 1: ok. ")) << all;
  EXPECT_EQ(fixture.check->TocChecksum(), second.tocChecksum) << "of the book last read";

  const BookCheck::Figures& totals = fixture.check->Totals();
  EXPECT_EQ(totals.tocsRead, 2u);
  EXPECT_EQ(totals.tocsNav, 1u);
  EXPECT_EQ(totals.tocsNone, 0u);
  EXPECT_EQ(totals.tocsNotRead, 0u);
  EXPECT_EQ(totals.tocEntries, 8u);
  EXPECT_EQ(totals.tocReads, first.tocReads + second.tocReads);
  EXPECT_EQ(totals.tocReadBytes, first.tocReadBytes + second.tocReadBytes);
  const std::string last = fixture.LineWith("book check: contents: ");
  EXPECT_TRUE(last.starts_with("book check: contents: 2 read (1 nav), 8 entries; ")) << last;
  EXPECT_NE(last.find(" ms for " + std::to_string(first.tocReads + second.tocReads) + " reads of " +
                      std::to_string(first.tocReadBytes + second.tocReadBytes) + " bytes; the slowest book "),
            std::string::npos)
      << last;
  EXPECT_TRUE(last.ends_with(" ms.")) << last;

  // The table of contents does not change the figures for the package or for
  // the book's entries.
  EXPECT_EQ(totals.packageReads, first.reads + second.reads);
  EXPECT_EQ(totals.reads + totals.packageReads + totals.tocReads + totals.stylesReads + totals.placeReads,
            fixture.storage.reads.size() - first.reads - first.tocReads - second.reads - second.tocReads)
      << "the check counts every read it made toward one of the five";
  EXPECT_EQ(totals.failedEntries, 0u);
}

// Returns a book whose table of contents has `entries` entries and needs many
// steps. The ZIP file stores the table of contents uncompressed, so reading it
// also needs reads of storage.
Bytes BookWithALongTableOfContents(int entries) {
  std::string points;
  for (int i = 0; i < entries; ++i) {
    points += "<navPoint><navLabel><text>Chapter " + std::to_string(i) +
              " of a long book</text></navLabel><content src=\"chapter" + std::to_string(i % 3) + ".xhtml#c" +
              std::to_string(i) + "\"/></navPoint>\n";
  }
  const std::string ncx = "<ncx><navMap>" + points + "</navMap></ncx>";
  ZipBuilder builder;
  builder.Add("META-INF/container.xml",
              BytesOf("<container><rootfiles><rootfile full-path=\"p.opf\"/></rootfiles></container>"));
  std::string manifest = "<item id=\"ncx\" href=\"toc.ncx\" media-type=\"application/x-dtbncx+xml\"/>";
  std::string spine;
  for (int i = 0; i < 3; ++i) {
    manifest += "<item id=\"c" + std::to_string(i) + "\" href=\"chapter" + std::to_string(i) +
                ".xhtml\" media-type=\"application/xhtml+xml\"/>";
    spine += "<itemref idref=\"c" + std::to_string(i) + "\"/>";
    builder.Add("chapter" + std::to_string(i) + ".xhtml", Xhtml(2'000, static_cast<unsigned>(i) + 1));
  }
  builder.Add("p.opf", BytesOf("<package><metadata/><manifest>" + manifest + "</manifest><spine>" + spine +
                               "</spine></package>"));
  builder.Add("toc.ncx", BytesOf(ncx));
  return builder.Finish();
}

TEST(BookCheck, ReadsATableOfContentsAPieceAtATimeAndCountsItsTimeSeparately) {
  // 800 entries make a table of contents of more than 80 KB.
  CheckFixture fixture;
  fixture.storage.Put("/books/long.epub", BookWithALongTableOfContents(800));
  // Each read of the clock advances it two milliseconds, so a turn has only a
  // few steps.
  fixture.clock.step = 2'000;
  fixture.check->Begin();
  int turnsWhileReadingIt = 0;
  int turns = 0;
  while (fixture.check->CurrentState() == State::kRunning && turns < 10'000) {
    const bool begun = !fixture.LineWith("book 1: package: ").empty();
    fixture.check->Tick();
    ++turns;
    if (begun && fixture.LineWith("book 1: contents: ").empty()) {
      ++turnsWhileReadingIt;
      EXPECT_EQ(fixture.storage.OpenCount(), 2) << "the book stays open from one turn to the next";
    }
  }
  ASSERT_EQ(fixture.check->CurrentState(), State::kPassed) << fixture.AllLines();
  EXPECT_GT(turnsWhileReadingIt, 10) << "about 80 pieces, a few a turn";

  const Opened opened = OpenAsAReaderWould(fixture.storage, "/books/long.epub");
  const BookCheck::Figures& totals = fixture.check->Totals();
  EXPECT_EQ(totals.tocEntries, 800u);
  EXPECT_EQ(fixture.check->TocChecksum(), opened.tocChecksum);
  EXPECT_EQ(totals.tocReads, opened.tocReads);
  EXPECT_GT(totals.tocReads, 15u);
  EXPECT_EQ(totals.tocReadBytes, opened.tocReadBytes);
  // The check counts storage's share of the time separately, and does not add
  // the time to the book's own.
  EXPECT_GT(totals.tocUs, totals.tocStorageUs);
  EXPECT_EQ(totals.tocUs % 2'000, 0u);
  EXPECT_GE(totals.tocStorageUs, std::uint64_t{2'000} * totals.tocReads);
  EXPECT_EQ(totals.tocLongestUs, totals.tocUs) << "of one book";
  const std::string line = fixture.LineWith("book 1: contents: ");
  EXPECT_NE(line.find("; " + std::to_string(totals.tocUs / 1000) + " ms: card " +
                      std::to_string(totals.tocStorageUs / 1000) + " ms for " + std::to_string(totals.tocReads) +
                      " reads of " + std::to_string(totals.tocReadBytes) + " bytes."),
            std::string::npos)
      << line;
  const std::string last = fixture.LineWith("book check: contents: ");
  EXPECT_TRUE(last.ends_with(" bytes; the slowest book " + std::to_string(totals.tocUs / 1000) + " ms.")) << last;
  EXPECT_EQ(totals.reads + totals.packageReads + totals.tocReads + totals.stylesReads + totals.placeReads,
            fixture.storage.reads.size() - opened.reads - opened.tocReads);
}

TEST(BookCheck, AddsUpTheTablesOfContentsOfAllTheBooks) {
  CheckFixture fixture;
  fixture.storage.Put("/books/a.epub", BookWithALongTableOfContents(600));
  fixture.storage.Put("/books/b.epub", BookWithALongTableOfContents(300));
  fixture.clock.step = 2'000;
  fixture.check->Begin();
  fixture.RunToTheEnd();
  ASSERT_EQ(fixture.check->CurrentState(), State::kPassed) << fixture.AllLines();
  const Opened first = OpenAsAReaderWould(fixture.storage, "/books/a.epub");
  const Opened second = OpenAsAReaderWould(fixture.storage, "/books/b.epub");
  ASSERT_GT(first.tocReads, second.tocReads);
  ASSERT_GT(second.tocReads, 3u);
  const BookCheck::Figures& totals = fixture.check->Totals();
  EXPECT_EQ(totals.tocsRead, 2u);
  EXPECT_EQ(totals.tocEntries, 900u);
  EXPECT_EQ(totals.tocReads, first.tocReads + second.tocReads);
  EXPECT_EQ(totals.tocReadBytes, first.tocReadBytes + second.tocReadBytes);
  // The longest time belongs to the longer table of contents: more than half of
  // the sum, but not all of it.
  EXPECT_GT(totals.tocLongestUs, totals.tocUs / 2);
  EXPECT_LT(totals.tocLongestUs, totals.tocUs);
  ASSERT_NE(totals.tocLongestUs / 1000, totals.tocUs / 1000);
  const std::string last = fixture.LineWith("book check: contents: ");
  EXPECT_TRUE(last.starts_with("book check: contents: 2 read (0 nav), 900 entries; " +
                               std::to_string(totals.tocUs / 1000) + " ms: card " +
                               std::to_string(totals.tocStorageUs / 1000) + " ms for " +
                               std::to_string(totals.tocReads) + " reads of " + std::to_string(totals.tocReadBytes) +
                               " bytes; the slowest book " + std::to_string(totals.tocLongestUs / 1000) + " ms."))
      << last;
}

TEST(BookCheck, ReportsABookWithNoTableOfContentsOrOneItCannotRead) {
  CheckFixture fixture;
  // The first book's NCX is not a table of contents. The second book has none,
  // and its package names a file that is not in the book. The third book's
  // table of contents is cut short after two entries. The check cannot read the
  // fourth book's package, so it does not look for a table of contents.
  fixture.storage.Put("/books/a.epub", RealBook("<dc:title>A</dc:title>", 2, "", "", "<ncx><head/></ncx>").file);
  ZipBuilder none;
  none.Add("META-INF/container.xml",
           BytesOf("<container><rootfiles><rootfile full-path=\"p.opf\"/></rootfiles></container>"));
  none.Add("p.opf", BytesOf("<package><metadata/><manifest><item id=\"c\" href=\"c.xhtml\"/>"
                            "<item id=\"ncx\" href=\"gone.ncx\" media-type=\"application/x-dtbncx+xml\"/></manifest>"
                            "<spine><itemref idref=\"c\"/></spine></package>"));
  none.Add("c.xhtml", Xhtml(1'000));
  fixture.storage.Put("/books/b.epub", none.Finish());
  fixture.storage.Put(
      "/books/c.epub",
      RealBook(
          "<dc:title>C</dc:title>", 2, "", "",
          "<ncx><navMap><navPoint><navLabel><text>One</text></navLabel><content src=\"chapter0.xhtml\"/></navPoint>"
          "<navPoint><navLabel><text>Two</text></navLabel><content src=\"gone.xhtml\"/></navPoint><navPoint>")
          .file);
  fixture.storage.Put("/books/d.epub", Book().file);
  fixture.check->Begin();
  fixture.RunToTheEnd();
  EXPECT_EQ(fixture.check->CurrentState(), State::kPassed) << "a book passes if the check can read it";

  const std::string all = fixture.AllLines();
  const std::string notRead = fixture.LineWith("book 1: contents: ");
  EXPECT_TRUE(notRead.starts_with("book 1: contents: NOT READ: not a table of contents. ")) << all;
  EXPECT_TRUE(notRead.ends_with(" bytes.")) << notRead;
  EXPECT_NE(notRead.find(" ms: card "), std::string::npos) << notRead;
  EXPECT_NE(all.find("book 2: contents: none.\n"), std::string::npos) << all;
  const std::string cut = fixture.LineWith("book 3: contents: ");
  EXPECT_TRUE(cut.starts_with("book 3: contents: ncx, 2 entries, 1 level; checksum ")) << all;
  EXPECT_TRUE(cut.ends_with(" bytes. Entries with no document: 1. Cut short.")) << cut;
  EXPECT_EQ(all.find("book 4: contents"), std::string::npos) << all;
  EXPECT_NE(all.find("book 4: package: NOT READ: "), std::string::npos) << all;
  EXPECT_EQ(fixture.check->TocChecksum(), 0u) << "the last book has none";

  const BookCheck::Figures& totals = fixture.check->Totals();
  EXPECT_EQ(totals.tocsRead, 1u);
  EXPECT_EQ(totals.tocsNav, 0u);
  EXPECT_EQ(totals.tocsNone, 1u);
  EXPECT_EQ(totals.tocsNotRead, 1u);
  EXPECT_EQ(totals.tocEntries, 2u);
  const std::string last = fixture.LineWith("book check: contents: ");
  EXPECT_TRUE(last.starts_with("book check: contents: 1 read (0 nav), 2 entries; ")) << last;
  EXPECT_TRUE(last.ends_with(" ms. No table of contents: 1. Not read: 1.")) << last;

  // The run also reports that its only book has no table of contents.
  CheckFixture only;
  ZipBuilder bare;
  bare.Add("META-INF/container.xml",
           BytesOf("<container><rootfiles><rootfile full-path=\"p.opf\"/></rootfiles></container>"));
  bare.Add("p.opf", BytesOf("<package><metadata/><manifest><item id=\"c\" href=\"c.xhtml\"/></manifest>"
                            "<spine><itemref idref=\"c\"/></spine></package>"));
  bare.Add("c.xhtml", Xhtml(1'000));
  only.storage.Put("/books/a.epub", bare.Finish());
  only.check->Begin();
  only.RunToTheEnd();
  EXPECT_TRUE(only.LineWith("book check: contents: ").starts_with("book check: contents: 0 read (0 nav), 0 entries; "))
      << only.AllLines();
  EXPECT_TRUE(only.LineWith("book check: contents: ").ends_with(" ms. No table of contents: 1.")) << only.AllLines();

  // If the check can read no package, the run logs no line about tables of
  // contents.
  CheckFixture without;
  without.storage.Put("/books/d.epub", Book().file);
  without.check->Begin();
  without.RunToTheEnd();
  EXPECT_EQ(without.AllLines().find("contents"), std::string::npos) << without.AllLines();
}

// Returns a page with `head` in its head.
Bytes Page(const std::string& head) {
  return BytesOf("<html xmlns=\"http://www.w3.org/1999/xhtml\"><head><title>A page</title>" + head +
                 "</head><body><p>Text.</p></body></html>");
}

std::string LinkTo(const std::string& href, const std::string& more = "") {
  return "<link rel=\"stylesheet\" type=\"text/css\" href=\"" + href + "\" " + more + "/>";
}

// A book whose documents use style sheets. Its spine is not in the order of its
// files: `three`, `one`, a document that the book lacks, and `two`. All three
// documents link `css/book.css`, which imports `css/fonts.css`. `one` also has
// its own rules and a link for another medium, and `three` links a sheet that
// the book lacks. The constructor puts `more` in the head of `two`. Pictures
// separate the sheets from the documents in the file, so moving from one to
// another needs a read of storage.
struct StyledBook {
  explicit StyledBook(const std::string& more = "") {
    ZipBuilder builder;
    builder.Add("mimetype", BytesOf("application/epub+zip"));
    builder.Add("META-INF/container.xml",
                BytesOf("<container><rootfiles><rootfile full-path=\"OEBPS/content.opf\" "
                        "media-type=\"application/oebps-package+xml\"/></rootfiles></container>"),
                {.deflate = true});
    const auto item = [](const std::string& id, const std::string& href) {
      return "<item id=\"" + id + "\" href=\"" + href + "\" media-type=\"application/xhtml+xml\"/>";
    };
    builder.Add("OEBPS/content.opf",
                BytesOf("<package><metadata xmlns:dc=\"http://purl.org/dc/elements/1.1/\">"
                        "<dc:title>Styled</dc:title></metadata><manifest>" +
                        item("one", "text/one.xhtml") + item("two", "text/two.xhtml") +
                        item("three", "text/three.xhtml") + item("gone", "text/gone.xhtml") +
                        "<item id=\"css\" href=\"css/book.css\" media-type=\"text/css\"/></manifest><spine>"
                        "<itemref idref=\"three\"/><itemref idref=\"one\"/><itemref idref=\"gone\"/>"
                        "<itemref idref=\"two\"/></spine></package>"),
                {.deflate = true});
    builder.Add("OEBPS/css/book.css", BytesOf("@import 'fonts.css'; p { text-indent: 1em } h1 { margin: 0 }"),
                {.deflate = true});
    builder.Add("OEBPS/css/fonts.css", BytesOf("body { font-family: serif }"));
    builder.Add("OEBPS/css/kindle.css", BytesOf("p { margin: 0 }"));
    builder.Add("OEBPS/images/first.jpg", Prose(9'000, 5));
    builder.Add("OEBPS/text/one.xhtml",
                Page(LinkTo("../css/book.css") + LinkTo("../css/kindle.css", "media=\"amzn-mobi\"") +
                     "<style>p.first { text-indent: 0 }</style>"),
                {.deflate = true});
    builder.Add("OEBPS/images/second.jpg", Prose(9'000, 6));
    builder.Add("OEBPS/text/two.xhtml", Page(LinkTo("../css/book.css") + more), {.deflate = true});
    builder.Add("OEBPS/text/three.xhtml", Page(LinkTo("../css/book.css") + LinkTo("gone.css")), {.deflate = true});
    file = builder.Finish();
  }
  // The checksum of the sheets that the documents use, from lines written by
  // hand in the format of epub/sheets_digest.h.
  static std::uint32_t Checksum() {
    const std::string lines =
        "D OEBPS/text/three.xhtml\nS OEBPS/css/fonts.css\nS OEBPS/css/book.css\nX link to a file not in the book 1\n"
        "D OEBPS/text/one.xhtml\nS OEBPS/css/fonts.css\nS OEBPS/css/book.css\nS <style>\n"
        "X link for another medium 1\n"
        "D OEBPS/text/two.xhtml\nS OEBPS/css/fonts.css\nS OEBPS/css/book.css\n";
    return bn::core::Crc32(BytesOf(lines));
  }
  Bytes file;
};

// The result and the cost of finding the sheets of every document of the spine
// straight through, as `bn-css sheets --spine` does. The tool opens the book
// twice, reads the package, and opens each document at the position that the
// package records.
struct Found {
  std::uint32_t checksum = 0;
  std::uint32_t documents = 0;
  std::uint64_t given = 0;
  std::size_t sheetsRead = 0;
  std::size_t tableBytes = 0;
  std::size_t namesBytes = 0;
  std::size_t reads = 0;
  std::uint64_t readBytes = 0;
};
Found FindSheetsAsAReaderWould(FakeStorage& storage, const std::string& path) {
  Found found;
  std::array<std::uint8_t, 4096> directoryBuffer{};
  std::array<std::uint8_t, 4096> entriesBuffer{};
  bn::core::BlockFile directory(directoryBuffer);
  bn::core::BlockFile entries(entriesBuffer);
  EXPECT_EQ(directory.Open(storage, path, bn::core::OpenMode::kRead), StorageStatus::kOk);
  EXPECT_EQ(entries.Open(storage, path, bn::core::OpenMode::kRead), StorageStatus::kOk);
  bn::epub::ZipArchive archive;
  EXPECT_EQ(archive.Open(directory), bn::epub::ZipStatus::kOk);
  std::vector<std::uint8_t> window(bn::core::Inflater::kWindowBytes);
  bn::epub::ZipEntryReader reader(window);
  std::vector<std::uint8_t> xmlMemory(65'536);
  bn::epub::XmlParser xml(xmlMemory);
  std::vector<std::uint8_t> memory(262'144);
  bn::epub::Package package(memory);
  EXPECT_EQ(package.Read(archive, entries, reader, xml), bn::epub::PackageStatus::kOk);
  // The check also computes the package's checksum and reads the table of
  // contents before it finds sheets. Those reads determine what the files'
  // buffers hold, and therefore which block the next step reads.
  EXPECT_TRUE(bn::epub::PackageChecksum(package, archive).has_value());
  bn::epub::TocReader toc;
  bn::epub::TocDigest tocDigest;
  (void)toc.Read(package, entries, reader, xml, tocDigest);

  const std::size_t before = storage.reads.size();
  std::vector<std::uint8_t> tableMemory(BookCheck::kTableBytes);
  bn::epub::CssRules rules(tableMemory);
  bn::epub::CssReader css;
  bn::epub::ZipBookFiles files(archive, entries, reader);
  std::vector<char> names(bn::epub::DocumentSheets::kNamesBytes);
  std::vector<std::uint8_t> style(bn::epub::DocumentSheets::kStyleBytes);
  bn::epub::DocumentSheets sheets(files, xml, css, rules, names, style);
  bn::epub::SheetsDigest digest;
  sheets.BeginBook();
  std::array<char, bn::epub::kMaxBookPath> name{};
  for (const bn::epub::SpineItem& item : package.Spine()) {
    if (!item.present) {
      continue;
    }
    const std::expected<bn::epub::ZipEntry, bn::epub::ZipStatus> entry = archive.ReadEntry(item.record);
    if (!entry) {
      ADD_FAILURE() << "a document's entry could not be read";
      return {};
    }
    const std::expected<std::size_t, bn::epub::ZipStatus> length = bn::epub::ReadZipEntryName(entries, *entry, name);
    if (!length) {
      ADD_FAILURE() << "a document's name could not be read";
      return {};
    }
    EXPECT_EQ(reader.Open(entries, *entry), bn::epub::ZipStatus::kOk);
    (void)sheets.Find(std::string_view(name.data(), *length), reader);
    digest.Add(std::string_view(name.data(), *length), sheets);
  }
  sheets.Begin({});
  found.checksum = digest.Checksum();
  found.documents = digest.Documents();
  found.given = digest.Given();
  found.sheetsRead = sheets.SheetsRead();
  found.tableBytes = rules.Bytes();
  found.namesBytes = sheets.NamesBytes();
  found.reads = storage.reads.size() - before;
  const std::uint64_t size = storage.Contents(path).size();
  for (std::size_t i = before; i < storage.reads.size(); ++i) {
    found.readBytes += std::min<std::uint64_t>(storage.reads[i].size, size - storage.reads[i].offset);
  }
  return found;
}

TEST(BookCheck, FindsTheSheetsOfEveryDocumentInTheSpineAndLogsWhatItFound) {
  CheckFixture fixture;
  fixture.storage.Put("/books/styled.epub", StyledBook().file);
  fixture.check->Begin();
  fixture.RunToTheEnd();
  ASSERT_EQ(fixture.check->CurrentState(), State::kPassed) << fixture.AllLines();
  ASSERT_TRUE(fixture.check->FindsStyles());

  // The digest lists the documents in reading order. Each document has the
  // imported sheet, then the sheet that imports it, and `one` has its own rules
  // last.
  EXPECT_EQ(fixture.check->StylesChecksum(), StyledBook::Checksum());
  const std::string first = fixture.LineWith("book 1: styles: 3 documents");
  EXPECT_EQ(first, "book 1: styles: 3 documents, 7 sheets given, 2 read, 1 with rules of its own; checksum " +
                       Hex8(StyledBook::Checksum()) + ". Not in the book: 1.")
      << fixture.AllLines();

  // The size of the table without the last document's own rules, and the cost
  // of finding the sheets alone.
  const BookCheck::Figures totals = fixture.check->Totals();
  const std::string second = fixture.LineWith("book 1: styles: table ");
  EXPECT_EQ(second, "book 1: styles: table " + std::to_string(totals.stylesTableBytes) + " bytes, 3 rules, names " +
                        std::to_string(totals.stylesNamesBytes) + " bytes; " + std::to_string(totals.stylesUs / 1000) +
                        " ms: card " + std::to_string(totals.stylesStorageUs / 1000) + " ms for " +
                        std::to_string(totals.stylesReads) + " reads of " + std::to_string(totals.stylesReadBytes) +
                        " bytes.")
      << fixture.AllLines();

  EXPECT_FALSE(fixture.LineWith("book 1: styles: left out 1: link for another medium.").empty()) << fixture.AllLines();
  EXPECT_FALSE(fixture.LineWith("book 1: styles: left out 1: link to a file not in the book.").empty());
  EXPECT_EQ(totals.stylesLeftOut[std::to_underlying(bn::epub::SheetLeftOut::kLinkMedia)], 1U);
  EXPECT_EQ(totals.stylesLeftOut[std::to_underlying(bn::epub::SheetLeftOut::kLinkNotInBook)], 1U);

  // The figures match a straight search, as the desktop tool makes it: the same
  // lists, the same memory, and the same reads.
  const Found found = FindSheetsAsAReaderWould(fixture.storage, "/books/styled.epub");
  EXPECT_EQ(fixture.check->StylesChecksum(), found.checksum);
  EXPECT_EQ(totals.stylesDocuments, found.documents);
  EXPECT_EQ(totals.stylesGiven, found.given);
  EXPECT_EQ(totals.stylesRead, found.sheetsRead);
  EXPECT_EQ(totals.stylesTableBytes, found.tableBytes);
  EXPECT_EQ(totals.stylesNamesBytes, found.namesBytes);
  EXPECT_EQ(totals.stylesReads, found.reads);
  EXPECT_EQ(totals.stylesReadBytes, found.readBytes);
  EXPECT_GT(totals.stylesReads, 0U);
  EXPECT_EQ(totals.stylesAbsent, 1U);
  EXPECT_EQ(totals.stylesUnopened, 0U);
  EXPECT_EQ(totals.stylesOwn, 1U);
  EXPECT_EQ(totals.stylesRules, 3U);
  EXPECT_EQ(totals.stylesRulesLeftOut, 0U);

  EXPECT_EQ(fixture.LineWith("book check: styles: 3 documents"),
            "book check: styles: 3 documents of 1 book, 7 sheets given, 2 read, 1 with rules of its own. "
            "Not in the book: 1.")
      << fixture.AllLines();
  const std::string cost = fixture.LineWith("book check: styles: " + std::to_string(totals.stylesUs / 1000) + " ms: ");
  EXPECT_TRUE(cost.ends_with(" bytes; the slowest book " + std::to_string(totals.stylesLongestUs / 1000) +
                             " ms; the most memory for one book: table " + std::to_string(totals.stylesTableBytes) +
                             " bytes, names " + std::to_string(totals.stylesNamesBytes) + " bytes."))
      << fixture.AllLines();
  EXPECT_FALSE(fixture.LineWith("book check: styles: left out 1: link for another medium.").empty());
  EXPECT_FALSE(fixture.LineWith("book check: styles: left out 1: link to a file not in the book.").empty());
}

TEST(BookCheck, CountsWhatFindingSheetsCostsSeparatelyAndAccountsForEveryRead) {
  CheckFixture fixture;
  fixture.storage.Put("/books/a-styled.epub", StyledBook().file);
  // The documents of the second book use no sheets.
  fixture.storage.Put("/books/plain.epub", RealBook().file);
  fixture.check->Begin();
  fixture.RunToTheEnd();
  ASSERT_EQ(fixture.check->CurrentState(), State::kPassed) << fixture.AllLines();
  const BookCheck::Figures totals = fixture.check->Totals();
  const std::size_t readsOfTheCheck = fixture.storage.reads.size();
  // The most memory for the table and the names is the first book's, although
  // the second book came later.
  const Found styled = FindSheetsAsAReaderWould(fixture.storage, "/books/a-styled.epub");
  EXPECT_EQ(totals.stylesTableBytes, styled.tableBytes);
  EXPECT_EQ(totals.stylesNamesBytes, styled.namesBytes);
  EXPECT_GT(styled.tableBytes, 2U);
  EXPECT_EQ(totals.reads + totals.packageReads + totals.tocReads + totals.stylesReads + totals.placeReads,
            readsOfTheCheck)
      << "the check counts every read it made toward one of the five";
  EXPECT_EQ(totals.stylesBooks, 2U);
  EXPECT_EQ(totals.stylesDocuments, 6U);
  EXPECT_EQ(totals.stylesGiven, 7U);
  EXPECT_GT(totals.stylesUs, totals.stylesStorageUs);
  EXPECT_GE(totals.stylesUs, totals.stylesLongestUs);
  // The plain book still has a checksum, of lines that name only its documents.
  const std::string plain = fixture.LineWith("book 2: styles: 3 documents, 0 sheets given, 0 read, 0 with rules");
  EXPECT_FALSE(plain.empty()) << fixture.AllLines();
  // An empty table uses two bytes.
  EXPECT_FALSE(fixture.LineWith("book 2: styles: table 2 bytes, 0 rules, names 0 bytes; ").empty())
      << fixture.AllLines();
  // The sheets do not change the line that counts the book's entries.
  EXPECT_FALSE(fixture.LineWith("book 1: ok. 11 entries").empty()) << fixture.AllLines();

  std::array<char, 1024> metrics{};
  bn::core::DefaultMetrics().FormatLine(metrics);
  EXPECT_NE(std::string(metrics.data()).find("css_table_bytes=" + std::to_string(totals.stylesTableBytes)),
            std::string::npos)
      << metrics.data();
}

TEST(BookCheck, ReportsHowManyRulesDidNotFitInTheTable) {
  // The sheet has more rules than the check's table can hold.
  std::string sheet;
  for (int rule = 0; rule < 1500; ++rule) {
    sheet += "p.c" + std::to_string(rule) + " { text-indent: " + std::to_string(rule) + "px }\n";
  }
  ZipBuilder builder;
  builder.Add("mimetype", BytesOf("application/epub+zip"));
  builder.Add("META-INF/container.xml",
              BytesOf("<container><rootfiles><rootfile full-path=\"content.opf\" "
                      "media-type=\"application/oebps-package+xml\"/></rootfiles></container>"));
  builder.Add("content.opf",
              BytesOf("<package><manifest><item id=\"a\" href=\"a.xhtml\" media-type=\"application/xhtml+xml\"/>"
                      "</manifest><spine><itemref idref=\"a\"/></spine></package>"));
  builder.Add("a.xhtml", Page(LinkTo("vast.css")));
  builder.Add("vast.css", BytesOf(sheet), {.deflate = true});
  CheckFixture fixture;
  fixture.storage.Put("/books/a.epub", builder.Finish());
  fixture.check->Begin();
  fixture.RunToTheEnd();
  ASSERT_EQ(fixture.check->CurrentState(), State::kPassed) << fixture.AllLines();
  const BookCheck::Figures totals = fixture.check->Totals();
  EXPECT_GT(totals.stylesRulesLeftOut, 100U);
  EXPECT_EQ(totals.stylesRules + totals.stylesRulesLeftOut, 1500U);
  EXPECT_LE(totals.stylesTableBytes, BookCheck::kTableBytes);
  EXPECT_GT(totals.stylesTableBytes, BookCheck::kTableBytes - 200);
  const std::string room = " Rules that did not fit in the table: " + std::to_string(totals.stylesRulesLeftOut) + ".";
  EXPECT_TRUE(fixture.LineWith("book 1: styles: 1 document, 1 sheet given, 1 read, ").ends_with(room))
      << fixture.AllLines();
  EXPECT_TRUE(fixture.LineWith("book check: styles: 1 document of 1 book, ").ends_with(room)) << fixture.AllLines();
  EXPECT_EQ(totals.stylesTableBytes, FindSheetsAsAReaderWould(fixture.storage, "/books/a.epub").tableBytes);
}

TEST(BookCheck, FindsSheetsAStepAtATime) {
  CheckFixture fixture;
  // The sheet needs many steps, and the clock makes each turn one step.
  std::string sheet;
  for (int rule = 0; rule < 400; ++rule) {
    sheet += "p.c" + std::to_string(rule) + " { text-indent: " + std::to_string(rule) + "px }\n";
  }
  ZipBuilder builder;
  builder.Add("mimetype", BytesOf("application/epub+zip"));
  builder.Add("META-INF/container.xml",
              BytesOf("<container><rootfiles><rootfile full-path=\"content.opf\" "
                      "media-type=\"application/oebps-package+xml\"/></rootfiles></container>"));
  builder.Add("content.opf",
              BytesOf("<package><manifest><item id=\"a\" href=\"a.xhtml\" media-type=\"application/xhtml+xml\"/>"
                      "</manifest><spine><itemref idref=\"a\"/></spine></package>"));
  builder.Add("a.xhtml", Page(LinkTo("long.css")));
  builder.Add("long.css", BytesOf(sheet));
  fixture.storage.Put("/books/a.epub", builder.Finish());
  fixture.clock.step = 30'000;
  fixture.check->Begin();
  const int turns = fixture.RunToTheEnd();
  ASSERT_EQ(fixture.check->CurrentState(), State::kPassed) << fixture.AllLines();
  // The sheet alone needs a step for each KB.
  EXPECT_GT(turns, static_cast<int>(sheet.size() / 1024));
  EXPECT_FALSE(fixture.LineWith("book 1: styles: 1 document, 1 sheet given, 1 read, 0 with rules").empty())
      << fixture.AllLines();
  EXPECT_EQ(fixture.check->Totals().stylesRules, 400U);
}

TEST(BookCheck, FindsNoSheetsInABriefRun) {
  CheckFixture fixture;
  fixture.check = std::make_unique<BookCheck>(fixture.storage, fixture.clock, fixture.stream, true);
  fixture.storage.Put("/books/styled.epub", StyledBook().file);
  fixture.check->Begin();
  fixture.RunToTheEnd();
  ASSERT_EQ(fixture.check->CurrentState(), State::kPassed) << fixture.AllLines();
  EXPECT_FALSE(fixture.check->FindsStyles());
  for (const std::string& line : fixture.Lines()) {
    EXPECT_EQ(line.find("styles"), std::string::npos) << line;
  }
  EXPECT_EQ(fixture.check->Totals().stylesBooks, 0U);
  EXPECT_EQ(fixture.check->Totals().stylesReads, 0U);
  EXPECT_EQ(fixture.check->StylesChecksum(), 0U);
}

TEST(BookCheck, DoesNotLookForSheetsInABookWithNoPackage) {
  CheckFixture fixture;
  fixture.storage.Put("/books/a.epub", Book().file);
  fixture.check->Begin();
  fixture.RunToTheEnd();
  ASSERT_EQ(fixture.check->CurrentState(), State::kPassed) << fixture.AllLines();
  for (const std::string& line : fixture.Lines()) {
    EXPECT_EQ(line.find("styles"), std::string::npos) << line;
  }
  EXPECT_EQ(fixture.check->Totals().stylesBooks, 0U);
}

TEST(BookCheck, ReportsADocumentOfTheSpineThatItCannotOpenOrThatIsNotXml) {
  CheckFixture fixture;
  // The head of `two` has an XML error that the parser does not repair, so the
  // check reads the head only up to the error.
  fixture.storage.Put("/books/styled.epub", StyledBook("<meta charset=\"utf-8\" charset=\"\"/>").file);
  // The second chapter of this book is marked as encrypted, so the check cannot
  // open it.
  ZipBuilder builder;
  builder.Add("mimetype", BytesOf("application/epub+zip"));
  builder.Add("META-INF/container.xml",
              BytesOf("<container><rootfiles><rootfile full-path=\"content.opf\" "
                      "media-type=\"application/oebps-package+xml\"/></rootfiles></container>"));
  builder.Add("content.opf",
              BytesOf("<package><manifest><item id=\"a\" href=\"a.xhtml\" media-type=\"application/xhtml+xml\"/>"
                      "<item id=\"b\" href=\"b.xhtml\" media-type=\"application/xhtml+xml\"/>"
                      "</manifest><spine><itemref idref=\"b\"/><itemref idref=\"a\"/></spine></package>"));
  builder.Add("a.xhtml", Page(LinkTo("a.css")), {.flags = 1});
  builder.Add("b.xhtml", Page(LinkTo("a.css")));
  builder.Add("a.css", BytesOf("p { margin: 0 }"));
  fixture.storage.Put("/books/odd.epub", builder.Finish());
  fixture.check->Begin();
  fixture.RunToTheEnd();

  // The book fails because of the encrypted entry, but the check still finds
  // the sheets of the other document.
  EXPECT_EQ(fixture.check->CurrentState(), State::kFailed) << fixture.AllLines();
  EXPECT_FALSE(
      fixture.LineWith("book 1: styles: 2 documents, 1 sheet given, 1 read, 0 with rules of their own; checksum ")
          .empty())
      << fixture.AllLines();
  EXPECT_TRUE(fixture.LineWith("book 1: styles: 2 documents").ends_with(". Not opened: 1.")) << fixture.AllLines();
  // The check must not give the encrypted document the sheets of the document
  // before it.
  const std::string lines = "D b.xhtml\nS a.css\nD a.xhtml\nN\n";
  EXPECT_NE(fixture.LineWith("book 1: styles: 2 documents").find(Hex8(bn::core::Crc32(BytesOf(lines)))),
            std::string::npos)
      << fixture.AllLines();
  // The check counts the partly read head for the second book, which contains
  // it.
  EXPECT_FALSE(fixture.LineWith("book 2: styles: left out 1: head read only in part.").empty()) << fixture.AllLines();
  EXPECT_FALSE(fixture
                   .LineWith("book check: styles: 5 documents of 2 books, 8 sheets given, 3 read, 1 with rules "
                             "of its own. Not opened: 1. Not in the book: 1.")
                   .empty())
      << fixture.AllLines();
}

TEST(BookCheck, CountsButDoesNotOpenADocumentWhoseNameIsTooLongToBeAPath) {
  // The code reads the name from the entry's own header, whose length field can
  // differ from the directory's. Here the header states 600 bytes, more than a
  // path in a book may have.
  CheckFixture fixture;
  ZipBuilder builder;
  builder.Add("mimetype", BytesOf("application/epub+zip"));
  builder.Add("META-INF/container.xml",
              BytesOf("<container><rootfiles><rootfile full-path=\"content.opf\" "
                      "media-type=\"application/oebps-package+xml\"/></rootfiles></container>"));
  builder.Add("content.opf",
              BytesOf("<package><manifest><item id=\"a\" href=\"a.xhtml\" media-type=\"application/xhtml+xml\"/>"
                      "<item id=\"b\" href=\"b.xhtml\" media-type=\"application/xhtml+xml\"/>"
                      "</manifest><spine><itemref idref=\"b\"/><itemref idref=\"a\"/></spine></package>"));
  builder.Add("a.xhtml", Page(LinkTo("a.css")));
  builder.Add("b.xhtml", Page(LinkTo("a.css")));
  builder.Add("a.css", BytesOf("p { margin: 0 }"));
  builder.Add("picture.jpg", Prose(2'000, 9));
  Bytes file = builder.Finish();
  const std::size_t header = builder.At(3).header;
  const std::uint32_t claimed = 600;
  file.at(header + 26) = static_cast<std::uint8_t>(claimed & 0xFFU);
  file.at(header + 27) = static_cast<std::uint8_t>(claimed >> 8U);
  fixture.storage.Put("/books/odd.epub", file);
  fixture.check->Begin();
  fixture.RunToTheEnd();

  // The checksum's line for the document holds the part of the name that fits
  // in a path: the 512 bytes after the header.
  const std::string first(file.begin() + static_cast<std::ptrdiff_t>(header + 30),
                          file.begin() + static_cast<std::ptrdiff_t>(header + 30 + 512));
  const std::string lines = "D b.xhtml\nS a.css\nD " + first + "\nN\n";
  EXPECT_EQ(fixture.check->StylesChecksum(), bn::core::Crc32(BytesOf(lines))) << fixture.AllLines();
  EXPECT_TRUE(fixture.LineWith("book 1: styles: 2 documents, 1 sheet given, 1 read, ").ends_with(". Not opened: 1."))
      << fixture.AllLines();
}

TEST(BookCheck, MeasuresABooksTableWithoutTheLastDocumentsOwnRules) {
  // The last document of the spine has its own rules. The table holds them
  // while the check finds that document's sheets, but not when the check
  // measures the table. The table then has three rules, as it does for the same
  // book without the document's own rules.
  CheckFixture fixture;
  fixture.storage.Put("/books/styled.epub", StyledBook("<style>h2 { margin: 0 } h3 { margin: 0 }</style>").file);
  CheckFixture without;
  without.storage.Put("/books/styled.epub", StyledBook().file);
  fixture.check->Begin();
  fixture.RunToTheEnd();
  without.check->Begin();
  without.RunToTheEnd();
  ASSERT_EQ(fixture.check->CurrentState(), State::kPassed) << fixture.AllLines();
  EXPECT_FALSE(
      fixture.LineWith("book 1: styles: 3 documents, 8 sheets given, 2 read, 2 with rules of their own").empty())
      << fixture.AllLines();
  EXPECT_EQ(fixture.check->Totals().stylesRules, 3U);
  EXPECT_EQ(fixture.check->Totals().stylesTableBytes, without.check->Totals().stylesTableBytes);
  EXPECT_EQ(fixture.check->Totals().stylesTableBytes,
            FindSheetsAsAReaderWould(fixture.storage, "/books/styled.epub").tableBytes);
}

TEST(BookCheck, ReportsWhatIsWrongWithAPackageItReads) {
  CheckFixture fixture;
  // The title is longer than the check shows, with a three-byte character at
  // the cut. The book also lacks one document, the manifest lacks two, and text
  // follows the end of the package.
  const std::string longTitle = std::string(79, 't') + "\xE2\x80\x94 and the rest of it";
  fixture.storage.Put("/books/a.epub", RealBook("<dc:title>" + longTitle + "</dc:title><dc:creator>" +
                                                    std::string(60, 'w') + "</dc:creator>",
                                                11, "<itemref idref=\"x\"/><itemref idref=\"y\"/>", "<oops>")
                                           .file);
  fixture.check->Begin();
  fixture.RunToTheEnd();
  ASSERT_EQ(fixture.check->CurrentState(), State::kPassed) << fixture.AllLines();
  const std::string all = fixture.AllLines();
  EXPECT_NE(all.find("book 1: package: title \"" + std::string(79, 't') + "...\", author \"" + std::string(40, 'w') +
                     "...\", no language.\n"),
            std::string::npos)
      << all;
  const std::string found = fixture.LineWith("book 1: package: 13 files, 11 documents, ");
  EXPECT_TRUE(found.ends_with(". Not in the book: 1. Not in the manifest: 2. Cut short.")) << all;
  // The checksum covers the whole title.
  EXPECT_EQ(fixture.check->PackageChecksum(), OpenAsAReaderWould(fixture.storage, "/books/a.epub").checksum);
  EXPECT_NE(found.find("checksum " + Hex8(fixture.check->PackageChecksum()) + "."), std::string::npos) << found;
}

TEST(BookCheck, ParsesTheXmlOfEveryBookAndLogsWhatItFound) {
  CheckFixture fixture;
  const Book first(1);
  const Book second(50);
  fixture.storage.Put("/books/a.epub", first.file);
  fixture.storage.Put("/books/b.epub", second.file);
  fixture.check->Begin();
  fixture.RunToTheEnd();
  ASSERT_EQ(fixture.check->CurrentState(), State::kPassed) << fixture.AllLines();

  const BookCheck::Figures& totals = fixture.check->Totals();
  EXPECT_EQ(totals.xmlDocuments, 2 * Book::kXmlDocuments);
  EXPECT_EQ(totals.xmlBytes, 2 * Book::kXmlBytes);
  EXPECT_EQ(totals.xmlNotXml, 0u);
  EXPECT_EQ(totals.xmlRefused, 0u);
  // The events match those of the same documents parsed alone, in the same
  // order.
  const auto [firstEvents, firstChecksum] = EventsOf(first.xml);
  const auto [secondEvents, secondChecksum] = EventsOf(second.xml);
  EXPECT_EQ(totals.xmlEvents, firstEvents + secondEvents);
  EXPECT_EQ(fixture.check->XmlChecksum(), secondChecksum) << "of the book last read";
  EXPECT_GT(firstEvents, 10u);
  EXPECT_GT(totals.xmlEventBytes, 2 * Book::kXmlBytes - 400)
      << "nearly all of it is text, and the check checksums the text";
  EXPECT_GT(totals.xmlMostMemory, 2'000u);
  EXPECT_LT(totals.xmlMostMemory, BookCheck::kXmlMemoryBytes);

  const std::string all = fixture.AllLines();
  EXPECT_NE(all.find("book 1: XML: 3 documents, 39300 bytes, " + std::to_string(firstEvents) + " events, checksum " +
                     Hex8(firstChecksum) + "; parsing "),
            std::string::npos)
      << all;
  EXPECT_NE(all.find("book 2: XML: 3 documents, 39300 bytes, " + std::to_string(secondEvents) + " events, checksum " +
                     Hex8(secondChecksum) + "; parsing "),
            std::string::npos)
      << all;
  const std::string line = fixture.LineWith("book 2: XML: ");
  EXPECT_NE(line.find(" KB/s); most memory "), std::string::npos) << line;
  EXPECT_TRUE(line.ends_with('.'));
  EXPECT_EQ(line.find("Not XML"), std::string::npos) << line;
  const std::string last = fixture.LineWith("book check: XML: ");
  EXPECT_NE(last.find("book check: XML: 6 documents, 78600 bytes, " + std::to_string(firstEvents + secondEvents) +
                      " events; parsing "),
            std::string::npos)
      << last;
  EXPECT_TRUE(last.ends_with(" KB/s); " + std::to_string(totals.xmlEventBytes) + " bytes of events checksummed."))
      << last;
  EXPECT_EQ(fixture.LineWith("book check: XML memory: "),
            "book check: XML memory: the most a document used " + std::to_string(totals.xmlMostMemory) +
                " bytes; documents over 8 KB: " + std::to_string(totals.xmlOver8K) + ", over 12 KB: " +
                std::to_string(totals.xmlOver12K) + ", over 16 KB: " + std::to_string(totals.xmlOver16K) + ".");

  std::array<char, 2048> metrics{};
  bn::core::DefaultMetrics().FormatLine(metrics);
  EXPECT_NE(std::string(metrics.data()).find("xml_kb_per_s="), std::string::npos) << metrics.data();
}

TEST(BookCheck, TreatsAFileAsXmlByTheEndOfItsName) {
  CheckFixture fixture;
  ZipBuilder builder;
  const Bytes document = Xhtml(500);
  for (const char* name : {"a.xhtml", "b.XHTML", "c.html", "d.htm", "e.xml", "f.opf", "g.ncx", "toc.NCX"}) {
    builder.Add(name, document, {.deflate = true});
  }
  for (const char* name : {"h.css", "i.jpg", "xhtml", "j.xhtml.bak", "mimetype"}) {
    builder.Add(name, document);
  }
  fixture.storage.Put("/books/a.epub", builder.Finish());
  fixture.check->Begin();
  fixture.RunToTheEnd();
  ASSERT_EQ(fixture.check->CurrentState(), State::kPassed) << fixture.AllLines();
  EXPECT_EQ(fixture.check->Totals().entries, 13u);
  EXPECT_EQ(fixture.check->Totals().xmlDocuments, 8u);
  EXPECT_EQ(fixture.check->Totals().xmlBytes, 8u * 500);
}

TEST(BookCheck, CountsWhatIsNotXmlAndStillReadsItToTheEnd) {
  CheckFixture fixture;
  // The parser stops in the first document near its start and in another near
  // its end, with a valid document between them.
  Bytes mismatched = BytesOf("<html><body><p>one</b>");
  const Bytes rest = Prose(20'000);
  mismatched.insert(mismatched.end(), rest.begin(), rest.end());
  Bytes unfinished = Xhtml(15'000);
  unfinished.resize(unfinished.size() - 10);
  const Bytes good = Xhtml(4'000, 7);
  const Bytes otherEncoding = BytesOf("<?xml version=\"1.0\" encoding=\"windows-1252\"?><a>caf\xE9</a>");
  ZipBuilder builder;
  builder.Add("mismatched.xhtml", mismatched, {.deflate = true});
  builder.Add("good.xhtml", good, {.deflate = true});
  builder.Add("unfinished.xhtml", unfinished);
  builder.Add("windows.xml", otherEncoding);
  fixture.storage.Put("/books/a.epub", builder.Finish());

  fixture.check->Begin();
  fixture.RunToTheEnd();
  // A file that is not XML does not fail the book.
  EXPECT_EQ(fixture.check->CurrentState(), State::kPassed) << fixture.AllLines();
  const BookCheck::Figures& totals = fixture.check->Totals();
  EXPECT_EQ(totals.entries, 4u);
  EXPECT_EQ(totals.failedEntries, 0u);
  EXPECT_EQ(totals.bytesOut, mismatched.size() + good.size() + unfinished.size() + otherEncoding.size())
      << "the check read out every byte";
  EXPECT_EQ(totals.xmlDocuments, 4u);
  EXPECT_EQ(totals.xmlNotXml, 3u);
  EXPECT_EQ(totals.xmlRefused, 0u);
  // The parser received the first document only up to the block with the
  // mistake, and all of the others.
  EXPECT_LE(totals.xmlBytes, 4'096u + good.size() + unfinished.size() + otherEncoding.size());
  EXPECT_GE(totals.xmlBytes, good.size() + unfinished.size() + otherEncoding.size());
  // The check counts the events before a mistake, as bn-xml does.
  const auto [events, checksum] = EventsOf({mismatched, good, unfinished, otherEncoding});
  EXPECT_EQ(totals.xmlEvents, events);
  EXPECT_EQ(fixture.check->XmlChecksum(), checksum);
  EXPECT_TRUE(fixture.LineWith("book 1: XML: 4 documents, ").ends_with(". Not XML: 3.")) << fixture.AllLines();
  EXPECT_NE(fixture.LineWith("book check: XML: 4 documents, ").find(" Not XML: 3."), std::string::npos)
      << fixture.AllLines();
}

TEST(BookCheck, CountsADocumentThatNeedsMoreMemoryThanTheParserHas) {
  CheckFixture fixture;
  // A name that is longer than all of the parser's memory, with more text after
  // it. The parser shortens a long value, but not a long name.
  std::string huge = "<html><" + std::string(2 * BookCheck::kXmlMemoryBytes, 'n') + "/>";
  huge += std::string(10'000, 'x') + "</html>";
  ZipBuilder builder;
  builder.Add("huge.xhtml", BytesOf(huge), {.deflate = true});
  builder.Add("good.xhtml", Xhtml(4'000), {.deflate = true});
  fixture.storage.Put("/books/a.epub", builder.Finish());

  fixture.check->Begin();
  fixture.RunToTheEnd();
  EXPECT_EQ(fixture.check->CurrentState(), State::kPassed) << fixture.AllLines();
  const BookCheck::Figures& totals = fixture.check->Totals();
  EXPECT_EQ(totals.failedEntries, 0u);
  EXPECT_EQ(totals.bytesOut, huge.size() + 4'000);
  EXPECT_EQ(totals.xmlDocuments, 2u);
  EXPECT_EQ(totals.xmlRefused, 1u);
  EXPECT_EQ(totals.xmlNotXml, 0u);
  // The long document used all the memory that it could get. The valid document
  // uses a few thousand bytes, and the exact number depends on the computer.
  EXPECT_GT(totals.xmlMostMemory, 16u * 1024);
  EXPECT_EQ(totals.xmlOver16K, 1u);
  EXPECT_GE(totals.xmlOver12K, 1u);
  EXPECT_GE(totals.xmlOver8K, totals.xmlOver12K);
  EXPECT_TRUE(fixture.LineWith("book 1: XML: 2 documents, ").ends_with(". Out of memory: 1.")) << fixture.AllLines();
  // The parser parsed the next document normally.
  const std::uint32_t events = EventsOf({Xhtml(4'000)}).first;
  EXPECT_EQ(totals.xmlEvents, events + 1) << "and the one event the long tag came after";
}

TEST(BookCheck, LogsHowManyTokensTheParserShortened) {
  // Two documents of one book each have an attribute that is too long for the
  // parser's memory. The other book has none.
  const std::string tooLong = "<html><p title=\"" + std::string(60'000, 'x') + "\">A word.</p></html>";
  CheckFixture fixture;
  ZipBuilder builder;
  builder.Add("one.xhtml", BytesOf(tooLong), {.deflate = true});
  builder.Add("two.xhtml", BytesOf(tooLong), {.deflate = true});
  fixture.storage.Put("/books/a.epub", builder.Finish());
  fixture.storage.Put("/books/b.epub", Book().file);
  fixture.check->Begin();
  fixture.RunToTheEnd();
  ASSERT_EQ(fixture.check->CurrentState(), State::kPassed) << fixture.AllLines();

  const std::string room = std::to_string(bn::epub::XmlParser::MostTokenBytesFor(BookCheck::kXmlMemoryBytes));
  EXPECT_EQ(fixture.check->Totals().xmlShortened, 2u);
  EXPECT_EQ(fixture.LineWith("book 1: XML: 2 tokens "),
            "book 1: XML: 2 tokens shortened to the " + room + " bytes that the parser's memory has room for.")
      << fixture.AllLines();
  EXPECT_EQ(fixture.LineWith("book 2: XML: 0 tokens"), "") << "a book with none has no line about them";
  EXPECT_EQ(fixture.LineWith("book check: XML: 2 tokens "),
            "book check: XML: 2 tokens shortened to the " + room + " bytes that the parser's memory has room for.")
      << fixture.AllLines();

  CheckFixture none;
  none.storage.Put("/books/b.epub", Book().file);
  none.check->Begin();
  none.RunToTheEnd();
  EXPECT_EQ(none.LineWith("shortened"), "") << "nor has a run with none";
}

TEST(BookCheck, CountsItsTimeInThreeParts) {
  CheckFixture fixture;
  fixture.storage.Put("/books/a.epub", Book().file);
  fixture.check->Begin();
  fixture.RunToTheEnd();
  ASSERT_EQ(fixture.check->CurrentState(), State::kPassed);
  const BookCheck::Figures& totals = fixture.check->Totals();
  // Each read of the clock advances it 50 us. The storage meter reads the clock
  // before and after each call that it forwards.
  EXPECT_GT(totals.storageUs, 0u);
  EXPECT_EQ(totals.storageUs % 50, 0u);
  EXPECT_GE(totals.storageUs, std::uint64_t{50} * totals.reads);
  EXPECT_GT(totals.inflateUs, 0u);
  EXPECT_GT(totals.xmlUs, 0u);
  EXPECT_EQ(totals.xmlUs % 50, 0u);
  EXPECT_GT(totals.workUs, totals.storageUs + totals.inflateUs + totals.xmlUs) << "the check also reads the directory";
  EXPECT_GT(fixture.check->ChecksumUs(), 0u);

  // This book has no compressed entries, so the check has no inflating to time.
  CheckFixture plain;
  ZipBuilder builder;
  builder.Add("mimetype", BytesOf("application/epub+zip"));
  builder.Add("OEBPS/cover.jpg", Prose(20'000));
  plain.storage.Put("/books/plain.epub", builder.Finish());
  plain.check->Begin();
  plain.RunToTheEnd();
  ASSERT_EQ(plain.check->CurrentState(), State::kPassed);
  EXPECT_EQ(plain.check->Totals().inflateUs, 0u);
  EXPECT_EQ(plain.check->Totals().inflatedOut, 0u);
  EXPECT_EQ(plain.check->Totals().inflatedIn, 0u);
  EXPECT_EQ(plain.check->Totals().bytesOut, 20'020u);
  // The book also has no XML, so the check logs no line about it.
  EXPECT_EQ(plain.check->Totals().xmlDocuments, 0u);
  EXPECT_EQ(plain.check->Totals().xmlUs, 0u);
  EXPECT_EQ(plain.AllLines().find("XML"), std::string::npos) << plain.AllLines();
}

TEST(BookCheck, ReportsHowLongOpeningABooksFileTookAndTheBooksPositionInItsFolder) {
  CheckFixture fixture;
  fixture.storage.Put("/books/a-note.txt", BytesOf("not a book"));
  fixture.storage.Put("/books/b.epub", Book().file);
  fixture.storage.Put("/books/more/c.epub", Book().file);
  fixture.storage.Put("/books/z.epub", Book().file);
  fixture.check->Begin();
  fixture.RunToTheEnd();
  ASSERT_EQ(fixture.check->CurrentState(), State::kPassed) << fixture.AllLines();
  // The check opens a book's file four times: twice to read the package and
  // twice to read the entries. Each read of the clock advances it 50 us, and
  // the meter reads the clock before and after an open. The position counts
  // every file and folder listed before the book.
  EXPECT_EQ(fixture.LineWith("book 1: opened"),
            "book 1: opened 4 times in 200 us, the longest 50 us; position 2 in the listing of its folder.");
  EXPECT_EQ(fixture.LineWith("book 2: opened"),
            "book 2: opened 4 times in 200 us, the longest 50 us; position 1 in the listing of its folder.");
  EXPECT_EQ(fixture.LineWith("book 3: opened"),
            "book 3: opened 4 times in 200 us, the longest 50 us; position 4 in the listing of its folder.");
  const BookCheck::Figures& totals = fixture.check->Totals();
  EXPECT_EQ(totals.opens, 12U);
  EXPECT_EQ(totals.openUs, 600U);
  EXPECT_EQ(totals.openLongestUs, 50U);
  EXPECT_EQ(fixture.LineWith("book check: files opened"),
            "book check: files opened 12 times in 0 ms; the longest 50 us.");
  // Storage's time also includes the opens.
  EXPECT_GE(totals.storageUs + totals.packageStorageUs, totals.openUs);
}

TEST(BookCheck, ReadsSixteenPlacesFarApartInABookOneAStepAndLogsWhatThatTook) {
  CheckFixture fixture;
  // One book has more than sixteen blocks, so each place is in its own block.
  // The other is smaller than a block.
  ZipBuilder builder;
  builder.Add("mimetype", BytesOf("application/epub+zip"));
  for (int chapter = 0; chapter < 20; ++chapter) {
    builder.Add("OEBPS/chapter-" + std::to_string(chapter) + ".xhtml", Prose(5'000, static_cast<unsigned>(chapter)),
                {.deflate = false});
  }
  const Bytes large = builder.Finish();
  ASSERT_GT(large.size(), std::size_t{16} * 4096);
  ZipBuilder little;
  little.Add("mimetype", BytesOf("application/epub+zip"));
  const Bytes small = little.Finish();
  ASSERT_LT(small.size(), 4096U);
  fixture.storage.Put("/books/a.epub", large);
  fixture.storage.Put("/books/b.epub", small);
  // Each read of the clock uses up a turn, so every turn is one step.
  fixture.clock.step = BookCheck::kSliceUs;
  fixture.check->Begin();
  int turns = 0;
  while (fixture.LineWith("book 1: package: NOT READ").empty() && turns < 1'000) {
    fixture.check->Tick();
    ++turns;
  }
  ASSERT_FALSE(fixture.LineWith("book 1: package: NOT READ").empty());
  // Until the check reports the places, each turn reads at most one block: the
  // block that contains the place, in this order.
  const std::size_t readsBefore = fixture.storage.reads.size();
  while (fixture.LineWith("book 1: places: ").empty() && turns < 1'000) {
    const std::size_t readsSoFar = fixture.storage.reads.size();
    fixture.check->Tick();
    EXPECT_LE(fixture.storage.reads.size() - readsSoFar, 1U) << turns;
    ++turns;
  }
  ASSERT_EQ(fixture.storage.reads.size() - readsBefore, BookCheck::kPlaces);
  const std::array<std::uint32_t, BookCheck::kPlaces> sixteenths = {0,  16, 8,  4, 12, 2, 14, 6,
                                                                    10, 1,  15, 7, 9,  3, 13, 5};
  const auto last = static_cast<std::uint64_t>(large.size() - 1);
  for (std::size_t i = 0; i < BookCheck::kPlaces; ++i) {
    const auto place = static_cast<std::uint32_t>((last * sixteenths.at(i)) / 16);
    EXPECT_EQ(fixture.storage.reads.at(readsBefore + i).offset, place - (place % 4096)) << i;
    EXPECT_EQ(fixture.storage.reads.at(readsBefore + i).size,
              std::min<std::size_t>(4096, large.size() - (place - (place % 4096))))
        << i;
  }
  EXPECT_EQ(fixture.storage.reads.at(readsBefore).offset, 0U) << "the first place is the file's start";
  EXPECT_EQ(fixture.storage.reads.at(readsBefore + 1).offset, last - (last % 4096)) << "and the second its end";
  // The clock advances by a whole turn at each read. The check reads the clock
  // before and after each place, and the meter reads it before and after the
  // read of storage.
  const std::string line = fixture.LineWith("book 1: places: ");
  const std::uint64_t one = std::uint64_t{3} * BookCheck::kSliceUs;
  EXPECT_EQ(line, "book 1: places: 16 far apart, 16 reads in " + std::to_string(16 * one) + " us, the slowest place " +
                      std::to_string(one) + " us.");

  fixture.clock.step = 50;
  fixture.RunToTheEnd();
  ASSERT_EQ(fixture.check->CurrentState(), State::kPassed) << fixture.AllLines();
  // Every place in the small book is in one block. That block may already be in
  // the file's buffer.
  const std::string second = fixture.LineWith("book 2: places: ");
  EXPECT_TRUE(second.starts_with("book 2: places: 16 far apart, 0 reads in ") ||
              second.starts_with("book 2: places: 16 far apart, 1 read in "))
      << second;
  const BookCheck::Figures& totals = fixture.check->Totals();
  EXPECT_GE(totals.placeReads, 16U);
  EXPECT_LE(totals.placeReads, 17U);
  EXPECT_GE(totals.placeReadBytes, std::uint64_t{15} * 4096);
  EXPECT_EQ(totals.placeLongestUs, one);
  const std::string all = fixture.LineWith("book check: places: ");
  EXPECT_TRUE(all.starts_with("book check: places: " + std::to_string(totals.placeReads) + " reads in ")) << all;
  EXPECT_TRUE(all.ends_with(" ms; the slowest place " + std::to_string(one) + " us.")) << all;
}

TEST(BookCheck, OpensEveryBookAndReadsNoneThroughInABriefRun) {
  CheckFixture fixture;
  fixture.check = std::make_unique<BookCheck>(fixture.storage, fixture.clock, fixture.stream, true);
  fixture.storage.Put("/books/a.epub", RealBook().file);
  fixture.storage.Put("/books/more/b.epub", Book().file);
  fixture.storage.Put("/books/c.epub", Prose(5'000));
  fixture.check->Begin();
  fixture.RunToTheEnd();
  // A brief check also fails for a file that is not a book.
  ASSERT_EQ(fixture.check->CurrentState(), State::kFailed) << fixture.AllLines();
  EXPECT_FALSE(fixture.LineWith("book 2: FAILED. The check cannot read it").empty()) << fixture.AllLines();

  // The check can read the package of book 1 but not of book 3. It opens each
  // book's file twice, reads the places, and closes it.
  const Opened opened = OpenAsAReaderWould(fixture.storage, "/books/a.epub");
  EXPECT_FALSE(fixture.LineWith("book 1: package: title ").empty()) << fixture.AllLines();
  EXPECT_FALSE(fixture.LineWith("book 1: contents: ").empty());
  EXPECT_FALSE(fixture.LineWith("book 1: places: 16 far apart, ").empty());
  EXPECT_EQ(fixture.LineWith("book 1: ok."), "book 1: ok. Not read through.");
  EXPECT_TRUE(fixture.LineWith("book 1: opened 2 times in ").ends_with("position 1 in the listing of its folder."))
      << fixture.LineWith("book 1: opened");
  EXPECT_FALSE(fixture.LineWith("book 3: package: NOT READ").empty());
  EXPECT_FALSE(fixture.LineWith("book 3: places: 16 far apart, ").empty());
  EXPECT_EQ(fixture.LineWith("book 3: ok."), "book 3: ok. Not read through.");

  // The check logs nothing about entries, bytes, or XML, and reads no entry.
  // Every read of storage is for the package, the table of contents, or a
  // place.
  for (const std::string& line : fixture.Lines()) {
    EXPECT_EQ(line.find(" bytes read from "), std::string::npos) << line;
    EXPECT_EQ(line.find("Finding the directory"), std::string::npos) << line;
    EXPECT_EQ(line.find("xml"), std::string::npos) << line;
    EXPECT_EQ(line.find("XML"), std::string::npos) << line;
  }
  const BookCheck::Figures& totals = fixture.check->Totals();
  EXPECT_EQ(totals.entries, 0U);
  EXPECT_EQ(totals.reads, 0U);
  EXPECT_EQ(totals.packagesRead, 1U);
  EXPECT_EQ(totals.tocsRead, 1U);
  EXPECT_EQ(totals.opens, 8U) << "each book twice, and the file that is not a book four times: it fails twice";
  EXPECT_GE(totals.packageReads, opened.reads);
  EXPECT_FALSE(fixture.LineWith("book check: FAILED. 1 of 3 books").empty()) << fixture.AllLines();
  EXPECT_FALSE(fixture.LineWith("book check: places: ").empty());
  EXPECT_FALSE(fixture.LineWith("book check: files opened 8 times in ").empty()) << fixture.AllLines();

  CheckFixture sound;
  sound.check = std::make_unique<BookCheck>(sound.storage, sound.clock, sound.stream, true);
  sound.storage.Put("/books/a.epub", RealBook().file);
  sound.storage.Put("/books/b.epub", RealBook().file);
  sound.check->Begin();
  sound.RunToTheEnd();
  EXPECT_EQ(sound.check->CurrentState(), State::kPassed) << sound.AllLines();
  EXPECT_EQ(sound.LineWith("book check: passed."), "book check: passed. 2 books opened, none read through.");
  EXPECT_EQ(sound.storage.OpenCount(), 0);
  EXPECT_EQ(sound.storage.opens, 4);
}

TEST(BookCheck, WorksForAShortWhileEachTurn) {
  CheckFixture fixture;
  fixture.storage.Put("/books/a.epub", Book().file);
  fixture.storage.Put("/books/b.epub", Book(9).file);
  // Each read of the clock advances it a millisecond, so a turn has only a few
  // steps.
  fixture.clock.step = 1'000;
  fixture.check->Begin();
  int turns = 0;
  while (fixture.check->CurrentState() == State::kRunning && turns < 10'000) {
    // The check can continue at once, so the loop does not need to pause.
    EXPECT_TRUE(fixture.check->WorkWaiting()) << turns;
    const std::uint64_t before = fixture.clock.now;
    fixture.check->Tick();
    const std::uint64_t took = fixture.clock.now - before;
    // A turn exceeds its time by at most one step. No step here reads the clock
    // more than forty times.
    EXPECT_LT(took, BookCheck::kSliceUs + 40'000) << turns;
    if (fixture.check->CurrentState() == State::kRunning) {
      EXPECT_GE(took, BookCheck::kSliceUs) << turns;
    }
    ++turns;
  }
  EXPECT_EQ(fixture.check->CurrentState(), State::kPassed);
  EXPECT_FALSE(fixture.check->WorkWaiting());
  EXPECT_GT(turns, 3);
  EXPECT_EQ(fixture.check->Totals().entries, 2 * Book::kEntries);

  // With a clock that does not advance, one turn finishes the whole run.
  CheckFixture still;
  still.storage.Put("/books/a.epub", Book().file);
  still.clock.step = 0;
  still.check->Begin();
  still.check->Tick();
  EXPECT_EQ(still.check->CurrentState(), State::kPassed);
  EXPECT_EQ(still.check->Totals().workUs, 0u);
  EXPECT_NE(still.LineWith("book 1: card ").find("(0 KB/s)"), std::string::npos) << still.AllLines();
}

TEST(BookCheck, LooksInTheTopDirectoryWhenBooksHasNoBook) {
  // /books does not exist.
  CheckFixture none;
  none.storage.Put("/top.epub", Book().file);
  none.storage.Put("/readme.txt", BytesOf("x"));
  none.check->Begin();
  none.RunToTheEnd();
  EXPECT_EQ(none.check->CurrentState(), State::kPassed) << none.AllLines();
  EXPECT_EQ(none.check->Books(), 1u);
  EXPECT_NE(none.AllLines().find("book check: there is no /books. Looking in the top directory.\n"), std::string::npos);
  EXPECT_NE(none.AllLines().find(" bytes, /top.epub\n"), std::string::npos) << none.AllLines();

  // /books contains no book.
  CheckFixture empty;
  empty.storage.Put("/books/readme.txt", BytesOf("x"));
  empty.storage.Put("/top.epub", Book().file);
  empty.check->Begin();
  empty.RunToTheEnd();
  EXPECT_EQ(empty.check->CurrentState(), State::kPassed) << empty.AllLines();
  EXPECT_NE(empty.AllLines().find("book check: no book in /books. Looking in the top directory.\n"), std::string::npos);
  EXPECT_EQ(empty.check->Books(), 1u);

  // /books contains a book, so the check does not look in the top directory.
  CheckFixture both;
  both.storage.Put("/books/a.epub", Book().file);
  both.storage.Put("/top.epub", BytesOf("not even a ZIP file"));
  both.check->Begin();
  both.RunToTheEnd();
  EXPECT_EQ(both.check->CurrentState(), State::kPassed) << both.AllLines();
  EXPECT_EQ(both.check->Books(), 1u);
  EXPECT_EQ(both.storage.directoryOpens, 1);
}

TEST(BookCheck, LooksInFoldersOneLevelDownAndNoFurther) {
  CheckFixture fixture;
  fixture.storage.Put("/books/Solo.epub", Book(1).file);
  fixture.storage.Put("/books/Series One/1 First.epub", Book(2).file);
  fixture.storage.Put("/books/Series One/2 Second.epub", Book(3).file);
  fixture.storage.Put("/books/Series One/cover.jpg", BytesOf("not a book"));
  fixture.storage.Put("/books/Series Two/Only.epub", Book(4).file);
  // The check skips a folder inside a folder, a folder whose name begins with a
  // dot, and a folder whose name leaves no space for a book's name.
  fixture.storage.Put("/books/Series One/extras/Deeper.epub", Book(5).file);
  fixture.storage.Put("/books/.cache/Hidden.epub", Book(6).file);
  fixture.storage.Put("/books/" + std::string(243, 'f') + "/a.epub", Book(7).file);
  // The check skips a file whose name begins with a dot, such as the `._` files
  // that a Mac writes.
  fixture.storage.Put("/books/._Solo.epub", BytesOf("Mac's notes on Solo.epub"));
  fixture.storage.Put("/books/Series One/._1 First.epub", BytesOf("Mac's notes"));

  fixture.check->Begin();
  fixture.RunToTheEnd();
  EXPECT_EQ(fixture.check->CurrentState(), State::kPassed) << fixture.AllLines();
  EXPECT_EQ(fixture.check->Books(), 4u);
  EXPECT_EQ(fixture.check->Totals().entries, 4 * Book::kEntries);
  EXPECT_EQ(fixture.storage.directoryOpens, 3) << "/books and the two series";
  const std::string all = fixture.AllLines();
  for (const char* path : {"/books/Solo.epub", "/books/Series One/1 First.epub", "/books/Series One/2 Second.epub",
                           "/books/Series Two/Only.epub"}) {
    EXPECT_NE(all.find(std::string(" bytes, ") + path + "\n"), std::string::npos) << path << "\n" << all;
  }
  EXPECT_EQ(all.find("Deeper"), std::string::npos) << all;
  EXPECT_EQ(all.find("Hidden"), std::string::npos) << all;
  EXPECT_NE(all.find("book check: skipped 1 folder inside a folder: the check looks only one level down.\n"),
            std::string::npos)
      << all;
  EXPECT_EQ(fixture.storage.OpenCount(), 0);
  EXPECT_EQ(fixture.storage.ListedCount(), 0);

  // The same applies to the top directory if /books does not exist.
  CheckFixture top;
  top.storage.Put("/Top.epub", Book(1).file);
  top.storage.Put("/Series/1.epub", Book(2).file);
  top.storage.Put("/Series/more/2.epub", Book(3).file);
  top.check->Begin();
  top.RunToTheEnd();
  EXPECT_EQ(top.check->CurrentState(), State::kPassed) << top.AllLines();
  EXPECT_EQ(top.check->Books(), 2u);
  EXPECT_NE(top.AllLines().find(" bytes, /Series/1.epub\n"), std::string::npos) << top.AllLines();
  EXPECT_NE(top.AllLines().find(" bytes, /Top.epub\n"), std::string::npos) << top.AllLines();
}

TEST(BookCheck, ReportsAFolderThatCannotBeListed) {
  CheckFixture fixture;
  fixture.storage.Put("/books/Series/1.epub", Book().file);
  fixture.storage.Put("/other", BytesOf("x"));
  // The test holds open all but one of the files that storage allows. While the
  // check lists /books, it therefore cannot also list the folder in /books.
  std::array<bn::core::FileHandle, bn::core::Storage::kMaxOpen - 1> held{};
  for (bn::core::FileHandle& file : held) {
    file = fixture.storage.Open("/other", bn::core::OpenMode::kRead).value_or(bn::core::kNoFile);
    ASSERT_NE(file, bn::core::kNoFile);
  }
  fixture.check->Begin();
  fixture.RunToTheEnd();
  EXPECT_EQ(fixture.check->CurrentState(), State::kFailed);
  EXPECT_NE(fixture.AllLines().find("book check: FAILED. The check cannot list /books/Series: too many open"),
            std::string::npos)
      << fixture.AllLines();
  EXPECT_EQ(fixture.storage.ListedCount(), 0);
  EXPECT_EQ(fixture.storage.OpenCount(), static_cast<int>(held.size())) << "only the held files are still open";
}

TEST(BookCheck, FailsWhenThereIsNoBookAnywhere) {
  CheckFixture fixture;
  fixture.storage.Put("/books/readme.txt", BytesOf("x"));
  fixture.storage.Put("/notes.txt", BytesOf("x"));
  fixture.check->Begin();
  fixture.RunToTheEnd();
  EXPECT_EQ(fixture.check->CurrentState(), State::kFailed);
  EXPECT_EQ(fixture.check->Books(), 0u);
  EXPECT_NE(fixture.AllLines().find("book check: FAILED. No book found"), std::string::npos) << fixture.AllLines();
  EXPECT_EQ(fixture.Recorded(bn::reader::kSpanBookCheck), std::vector<std::uint32_t>{0});
  EXPECT_EQ(fixture.storage.ListedCount(), 0);
}

TEST(BookCheck, SkipsABookWhosePathWouldBeTooLong) {
  CheckFixture fixture;
  // "/books/" and 249 bytes make 256, one more than a path may have.
  const std::string tooLong = std::string(244, 'n') + ".epub";
  const std::string longest = std::string(243, 'n') + ".epub";
  fixture.storage.Put("/books/" + tooLong, Book().file);
  fixture.storage.Put("/books/" + longest, Book().file);
  fixture.check->Begin();
  fixture.RunToTheEnd();
  EXPECT_EQ(fixture.check->CurrentState(), State::kPassed) << fixture.AllLines();
  EXPECT_EQ(fixture.check->Books(), 1u);
  // The check cuts the line that names the book at the greatest length that a
  // line may have.
  EXPECT_EQ(fixture.LineWith("book 1: " + std::to_string(Book().file.size()) + " bytes, /books/nnn").size(),
            bn::core::kMaxTextLength);
}

TEST(BookCheck, ReportsWhichBookItCannotReadAndGoesOnToTheNext) {
  CheckFixture fixture;
  fixture.storage.Put("/books/a-not-a-zip.epub", Prose(5'000));
  fixture.storage.Put("/books/b-empty.epub", {});
  Bytes cut = Book().file;
  cut.resize(cut.size() - 30);
  fixture.storage.Put("/books/c-cut-short.epub", cut);
  fixture.storage.Put("/books/d-good.epub", Book().file);

  fixture.check->Begin();
  fixture.RunToTheEnd();
  EXPECT_EQ(fixture.check->CurrentState(), State::kFailed);
  EXPECT_EQ(fixture.check->Books(), 4u);
  EXPECT_EQ(fixture.check->FailedBooks(), 3u);
  EXPECT_EQ(fixture.check->Totals().entries, Book::kEntries) << "the check still read the good one";
  const std::string all = fixture.AllLines();
  EXPECT_NE(all.find("book 1: FAILED. The check cannot read it: not a zip file\n"), std::string::npos) << all;
  EXPECT_NE(all.find("book 2: FAILED. The check cannot read it: not a zip file\n"), std::string::npos) << all;
  EXPECT_NE(all.find("book 3: FAILED. The check cannot read it: "), std::string::npos) << all;
  EXPECT_NE(all.find("book 4: ok. 5 entries"), std::string::npos) << all;
  EXPECT_NE(all.find("book check: FAILED. 3 of 4 books, 5 entries, "), std::string::npos) << all;
  // The check looked for a package only in the one file that it could open.
  EXPECT_EQ(all.find("book 1: package"), std::string::npos) << all;
  EXPECT_EQ(all.find("book 3: package"), std::string::npos) << all;
  EXPECT_NE(all.find("book 4: package: NOT READ: no container. "), std::string::npos) << all;
  EXPECT_EQ(fixture.check->Totals().packagesNotRead, 1u);
  EXPECT_EQ(fixture.Recorded(bn::reader::kSpanBookCheckBook), (std::vector<std::uint32_t>{0, 0, 0, 1}));
  EXPECT_EQ(fixture.storage.OpenCount(), 0);
  EXPECT_EQ(fixture.storage.ListedCount(), 0);

  std::array<char, 2048> metrics{};
  bn::core::DefaultMetrics().FormatLine(metrics);
  EXPECT_NE(std::string(metrics.data()).find("book_check=0["), std::string::npos) << metrics.data();
}

TEST(BookCheck, CountsInTheTotalsWhatItDidWithABookThatItCouldNotReadThrough) {
  // The file is not a ZIP file. The check opens it twice for the package and
  // twice for the entries, and reads no entry.
  CheckFixture fixture;
  fixture.storage.Put("/books/a-not-a-zip.epub", Prose(5'000));
  fixture.check->Begin();
  fixture.RunToTheEnd();
  EXPECT_EQ(fixture.check->FailedBooks(), 1U);
  EXPECT_EQ(fixture.storage.opens, 4);
  EXPECT_EQ(fixture.check->Totals().opens, 4U);
  EXPECT_GT(fixture.check->Totals().openUs, 0U);
  EXPECT_GT(fixture.check->Totals().openLongestUs, 0U);
  EXPECT_EQ(fixture.check->Totals().reads, 0U);
  EXPECT_NE(fixture.LineWith("book check: files opened 4 times in "), "") << fixture.AllLines();

  // The card fails after the check has read the package, and before it opens
  // the book again.
  CheckFixture stops;
  stops.storage.Put("/books/a.epub", RealBook().file);
  stops.clock.step = BookCheck::kSliceUs;  // One step in each turn.
  stops.check->Begin();
  for (int turn = 0; turn < 10'000 && stops.LineWith("book 1: places: ").empty(); ++turn) {
    stops.check->Tick();
  }
  stops.storage.failReads = true;
  stops.RunToTheEnd();
  EXPECT_NE(stops.LineWith("book 1: FAILED. The check cannot read it: "), "") << stops.AllLines();
  EXPECT_EQ(stops.check->Totals().packagesRead, 1U);
  EXPECT_EQ(stops.check->Totals().tocsRead, 1U);
  EXPECT_GT(stops.check->Totals().placeReads, 0U);
  EXPECT_NE(stops.LineWith("book check: packages: 1 read; "), "") << stops.AllLines();
}

TEST(BookCheck, ReportsWhichEntryFailsAndReadsTheRest) {
  CheckFixture fixture;
  const Book book;
  Bytes damaged = book.file;
  damaged.at(book.chapterData + 2'000) ^= 0x10U;
  fixture.storage.Put("/books/damaged.epub", damaged);

  fixture.check->Begin();
  fixture.RunToTheEnd();
  EXPECT_EQ(fixture.check->CurrentState(), State::kFailed);
  EXPECT_EQ(fixture.check->Books(), 1u);
  EXPECT_EQ(fixture.check->FailedBooks(), 1u);
  EXPECT_EQ(fixture.check->Totals().entries, Book::kEntries);
  EXPECT_EQ(fixture.check->Totals().failedEntries, 1u);
  const std::string line = fixture.LineWith("book 1: FAILED. ");
  EXPECT_NE(line.find("1 of 5 entries, "), std::string::npos) << line;
  // The changed bit decides which of the two errors the entry has.
  EXPECT_TRUE(line.ends_with(" First to fail: entry 3, bad checksum") ||
              line.ends_with(" First to fail: entry 3, damaged"))
      << line;
  EXPECT_NE(fixture.AllLines().find("book check: FAILED. 1 of 1 book, 1 of 5 entries, "), std::string::npos)
      << fixture.AllLines();
  EXPECT_EQ(fixture.Recorded(bn::reader::kSpanBookCheckBook), std::vector<std::uint32_t>{0});
}

TEST(BookCheck, ReportsAZipDirectoryThatStopsPartWay) {
  CheckFixture fixture;
  ZipBuilder builder;
  builder.Add("first.txt", Prose(100));
  builder.Add("second.txt", Prose(100));
  builder.Add("third.txt", Prose(100));
  Bytes file = builder.Finish();
  // The third record of the directory does not begin with a record's signature.
  file.at(builder.At(2).record) ^= 0xFFU;
  fixture.storage.Put("/books/broken-directory.epub", file);

  fixture.check->Begin();
  fixture.RunToTheEnd();
  EXPECT_EQ(fixture.check->CurrentState(), State::kFailed);
  EXPECT_EQ(fixture.check->Totals().entries, 2u);
  EXPECT_EQ(fixture.check->Totals().failedEntries, 1u);
  const std::string line = fixture.LineWith("book 1: FAILED. ");
  EXPECT_NE(line.find("1 of 2 entries, "), std::string::npos) << line;
  EXPECT_TRUE(line.ends_with(" First to fail: entry 3, damaged")) << line;
}

TEST(BookCheck, ReportsStorageThatFails) {
  // Storage cannot list any directory.
  CheckFixture unlistable;
  unlistable.storage.Put("/books/a.epub", Book().file);
  unlistable.storage.failListing = true;
  unlistable.check->Begin();
  unlistable.RunToTheEnd();
  EXPECT_EQ(unlistable.check->CurrentState(), State::kFailed);
  EXPECT_NE(unlistable.AllLines().find("book check: FAILED. The check cannot list /books: failed"), std::string::npos)
      << unlistable.AllLines();

  // The listing fails after one entry.
  CheckFixture stops;
  stops.storage.Put("/books/a.epub", Book().file);
  stops.storage.Put("/books/b.epub", Book().file);
  stops.storage.failListingAfter = 1;
  stops.check->Begin();
  stops.RunToTheEnd();
  EXPECT_EQ(stops.check->CurrentState(), State::kFailed);
  EXPECT_EQ(stops.check->Books(), 1u);
  EXPECT_NE(stops.AllLines().find("book check: FAILED. The listing stopped: failed"), std::string::npos)
      << stops.AllLines();
  EXPECT_EQ(stops.storage.ListedCount(), 0);
  EXPECT_EQ(stops.storage.OpenCount(), 0);

  // Every read fails.
  CheckFixture unreadable;
  unreadable.storage.Put("/books/a.epub", Book().file);
  unreadable.storage.failReads = true;
  unreadable.check->Begin();
  unreadable.RunToTheEnd();
  EXPECT_EQ(unreadable.check->CurrentState(), State::kFailed);
  EXPECT_NE(unreadable.AllLines().find("book 1: FAILED. The check cannot read it: storage failed"), std::string::npos)
      << unreadable.AllLines();

  // There is no card.
  CheckFixture absent;
  absent.storage.present = false;
  EXPECT_EQ(absent.storage.Start(), StorageStatus::kAbsent);
  absent.check->Begin();
  absent.RunToTheEnd();
  EXPECT_EQ(absent.check->CurrentState(), State::kFailed);
  EXPECT_NE(absent.AllLines().find("book check: FAILED. The check cannot list /books: absent"), std::string::npos)
      << absent.AllLines();
}

TEST(BookCheck, CanBeRunAgainAndResetsItsCounts) {
  CheckFixture fixture;
  fixture.storage.Put("/books/a.epub", Book().file);
  fixture.check->Begin();
  fixture.RunToTheEnd();
  ASSERT_EQ(fixture.check->CurrentState(), State::kPassed);
  const BookCheck::Figures first = fixture.check->Totals();

  // Begin() does not restart an active run. Each read of the clock advances it
  // far enough that a turn has only a few steps.
  fixture.clock.step = 2'000;
  fixture.check->Begin();
  for (int turn = 0; turn < 3; ++turn) {
    fixture.check->Tick();
  }
  ASSERT_EQ(fixture.check->CurrentState(), State::kRunning);
  const int opensSoFar = fixture.storage.directoryOpens;
  EXPECT_EQ(opensSoFar, 2) << "it has begun listing /books again";
  fixture.check->Begin();
  fixture.RunToTheEnd();
  EXPECT_EQ(fixture.storage.directoryOpens, opensSoFar);

  EXPECT_EQ(fixture.check->CurrentState(), State::kPassed);
  EXPECT_EQ(fixture.check->Books(), 1u);
  EXPECT_EQ(fixture.check->Totals().entries, first.entries);
  EXPECT_EQ(fixture.check->Totals().bytesOut, first.bytesOut);
  EXPECT_EQ(fixture.check->Totals().reads, first.reads);
  EXPECT_EQ(fixture.check->Totals().packagesNotRead, 1u);
  EXPECT_EQ(fixture.check->Totals().packageReads, first.packageReads);

  // The same for a book that has a table of contents.
  CheckFixture real;
  real.storage.Put("/books/a.epub", RealBook().file);
  real.check->Begin();
  real.RunToTheEnd();
  const BookCheck::Figures once = real.check->Totals();
  const std::uint32_t checksum = real.check->TocChecksum();
  real.check->Begin();
  real.RunToTheEnd();
  EXPECT_EQ(real.check->Totals().tocsRead, 1u);
  EXPECT_EQ(real.check->Totals().tocEntries, once.tocEntries);
  EXPECT_EQ(real.check->Totals().tocReads, once.tocReads);
  EXPECT_EQ(real.check->TocChecksum(), checksum);
}

TEST(BookCheck, ClosesItsFilesAndDirectoriesWhenDestroyedPartWay) {
  CheckFixture fixture;
  fixture.storage.Put("/books/a.epub", Book().file);
  fixture.clock.step = 5'000;  // A step or two in each turn.
  fixture.check->Begin();
  for (int turn = 0; turn < 4; ++turn) {
    fixture.check->Tick();
  }
  ASSERT_EQ(fixture.check->CurrentState(), State::kRunning);
  EXPECT_GT(fixture.storage.OpenCount() + fixture.storage.ListedCount(), 0);
  fixture.check.reset();
  EXPECT_EQ(fixture.storage.OpenCount(), 0);
  EXPECT_EQ(fixture.storage.ListedCount(), 0);
}

}  // namespace

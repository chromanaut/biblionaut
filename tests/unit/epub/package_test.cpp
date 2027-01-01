#include "epub/package.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <expected>
#include <functional>
#include <memory>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "book_paths.h"
#include "core/block_file.h"
#include "core/checksum.h"
#include "core/inflate.h"
#include "counters.h"
#include "epub/import_sources.h"
#include "epub/package_digest.h"
#include "epub/segment.h"
#include "epub/trace_ids.h"
#include "storage_fakes.h"
#include "trace_fakes.h"
#include "zip_builder.h"

namespace {

using bn::core::StorageStatus;
using bn::epub::MediaType;
using bn::epub::Package;
using bn::epub::PackageStatus;
using bn::test::CounterNow;
using bn::test::FakeStorage;
using bn::test::PathsOf;
using bn::test::ZipBuilder;
using Bytes = std::vector<std::uint8_t>;

// The files of a book, in the order that the test adds them to the ZIP
// file: (path, contents).
using Files = std::vector<std::pair<std::string, std::string>>;

Bytes BytesOf(const std::string& text) { return {text.begin(), text.end()}; }

// container.xml, pointing at `packagePath`.
std::string Container(const std::string& packagePath) {
  return "<?xml version=\"1.0\"?>\n<container version=\"1.0\" "
         "xmlns=\"urn:oasis:names:tc:opendocument:xmlns:container\">\n"
         "<rootfiles><rootfile full-path=\"" +
         packagePath + "\" media-type=\"application/oebps-package+xml\"/></rootfiles>\n</container>\n";
}

// A package file with these three parts in it.
std::string Opf(const std::string& metadata, const std::string& manifest, const std::string& spine,
                const std::string& spineAttributes = " toc=\"ncx\"") {
  return "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
         "<package xmlns=\"http://www.idpf.org/2007/opf\" version=\"2.0\" unique-identifier=\"id\">\n"
         "<metadata xmlns:dc=\"http://purl.org/dc/elements/1.1/\">\n" +
         metadata + "</metadata>\n<manifest>\n" + manifest + "</manifest>\n<spine" + spineAttributes + ">\n" + spine +
         "</spine>\n</package>\n";
}

const std::string kMetadata =
    "<dc:title>The Book</dc:title><dc:creator>A. Writer</dc:creator><dc:language>en</dc:language>\n";

// Everything needed to read the package of a book built for the test.
struct PackageFixture {
  PackageFixture() { EXPECT_EQ(storage.Start(), StorageStatus::kOk); }

  // Makes a ZIP file of `files`, every one compressed, and reads its
  // package with `memoryBytes` for the manifest and the spine.
  PackageStatus Read(const Files& files, std::size_t memoryBytes = 65'536) {
    ZipBuilder builder;
    for (const auto& [path, contents] : files) {
      builder.Add(path, BytesOf(contents), {.deflate = true});
    }
    return ReadZip(builder.Finish(), memoryBytes);
  }

  PackageStatus ReadZip(const Bytes& zip, std::size_t memoryBytes = 65'536) {
    directory.Close();
    entries.Close();
    storage.Put("/book.epub", zip);
    EXPECT_EQ(directory.Open(storage, "/book.epub", bn::core::OpenMode::kRead), StorageStatus::kOk);
    EXPECT_EQ(entries.Open(storage, "/book.epub", bn::core::OpenMode::kRead), StorageStatus::kOk);
    EXPECT_EQ(archive.Open(directory), bn::epub::ZipStatus::kOk);
    memory.assign(memoryBytes, 0xEE);
    package = std::make_unique<Package>(memory);
    return ReadInSteps();
  }

  // Reads the package of the book that is open, a step at a time, as the
  // device does. ReadInSteps() holds every step of every reading in these
  // tests to what one step may read from storage and to the comparisons it
  // may make, whatever the book is.
  PackageStatus ReadInSteps() {
    steps = 0;
    mostReadByAStep = 0;
    mostRecordsByAStep = 0;
    mostComparesByAStep = 0;
    bool more = package->Begin(archive, entries, reader, xml) == PackageStatus::kOk;
    while (more) {
      const std::size_t readsBefore = storage.reads.size();
      const std::uint32_t recordsBefore = countRecords ? CounterNow("zip_records") : 0;
      more = package->Step();
      ++steps;
      std::size_t read = 0;
      for (std::size_t i = readsBefore; i < storage.reads.size(); ++i) {
        read += storage.reads[i].size;
      }
      mostReadByAStep = std::max(mostReadByAStep, read);
      mostComparesByAStep = std::max(mostComparesByAStep, package->Compares());
      if (countRecords) {
        mostRecordsByAStep = std::max(mostRecordsByAStep, CounterNow("zip_records") - recordsBefore);
      }
      if (more) {
        // Package reports nothing about a book until the reading is over.
        EXPECT_EQ(package->Status(), PackageStatus::kOk);
        EXPECT_TRUE(package->Spine().empty());
      }
      if (steps > 1'000'000) {
        ADD_FAILURE() << "the reading does not end";
        break;
      }
    }
    EXPECT_LE(mostReadByAStep, kMostReadByAStep) << "of " << steps << " steps";
    // A step makes at most kComparesPerStep comparisons, or those for one
    // document of the spine (a walk of the manifest) or for one entry of the
    // directory (a walk of the spine) where that alone is more.
    const std::size_t one = std::max<std::size_t>(package->ManifestItems() + 1, package->Spine().size() + 3);
    EXPECT_LE(mostComparesByAStep, std::max<std::size_t>(Package::kComparesPerStep, one)) << "of " << steps << " steps";
    return package->Status();
  }

  // The entry of a document of the spine, read again from the directory.
  bn::epub::ZipEntry EntryOf(const bn::epub::SpineItem& item) {
    const std::expected<bn::epub::ZipEntry, bn::epub::ZipStatus> entry = archive.ReadEntry(item.record);
    EXPECT_TRUE(entry.has_value());
    return entry.value_or(bn::epub::ZipEntry{});
  }

  // The package's checksum, or 0 if an entry could not be read for it.
  std::uint32_t Checksum() {
    const std::expected<std::uint32_t, bn::epub::ZipStatus> checksum = bn::epub::PackageChecksum(*package, archive);
    EXPECT_TRUE(checksum.has_value());
    return checksum.value_or(0);
  }

  // Returns the path of an entry, read back from the file, or "-" for none.
  std::string PathOf(const bn::epub::ZipEntry& entry) { return PathOf(&entry); }
  std::string PathOf(const bn::epub::ZipEntry* entry) {
    if (entry == nullptr) {
      return "-";
    }
    std::array<char, 600> name{};
    const std::expected<std::size_t, bn::epub::ZipStatus> length = bn::epub::ReadZipEntryName(entries, *entry, name);
    EXPECT_TRUE(length.has_value());
    return {name.data(), std::min<std::size_t>(length.value_or(0), name.size())};
  }

  // The spine as bn-epub prints it: "+ xhtml path" for each document, '-'
  // for a non-linear one, '?' for a file that is not in the book.
  std::vector<std::string> Spine() {
    std::vector<std::string> lines;
    for (const bn::epub::SpineItem& item : package->Spine()) {
      lines.push_back(std::string(item.linear ? "+ " : "- ") + bn::epub::MediaTypeName(item.type) + " " +
                      (item.present ? PathOf(EntryOf(item)) : "?"));
    }
    return lines;
  }

  // The most that one step may read from storage: five of the 4 KB blocks
  // that these tests read the files in.
  static constexpr std::size_t kMostReadByAStep = 20480;

  std::size_t steps = 0;                  // How many steps the last reading took,
  std::size_t mostReadByAStep = 0;        // the most bytes any of them read from storage,
  std::uint32_t mostComparesByAStep = 0;  // the most comparisons any of them made,
  std::uint32_t mostRecordsByAStep = 0;   // and the most directory records any of them read, if counted:
  bool countRecords = false;              // counting is slow, so it happens only where a test requests it.

  FakeStorage storage;
  std::array<std::uint8_t, 4096> directoryBuffer{};
  std::array<std::uint8_t, 4096> entriesBuffer{};
  bn::core::BlockFile directory{directoryBuffer};
  bn::core::BlockFile entries{entriesBuffer};
  bn::epub::ZipArchive archive;
  std::vector<std::uint8_t> window = std::vector<std::uint8_t>(bn::core::Inflater::kWindowBytes);
  bn::epub::ZipEntryReader reader{window};
  std::vector<std::uint8_t> xmlMemory = std::vector<std::uint8_t>(32'768);
  bn::epub::XmlParser xml{xmlMemory};
  std::vector<std::uint8_t> memory;
  std::unique_ptr<Package> package;
};

// A book in the layout that EPUB 2 uses, with its package in a folder.
Files Epub2Book() {
  const std::string manifest =
      "<item id=\"ncx\" href=\"toc.ncx\" media-type=\"application/x-dtbncx+xml\"/>\n"
      "<item id=\"css\" href=\"styles/main.css\" media-type=\"text/css\"/>\n"
      "<item id=\"cover-image\" href=\"images/cover.jpg\" media-type=\"image/jpeg\"/>\n"
      "<item id=\"cover\" href=\"text/cover.xhtml\" media-type=\"application/xhtml+xml\"/>\n"
      "<item id=\"ch1\" href=\"text/chapter1.xhtml\" media-type=\"application/xhtml+xml\"/>\n"
      "<item id=\"ch2\" href=\"text/chapter2.xhtml\" media-type=\"application/xhtml+xml\"/>\n"
      "<item id=\"notes\" href=\"text/notes.xhtml\" media-type=\"application/xhtml+xml\"/>\n";
  const std::string spine =
      "<itemref idref=\"cover\"/><itemref idref=\"ch1\"/><itemref idref=\"ch2\"/>"
      "<itemref idref=\"notes\" linear=\"no\"/>\n";
  const std::string metadata = kMetadata + "<meta name=\"cover\" content=\"cover-image\"/>\n";
  return {
      {"mimetype", "application/epub+zip"},
      {"META-INF/container.xml", Container("OEBPS/content.opf")},
      {"OEBPS/content.opf", Opf(metadata, manifest, spine)},
      {"OEBPS/toc.ncx", "<ncx/>"},
      {"OEBPS/styles/main.css", "p { margin: 0 }"},
      {"OEBPS/images/cover.jpg", "not really a picture"},
      {"OEBPS/text/cover.xhtml", "<html/>"},
      {"OEBPS/text/chapter1.xhtml", "<html>one</html>"},
      {"OEBPS/text/chapter2.xhtml", "<html>two</html>"},
      {"OEBPS/text/notes.xhtml", "<html>notes</html>"},
  };
}

TEST(Package, ReadsWhatABookDeclaresAboutItself) {
  PackageFixture f;
  ASSERT_EQ(f.Read(Epub2Book()), PackageStatus::kOk);
  EXPECT_EQ(f.package->Title(), "The Book");
  EXPECT_EQ(f.package->Author(), "A. Writer");
  EXPECT_EQ(f.package->Language(), "en");
  EXPECT_EQ(f.package->PackagePath(), "OEBPS/content.opf");
  EXPECT_EQ(f.package->ManifestItems(), 7u);
  EXPECT_EQ(f.Spine(),
            (std::vector<std::string>{"+ xhtml OEBPS/text/cover.xhtml", "+ xhtml OEBPS/text/chapter1.xhtml",
                                      "+ xhtml OEBPS/text/chapter2.xhtml", "- xhtml OEBPS/text/notes.xhtml"}));
  EXPECT_EQ(f.PathOf(f.package->Cover()), "OEBPS/images/cover.jpg");
  EXPECT_EQ(f.package->CoverType(), MediaType::kJpeg);
  EXPECT_EQ(f.PathOf(f.package->Ncx()), "OEBPS/toc.ncx");
  EXPECT_EQ(f.package->Nav(), nullptr);
  EXPECT_EQ(f.package->UnknownSpineItems(), 0u);
  EXPECT_FALSE(f.package->CutShort());

  // A spine item's record leads to the entry that opens the document itself.
  const bn::epub::SpineItem& second = f.package->Spine()[1];
  ASSERT_EQ(f.reader.Open(f.entries, f.EntryOf(second)), bn::epub::ZipStatus::kOk);
  std::array<std::uint8_t, 64> text{};
  ASSERT_EQ(f.reader.Read(text), 16);
  EXPECT_EQ(std::string(text.begin(), text.begin() + 16), "<html>one</html>");
}

// Reads the title, the author and the cover of the book that `f` read last, and
// nothing else, with one file for the directory and the entries and no memory for
// the book's files. Holds each step to its bound.
PackageStatus ReadNames(PackageFixture& f) {
  f.package = std::make_unique<Package>(std::span<std::uint8_t>());
  bool more = f.package->Begin(f.archive, f.directory, f.reader, f.xml, bn::epub::PackageExtent::kNamesAndCover) ==
              PackageStatus::kOk;
  while (more) {
    EXPECT_EQ(f.package->Cover(), nullptr) << "not before the reading is over";
    const std::size_t before = f.storage.reads.size();
    more = f.package->Step();
    std::size_t read = 0;
    for (std::size_t i = before; i < f.storage.reads.size(); ++i) {
      read += f.storage.reads[i].size;
    }
    EXPECT_LE(read, PackageFixture::kMostReadByAStep);
  }
  EXPECT_TRUE(f.package->Spine().empty());
  EXPECT_EQ(f.package->MemoryUsed(), 0U);
  return f.package->Status();
}

TEST(Package, ReadsTheNamesAndTheCoverAloneInNoMemoryForTheFiles) {
  PackageFixture f;
  ASSERT_EQ(f.Read(Epub2Book()), PackageStatus::kOk);
  ASSERT_EQ(ReadNames(f), PackageStatus::kOk);
  EXPECT_EQ(f.package->Title(), "The Book");
  EXPECT_EQ(f.package->Author(), "A. Writer");
  EXPECT_EQ(f.PathOf(f.package->Cover()), "OEBPS/images/cover.jpg");
  EXPECT_EQ(f.package->CoverType(), MediaType::kJpeg);
  EXPECT_EQ(f.package->CoverPicture(), 0U);
  EXPECT_EQ(f.package->Pictures(), 1U);
  EXPECT_EQ(f.package->Nav(), nullptr);
  EXPECT_EQ(f.package->Ncx(), nullptr);

  // The same object can then read the whole of the package.
  f.package->UseMemory(f.memory);
  ASSERT_EQ(f.ReadInSteps(), PackageStatus::kOk);
  EXPECT_EQ(f.package->Spine().size(), 4U);
}

TEST(Package, FindsEachBooksOwnCoverAloneOneBookAfterAnother) {
  PackageFixture f;
  Package package{std::span<std::uint8_t>()};
  const std::string plain = "<item id=\"a\" href=\"a.png\"/><item id=\"c\" href=\"c.png\"/>";
  const std::string marked =
      "<item id=\"a\" href=\"a.png\"/><item id=\"c\" href=\"c.png\" properties=\"cover-image\"/>";
  const std::string markedFirst =
      "<item id=\"c\" href=\"c.png\" properties=\"cover-image\"/><item id=\"a\" href=\"a.png\"/>";
  struct Case {
    std::string named;  // What the metadata gives for the cover, if anything.
    std::string manifest;
    std::string cover;
    bool late = false;  // The metadata comes after the manifest.
  };
  for (const Case& one : std::vector<Case>{
           {"a", marked, "c.png"},
           {"", plain, "-"},
           {"a", plain, "a.png"},
           {"", plain, "-"},
           {"a.png", plain, "a.png"},
           {"", plain, "-"},
           {"", marked, "c.png"},
           {"a", markedFirst, "c.png"},
           {"a", plain, "-", true},
           {"a", plain, "a.png"},
       }) {
    SCOPED_TRACE(one.manifest);
    std::string metadata = "<metadata><title>T</title>";
    if (!one.named.empty()) {
      metadata.append("<meta name=\"cover\" content=\"").append(one.named).append("\"/>");
    }
    metadata.append("</metadata>");
    const std::string manifest = "<manifest>" + one.manifest + "</manifest>";
    const std::string opf = "<package>" + (one.late ? manifest + metadata : metadata + manifest) + "</package>";
    static_cast<void>(f.Read(
        {{"META-INF/container.xml", Container("content.opf")}, {"content.opf", opf}, {"a.png", "a"}, {"c.png", "c"}}));
    ASSERT_EQ(package.Begin(f.archive, f.directory, f.reader, f.xml, bn::epub::PackageExtent::kNamesAndCover),
              PackageStatus::kOk);
    while (package.Step()) {
    }
    EXPECT_EQ(package.Status(), PackageStatus::kOk);
    EXPECT_EQ(f.PathOf(package.Cover()), one.cover);
    EXPECT_EQ(package.Pictures(), 2U);
  }
}

TEST(Package, ReportsACardThatFailsAsItLooksForTheCoverAlone) {
  const std::string manifest = "<item id=\"c\" href=\"c.png\" media-type=\"image/png\" properties=\"cover-image\"/>";
  ZipBuilder builder;
  builder.Add("META-INF/container.xml", BytesOf(Container("content.opf")));
  builder.Add("content.opf", BytesOf(Opf("<dc:title>T</dc:title>", manifest, "")));
  // A directory of more bytes than one step may read.
  for (int entry = 0; entry < 1000; ++entry) {
    builder.Add("t" + std::to_string(entry) + ".xhtml", {});
  }
  builder.Add("c.png", BytesOf("png"));
  PackageFixture f;
  static_cast<void>(f.ReadZip(builder.Finish()));
  int reads = 0;
  for (; reads < 100; ++reads) {
    f.storage.failReadAfter = reads;
    const PackageStatus status = ReadNames(f);
    if (f.storage.failReadAfter >= 0) {
      f.storage.failReadAfter = -1;
      EXPECT_EQ(status, PackageStatus::kOk);
      EXPECT_EQ(f.PathOf(f.package->Cover()), "c.png");
      break;
    }
    EXPECT_EQ(status, PackageStatus::kUnreadable) << "after " << reads << " reads";
    EXPECT_EQ(f.package->Cover(), nullptr);
  }
  EXPECT_GE(reads, 4);
}

TEST(Package, HasTheNamesButNoCoverOfAPackageFileThatIsDamagedPastThem) {
  ZipBuilder builder;
  builder.Add("META-INF/container.xml", BytesOf(Container("content.opf")));
  builder.Add("content.opf",
              BytesOf(Opf("<dc:title>T</dc:title>",
                          "<item id=\"c\" href=\"c.png\" media-type=\"image/png\" properties=\"cover-image\"/>"
                          "<item id=\"d\" href=\"d.png\" media-type=\"image/png\"/>",
                          "")));
  builder.Add("c.png", BytesOf("png"));
  std::vector<std::uint8_t> file = builder.Finish();
  // Another picture's name than the one that the checksum of the package file has.
  const std::string name = "d.png";
  const auto at = std::ranges::search(file, name).begin();
  ASSERT_NE(at, file.end());
  *at = 'e';
  PackageFixture f;
  ASSERT_EQ(f.ReadZip(file), PackageStatus::kUnreadable);
  EXPECT_EQ(ReadNames(f), PackageStatus::kOk);
  EXPECT_EQ(f.package->Title(), "T");
  EXPECT_EQ(f.package->Cover(), nullptr) << "nobody knows how many pictures there are";
}

TEST(Package, FindsTheCoverAloneInABookOfMoreFilesThanTheMemoryHolds) {
  std::string manifest;
  for (int item = 0; item < 2000; ++item) {
    const std::string number = std::to_string(item * 7919);
    manifest.append("<item id=\"i").append(number).append("\" href=\"t").append(number);
    manifest.append(".xhtml\" media-type=\"application/xhtml+xml\"/>\n");
  }
  manifest +=
      "<item id=\"p\" href=\"p.gif\" media-type=\"image/gif\"/>"
      "<item id=\"c\" href=\"c.png\" media-type=\"image/png\" properties=\"cover-image\"/>";
  ZipBuilder builder;
  builder.Add("META-INF/container.xml", BytesOf(Container("content.opf")), {.deflate = true});
  builder.Add("content.opf", BytesOf(Opf("<dc:title>Only a Title</dc:title>", manifest, "<itemref idref=\"i0\"/>")));
  // The cover comes after more entries than a few steps look at.
  for (int entry = 0; entry < 100; ++entry) {
    builder.Add("t" + std::to_string(entry) + ".xhtml", {});
  }
  builder.Add("c.png", BytesOf("png"));
  PackageFixture f;
  ASSERT_EQ(f.ReadZip(builder.Finish(), 1024), PackageStatus::kNoMemory);
  ASSERT_EQ(ReadNames(f), PackageStatus::kOk);
  EXPECT_EQ(f.package->Title(), "Only a Title");
  EXPECT_EQ(f.package->Author(), "");
  EXPECT_EQ(f.PathOf(f.package->Cover()), "c.png");
  EXPECT_EQ(f.package->CoverPicture(), 1U);
}

TEST(Package, ReadsTheNamesWhereverTheMetadataIsAndWhateverIsWrongAfterIt) {
  const std::string marked = "<item id=\"c\" href=\"c.png\" properties=\"cover-image\"/>";
  const std::string head = "<package><manifest><item id=\"a\" href=\"a.png\"/>";
  const std::string named = "<meta name=\"cover\" content=\"a\"/>";
  struct Case {
    std::string opf;
    PackageStatus status;
    std::string title;
    std::string author;
    std::string cover = "-";
  };
  const std::vector<Case> cases = {
      {head + marked + "</manifest><spine/><metadata><title>T</title><creator>C</creator></metadata></package>",
       PackageStatus::kOk, "T", "C", "c.png"},
      // A picture of the manifest has gone by when the metadata names the file.
      {head + "</manifest><spine/><metadata><title>T</title>" + named + "</metadata></package>", PackageStatus::kOk,
       "T", ""},
      // So it has here, and nothing says whether that was the cover.
      {head + "</manifest><metadata><title>T</title>" + named + "</metadata><manifest><item id=\"a\" href=\"c.png\"/>" +
           "</manifest></package>",
       PackageStatus::kOk, "T", ""},
      // No picture is the cover for its name alone then either, on either side of the
      // metadata, but one that the manifest marks is.
      {"<package><manifest><item id=\"cover\" href=\"c.png\"/></manifest><metadata><title>T</title>" + named +
           "</metadata><manifest><item id=\"cover2\" href=\"a.png\"/></manifest></package>",
       PackageStatus::kOk, "T", ""},
      {head + "</manifest><metadata><title>T</title>" + named + "</metadata><manifest>" + marked +
           "</manifest></package>",
       PackageStatus::kOk, "T", "", "c.png"},
      {head + marked + "</manifest><metadata><title>T</title>" + named + "</metadata></package>", PackageStatus::kOk,
       "T", "", "c.png"},
      // Metadata that names no cover makes no difference, wherever it is.
      {"<package><manifest><item id=\"cover\" "
       "href=\"c.png\"/></manifest><metadata><title>T</title></metadata></package>",
       PackageStatus::kOk, "T", "", "c.png"},
      {"<package><metadata><creator>C</creator><title> </title><title>T</title><x", PackageStatus::kOk, "T", "C"},
      {"<package><metadata><title>T</title></metadata></wrong>", PackageStatus::kOk, "T", ""},
      {"<package><metadata><title>T</title></metadata><manifest>" + marked + "</wrong>", PackageStatus::kOk, "T", "",
       "c.png"},
      {"<package><metadata><title>T</title>" + named + "</metadata><manifest><item id=\"a\" href=\"a.png\"/><x",
       PackageStatus::kOk, "T", "", "a.png"},
      {"<package><metadata/></package>", PackageStatus::kOk, "", ""},
      {head + "</manifest><spine/></package>", PackageStatus::kOk, "", ""},
      {"<package><metadata><title>T</title></wrong>", PackageStatus::kNotPackage, "T", ""},
      {head + marked + "</manifest><metadata><title>T</title></wrong>", PackageStatus::kNotPackage, "T", ""},
      {"this is no package", PackageStatus::kNotPackage, "", ""}};
  for (const Case& one : cases) {
    PackageFixture f;
    static_cast<void>(f.Read({{"META-INF/container.xml", Container("content.opf")},
                              {"content.opf", one.opf},
                              {"a.png", "a"},
                              {"c.png", "c"}}));
    EXPECT_EQ(ReadNames(f), one.status) << one.opf;
    EXPECT_EQ(f.package->Title(), one.title) << one.opf;
    EXPECT_EQ(f.package->Author(), one.author) << one.opf;
    EXPECT_EQ(f.PathOf(f.package->Cover()), one.cover) << one.opf;
  }
}

TEST(Package, ReadsTheNamesWhereTheDirectoryIsDamagedBeforeTheCover) {
  ZipBuilder builder;
  builder.Add("META-INF/container.xml", BytesOf(Container("content.opf")));
  builder.Add("content.opf", BytesOf("<package><metadata><title>T</title></metadata><manifest><item id=\"c\" "
                                     "href=\"c.png\" properties=\"cover-image\"/></manifest></package>"));
  builder.Add("b.png", BytesOf("b"));
  builder.Add("c.png", BytesOf("c"));
  std::vector<std::uint8_t> file = builder.Finish();
  const std::string name = "b.png";
  // The last place that has the name is the directory's record of the entry.
  const auto at = std::ranges::find_end(file, name).begin();
  ASSERT_NE(at, file.end());
  *(at - 46) = 'X';
  PackageFixture f;
  static_cast<void>(f.ReadZip(file));
  EXPECT_EQ(ReadNames(f), PackageStatus::kOk);
  EXPECT_EQ(f.package->Title(), "T");
  EXPECT_EQ(f.package->Cover(), nullptr);
  EXPECT_EQ(f.package->CoverPicture(), Package::kNotPicture);
}

TEST(Package, ReadsABookLaidOutAsEpub3HasIt) {
  // The package at the top of the book, names with the opf: prefix, and the
  // cover and the table of contents marked by their properties.
  const std::string opf =
      "<?xml version=\"1.0\"?>\n"
      "<opf:package xmlns:opf=\"http://www.idpf.org/2007/opf\" xmlns:dc=\"http://purl.org/dc/elements/1.1/\" "
      "version=\"3.0\">\n"
      "<opf:metadata><dc:title id=\"t\">Other &amp; Stranger Things</dc:title>\n"
      "<dc:creator opf:role=\"aut\">First Author</dc:creator><dc:creator>Second Author</dc:creator>\n"
      "<dc:language>pt-BR</dc:language><opf:meta property=\"dcterms:modified\">2026</opf:meta></opf:metadata>\n"
      "<opf:manifest>\n"
      "<opf:item id=\"nav\" href=\"nav.xhtml\" media-type=\"application/xhtml+xml\" properties=\"nav\"/>\n"
      "<opf:item id=\"c\" href=\"cover.png\" media-type=\"image/png\" properties=\"other cover-image\"/>\n"
      "<opf:item id=\"p1\" href=\"p1.xhtml\" media-type=\"application/xhtml+xml\" properties=\"scripted svg\"/>\n"
      "</opf:manifest>\n<opf:spine><opf:itemref idref=\"p1\"/></opf:spine>\n</opf:package>\n";
  PackageFixture f;
  ASSERT_EQ(f.Read({{"mimetype", "application/epub+zip"},
                    {"META-INF/container.xml", Container("package.opf")},
                    {"package.opf", opf},
                    {"nav.xhtml", "<html/>"},
                    {"cover.png", "png"},
                    {"p1.xhtml", "<html/>"}}),
            PackageStatus::kOk);
  EXPECT_EQ(f.package->Title(), "Other & Stranger Things");
  EXPECT_EQ(f.package->Author(), "First Author") << "the first author";
  EXPECT_EQ(f.package->Language(), "pt-BR");
  EXPECT_EQ(f.package->PackagePath(), "package.opf");
  EXPECT_EQ(f.Spine(), std::vector<std::string>{"+ xhtml p1.xhtml"});
  EXPECT_EQ(f.PathOf(f.package->Cover()), "cover.png");
  EXPECT_EQ(f.package->CoverType(), MediaType::kPng);
  EXPECT_EQ(f.PathOf(f.package->Nav()), "nav.xhtml");
  EXPECT_EQ(f.package->Ncx(), nullptr);
}

TEST(Package, FindsTheBooksFilesInOnePassInAnyOrderInTheZip) {
  // The same book with its files in the ZIP file in three different
  // orders: as the package lists them, backwards, and shuffled.
  const Files book = Epub2Book();
  const Files backwards(book.rbegin(), book.rend());
  Files shuffled = book;
  for (std::size_t i = 0; i < shuffled.size(); ++i) {
    std::swap(shuffled[i], shuffled[(i * 7 + 3) % shuffled.size()]);
  }
  PackageFixture reference;
  ASSERT_EQ(reference.Read(book), PackageStatus::kOk);
  for (const Files& files : {book, backwards, shuffled}) {
    PackageFixture f;
    const std::uint32_t finds = CounterNow("zip_finds");
    const std::uint32_t records = CounterNow("zip_records");
    ASSERT_EQ(f.Read(files), PackageStatus::kOk);
    const std::uint32_t recordsRead = CounterNow("zip_records") - records;
    EXPECT_EQ(f.Spine(), reference.Spine());
    EXPECT_EQ(f.PathOf(f.package->Cover()), "OEBPS/images/cover.jpg");
    EXPECT_EQ(f.PathOf(f.package->Ncx()), "OEBPS/toc.ncx");
    // Package looks for two files by name, container.xml and then the
    // package from where container.xml was, and then reads through the
    // directory once: never more than three times over, however the files
    // lie. Package does its own looking, a step at a time, and does not use
    // ZipArchive's Find(), which continues until it has an answer.
    EXPECT_EQ(CounterNow("zip_finds") - finds, 0u);
    EXPECT_LE(recordsRead, 3 * files.size());
  }
}

TEST(Package, StopsReadingTheDirectoryOnceItHasFoundEverything) {
  // A book whose first files are those that Package looks for, with two
  // hundred pictures after them.
  Files files = Epub2Book();
  for (int i = 0; i < 200; ++i) {
    files.emplace_back("OEBPS/images/picture-" + std::to_string(i) + ".jpg", "p");
  }
  PackageFixture f;
  const std::uint32_t records = CounterNow("zip_records");
  ASSERT_EQ(f.Read(files), PackageStatus::kOk);
  // container.xml and the package are the second and third entries, and
  // the last file that Package looks for is the tenth.
  EXPECT_LE(CounterNow("zip_records") - records, 2u + 3u + 10u);
  EXPECT_EQ(f.package->Spine().size(), 4u);
}

TEST(Package, ResolvesEachFileFromTheWayThePackageRefersToIt) {
  const std::string manifest =
      "<item id=\"a\" href=\"../shared/a%20file.xhtml\" media-type=\"application/xhtml+xml\"/>\n"
      "<item id=\"b\" href=\"./text/b.xhtml#start\" media-type=\"application/xhtml+xml\"/>\n"
      "<item id=\"c\" href=\"/top.xhtml\" media-type=\"application/xhtml+xml\"/>\n"
      "<item id=\"d\" href=\"text/../d.xhtml\" media-type=\"application/xhtml+xml\"/>\n"
      "<item id=\"e\" href=\"caf%C3%A9.xhtml\" media-type=\"application/xhtml+xml\"/>\n"
      "<item id=\"web\" href=\"https://example.com/remote.xhtml\" media-type=\"application/xhtml+xml\"/>\n"
      "<item id=\"gone\" href=\"text/not-in-the-book.xhtml\" media-type=\"application/xhtml+xml\"/>\n"
      "<item id=\"nohref\" media-type=\"application/xhtml+xml\"/>\n";
  const std::string spine =
      "<itemref idref=\"a\"/><itemref idref=\"b\"/><itemref idref=\"c\"/><itemref idref=\"d\"/>"
      "<itemref idref=\"e\"/><itemref idref=\"web\"/><itemref idref=\"gone\"/>"
      "<itemref idref=\"nohref\"/><itemref idref=\"never-listed\"/><itemref/>";
  PackageFixture f;
  ASSERT_EQ(f.Read({{"META-INF/container.xml", Container("OEBPS/pkg/content.opf")},
                    {"OEBPS/pkg/content.opf", Opf(kMetadata, manifest, spine)},
                    {"OEBPS/shared/a file.xhtml", "a"},
                    {"OEBPS/pkg/text/b.xhtml", "b"},
                    {"top.xhtml", "c"},
                    {"OEBPS/pkg/d.xhtml", "d"},
                    {"OEBPS/pkg/caf\xC3\xA9.xhtml", "e"}}),
            PackageStatus::kOk);
  // A file that is somewhere else, or has no path, is not a file of the
  // book, and Package leaves out a document that the spine names and that
  // is not a file of the book. A file that the package lists and the ZIP
  // file lacks keeps its place.
  EXPECT_EQ(f.package->ManifestItems(), 6u);
  EXPECT_EQ(f.Spine(), (std::vector<std::string>{"+ xhtml OEBPS/shared/a file.xhtml", "+ xhtml OEBPS/pkg/text/b.xhtml",
                                                 "+ xhtml top.xhtml", "+ xhtml OEBPS/pkg/d.xhtml",
                                                 "+ xhtml OEBPS/pkg/caf\xC3\xA9.xhtml", "+ xhtml ?"}));
  EXPECT_EQ(f.package->UnknownSpineItems(), 3u);
  const bn::epub::SpineItem& missing = f.package->Spine()[5];
  EXPECT_FALSE(missing.present);
  EXPECT_EQ(missing.record, 0u);
}

TEST(Package, ReadsAChapterWhoseMediaTypeIsWrittenAnotherWayOrNotAtAll) {
  const std::string manifest =
      "<item id=\"a\" href=\"a.xhtml\" media-type=\"text/x-oeb1-document\"/>\n"
      "<item id=\"b\" href=\"b.xhtml\" media-type=\"application/xhtml+xml; charset=utf-8\"/>\n"
      "<item id=\"c\" href=\"c.xhtml\" media-type=\" application/xhtml+xml \"/>\n"
      "<item id=\"d\" href=\"d.HTML\"/>\n"
      "<item id=\"e\" href=\"e.xml\"/>\n"
      "<item id=\"f\" href=\"f.xhtml\" media-type=\"text/plain\"/>\n";
  PackageFixture f;
  ASSERT_EQ(f.Read({{"META-INF/container.xml", Container("content.opf")},
                    {"content.opf", Opf(kMetadata, manifest,
                                        "<itemref idref=\"a\"/><itemref idref=\"b\"/><itemref idref=\"c\"/>"
                                        "<itemref idref=\"d\"/><itemref idref=\"e\"/><itemref idref=\"f\"/>")},
                    {"a.xhtml", "a"},
                    {"b.xhtml", "b"},
                    {"c.xhtml", "c"},
                    {"d.HTML", "d"},
                    {"e.xml", "e"},
                    {"f.xhtml", "f"}}),
            PackageStatus::kOk);
  // A type that the package declares decides, whatever the file's name ends in.
  EXPECT_EQ(f.Spine(), (std::vector<std::string>{"+ xhtml a.xhtml", "+ xhtml b.xhtml", "+ xhtml c.xhtml",
                                                 "+ xhtml d.HTML", "+ other e.xml", "+ other f.xhtml"}));
}

TEST(Package, LeavesNoGapInTheSpineWhereItLeavesOutADocument) {
  const std::string manifest =
      "<item id=\"a\" href=\"a.xhtml\" media-type=\"application/xhtml+xml\"/>\n"
      "<item id=\"b\" href=\"b.xhtml\" media-type=\"text/css\"/>\n"
      "<item id=\"c\" href=\"c.xhtml\" media-type=\"application/xhtml+xml\"/>\n";
  PackageFixture f;
  ASSERT_EQ(f.Read({{"META-INF/container.xml", Container("content.opf")},
                    {"content.opf", Opf(kMetadata, manifest,
                                        "<itemref idref=\"unknown\" linear=\"no\"/><itemref idref=\"a\"/>"
                                        "<itemref idref=\"gone\"/><itemref idref=\"b\" linear=\"no\"/>"
                                        "<itemref idref=\"c\"/>")},
                    {"a.xhtml", "a"},
                    {"b.xhtml", "b"},
                    {"c.xhtml", "c"}}),
            PackageStatus::kOk);
  EXPECT_EQ(f.Spine(), (std::vector<std::string>{"+ xhtml a.xhtml", "- css b.xhtml", "+ xhtml c.xhtml"}));
  EXPECT_EQ(f.package->UnknownSpineItems(), 2u);
}

// Package keeps ids and paths as numbers of 48 bits. These two ids, and
// these two paths, have numbers that match in their low 32 bits and
// differ only in the rest, so Package distinguishes them only if it compares
// the whole number.
TEST(Package, DistinguishesNamesWhoseHashesShareTheirLow32Bits) {
  ASSERT_EQ(bn::epub::NameHash("id12514") & 0xFFFFFFFFU, bn::epub::NameHash("id93504") & 0xFFFFFFFFU);
  ASSERT_NE(bn::epub::NameHash("id12514"), bn::epub::NameHash("id93504"));
  ASSERT_EQ(bn::epub::PathHash("t/10123.xhtml") & 0xFFFFFFFFU, bn::epub::PathHash("t/22393.xhtml") & 0xFFFFFFFFU);
  ASSERT_NE(bn::epub::PathHash("t/10123.xhtml"), bn::epub::PathHash("t/22393.xhtml"));
  const std::string manifest =
      "<item id=\"id12514\" href=\"first.xhtml\" media-type=\"application/xhtml+xml\"/>\n"
      "<item id=\"id93504\" href=\"second.xhtml\" media-type=\"application/xhtml+xml\"/>\n"
      "<item id=\"x\" href=\"t/22393.xhtml\" media-type=\"application/xhtml+xml\"/>\n";
  PackageFixture f;
  // The ZIP file has both paths, the one missing from the manifest first.
  ASSERT_EQ(f.Read({{"META-INF/container.xml", Container("content.opf")},
                    {"content.opf", Opf(kMetadata, manifest, "<itemref idref=\"id93504\"/><itemref idref=\"x\"/>")},
                    {"t/10123.xhtml", "the other one"},
                    {"first.xhtml", "1"},
                    {"second.xhtml", "2"},
                    {"t/22393.xhtml", "the one"}}),
            PackageStatus::kOk);
  EXPECT_EQ(f.Spine(), (std::vector<std::string>{"+ xhtml second.xhtml", "+ xhtml t/22393.xhtml"}));
  // The same holds when SpineIndexOf() looks a path up.
  EXPECT_EQ(f.package->SpineIndexOf("t/22393.xhtml"), 1u);
  EXPECT_EQ(f.package->SpineIndexOf("t/10123.xhtml"), Package::kNotInSpine);
}

TEST(Package, KeepsADocumentThatIsInTheSpineTwiceAndTheFirstOfTwoWithOneId) {
  const std::string manifest =
      "<item id=\"a\" href=\"a.xhtml\" media-type=\"application/xhtml+xml\"/>\n"
      "<item id=\"a\" href=\"other.xhtml\" media-type=\"application/xhtml+xml\"/>\n"
      "<item id=\"b\" href=\"b.xhtml\" media-type=\"application/xhtml+xml\"/>\n"
      "<item id=\"b-again\" href=\"b.xhtml\" media-type=\"text/css\"/>\n";
  PackageFixture f;
  ASSERT_EQ(f.Read({{"META-INF/container.xml", Container("content.opf")},
                    {"content.opf", Opf(kMetadata, manifest,
                                        "<itemref idref=\"a\"/><itemref idref=\"b\"/><itemref idref=\"a\"/>"
                                        "<itemref idref=\"b-again\"/>")},
                    {"a.xhtml", "a"},
                    {"b.xhtml", "b"},
                    {"other.xhtml", "o"}}),
            PackageStatus::kOk);
  EXPECT_EQ(f.Spine(),
            (std::vector<std::string>{"+ xhtml a.xhtml", "+ xhtml b.xhtml", "+ xhtml a.xhtml", "+ css b.xhtml"}));
}

TEST(Package, UsesTheFirstEntryWhenTheZipHasANameTwiceOrInTwoCases) {
  ZipBuilder builder;
  builder.Add("META-INF/container.xml", BytesOf(Container("content.opf")));
  builder.Add("content.opf",
              BytesOf(Opf(kMetadata,
                          "<item id=\"a\" href=\"a.xhtml\" media-type=\"application/xhtml+xml\"/>"
                          "<item id=\"c\" href=\"c.png\" media-type=\"image/png\" properties=\"cover-image\"/>"
                          "<item id=\"z\" href=\"z.xhtml\" media-type=\"application/xhtml+xml\"/>"
                          "<item id=\"y\" href=\"y.xhtml\" media-type=\"application/xhtml+xml\"/>",
                          "<itemref idref=\"a\"/><itemref idref=\"z\"/><itemref idref=\"y\"/>")));
  builder.Add("a.xhtml", BytesOf("the first"));
  builder.Add("c.png", BytesOf("first"));
  builder.Add("a.xhtml", BytesOf("the second, longer one"));
  builder.Add("c.png", BytesOf("the second cover"));
  builder.Add("z.xhtml", BytesOf("z"));
  // The EPUB standard forbids two names that differ only in case.
  builder.Add("Y.xhtml", BytesOf("the capital"));
  builder.Add("y.xhtml", BytesOf("y"));
  PackageFixture f;
  ASSERT_EQ(f.ReadZip(builder.Finish()), PackageStatus::kOk);
  ASSERT_EQ(f.package->Spine().size(), 3u);
  EXPECT_EQ(f.EntryOf(f.package->Spine()[0]).size, 9u);
  ASSERT_NE(f.package->Cover(), nullptr);
  EXPECT_EQ(f.package->Cover()->size, 5u);
  EXPECT_TRUE(f.package->Spine()[1].present);
  EXPECT_EQ(f.EntryOf(f.package->Spine()[2]).size, 11u);
}

TEST(Package, FindsAFileThatTheBookNamesInAnotherCaseOfAsciiLetters) {
  // A book made where file names ignore case: its container, its package
  // and its links can name a file in another case than the ZIP file does.
  const std::string manifest =
      "<item id=\"ncx\" href=\"TOC.NCX\" media-type=\"application/x-dtbncx+xml\"/>\n"
      "<item id=\"nav\" href=\"Text/Nav.xhtml\" media-type=\"application/xhtml+xml\" properties=\"nav\"/>\n"
      "<item id=\"pic\" href=\"Images/Cover.JPG\" media-type=\"image/jpeg\" properties=\"cover-image\"/>\n"
      "<item id=\"one\" href=\"Text/Chapter1.xhtml\" media-type=\"application/xhtml+xml\"/>\n"
      "<item id=\"two\" href=\"text/chapter2.XHTML\" media-type=\"application/xhtml+xml\"/>\n"
      // "Été", where the ZIP file has "été": a letter beyond ASCII must be in its case.
      "<item id=\"accented\" href=\"Text/\xC3\x89t\xC3\xA9.xhtml\" media-type=\"application/xhtml+xml\"/>\n";
  const std::string spine =
      "<itemref idref=\"one\"/><itemref idref=\"two\"/><itemref idref=\"accented\"/><itemref idref=\"ONE\"/>";
  PackageFixture f;
  ASSERT_EQ(f.Read({{"meta-inf/Container.XML", Container("oebps/Content.opf")},
                    {"OEBPS/content.opf", Opf(kMetadata, manifest, spine)},
                    {"OEBPS/toc.ncx", "<ncx/>"},
                    {"OEBPS/text/nav.xhtml", "nav"},
                    {"OEBPS/images/cover.jpg", "jpeg"},
                    {"OEBPS/text/chapter1.xhtml", "one"},
                    {"OEBPS/text/chapter2.xhtml", "two"},
                    {"OEBPS/text/\xC3\xA9t\xC3\xA9.xhtml", "accented"}}),
            PackageStatus::kOk);
  EXPECT_EQ(f.package->PackagePath(), "oebps/Content.opf") << "as the container names it";
  // Each file has its name as the ZIP file has it.
  EXPECT_EQ(f.Spine(), (std::vector<std::string>{"+ xhtml OEBPS/text/chapter1.xhtml",
                                                 "+ xhtml OEBPS/text/chapter2.xhtml", "+ xhtml ?"}));
  EXPECT_EQ(f.PathOf(f.package->Cover()), "OEBPS/images/cover.jpg");
  EXPECT_EQ(f.PathOf(f.package->Nav()), "OEBPS/text/nav.xhtml");
  EXPECT_EQ(f.PathOf(f.package->Ncx()), "OEBPS/toc.ncx");
  // An id is not a path: "ONE" is not "one".
  EXPECT_EQ(f.package->UnknownSpineItems(), 1u);
  // A link leads to its file in any case of ASCII letters.
  EXPECT_EQ(f.package->SpineIndexOf("OEBPS/TEXT/CHAPTER2.xhtml"), 1u);
  EXPECT_EQ(f.package->SpineIndexOf("oebps/text/chapter1.xhtml"), 0u);
  EXPECT_EQ(f.package->PictureOf("OEBPS/images/COVER.jpg").index, 0u);
  EXPECT_TRUE(f.package->PictureOf("oebps/IMAGES/cover.jpg").isCover);
  EXPECT_EQ(f.package->SpineIndexOf("OEBPS/text/\xC3\x89t\xC3\xA9.xhtml"), 2u) << "as the package names it";
  EXPECT_EQ(f.package->SpineIndexOf("OEBPS/text/\xC3\xA9t\xC3\xA9.xhtml"), Package::kNotInSpine);
}

TEST(Package, TidiesTheTitleAndUsesTheFirstNonEmptyValueOfEachField) {
  const std::string metadata =
      "<dc:title>  </dc:title>\n<dc:title>\n   A  Tale\tof\n   Two&#160;Cities &amp; <i>More</i> Besides "
      "\n</dc:title>\n"
      "<dc:title>A Subtitle</dc:title>\n"
      "<dc:creator/><dc:creator>\n  Charles   Dickens\n</dc:creator><dc:creator>Someone Else</dc:creator>\n"
      "<dc:language> en-GB </dc:language><dc:language>fr</dc:language>\n";
  PackageFixture f;
  ASSERT_EQ(
      f.Read({{"META-INF/container.xml", Container("content.opf")},
              {"content.opf", Opf(metadata, "<item id=\"a\" href=\"a.xhtml\" media-type=\"application/xhtml+xml\"/>",
                                  "<itemref idref=\"a\"/>")},
              {"a.xhtml", "a"}}),
      PackageStatus::kOk);
  EXPECT_EQ(f.package->Title(),
            "A Tale of Two\xC2\xA0"
            "Cities & More Besides");
  EXPECT_EQ(f.package->Author(), "Charles Dickens");
  EXPECT_EQ(f.package->Language(), "en-GB");

  // A no-break space, written the way HTML writes it, in a package that
  // names a DTD, comes out as a space. Package skips any other such name.
  ASSERT_EQ(
      f.Read(
          {{"META-INF/container.xml", Container("content.opf")},
           {"content.opf",
            "<!DOCTYPE package PUBLIC \"x\" \"y\"><package><metadata><title>Tom&nbsp;Jones&mdash;A&nbsp;&nbsp;Foundling"
            "</title></metadata><manifest><item id=\"a\" href=\"a.xhtml\"/></manifest>"
            "<spine><itemref idref=\"a\"/></spine></package>"},
           {"a.xhtml", "a"}}),
      PackageStatus::kOk);
  EXPECT_EQ(f.package->Title(), "Tom JonesA Foundling");

  // With none of them given, Package knows none of them, and still reads
  // the book.
  ASSERT_EQ(f.Read({{"META-INF/container.xml", Container("content.opf")},
                    {"content.opf", Opf("", "<item id=\"a\" href=\"a.xhtml\" media-type=\"application/xhtml+xml\"/>",
                                        "<itemref idref=\"a\"/>")},
                    {"a.xhtml", "a"}}),
            PackageStatus::kOk);
  EXPECT_EQ(f.package->Title(), "");
  EXPECT_EQ(f.package->Author(), "");
  EXPECT_EQ(f.package->Language(), "");
}

TEST(Package, UsesTheIdentifierThePackageNamesOrElseTheFirstNonEmptyOne) {
  const auto book = [](const std::string& metadata) {
    return Files{{"META-INF/container.xml", Container("content.opf")},
                 {"content.opf", Opf(metadata, "<item id=\"a\" href=\"a.xhtml\" media-type=\"application/xhtml+xml\"/>",
                                     "<itemref idref=\"a\"/>")},
                 {"a.xhtml", "a"}};
  };
  PackageFixture f;
  // The package these tests write names the identifier whose id is "id".
  ASSERT_EQ(f.Read(book("<dc:identifier id=\"isbn\">9780000000002</dc:identifier>\n"
                        "<dc:identifier id=\"id\">\n  urn:uuid:1234  5678\n</dc:identifier>\n"
                        "<dc:identifier id=\"id\">a second with that id</dc:identifier>\n")),
            PackageStatus::kOk);
  EXPECT_EQ(f.package->Identifier(), "urn:uuid:1234 5678") << "the named identifier, tidied like the title";

  // Where the named identifier is empty, or no identifier has that id,
  // Package uses the first identifier that has any text.
  ASSERT_EQ(f.Read(book("<dc:identifier id=\"id\">  </dc:identifier><dc:identifier/>\n"
                        "<dc:identifier id=\"isbn\">9780000000002</dc:identifier>\n"
                        "<dc:identifier>another</dc:identifier>\n")),
            PackageStatus::kOk);
  EXPECT_EQ(f.package->Identifier(), "9780000000002");
  ASSERT_EQ(f.Read(book("<dc:Identifier>written the old way</dc:Identifier>\n")), PackageStatus::kOk);
  EXPECT_EQ(f.package->Identifier(), "written the old way");

  // Where the package names no identifier, Package uses the first. A book
  // may also have none.
  ASSERT_EQ(f.Read({{"META-INF/container.xml", Container("content.opf")},
                    {"content.opf",
                     "<package><metadata><identifier id=\"x\">first</identifier><identifier id=\"id\">second"
                     "</identifier></metadata><manifest><item id=\"a\" href=\"a.xhtml\"/></manifest>"
                     "<spine><itemref idref=\"a\"/></spine></package>"},
                    {"a.xhtml", "a"}}),
            PackageStatus::kOk);
  EXPECT_EQ(f.package->Identifier(), "first");
  ASSERT_EQ(f.Read(book(kMetadata)), PackageStatus::kOk);
  EXPECT_EQ(f.package->Identifier(), "");

  // Package cuts an identifier that is too long, at a character boundary.
  // And what one book gave does not carry over to the next.
  ASSERT_EQ(f.Read(book("<dc:identifier id=\"id\">" + std::string(127, 'x') + "\xC3\xA9 and more</dc:identifier>\n")),
            PackageStatus::kOk);
  EXPECT_EQ(f.package->Identifier(), std::string(127, 'x'));
  ASSERT_EQ(f.Read(book("<dc:identifier>plain</dc:identifier>\n")), PackageStatus::kOk);
  EXPECT_EQ(f.package->Identifier(), "plain");

  // Nor does it carry over in a Package that reads another book after one
  // that named its identifier: the second book's identifier is its own
  // first one.
  ASSERT_EQ(f.Read(book("<dc:identifier id=\"id\">named</dc:identifier>\n")), PackageStatus::kOk);
  ASSERT_EQ(f.package->Identifier(), "named");
  ZipBuilder builder;
  for (const auto& [path, contents] : book("<dc:identifier id=\"other\">the next book's</dc:identifier>\n")) {
    builder.Add(path, BytesOf(contents), {.deflate = true});
  }
  f.directory.Close();
  f.entries.Close();
  f.storage.Put("/book.epub", builder.Finish());
  ASSERT_EQ(f.directory.Open(f.storage, "/book.epub", bn::core::OpenMode::kRead), StorageStatus::kOk);
  ASSERT_EQ(f.entries.Open(f.storage, "/book.epub", bn::core::OpenMode::kRead), StorageStatus::kOk);
  ASSERT_EQ(f.archive.Open(f.directory), bn::epub::ZipStatus::kOk);
  ASSERT_EQ(f.ReadInSteps(), PackageStatus::kOk);
  EXPECT_EQ(f.package->Identifier(), "the next book's");
}

TEST(Package, IndexesPicturesInTheOrderTheManifestListsThem) {
  const std::string manifest =
      "<item id=\"a\" href=\"a.xhtml\" media-type=\"application/xhtml+xml\"/>\n"
      "<item id=\"p0\" href=\"images/one.jpg\" media-type=\"image/jpeg\"/>\n"
      "<item id=\"css\" href=\"main.css\" media-type=\"text/css\"/>\n"
      "<item id=\"p1\" href=\"images/two.png\" media-type=\"image/png\"/>\n"
      "<item id=\"p2\" href=\"images/three.gif\" media-type=\"image/gif\"/>\n"
      "<item id=\"again\" href=\"images/two.png\" media-type=\"image/png\"/>\n"
      "<item id=\"p4\" href=\"images/four%20and%20a%20space.svg\" media-type=\"image/svg+xml\"/>\n"
      "<item id=\"gone\" href=\"images/not-in-the-zip.jpg\" media-type=\"image/jpg\"/>\n"
      "<item id=\"odd\" href=\"images/called-a-page.jpg\" media-type=\"application/xhtml+xml\"/>\n";
  PackageFixture f;
  const Files book = {
      {"META-INF/container.xml", Container("OPS/content.opf")},
      {"OPS/content.opf", Opf("<meta name=\"cover\" content=\"p2\"/>", manifest, "<itemref idref=\"a\"/>")},
      {"OPS/a.xhtml", "a"},
      {"OPS/images/one.jpg", "1"},
      {"OPS/images/two.png", "2"},
      {"OPS/images/three.gif", "3"},
      {"OPS/images/four and a space.svg", "4"},
      {"OPS/images/called-a-page.jpg", "5"}};
  ASSERT_EQ(f.Read(book), PackageStatus::kOk);
  EXPECT_EQ(f.package->Pictures(), 6u) << "every item that is a picture by its media type, in the ZIP file or not";

  const auto place = [&f](const std::string& path) { return f.package->PictureOf(path).index; };
  EXPECT_EQ(place("OPS/images/one.jpg"), 0u);
  EXPECT_EQ(place("OPS/images/two.png"), 1u) << "the first of two items with one path";
  EXPECT_EQ(place("OPS/images/three.gif"), 2u);
  EXPECT_EQ(place("OPS/images/four and a space.svg"), 4u) << "by the path the file has, not as the manifest wrote it";
  EXPECT_EQ(place("OPS/images/not-in-the-zip.jpg"), 5u) << "a picture has a place whether or not its file is there";
  EXPECT_EQ(place("OPS/a.xhtml"), Package::kNotPicture);
  EXPECT_EQ(place("OPS/images/called-a-page.jpg"), Package::kNotPicture) << "by its media type in the manifest";
  EXPECT_EQ(place("OPS/images/no-such.jpg"), Package::kNotPicture);
  EXPECT_EQ(place("images/one.jpg"), Package::kNotPicture) << "the whole path within the book";
  EXPECT_EQ(place(""), Package::kNotPicture);

  EXPECT_EQ(f.package->PictureOf("OPS/images/one.jpg").type, MediaType::kJpeg);
  EXPECT_EQ(f.package->PictureOf("OPS/images/four and a space.svg").type, MediaType::kSvg);
  EXPECT_EQ(f.package->PictureOf("OPS/images/not-in-the-zip.jpg").type, MediaType::kJpeg);
  EXPECT_TRUE(f.package->PictureOf("OPS/images/three.gif").isCover);
  EXPECT_FALSE(f.package->PictureOf("OPS/images/one.jpg").isCover);
  EXPECT_FALSE(f.package->PictureOf("OPS/a.xhtml").isCover);

  // A book with no pictures has none, and a book that Package could not
  // read reports no pictures.
  ASSERT_EQ(f.Read({{"META-INF/container.xml", Container("content.opf")},
                    {"content.opf", Opf("", "<item id=\"a\" href=\"a.xhtml\" media-type=\"application/xhtml+xml\"/>",
                                        "<itemref idref=\"a\"/>")},
                    {"a.xhtml", "a"}}),
            PackageStatus::kOk);
  EXPECT_EQ(f.package->Pictures(), 0u);
  EXPECT_EQ(f.package->PictureOf("a.xhtml").index, Package::kNotPicture);
  ASSERT_NE(f.Read({{"META-INF/container.xml", Container("content.opf")},
                    {"content.opf", Opf("", "<item id=\"p\" href=\"p.jpg\" media-type=\"image/jpeg\"/>", "")},
                    {"p.jpg", "1"}}),
            PackageStatus::kOk);
  EXPECT_EQ(f.package->Pictures(), 0u);
  EXPECT_EQ(f.package->PictureOf("p.jpg").index, Package::kNotPicture);
}

TEST(BookPaths, NumbersEachPictureByItsIndexUpToTheLastValidNumber) {
  // 65,536 pictures. The last has no number, since 65,535 means a picture
  // that the book does not have.
  std::string manifest = "<item id=\"a\" href=\"a.xhtml\" media-type=\"application/xhtml+xml\"/>";
  for (int i = 0; i < 65536; ++i) {
    manifest +=
        "<item id=\"p" + std::to_string(i) + "\" href=\"" + std::to_string(i) + ".png\" media-type=\"image/png\"/>";
  }
  PackageFixture f;
  ASSERT_EQ(f.Read({{"META-INF/container.xml", Container("content.opf")},
                    {"content.opf", Opf("", manifest, "<itemref idref=\"a\"/>")},
                    {"a.xhtml", "a"}},
                   1'200'000),
            PackageStatus::kOk);
  const std::vector<std::uint8_t> table = PathsOf(*f.package);
  bn::epub::BookPaths pictures;
  ASSERT_TRUE(pictures.Use(1, 65536, table));
  EXPECT_EQ(pictures.PictureNumber("0.png"), 0);
  EXPECT_EQ(pictures.PictureNumber("700.png"), 700);
  EXPECT_EQ(pictures.PictureNumber("65534.png"), 65534);
  EXPECT_EQ(pictures.PictureNumber("65535.png"), bn::epub::kSegmentNoPicture);
  EXPECT_EQ(pictures.PictureNumber("a.xhtml"), bn::epub::kSegmentNoPicture);
  EXPECT_EQ(pictures.PictureNumber("no-such.png"), bn::epub::kSegmentNoPicture);
}

TEST(BookPaths, ReturnsAChaptersSpineIndexAndLinearity) {
  PackageFixture f;
  ASSERT_EQ(f.Read({{"META-INF/container.xml", Container("OEBPS/content.opf")},
                    {"OEBPS/content.opf",
                     Opf("",
                         "<item id=\"a\" href=\"text/a.xhtml\" media-type=\"application/xhtml+xml\"/>"
                         "<item id=\"n\" href=\"text/notes.xhtml\" media-type=\"application/xhtml+xml\"/>"
                         "<item id=\"b\" href=\"text/b.xhtml\" media-type=\"application/xhtml+xml\"/>"
                         "<item id=\"p\" href=\"p.png\" media-type=\"image/png\"/>",
                         "<itemref idref=\"a\"/><itemref idref=\"n\" linear=\"no\"/><itemref idref=\"b\"/>"
                         "<itemref idref=\"a\"/>")},
                    {"OEBPS/text/a.xhtml", "a"},
                    {"OEBPS/text/notes.xhtml", "n"},
                    {"OEBPS/text/b.xhtml", "b"},
                    {"OEBPS/p.png", "p"}}),
            PackageStatus::kOk);
  const std::vector<std::uint8_t> table = PathsOf(*f.package);
  bn::epub::BookPaths chapters;
  ASSERT_TRUE(chapters.Use(4, 1, table));
  bool linear = false;
  EXPECT_EQ(chapters.ChapterNumber("OEBPS/text/a.xhtml", linear), 0);  // The first of its two places.
  EXPECT_TRUE(linear);
  EXPECT_EQ(chapters.ChapterNumber("OEBPS/text/notes.xhtml", linear), 1);
  EXPECT_FALSE(linear);
  EXPECT_EQ(chapters.ChapterNumber("OEBPS/text/b.xhtml", linear), 2);
  EXPECT_TRUE(linear);
  EXPECT_EQ(chapters.ChapterNumber("OEBPS/p.png", linear), bn::epub::kNoChapterNumber);
  EXPECT_EQ(chapters.ChapterNumber("OEBPS/text/c.xhtml", linear), bn::epub::kNoChapterNumber);
}

// A book with documents, one of them twice and one not linear, and
// pictures, one of them the cover.
Files BookWithPictures() {
  return {{"META-INF/container.xml", Container("OEBPS/content.opf")},
          {"OEBPS/content.opf", Opf(kMetadata + "<meta name=\"cover\" content=\"p1\"/>",
                                    "<item id=\"a\" href=\"text/a.xhtml\" media-type=\"application/xhtml+xml\"/>"
                                    "<item id=\"n\" href=\"text/notes.xhtml\" media-type=\"application/xhtml+xml\"/>"
                                    "<item id=\"p0\" href=\"images/one.jpg\" media-type=\"image/jpeg\"/>"
                                    "<item id=\"b\" href=\"text/b.xhtml\" media-type=\"application/xhtml+xml\"/>"
                                    "<item id=\"p1\" href=\"images/two.png\" media-type=\"image/png\"/>",
                                    "<itemref idref=\"a\"/><itemref idref=\"n\" linear=\"no\"/><itemref idref=\"b\"/>"
                                    "<itemref idref=\"a\"/>")},
          {"OEBPS/text/a.xhtml", "a"},
          {"OEBPS/text/notes.xhtml", "n"},
          {"OEBPS/text/b.xhtml", "b"},
          {"OEBPS/images/one.jpg", "1"},
          {"OEBPS/images/two.png", "2"}};
}

// Which chapter and which picture each of some paths is, as `find` returns
// them: the package's answers, or a BookPaths's, as lines to compare.
std::vector<std::string> Answers(const std::vector<std::string>& paths,
                                 const std::function<std::array<std::size_t, 3>(std::string_view)>& find) {
  std::vector<std::string> lines;
  for (const std::string& path : paths) {
    const std::array<std::size_t, 3> found = find(path);
    lines.push_back(path + " chapter " + std::to_string(found[0]) + (found[1] != 0 ? " linear" : "") + " picture " +
                    std::to_string(found[2]));
  }
  return lines;
}
std::vector<std::string> Answers(const std::vector<std::string>& paths, const Package& package) {
  return Answers(paths, [&package](std::string_view path) {
    const std::size_t chapter = package.SpineIndexOf(path);
    const std::size_t picture = package.PictureOf(path).index;
    const bool chapterFound = chapter != Package::kNotInSpine;
    return std::array<std::size_t, 3>{chapterFound ? chapter : bn::epub::kNoChapterNumber,
                                      chapterFound && package.Spine()[chapter].linear ? 1U : 0U,
                                      picture == Package::kNotPicture ? bn::epub::kSegmentNoPicture : picture};
  });
}
std::vector<std::string> Answers(const std::vector<std::string>& asked, const bn::epub::BookPaths& paths) {
  return Answers(asked, [&paths](std::string_view path) {
    bool linear = false;
    const std::uint16_t chapter = paths.ChapterNumber(path, linear);
    return std::array<std::size_t, 3>{chapter, linear ? 1U : 0U, paths.PictureNumber(path)};
  });
}

TEST(BookPaths, AnswersAsThePackageDoesOnceThePackageHasForgottenTheBooksFiles) {
  const std::vector<std::string> asked = {"OEBPS/text/a.xhtml",   "OEBPS/text/notes.xhtml", "OEBPS/text/b.xhtml",
                                          "OEBPS/images/one.jpg", "OEBPS/images/two.png",   "OEBPS/TEXT/Notes.xhtml",
                                          "OEBPS/text/c.xhtml",   "text/a.xhtml",           ""};
  PackageFixture f;
  ASSERT_EQ(f.Read(BookWithPictures()), PackageStatus::kOk);
  const std::vector<std::string> before = Answers(asked, *f.package);
  // Four documents and two pictures, of 6 bytes each, and a bit for each
  // document.
  const std::vector<std::uint8_t> table = PathsOf(*f.package);
  ASSERT_EQ(table.size(), (6U * 6U) + 1U);
  for (std::size_t offset = 0; offset < 4; ++offset) {  // At any alignment.
    std::vector<std::uint8_t> memory(offset, 0xEE);
    memory.insert(memory.end(), table.begin(), table.end());
    bn::epub::BookPaths paths;
    ASSERT_TRUE(paths.Use(4, 2, std::span<const std::uint8_t>(memory).subspan(offset)));
    EXPECT_EQ(Answers(asked, paths), before) << offset;
  }
  bn::epub::BookPaths paths;
  ASSERT_TRUE(paths.Use(4, 2, table));
  f.package->ForgetFiles();
  std::ranges::fill(f.memory, std::uint8_t{0x55});
  EXPECT_EQ(Answers(asked, paths), before);
  paths.Clear();
  EXPECT_EQ(Answers({"OEBPS/text/a.xhtml", "OEBPS/images/one.jpg"}, paths),
            (std::vector<std::string>{"OEBPS/text/a.xhtml chapter 65535 picture 65535",
                                      "OEBPS/images/one.jpg chapter 65535 picture 65535"}));
}

TEST(BookPaths, KnowsWhichOfManyChaptersAreNotLinear) {
  // More chapters than a byte has bits, and more than one byte's worth.
  std::ostringstream manifest;
  std::ostringstream spine;
  std::vector<std::string> asked;
  for (int i = 0; i < 21; ++i) {
    manifest << "<item id=\"c" << i << "\" href=\"" << i << ".xhtml\" media-type=\"application/xhtml+xml\"/>";
    spine << "<itemref idref=\"c" << i << (i % 5 == 2 || i == 20 ? "\" linear=\"no\"/>" : "\"/>");
    asked.push_back(std::to_string(i) + ".xhtml");
  }
  PackageFixture f;
  ASSERT_EQ(f.Read({{"META-INF/container.xml", Container("content.opf")},
                    {"content.opf", Opf("", manifest.str(), spine.str())}}),
            PackageStatus::kOk);
  ASSERT_EQ(f.package->Spine().size(), 21U);
  const std::vector<std::uint8_t> table = PathsOf(*f.package);
  ASSERT_EQ(table.size(), (21U * 6U) + 3U);
  bn::epub::BookPaths paths;
  ASSERT_TRUE(paths.Use(21, 0, table));
  EXPECT_EQ(Answers(asked, paths), Answers(asked, *f.package));
  // The same table, in parts of any size that holds a hash.
  for (const std::size_t part : {std::size_t{6}, std::size_t{7}, std::size_t{13}, std::size_t{126}, std::size_t{127},
                                 std::size_t{128}, std::size_t{129}}) {
    EXPECT_EQ(PathsOf(*f.package, part), table) << part;
  }
}

TEST(BookPaths, NeedsNoMoreThanItsBoundForAnyBookThatFitsThePackage) {
  // Every mix of chapters and other files, all of them pictures, that fills a
  // package's memory.
  constexpr std::size_t kChapterBytes = Package::kBytesPerFile + sizeof(bn::epub::SpineItem);
  for (const std::size_t bytes : {std::size_t{0}, std::size_t{23}, std::size_t{24}, std::size_t{39}, std::size_t{40},
                                  std::size_t{1000}, std::size_t{50704}}) {
    SCOPED_TRACE(bytes);
    std::size_t most = 0;
    for (std::size_t chapters = 1; chapters * kChapterBytes <= bytes; ++chapters) {
      const std::size_t pictures = (bytes - (chapters * kChapterBytes)) / Package::kBytesPerFile;
      most = std::max(most, ((chapters + pictures) * Package::kPathHashBytes) + ((chapters + 7) / 8));
    }
    EXPECT_EQ(bn::epub::BookPaths::MostBytesFor(bytes), most);
  }
  // A book of one chapter and two pictures, whose package needs 56 bytes.
  PackageFixture f;
  ASSERT_EQ(f.Read({{"META-INF/container.xml", Container("content.opf")},
                    {"content.opf", Opf("",
                                        "<item id=\"a\" href=\"a.xhtml\" media-type=\"application/xhtml+xml\"/>"
                                        "<item id=\"p\" href=\"p.png\" media-type=\"image/png\"/>"
                                        "<item id=\"q\" href=\"q.png\" media-type=\"image/png\"/>",
                                        "<itemref idref=\"a\"/>")},
                    {"a.xhtml", "a"}}),
            PackageStatus::kOk);
  ASSERT_EQ(f.package->MemoryUsed(), 56U);
  EXPECT_EQ(PathsOf(*f.package).size(), bn::epub::BookPaths::MostBytesFor(56));
}

TEST(BookPaths, KnowsNoPathWithoutATableOfItsBooksSize) {
  PackageFixture f;
  bn::epub::BookPaths paths;
  bool linear = false;
  const Package unread(f.memory);
  EXPECT_TRUE(PathsOf(unread).empty()) << "no book has been read";
  ASSERT_EQ(f.Read(BookWithPictures()), PackageStatus::kOk);
  const std::vector<std::uint8_t> table = PathsOf(*f.package);
  ASSERT_TRUE(paths.Use(4, 2, table));
  EXPECT_EQ(paths.ChapterNumber("OEBPS/text/b.xhtml", linear), 2);
  // A table that is too short, or another book's, after a book that it knew.
  EXPECT_FALSE(paths.Use(4, 2, std::span<const std::uint8_t>(table).first(table.size() - 1)));
  EXPECT_EQ(paths.ChapterNumber("OEBPS/text/b.xhtml", linear), bn::epub::kNoChapterNumber);
  EXPECT_EQ(paths.PictureNumber("OEBPS/images/one.jpg"), bn::epub::kSegmentNoPicture);
  EXPECT_FALSE(paths.Use(4, 3, table));
  EXPECT_FALSE(paths.Use(3, 2, table));
  EXPECT_TRUE(paths.Use(0, 0, {}));
  EXPECT_EQ(paths.ChapterNumber("OEBPS/text/b.xhtml", linear), bn::epub::kNoChapterNumber);
  // A package partway through a reading, and one that has forgotten the files.
  ASSERT_EQ(f.package->Begin(f.archive, f.entries, f.reader, f.xml), PackageStatus::kOk);
  ASSERT_TRUE(f.package->Step());
  EXPECT_TRUE(PathsOf(*f.package).empty());
  while (f.package->Step()) {
  }
  EXPECT_EQ(PathsOf(*f.package), table);
  f.package->ForgetFiles();
  EXPECT_TRUE(PathsOf(*f.package).empty());
}

TEST(Package, CopiesAsManyPathHashesAsItIsAskedForFromAnyOfThem) {
  PackageFixture f;
  ASSERT_EQ(f.Read(BookWithPictures()), PackageStatus::kOk);
  constexpr std::size_t kBytes = Package::kPathHashBytes;
  // Four documents and two pictures.
  std::vector<std::uint8_t> all(6 * kBytes);
  ASSERT_TRUE(f.package->CopyPathHashes(0, all));
  // The spine lists its first document again at its end.
  EXPECT_TRUE(std::equal(all.begin(), all.begin() + kBytes, all.begin() + (3 * kBytes)));
  for (std::size_t first = 0; first <= 6; ++first) {
    for (std::size_t count = 0; first + count <= 6; ++count) {
      std::vector<std::uint8_t> some(count * kBytes);
      ASSERT_TRUE(f.package->CopyPathHashes(first, some));
      EXPECT_TRUE(std::equal(some.begin(), some.end(), all.begin() + static_cast<std::ptrdiff_t>(first * kBytes)))
          << first << " " << count;
    }
  }
  std::vector<std::uint8_t> untouched(7 * kBytes, 0xEE);
  const std::span<std::uint8_t> out(untouched);
  EXPECT_FALSE(f.package->CopyPathHashes(0, out)) << "more than there are";
  EXPECT_FALSE(f.package->CopyPathHashes(5, out.first(2 * kBytes)));
  EXPECT_FALSE(f.package->CopyPathHashes(7, out.first(0)));
  EXPECT_FALSE(f.package->CopyPathHashes(0, out.first(kBytes + 1))) << "part of a hash";
  EXPECT_EQ(untouched, std::vector<std::uint8_t>(7 * kBytes, 0xEE)) << "it wrote nothing";
}

TEST(Package, KeepsAllButTheBooksFilesWhenItForgetsThem) {
  PackageFixture f;
  ASSERT_EQ(f.Read(BookWithPictures()), PackageStatus::kOk);
  const std::string cover = f.PathOf(f.package->Cover());
  ASSERT_EQ(cover, "OEBPS/images/two.png");
  f.package->ForgetFiles();
  // The memory is free for another use.
  std::ranges::fill(f.memory, std::uint8_t{0x55});
  EXPECT_EQ(f.package->Status(), PackageStatus::kOk);
  EXPECT_EQ(f.package->Title(), "The Book");
  EXPECT_EQ(f.PathOf(f.package->Cover()), cover);
  EXPECT_TRUE(f.package->Spine().empty());
  EXPECT_EQ(f.package->Pictures(), 0U);
  EXPECT_EQ(f.package->ManifestItems(), 0U);
  EXPECT_EQ(f.package->SpineIndexOf("OEBPS/text/a.xhtml"), Package::kNotInSpine);
  EXPECT_EQ(f.package->PictureOf("OEBPS/images/one.jpg").index, Package::kNotPicture);
  // It reads nothing more until it has memory again.
  EXPECT_EQ(f.package->Begin(f.archive, f.entries, f.reader, f.xml), PackageStatus::kNoMemory);
  f.package->UseMemory(f.memory);
  ASSERT_EQ(f.package->Read(f.archive, f.entries, f.reader, f.xml), PackageStatus::kOk);
  EXPECT_EQ(f.package->SpineIndexOf("OEBPS/text/b.xhtml"), 2U);
  // Partway through a reading, it drops everything.
  ASSERT_EQ(f.package->Begin(f.archive, f.entries, f.reader, f.xml), PackageStatus::kOk);
  ASSERT_TRUE(f.package->Step());
  f.package->ForgetFiles();
  EXPECT_FALSE(f.package->Step());
  EXPECT_NE(f.package->Status(), PackageStatus::kOk);
  EXPECT_EQ(f.package->Title(), "");
}

TEST(Package, ForgetsWhatItReadWhenItIsGivenOtherMemoryAndReadsTheNextBookThere) {
  PackageFixture f;
  ASSERT_EQ(f.Read(BookWithPictures()), PackageStatus::kOk);
  std::vector<std::uint8_t> other(4096, 0xEE);
  f.package->UseMemory(other);
  EXPECT_TRUE(f.package->Spine().empty());
  EXPECT_EQ(f.package->Pictures(), 0u);
  EXPECT_EQ(f.package->Title(), "");
  EXPECT_NE(f.package->Status(), PackageStatus::kOk);
  // The next book goes into the memory it was given, not the memory it had.
  std::ranges::fill(f.memory, std::uint8_t{0x55});
  ASSERT_EQ(f.package->Read(f.archive, f.entries, f.reader, f.xml), PackageStatus::kOk);
  EXPECT_GE(reinterpret_cast<const std::uint8_t*>(f.package->Spine().data()), other.data());
  EXPECT_LT(reinterpret_cast<const std::uint8_t*>(f.package->Spine().data()), other.data() + other.size());
  EXPECT_EQ(f.package->Spine().size(), 4u);
  EXPECT_TRUE(std::ranges::all_of(f.memory, [](std::uint8_t byte) { return byte == 0x55; }));
}

TEST(Package, ReadsTheOldWayOfWritingMetadata) {
  // As books made before EPUB wrote metadata: the names with capitals,
  // inside another element.
  const std::string metadata =
      "<dc-metadata><dc:Title>Old Style</dc:Title><dc:Creator>Old Hand</dc:Creator>"
      "<dc:Language>de</dc:Language></dc-metadata><x-metadata><meta name=\"cover\" content=\"c\"/>"
      "</x-metadata>\n";
  PackageFixture f;
  ASSERT_EQ(f.Read({{"META-INF/container.xml", Container("content.opf")},
                    {"content.opf", Opf(metadata,
                                        "<item id=\"a\" href=\"a.xhtml\" media-type=\"application/xhtml+xml\"/>"
                                        "<item id=\"c\" href=\"c.gif\" media-type=\"image/gif\"/>",
                                        "<itemref idref=\"a\"/>")},
                    {"a.xhtml", "a"},
                    {"c.gif", "gif"}}),
            PackageStatus::kOk);
  EXPECT_EQ(f.package->Title(), "Old Style");
  EXPECT_EQ(f.package->Author(), "Old Hand");
  EXPECT_EQ(f.package->Language(), "de");
  EXPECT_EQ(f.PathOf(f.package->Cover()), "c.gif");
  EXPECT_EQ(f.package->CoverType(), MediaType::kGif);
}

TEST(Package, CutsATitleThatIsTooLongAtACharacterBoundary) {
  // 100 characters of three bytes each: 300 bytes, where 256 are kept.
  std::string longTitle;
  for (int i = 0; i < 100; ++i) {
    longTitle += "\xE6\x96\x87";
  }
  PackageFixture f;
  ASSERT_EQ(
      f.Read({{"META-INF/container.xml", Container("content.opf")},
              {"content.opf",
               Opf("<dc:title>" + longTitle + "</dc:title><dc:creator>" + std::string(200, 'n') + "</dc:creator>",
                   "<item id=\"a\" href=\"a.xhtml\" media-type=\"application/xhtml+xml\"/>", "<itemref idref=\"a\"/>")},
              {"a.xhtml", "a"}}),
      PackageStatus::kOk);
  EXPECT_EQ(f.package->Title(), longTitle.substr(0, 255)) << "85 whole characters";
  EXPECT_EQ(f.package->Author(), std::string(128, 'n'));
}

TEST(Package, FindsTheCoverTheWayTheBookNamesIt) {
  const auto coverOf = [](const std::string& metadata, const std::string& extraItems) {
    PackageFixture f;
    const std::string manifest =
        "<item id=\"page\" href=\"cover.xhtml\" media-type=\"application/xhtml+xml\"/>\n"
        "<item id=\"pic\" href=\"front.jpg\" media-type=\"image/jpg\"/>\n"
        "<item id=\"other\" href=\"other.png\" media-type=\"image/png\"/>\n" +
        extraItems;
    EXPECT_EQ(f.Read({{"META-INF/container.xml", Container("content.opf")},
                      {"content.opf", Opf(kMetadata + metadata, manifest, "<itemref idref=\"page\"/>")},
                      {"cover.xhtml", "page"},
                      {"front.jpg", "jpeg"},
                      {"other.png", "png"}}),
              PackageStatus::kOk);
    const auto named = [&f] {
      return f.PathOf(f.package->Cover()) + " " + bn::epub::MediaTypeName(f.package->CoverType());
    };
    const std::string cover = named();
    const std::size_t picture = f.package->CoverPicture();
    const std::uint32_t pictures = f.package->Pictures();
    if (f.package->Cover() != nullptr) {
      // Where the manifest lists the file twice, the path finds the first.
      EXPECT_LE(f.package->PictureOf(f.PathOf(f.package->Cover())).index, picture);
    }
    // A reading of the names and the cover alone finds the same.
    EXPECT_EQ(ReadNames(f), PackageStatus::kOk);
    EXPECT_EQ(named(), cover);
    EXPECT_EQ(f.package->CoverPicture(), picture);
    EXPECT_EQ(f.package->Pictures(), pictures);
    return cover + (picture == Package::kNotPicture ? "" : " " + std::to_string(picture));
  };
  // EPUB 2's way: a meta element that holds the picture's id.
  EXPECT_EQ(coverOf("<meta name=\"cover\" content=\"pic\"/>", ""), "front.jpg jpeg 0");
  EXPECT_EQ(coverOf("<meta content=\"other\" name=\"cover\"/>", ""), "other.png png 1");
  EXPECT_EQ(coverOf("<meta name=\"calibre:series\" content=\"other\"/><meta name=\"cover\" content=\"pic\"/>"
                    "<meta name=\"cover\" content=\"other\"/><meta name=\"last\" content=\"other\"/>",
                    ""),
            "front.jpg jpeg 0");
  // Some books put the id of the cover's page there, which is not a picture.
  EXPECT_EQ(coverOf("<meta name=\"cover\" content=\"page\"/>", ""), "- other");
  // Or an id that no item has, or no cover at all.
  EXPECT_EQ(coverOf("<meta name=\"cover\" content=\"nothing\"/>", ""), "- other");
  EXPECT_EQ(coverOf("<meta name=\"cover\" content=\"\"/>", ""), "- other");
  // A meta element whose content is empty does not name the cover, and
  // does not name a file that has no id.
  EXPECT_EQ(coverOf("<meta name=\"cover\" content=\"\"/><meta name=\"cover\" content=\"pic\"/>", ""),
            "front.jpg jpeg 0");
  EXPECT_EQ(coverOf("<meta name=\"cover\" content=\"\"/>", "<item href=\"other.png\" media-type=\"image/png\"/>"),
            "- other");
  EXPECT_EQ(coverOf("", ""), "- other");
  // EPUB 3's way wins where a book has both.
  EXPECT_EQ(coverOf("<meta name=\"cover\" content=\"pic\"/>",
                    "<item id=\"x\" href=\"other.png\" media-type=\"image/png\" properties=\"cover-image\"/>"),
            "other.png png 2");
  // Of two items marked as the cover, Package uses the first.
  EXPECT_EQ(coverOf("",
                    "<item id=\"x\" href=\"other.png\" media-type=\"image/png\" properties=\"cover-image\"/>"
                    "<item id=\"y\" href=\"front.jpg\" media-type=\"image/jpeg\" properties=\"cover-image\"/>"),
            "other.png png 2");
  // A picture the book names but does not have.
  EXPECT_EQ(coverOf("", "<item id=\"x\" href=\"lost.png\" media-type=\"image/png\" properties=\"cover-image\"/>"),
            "- png");
}

// The cover that Package finds in a book whose package file is OEBPS/content.opf
// and whose manifest is `items`, with its number among the pictures. A reading of
// the names and the cover alone must find the same one.
std::string CoverIn(const std::string& metadata, const std::string& items) {
  const std::string page = "<item id=\"text\" href=\"text.xhtml\" media-type=\"application/xhtml+xml\"/>\n";
  PackageFixture f;
  Files files = {{"META-INF/container.xml", Container("OEBPS/content.opf")},
                 {"OEBPS/content.opf", Opf(kMetadata + metadata, page + items, "<itemref idref=\"text\"/>")},
                 {"OEBPS/text.xhtml", "text"},
                 {"top.jpg", "a picture outside the package's folder"}};
  // Every file that a manifest below names.
  for (const char* name : {"a.jpg", "b.jpg", "images/a b.jpg", "images/Cover.JPG", "cover.jpg", "cover.svg",
                           "cover.xhtml", "covers/a.jpg", "back-cover.jpg", "cover-thumbnail.jpg", "discover.jpg"}) {
    files.emplace_back(std::string("OEBPS/") + name, name);
  }
  EXPECT_EQ(f.Read(files), PackageStatus::kOk);
  const auto found = [&f] {
    const std::size_t number = f.package->CoverPicture();
    return f.PathOf(f.package->Cover()) + (number == Package::kNotPicture ? "" : " " + std::to_string(number));
  };
  const std::string cover = found();
  const std::uint32_t pictures = f.package->Pictures();
  EXPECT_EQ(ReadNames(f), PackageStatus::kOk);
  EXPECT_EQ(found(), cover) << "the names and the cover alone";
  EXPECT_EQ(f.package->Pictures(), pictures);
  return cover;
}

std::string PictureItem(const std::string& id, const std::string& href, const std::string& type = "image/jpeg") {
  return "<item id=\"" + id + "\" href=\"" + href + "\" media-type=\"" + type + "\"/>\n";
}

TEST(Package, TakesThePictureWhosePathTheMetadataGivesForTheCover) {
  const auto named = [](const std::string& content) { return "<meta name=\"cover\" content=\"" + content + "\"/>"; };
  const std::string items = PictureItem("x1", "b.jpg") + PictureItem("x2", "images/a%20b.jpg") +
                            PictureItem("x3", "../top.jpg") + PictureItem("x4", "a.jpg");
  EXPECT_EQ(CoverIn(named("a.jpg"), items), "OEBPS/a.jpg 3");
  // However the path is written, from the folder of the package file.
  EXPECT_EQ(CoverIn(named("./a.jpg"), items), "OEBPS/a.jpg 3");
  EXPECT_EQ(CoverIn(named("images/a%20b.jpg"), items), "OEBPS/images/a b.jpg 1");
  EXPECT_EQ(CoverIn(named("images/a b.jpg"), items), "OEBPS/images/a b.jpg 1");
  EXPECT_EQ(CoverIn(named("images/../A.JPG#top"), items), "OEBPS/a.jpg 3");
  EXPECT_EQ(CoverIn(named("/OEBPS/a.jpg"), items), "OEBPS/a.jpg 3");
  EXPECT_EQ(CoverIn(named("../top.jpg"), items), "top.jpg 2");
  // Not from the top of the book, nor a file that is no picture or not in the manifest.
  EXPECT_EQ(CoverIn(named("OEBPS/a.jpg"), items), "-");
  EXPECT_EQ(CoverIn(named("text.xhtml"), items), "-");
  EXPECT_EQ(CoverIn(named("cover.jpg"), items), "-");
  EXPECT_EQ(CoverIn(named("https://example.com/a.jpg"), items), "-");
  // An id comes before a path, wherever the two pictures are in the manifest, and
  // both before a picture that only its name says is the cover.
  const std::string both = PictureItem("x1", "a.jpg") + PictureItem("a.jpg", "b.jpg");
  EXPECT_EQ(CoverIn(named("a.jpg"), both), "OEBPS/b.jpg 1");
  EXPECT_EQ(CoverIn(named("a.jpg"), PictureItem("cover", "cover.jpg") + both), "OEBPS/b.jpg 2");
  EXPECT_EQ(CoverIn(named("a.jpg"), PictureItem("cover", "cover.jpg") + PictureItem("x1", "a.jpg")), "OEBPS/a.jpg 1");
  // The mark of EPUB 3 comes before them all.
  EXPECT_EQ(CoverIn(named("a.jpg"), both + "<item id=\"m\" href=\"cover-thumbnail.jpg\" media-type=\"image/jpeg\" "
                                           "properties=\"cover-image\"/>"),
            "OEBPS/cover-thumbnail.jpg 2");
}

TEST(Package, TakesTheFirstPictureThatItsNameSaysIsTheCoverWhereNothingElseNamesOne) {
  const std::string other = PictureItem("x1", "a.jpg");
  // By its id or by its file's name, in any case of ASCII letters.
  EXPECT_EQ(CoverIn("", other + PictureItem("cover", "b.jpg")), "OEBPS/b.jpg 1");
  EXPECT_EQ(CoverIn("", other + PictureItem("x2", "images/Cover.JPG")), "OEBPS/images/Cover.JPG 1");
  EXPECT_EQ(CoverIn("", other + PictureItem("my-COVER_2", "b.jpg")), "OEBPS/b.jpg 1");
  EXPECT_EQ(CoverIn("", other + PictureItem("coverimagestandard", "b.jpg")), "OEBPS/b.jpg 1");
  // Also where the metadata names a page, or an id that no item has.
  EXPECT_EQ(CoverIn("<meta name=\"cover\" content=\"text\"/>", other + PictureItem("x2", "cover.jpg")),
            "OEBPS/cover.jpg 1");
  EXPECT_EQ(CoverIn("<meta name=\"cover\" content=\"nothing\"/>", other + PictureItem("x2", "cover.jpg")),
            "OEBPS/cover.jpg 1");
  // The first of two.
  EXPECT_EQ(CoverIn("", PictureItem("x1", "cover-thumbnail.jpg") + PictureItem("x2", "cover.jpg")),
            "OEBPS/cover-thumbnail.jpg 0");
  // A page is no picture, and no screen shows a drawing as a cover.
  EXPECT_EQ(CoverIn("", "<item id=\"cover\" href=\"cover.xhtml\" media-type=\"application/xhtml+xml\"/>" + other), "-");
  EXPECT_EQ(CoverIn("", PictureItem("cover", "cover.svg", "image/svg+xml")), "-");
  EXPECT_EQ(CoverIn("", PictureItem("cover", "cover.svg", "image/svg+xml") + PictureItem("x2", "cover.jpg")),
            "OEBPS/cover.jpg 1");
  // The name of a folder says nothing of one picture in it.
  EXPECT_EQ(CoverIn("", PictureItem("x1", "covers/a.jpg")), "-");
}

TEST(Package, TakesNoPictureForTheCoverWhoseNameHasTheWordInsideAnotherOrIsOfTheBack) {
  EXPECT_EQ(CoverIn("", PictureItem("x1", "discover.jpg")), "-");
  for (const char* id : {"recover", "Discovery", "hardcover", "backcover", "back-cover", "Back_Cover", "cover-back",
                         "cover back", "cove", "over"}) {
    EXPECT_EQ(CoverIn("", PictureItem(id, "a.jpg")), "-") << id;
  }
  for (const char* id : {"discover-cover", "1cover", "background-cover", "paperback_cover", "cover-feedback"}) {
    EXPECT_EQ(CoverIn("", PictureItem(id, "a.jpg")), "OEBPS/a.jpg 0") << id;
  }
  // The front cover is found past the back one, whichever of its two names says so.
  EXPECT_EQ(CoverIn("", PictureItem("x1", "back-cover.jpg") + PictureItem("x2", "cover.jpg")), "OEBPS/cover.jpg 1");
  EXPECT_EQ(CoverIn("", PictureItem("cover1", "back-cover.jpg") + PictureItem("cover2", "b.jpg")), "OEBPS/b.jpg 1");
  // A cover that the book names stays the cover, whatever its name.
  EXPECT_EQ(CoverIn("<meta name=\"cover\" content=\"x1\"/>",
                    PictureItem("x0", "cover.jpg") + PictureItem("x1", "back-cover.jpg")),
            "OEBPS/back-cover.jpg 1");
}

TEST(Package, FindsTheTablesOfContents) {
  const auto tocsOf = [](const std::string& manifest, const std::string& spineAttributes) {
    PackageFixture f;
    EXPECT_EQ(
        f.Read({{"META-INF/container.xml", Container("content.opf")},
                {"content.opf",
                 Opf(kMetadata, "<item id=\"a\" href=\"a.xhtml\" media-type=\"application/xhtml+xml\"/>\n" + manifest,
                     "<itemref idref=\"a\"/>", spineAttributes)},
                {"a.xhtml", "a"},
                {"toc.ncx", "ncx"},
                {"second.ncx", "ncx"},
                {"nav.xhtml", "nav"}}),
        PackageStatus::kOk);
    return "nav " + f.PathOf(f.package->Nav()) + ", ncx " + f.PathOf(f.package->Ncx());
  };
  const std::string ncx = "<item id=\"ncx\" href=\"toc.ncx\" media-type=\"application/x-dtbncx+xml\"/>\n";
  const std::string second = "<item id=\"ncx2\" href=\"second.ncx\" media-type=\"application/x-dtbncx+xml\"/>\n";
  const std::string nav =
      "<item id=\"nav\" href=\"nav.xhtml\" media-type=\"application/xhtml+xml\" properties=\"nav\"/>\n";
  EXPECT_EQ(tocsOf(ncx, " toc=\"ncx\""), "nav -, ncx toc.ncx");
  EXPECT_EQ(tocsOf(ncx + nav, " toc=\"ncx\""), "nav nav.xhtml, ncx toc.ncx");
  EXPECT_EQ(tocsOf(nav, ""), "nav nav.xhtml, ncx -");
  EXPECT_EQ(tocsOf("", ""), "nav -, ncx -");
  // Where there are two, the spine names which. Where the spine names none,
  // or names an id that no item has, Package uses the first NCX file.
  EXPECT_EQ(tocsOf(ncx + second, " toc=\"ncx2\""), "nav -, ncx second.ncx");
  EXPECT_EQ(tocsOf(second + ncx, ""), "nav -, ncx second.ncx");
  EXPECT_EQ(tocsOf(ncx, " toc=\"no-such-id\""), "nav -, ncx toc.ncx");
  // Package trusts the spine, whatever media type the manifest lists.
  EXPECT_EQ(tocsOf("<item id=\"t\" href=\"toc.ncx\" media-type=\"text/xml\"/>\n", " toc=\"t\""), "nav -, ncx toc.ncx");
  // Of two items marked as the nav, Package uses the first.
  EXPECT_EQ(
      tocsOf(nav + "<item id=\"n2\" href=\"a.xhtml\" media-type=\"application/xhtml+xml\" properties=\"nav\"/>\n", ""),
      "nav nav.xhtml, ncx -");
  // A property that only contains "nav" is a different property.
  EXPECT_EQ(
      tocsOf("<item id=\"n\" href=\"nav.xhtml\" media-type=\"application/xhtml+xml\" properties=\"navigation\"/>\n",
             ""),
      "nav -, ncx -");
}

TEST(Package, FindsThePackageFileTheContainerNames) {
  const Files rest = {
      {"OEBPS/content.opf", Opf(kMetadata, "<item id=\"a\" href=\"a.xhtml\" media-type=\"application/xhtml+xml\"/>",
                                "<itemref idref=\"a\"/>")},
      {"OEBPS/a.xhtml", "a"},
      {"my book/content.opf",
       Opf("<dc:title>Spaced</dc:title>", "<item id=\"a\" href=\"a.xhtml\" media-type=\"application/xhtml+xml\"/>",
           "<itemref idref=\"a\"/>")},
      {"my book/a.xhtml", "a"}};
  const auto with = [&rest](const std::string& container) {
    Files files = rest;
    files.insert(files.begin(), {"META-INF/container.xml", container});
    return files;
  };
  PackageFixture f;
  // Two are named: the one whose media type states that it is a package is
  // the one, wherever it comes.
  ASSERT_EQ(f.Read(with("<container><rootfiles><rootfile full-path=\"other.pdf\" media-type=\"application/pdf\"/>"
                        "<rootfile full-path=\"OEBPS/content.opf\" media-type=\"Application/OEBPS-Package+XML\"/>"
                        "<rootfile full-path=\"my book/content.opf\" media-type=\"application/oebps-package+xml\"/>"
                        "</rootfiles></container>")),
            PackageStatus::kOk);
  EXPECT_EQ(f.package->PackagePath(), "OEBPS/content.opf");
  // Where none states its media type, Package uses the first.
  ASSERT_EQ(f.Read(with("<container><rootfile full-path=\"my book/content.opf\"/>"
                        "<rootfile full-path=\"OEBPS/content.opf\"/></container>")),
            PackageStatus::kOk);
  EXPECT_EQ(f.package->PackagePath(), "my book/content.opf");
  EXPECT_EQ(f.package->Title(), "Spaced");
  EXPECT_EQ(f.Spine(), std::vector<std::string>{"+ xhtml my book/a.xhtml"});
  // A path written the way a link is written, where no file has the path
  // exactly as written.
  ASSERT_EQ(f.Read(with(Container("my%20book/./content.opf"))), PackageStatus::kOk);
  EXPECT_EQ(f.package->PackagePath(), "my book/content.opf");
  EXPECT_EQ(f.Spine(), std::vector<std::string>{"+ xhtml my book/a.xhtml"});
  // A container that fails to parse after it names the package is still enough.
  ASSERT_EQ(f.Read(with("<container><rootfile full-path=\"OEBPS/content.opf\"/><oops></container>")),
            PackageStatus::kOk);
  EXPECT_EQ(f.package->PackagePath(), "OEBPS/content.opf");
}

TEST(Package, ReportsWhatIsMissingWhenABookHasNoPackage) {
  PackageFixture f;
  const Files rest = {
      {"content.opf", Opf(kMetadata, "<item id=\"a\" href=\"a.xhtml\" media-type=\"application/xhtml+xml\"/>",
                          "<itemref idref=\"a\"/>")},
      {"a.xhtml", "a"}};
  const auto with = [&rest](const std::string& name, const std::string& container) {
    Files files = rest;
    files.insert(files.begin(), {name, container});
    return files;
  };
  EXPECT_EQ(f.Read(rest), PackageStatus::kNoContainer);
  EXPECT_EQ(f.Read(with("OEBPS/container.xml", Container("content.opf"))), PackageStatus::kNoContainer)
      << "only META-INF/container.xml names the package";
  EXPECT_EQ(f.Read(with("META-INF/container.xml", "<container><rootfiles/></container>")), PackageStatus::kNoContainer);
  EXPECT_EQ(f.Read(with("META-INF/container.xml", "<container><rootfile full-path=\"\"/></container>")),
            PackageStatus::kNoContainer);
  EXPECT_EQ(f.Read(with("META-INF/container.xml", "not XML at all")), PackageStatus::kNoContainer);
  EXPECT_EQ(f.Read(with("META-INF/container.xml", "")), PackageStatus::kNoContainer);
  EXPECT_EQ(f.Read(with("META-INF/container.xml", Container(std::string(600, 'p') + ".opf"))),
            PackageStatus::kNoContainer);
  EXPECT_EQ(f.Read(with("META-INF/container.xml", Container("OEBPS/content.opf"))), PackageStatus::kNoPackage);
  EXPECT_EQ(f.Read(with("META-INF/container.xml", Container("https://example.com/content.opf"))),
            PackageStatus::kNoPackage);
  // Whatever went wrong, Package leaves nothing half read that could be
  // mistaken for an answer.
  EXPECT_TRUE(f.package->Spine().empty());
  EXPECT_EQ(f.package->Cover(), nullptr);
  EXPECT_EQ(f.package->Status(), PackageStatus::kNoPackage);
}

TEST(Package, RejectsAPackageFileThatListsNothingToRead) {
  PackageFixture f;
  const std::string item = "<item id=\"a\" href=\"a.xhtml\" media-type=\"application/xhtml+xml\"/>";
  const auto read = [&f](const std::string& opf) {
    return f.Read({{"META-INF/container.xml", Container("content.opf")}, {"content.opf", opf}, {"a.xhtml", "a"}});
  };
  EXPECT_EQ(read("this is not XML"), PackageStatus::kNotPackage);
  EXPECT_EQ(read(""), PackageStatus::kNotPackage);
  EXPECT_EQ(read("<html><body>some other XML</body></html>"), PackageStatus::kNotPackage);
  EXPECT_EQ(read(Opf(kMetadata, item, "")), PackageStatus::kNotPackage) << "an empty spine";
  EXPECT_EQ(read(Opf(kMetadata, "", "<itemref idref=\"a\"/>")), PackageStatus::kNotPackage)
      << "a spine that names nothing the manifest has";
  // A package that ends before its spine leaves Package nothing to use.
  const std::string whole = Opf(kMetadata, item, "<itemref idref=\"a\"/>");
  EXPECT_EQ(read(whole.substr(0, whole.find("<spine"))), PackageStatus::kNotPackage);
  // The parts must be where a package has them: an item counts only as an
  // item of the manifest, not as any element of that name anywhere.
  EXPECT_EQ(read("<package><metadata>" + item + "<itemref idref=\"a\"/></metadata></package>"),
            PackageStatus::kNotPackage);
  EXPECT_EQ(
      read("<package><manifest><group>" + item + "</group></manifest><spine><itemref idref=\"a\"/></spine></package>"),
      PackageStatus::kNotPackage);
  EXPECT_EQ(
      read("<package><manifest>" + item + "</manifest><spine><group><itemref idref=\"a\"/></group></spine></package>"),
      PackageStatus::kNotPackage);
}

// An element with the name of one of a package's parts, inside another of
// them, is not a part.
TEST(Package, RecognizesThePartsOfAPackageOnlyWhereAPackageHasThem) {
  const std::string opf =
      "<package><metadata><spine/><manifest/><dc:title>Nested</dc:title>"
      "<meta name=\"cover\" content=\"c\"/></metadata>"
      "<manifest><metadata/><spine/><item id=\"a\" href=\"a.xhtml\" media-type=\"application/xhtml+xml\"/>"
      "<item id=\"c\" href=\"c.png\" media-type=\"image/png\"/></manifest>"
      "<spine><manifest/><metadata/><itemref idref=\"a\"/></spine></package>";
  PackageFixture f;
  ASSERT_EQ(f.Read({{"META-INF/container.xml", Container("content.opf")},
                    {"content.opf", opf},
                    {"a.xhtml", "a"},
                    {"c.png", "c"}}),
            PackageStatus::kOk);
  EXPECT_EQ(f.package->Title(), "Nested");
  EXPECT_EQ(f.Spine(), std::vector<std::string>{"+ xhtml a.xhtml"});
  EXPECT_EQ(f.PathOf(f.package->Cover()), "c.png");
}

TEST(Package, KeepsWhatItReadFromAPackageBeforeAnError) {
  PackageFixture f;
  const std::string item = "<item id=\"a\" href=\"a.xhtml\" media-type=\"application/xhtml+xml\"/>";
  const std::string whole = Opf(kMetadata, item, "<itemref idref=\"a\"/>");
  // Cut off after its spine has begun, and with rubbish after its end.
  for (const std::string& damaged :
       {whole.substr(0, whole.find("</spine>")), whole + "<trailing>", whole.substr(0, whole.size() - 12)}) {
    ASSERT_EQ(
        f.Read({{"META-INF/container.xml", Container("content.opf")}, {"content.opf", damaged}, {"a.xhtml", "a"}}),
        PackageStatus::kOk);
    EXPECT_TRUE(f.package->CutShort());
    EXPECT_EQ(f.package->Title(), "The Book");
    EXPECT_EQ(f.Spine(), std::vector<std::string>{"+ xhtml a.xhtml"});
  }
  ASSERT_EQ(f.Read({{"META-INF/container.xml", Container("content.opf")}, {"content.opf", whole}, {"a.xhtml", "a"}}),
            PackageStatus::kOk);
  EXPECT_FALSE(f.package->CutShort());
}

TEST(Package, ReadsTheSpineWhereverItAppearsInThePackage) {
  // The spine comes before the manifest: a package should not do that, but
  // nothing stops it.
  const std::string opf =
      "<package><spine toc=\"n\"><itemref idref=\"b\"/><itemref idref=\"a\"/></spine>"
      "<manifest><item id=\"a\" href=\"a.xhtml\" media-type=\"application/xhtml+xml\"/>"
      "<item id=\"b\" href=\"b.xhtml\" media-type=\"application/xhtml+xml\"/>"
      "<item id=\"n\" href=\"toc.ncx\" media-type=\"application/x-dtbncx+xml\"/></manifest>"
      "<metadata><title>Backwards</title><meta name=\"cover\" content=\"missing\"/></metadata></package>";
  PackageFixture f;
  ASSERT_EQ(f.Read({{"META-INF/container.xml", Container("content.opf")},
                    {"content.opf", opf},
                    {"a.xhtml", "a"},
                    {"b.xhtml", "b"},
                    {"toc.ncx", "n"}}),
            PackageStatus::kOk);
  EXPECT_EQ(f.package->Title(), "Backwards");
  EXPECT_EQ(f.Spine(), (std::vector<std::string>{"+ xhtml b.xhtml", "+ xhtml a.xhtml"}));
  EXPECT_EQ(f.PathOf(f.package->Ncx()), "toc.ncx");

  // Package counts its memory the same way. When there is not enough for
  // the files, which here come last, Package reports that.
  const Files book = {{"META-INF/container.xml", Container("content.opf")},
                      {"content.opf", opf},
                      {"a.xhtml", "a"},
                      {"b.xhtml", "b"},
                      {"toc.ncx", "n"}};
  const std::size_t needed = (2 * 8) + (3 * 16);
  ASSERT_EQ(f.Read(book, needed), PackageStatus::kOk);
  EXPECT_EQ(f.package->MemoryUsed(), needed);
  EXPECT_EQ(f.PathOf(f.package->Ncx()), "toc.ncx");
  EXPECT_EQ(f.Read(book, needed - 16), PackageStatus::kNoMemory);
  EXPECT_EQ(f.Read(book, needed - 4), PackageStatus::kNoMemory);
}

// A book of `items` files, of which the first `documents` are its spine.
Files BigBook(int items, int documents) {
  std::string manifest;
  std::string spine;
  Files files = {{"META-INF/container.xml", Container("OEBPS/content.opf")}, {"OEBPS/content.opf", ""}};
  for (int i = 0; i < items; ++i) {
    const std::string name = "file-" + std::to_string(i) + ".xhtml";
    manifest +=
        "<item id=\"id" + std::to_string(i) + "\" href=\"text/" + name + "\" media-type=\"application/xhtml+xml\"/>\n";
    if (i < documents) {
      spine += "<itemref idref=\"id" + std::to_string(i) + "\"/>";
    }
    files.emplace_back("OEBPS/text/" + name, std::to_string(i));
  }
  files[1].second = Opf(kMetadata, manifest, spine);
  return files;
}

TEST(Package, NeedsSixteenBytesAFileAndEightADocument) {
  ASSERT_EQ(sizeof(bn::epub::SpineItem), 8u);
  const Files book = BigBook(100, 40);
  const std::size_t forFiles = 1'600;         // 100 files at 16 bytes,
  const std::size_t needed = forFiles + 320;  // and 40 documents at 8.
  PackageFixture f;
  ASSERT_EQ(f.Read(book, needed), PackageStatus::kOk);
  EXPECT_EQ(f.package->MemoryUsed(), needed);
  EXPECT_EQ(f.package->ManifestItems(), 100u);
  ASSERT_EQ(f.package->Spine().size(), 40u);
  EXPECT_EQ(f.PathOf(f.EntryOf(f.package->Spine()[39])), "OEBPS/text/file-39.xhtml");
  for (const bn::epub::SpineItem& item : f.package->Spine()) {
    EXPECT_TRUE(item.present);
  }
  // With room to spare, Package uses no more.
  ASSERT_EQ(f.Read(book, 4 * needed), PackageStatus::kOk);
  EXPECT_EQ(f.package->MemoryUsed(), needed);

  // With one file's worth of memory too little, or one document's, Package
  // rejects the book, and leaves nothing half listed.
  EXPECT_EQ(f.Read(book, needed - 4), PackageStatus::kNoMemory);
  EXPECT_TRUE(f.package->Spine().empty());
  EXPECT_EQ(f.Read(book, forFiles + 12), PackageStatus::kNoMemory);
  EXPECT_EQ(f.Read(book, forFiles), PackageStatus::kNoMemory);
  EXPECT_EQ(f.Read(book, forFiles - 4), PackageStatus::kNoMemory);
  EXPECT_EQ(f.Read(book, forFiles - 16), PackageStatus::kNoMemory);
  EXPECT_EQ(f.Read(book, 0), PackageStatus::kNoMemory);
  EXPECT_EQ(f.Read(book, 3), PackageStatus::kNoMemory);
  EXPECT_EQ(f.Read({{"mimetype", "not a book at all"}}, 0), PackageStatus::kNoMemory)
      << "reported before anything is read";
}

TEST(Package, ReadsABookOfManyFilesInLittleMemory) {
  // Larger than the largest book that has been seen: 800 files, 400 of
  // them documents.
  const Files book = BigBook(800, 400);
  PackageFixture f;
  ASSERT_EQ(f.Read(book, 16'000), PackageStatus::kOk);
  EXPECT_EQ(f.package->MemoryUsed(), 16'000u) << "800 files at 16 bytes and 400 documents at 8";
  ASSERT_EQ(f.package->Spine().size(), 400u);
  EXPECT_EQ(f.PathOf(f.EntryOf(f.package->Spine()[0])), "OEBPS/text/file-0.xhtml");
  EXPECT_EQ(f.PathOf(f.EntryOf(f.package->Spine()[399])), "OEBPS/text/file-399.xhtml");
  EXPECT_EQ(f.EntryOf(f.package->Spine()[217]).size, 3u) << "the file that contains \"217\"";
}

TEST(Package, ReadsTheSameBookInTwoBlocksAsInOneHoweverTheMemoryIsDivided) {
  // The small book's manifest lists pictures, a file that the spine lists
  // twice and others, and the big one's fills either block.
  for (const Files& book : {BookWithPictures(), BigBook(100, 40)}) {
    PackageFixture f;
    ASSERT_EQ(f.Read(book), PackageStatus::kOk);
    const std::uint32_t whole = f.Checksum();
    const std::size_t needed = f.package->MemoryUsed();
    const std::size_t items = f.package->ManifestItems();
    const std::vector<std::string> spine = f.Spine();
    std::vector<std::size_t> indexes;
    std::vector<std::size_t> pictures;
    for (const auto& [path, contents] : book) {
      indexes.push_back(f.package->SpineIndexOf(path));
      pictures.push_back(f.package->PictureOf(path).index);
    }
    for (std::size_t lentItems = 0; lentItems <= items; ++lentItems) {
      // Each block is exactly as large as its share of the records, so that
      // AddressSanitizer reports a record that goes past either end.
      const std::size_t lentBytes = lentItems * 16;
      std::vector<std::uint8_t> own(needed - lentBytes, 0xEE);
      std::vector<std::uint8_t> lent(lentBytes, 0xEE);
      f.package = std::make_unique<Package>(own, lent);
      ASSERT_EQ(f.ReadInSteps(), PackageStatus::kOk) << lentItems;
      EXPECT_EQ(f.package->MemoryUsed(), needed) << lentItems;
      ASSERT_EQ(f.Checksum(), whole) << lentItems;
      EXPECT_EQ(f.Spine(), spine) << lentItems;
      for (std::size_t i = 0; i < book.size(); ++i) {
        ASSERT_EQ(f.package->SpineIndexOf(book[i].first), indexes[i]) << lentItems << " " << book[i].first;
        ASSERT_EQ(f.package->PictureOf(book[i].first).index, pictures[i]) << lentItems << " " << book[i].first;
      }
      // One record too little in either block is too little.
      if (lentItems > 0) {
        Package less(own, std::span<std::uint8_t>(lent).first(lentBytes - 4));
        EXPECT_EQ(less.Read(f.archive, f.entries, f.reader, f.xml), PackageStatus::kNoMemory) << lentItems;
      }
      Package less(std::span<std::uint8_t>(own).first(own.size() - 4), lent);
      EXPECT_EQ(less.Read(f.archive, f.entries, f.reader, f.xml), PackageStatus::kNoMemory) << lentItems;
    }
  }
}

TEST(Package, GivesBackTheLentBlockWithItsOwn) {
  PackageFixture f;
  ASSERT_EQ(f.Read(BookWithPictures()), PackageStatus::kOk);
  const std::uint32_t whole = f.Checksum();
  // A lent block may begin anywhere. This one has room for two files.
  alignas(8) std::array<std::uint8_t, 40> lent{};
  const std::span<std::uint8_t> crooked = std::span(lent).subspan(1, 38);
  f.package->UseMemory(f.memory, crooked);
  ASSERT_EQ(f.package->Read(f.archive, f.entries, f.reader, f.xml), PackageStatus::kOk);
  EXPECT_EQ(f.Checksum(), whole);
  EXPECT_TRUE(std::ranges::any_of(lent, [](std::uint8_t byte) { return byte != 0; }));
  f.package->ForgetFiles();
  std::ranges::fill(lent, std::uint8_t{0x55});
  std::ranges::fill(f.memory, std::uint8_t{0x55});
  EXPECT_EQ(f.package->SpineIndexOf("OEBPS/text/a.xhtml"), Package::kNotInSpine);
  EXPECT_EQ(f.package->Begin(f.archive, f.entries, f.reader, f.xml), PackageStatus::kNoMemory);
  // Given only its own block again, it leaves the other alone.
  f.package->UseMemory(f.memory);
  ASSERT_EQ(f.package->Read(f.archive, f.entries, f.reader, f.xml), PackageStatus::kOk);
  EXPECT_EQ(f.Checksum(), whole);
  EXPECT_TRUE(std::ranges::all_of(lent, [](std::uint8_t byte) { return byte == 0x55; }));
}

TEST(PackageChecksum, ReportsAnEntryThatItCannotRead) {
  PackageFixture f;
  ASSERT_EQ(f.Read(BigBook(200, 200)), PackageStatus::kOk);
  f.storage.failReads = true;
  const std::expected<std::uint32_t, bn::epub::ZipStatus> checksum = bn::epub::PackageChecksum(*f.package, f.archive);
  ASSERT_FALSE(checksum.has_value());
  EXPECT_EQ(checksum.error(), bn::epub::ZipStatus::kStorageFailed);
}

TEST(Package, ReadsNoMoreOfAPackageFileOnceItHasRunOutOfMemory) {
  // A package file of over 70 KB, stored uncompressed, and room for ten of its
  // 800 files. Reading it to its end would take eighteen reads of storage.
  const Files book = BigBook(800, 400);
  ASSERT_GT(book[1].second.size(), 70'000u);
  ZipBuilder builder;
  for (const auto& [path, contents] : book) {
    builder.Add(path, BytesOf(contents));
  }
  PackageFixture f;
  const std::size_t before = f.storage.reads.size();
  ASSERT_EQ(f.ReadZip(builder.Finish(), 160), PackageStatus::kNoMemory);
  EXPECT_LE(f.storage.reads.size() - before, 8u);
}

TEST(Package, UsesMemoryThatStartsAtAnyAlignment) {
  const Files book = BigBook(20, 10);
  for (std::size_t offset = 1; offset < 8; ++offset) {
    PackageFixture f;
    ZipBuilder builder;
    for (const auto& [path, contents] : book) {
      builder.Add(path, BytesOf(contents));
    }
    f.storage.Put("/book.epub", builder.Finish());
    ASSERT_EQ(f.directory.Open(f.storage, "/book.epub", bn::core::OpenMode::kRead), StorageStatus::kOk);
    ASSERT_EQ(f.entries.Open(f.storage, "/book.epub", bn::core::OpenMode::kRead), StorageStatus::kOk);
    ASSERT_EQ(f.archive.Open(f.directory), bn::epub::ZipStatus::kOk);
    alignas(8) std::array<std::uint8_t, 2048> memory{};
    Package package{std::span<std::uint8_t>(memory).subspan(offset, 1024)};
    ASSERT_EQ(package.Read(f.archive, f.entries, f.reader, f.xml), PackageStatus::kOk) << offset;
    ASSERT_EQ(package.Spine().size(), 10u);
    EXPECT_EQ(reinterpret_cast<std::uintptr_t>(package.Spine().data()) % alignof(bn::epub::SpineItem), 0u);
    EXPECT_GE(reinterpret_cast<const std::uint8_t*>(package.Spine().data()), memory.data() + offset);
  }
}

TEST(Package, ReportsABookItCannotRead) {
  // Storage that fails.
  PackageFixture failing;
  ASSERT_EQ(failing.Read(Epub2Book()), PackageStatus::kOk);
  failing.storage.failReads = true;
  failing.directory.Close();
  ASSERT_EQ(failing.directory.Open(failing.storage, "/book.epub", bn::core::OpenMode::kRead), StorageStatus::kOk);
  EXPECT_EQ(failing.package->Read(failing.archive, failing.entries, failing.reader, failing.xml),
            PackageStatus::kUnreadable);
  EXPECT_TRUE(failing.package->Spine().empty());

  // A package file whose bytes do not match its checksum: the test changes
  // one letter of its title to another, so the file is still valid XML.
  ZipBuilder builder;
  const Files book = Epub2Book();
  for (const auto& [path, contents] : book) {
    builder.Add(path, BytesOf(contents));
  }
  Bytes zip = builder.Finish();
  zip.at(builder.At(2).data + book[2].second.find("The Book")) ^= 0x01U;
  PackageFixture damaged;
  EXPECT_EQ(damaged.ReadZip(zip), PackageStatus::kUnreadable);

  // A parser with too little memory to parse anything.
  PackageFixture small;
  std::vector<std::uint8_t> tiny(256);
  bn::epub::XmlParser smallParser(tiny);
  ZipBuilder plain;
  for (const auto& [path, contents] : book) {
    plain.Add(path, BytesOf(contents));
  }
  small.storage.Put("/book.epub", plain.Finish());
  ASSERT_EQ(small.directory.Open(small.storage, "/book.epub", bn::core::OpenMode::kRead), StorageStatus::kOk);
  ASSERT_EQ(small.entries.Open(small.storage, "/book.epub", bn::core::OpenMode::kRead), StorageStatus::kOk);
  ASSERT_EQ(small.archive.Open(small.directory), bn::epub::ZipStatus::kOk);
  std::vector<std::uint8_t> memory(4096);
  Package package(memory);
  EXPECT_EQ(package.Read(small.archive, small.entries, small.reader, smallParser), PackageStatus::kNoMemory);
}

TEST(Package, ReportsADirectoryInWhichItCannotFindTheFilesItNeeds) {
  ZipBuilder builder;
  const Files book = Epub2Book();
  for (const auto& [path, contents] : book) {
    builder.Add(path, BytesOf(contents));
  }
  Bytes zip = builder.Finish();
  // The record of the second-to-last file no longer begins as a record
  // does. container.xml and the package come before it, and Package finds
  // them. The last document of the spine comes after it, and Package cannot
  // find it.
  zip.at(builder.At(book.size() - 2).record) ^= 0xFFU;
  PackageFixture f;
  EXPECT_EQ(f.ReadZip(zip), PackageStatus::kUnreadable);
  EXPECT_TRUE(f.package->Spine().empty());
  // The cover and the NCX come before it too, and Package found them, but
  // it does not return them either.
  EXPECT_EQ(f.package->Cover(), nullptr);
  EXPECT_EQ(f.package->Ncx(), nullptr);
  // And Package reports no file as part of a spine that it does not return.
  EXPECT_EQ(f.package->SpineIndexOf("OEBPS/text/cover.xhtml"), Package::kNotInSpine);
  EXPECT_EQ(f.package->SpineIndexOf("OEBPS/text/chapter1.xhtml"), Package::kNotInSpine);
}

TEST(Package, SkipsAFileWithANameLongerThanAnyItKeeps) {
  Files files = Epub2Book();
  files.insert(files.begin() + 3, {"OEBPS/" + std::string(700, 'n') + ".xhtml", "long"});
  PackageFixture f;
  ASSERT_EQ(f.Read(files), PackageStatus::kOk);
  EXPECT_EQ(f.package->Spine().size(), 4u);
  for (const bn::epub::SpineItem& item : f.package->Spine()) {
    EXPECT_TRUE(item.present);
  }
}

TEST(Package, CanReadOneBookAfterAnother) {
  PackageFixture f;
  ASSERT_EQ(f.Read(Epub2Book()), PackageStatus::kOk);
  Package& package = *f.package;
  // The same Package reads another book, and keeps nothing from the first.
  ZipBuilder builder;
  builder.Add("META-INF/container.xml", BytesOf(Container("p.opf")));
  builder.Add("p.opf", BytesOf(Opf("<dc:title>Second</dc:title>",
                                   "<item id=\"x\" href=\"x.xhtml\" media-type=\"application/xhtml+xml\"/>",
                                   "<itemref idref=\"x\"/>", "")));
  builder.Add("x.xhtml", BytesOf("x"));
  f.directory.Close();
  f.entries.Close();
  f.storage.Put("/second.epub", builder.Finish());
  ASSERT_EQ(f.directory.Open(f.storage, "/second.epub", bn::core::OpenMode::kRead), StorageStatus::kOk);
  ASSERT_EQ(f.entries.Open(f.storage, "/second.epub", bn::core::OpenMode::kRead), StorageStatus::kOk);
  ASSERT_EQ(f.archive.Open(f.directory), bn::epub::ZipStatus::kOk);
  ASSERT_EQ(package.Read(f.archive, f.entries, f.reader, f.xml), PackageStatus::kOk);
  EXPECT_EQ(package.Title(), "Second");
  EXPECT_EQ(package.Author(), "");
  EXPECT_EQ(package.Language(), "");
  EXPECT_EQ(package.PackagePath(), "p.opf");
  EXPECT_EQ(package.ManifestItems(), 1u);
  EXPECT_EQ(f.Spine(), std::vector<std::string>{"+ xhtml x.xhtml"});
  EXPECT_EQ(package.Cover(), nullptr);
  EXPECT_EQ(package.Ncx(), nullptr);
  EXPECT_EQ(package.MemoryUsed(), 16u + 8);

  // And the first book again: Package finds what it names as it did the
  // first time.
  f.directory.Close();
  f.entries.Close();
  ASSERT_EQ(f.directory.Open(f.storage, "/book.epub", bn::core::OpenMode::kRead), StorageStatus::kOk);
  ASSERT_EQ(f.entries.Open(f.storage, "/book.epub", bn::core::OpenMode::kRead), StorageStatus::kOk);
  ASSERT_EQ(f.archive.Open(f.directory), bn::epub::ZipStatus::kOk);
  ASSERT_EQ(package.Read(f.archive, f.entries, f.reader, f.xml), PackageStatus::kOk);
  EXPECT_EQ(package.Title(), "The Book");
  EXPECT_EQ(f.PathOf(package.Cover()), "OEBPS/images/cover.jpg");
  EXPECT_EQ(f.PathOf(package.Ncx()), "OEBPS/toc.ncx");
  EXPECT_EQ(package.Spine().size(), 4u);
}

TEST(Package, CountsThePackagesItReads) {
  PackageFixture f;
  const std::uint32_t read = CounterNow("packages_read");
  const std::uint32_t failed = CounterNow("packages_failed");
  ASSERT_EQ(f.Read(Epub2Book()), PackageStatus::kOk);
  EXPECT_EQ(f.Read({{"mimetype", "x"}}), PackageStatus::kNoContainer);
  EXPECT_EQ(CounterNow("packages_read") - read, 2u);
  EXPECT_EQ(CounterNow("packages_failed") - failed, 1u);
}

TEST(Package, ReturnsTheSpineIndexOfAPath) {
  PackageFixture f;
  EXPECT_EQ(f.package, nullptr);
  ASSERT_EQ(f.Read(Epub2Book()), PackageStatus::kOk);
  const Package& package = *f.package;
  EXPECT_EQ(package.SpineIndexOf("OEBPS/text/cover.xhtml"), 0u);
  EXPECT_EQ(package.SpineIndexOf("OEBPS/text/chapter2.xhtml"), 2u);
  EXPECT_EQ(package.SpineIndexOf("OEBPS/text/notes.xhtml"), 3u) << "linear or not, it is a document of the spine";
  // A file of the book that is not a document of the spine, a file that is
  // not in the book, and a path that is not written the way paths within a
  // book are written.
  EXPECT_EQ(package.SpineIndexOf("OEBPS/styles/main.css"), Package::kNotInSpine);
  EXPECT_EQ(package.SpineIndexOf("OEBPS/text/chapter3.xhtml"), Package::kNotInSpine);
  EXPECT_EQ(package.SpineIndexOf("text/chapter2.xhtml"), Package::kNotInSpine);
  EXPECT_EQ(package.SpineIndexOf("/OEBPS/text/chapter2.xhtml"), Package::kNotInSpine);
  EXPECT_EQ(package.SpineIndexOf(""), Package::kNotInSpine);

  // A document that the spine has twice is at its first place. A document
  // that the book lists and lacks is still a document of the spine. Of two
  // files with one path, SpineIndexOf() finds the one that the spine uses.
  const std::string manifest =
      "<item id=\"extra\" href=\"b.xhtml\" media-type=\"application/xhtml+xml\"/>"
      "<item id=\"a\" href=\"a.xhtml\" media-type=\"application/xhtml+xml\"/>"
      "<item id=\"b\" href=\"b.xhtml\" media-type=\"application/xhtml+xml\"/>"
      "<item id=\"gone\" href=\"gone.xhtml\" media-type=\"application/xhtml+xml\"/>";
  ASSERT_EQ(f.Read({{"META-INF/container.xml", Container("content.opf")},
                    {"content.opf", Opf(kMetadata, manifest,
                                        "<itemref idref=\"nothing\"/><itemref idref=\"b\"/><itemref idref=\"a\"/>"
                                        "<itemref idref=\"gone\"/><itemref idref=\"b\"/>")},
                    {"a.xhtml", "a"},
                    {"b.xhtml", "b"}}),
            PackageStatus::kOk);
  EXPECT_EQ(f.package->SpineIndexOf("b.xhtml"), 0u);
  EXPECT_EQ(f.package->SpineIndexOf("a.xhtml"), 1u);
  EXPECT_EQ(f.package->SpineIndexOf("gone.xhtml"), 2u);
  EXPECT_FALSE(f.package->Spine()[2].present);
  EXPECT_EQ(f.package->SpineIndexOf("OEBPS/text/cover.xhtml"), Package::kNotInSpine) << "from the previous book";

  // Where the spine uses both of two files with one path, SpineIndexOf()
  // still returns the file's first place, whichever of the two items is there.
  const std::string twice =
      "<item id=\"x1\" href=\"x.xhtml\" media-type=\"application/xhtml+xml\"/>"
      "<item id=\"x2\" href=\"x.xhtml\" media-type=\"application/xhtml+xml\"/>"
      "<item id=\"a\" href=\"a.xhtml\" media-type=\"application/xhtml+xml\"/>";
  ASSERT_EQ(f.Read({{"META-INF/container.xml", Container("content.opf")},
                    {"content.opf",
                     Opf(kMetadata, twice, "<itemref idref=\"a\"/><itemref idref=\"x2\"/><itemref idref=\"x1\"/>")},
                    {"a.xhtml", "a"},
                    {"x.xhtml", "x"}}),
            PackageStatus::kOk);
  EXPECT_EQ(f.package->SpineIndexOf("x.xhtml"), 1u);
  EXPECT_EQ(f.package->SpineIndexOf("a.xhtml"), 0u);

  // In a book that Package could not read, no path is in the spine.
  ASSERT_EQ(
      f.Read({{"META-INF/container.xml", Container("content.opf")},
              {"content.opf", Opf(kMetadata, manifest, "<itemref idref=\"a\"/><itemref idref=\"b\"/>") + "<oops>"},
              {"a.xhtml", "a"},
              {"b.xhtml", "b"}},
             40),
      PackageStatus::kNoMemory);
  EXPECT_EQ(f.package->SpineIndexOf("a.xhtml"), Package::kNotInSpine);
  // Nor in a Package that has read no book.
  std::array<std::uint8_t, 256> memory{};
  const Package unread(memory);
  EXPECT_EQ(unread.SpineIndexOf("a.xhtml"), Package::kNotInSpine);
}

// Returns an entry as the checksum's lines show it, from what the ZIP
// file's directory records for the file of that name.
std::string EntryLine(PackageFixture& f, const std::string& name) {
  const std::expected<bn::epub::ZipEntry, bn::epub::ZipStatus> read = f.archive.Find(name);
  EXPECT_TRUE(read.has_value()) << name;
  const bn::epub::ZipEntry found = read.value_or(bn::epub::ZipEntry{});
  std::array<char, 16> crc{};
  std::snprintf(crc.data(), crc.size(), "%08x", static_cast<unsigned>(found.crc32));
  return std::to_string(found.headerOffset) + " " + std::to_string(found.size) + " " + crc.data();
}

std::uint32_t ChecksumOf(const std::string& lines) { return bn::core::Crc32(BytesOf(lines)); }

TEST(PackageChecksum, ChecksumsLinesThatDescribeWhatThePackageContains) {
  PackageFixture f;
  ASSERT_EQ(f.Read(Epub2Book()), PackageStatus::kOk);
  const std::string lines =
      "title: The Book\nauthor: A. Writer\nlanguage: en\npackage: OEBPS/content.opf\n"
      "manifest: 7\ncover: jpeg " +
      EntryLine(f, "OEBPS/images/cover.jpg") + "\nnav: -\nncx: " + EntryLine(f, "OEBPS/toc.ncx") +
      "\nspine: 4\n+ xhtml " + EntryLine(f, "OEBPS/text/cover.xhtml") + "\n+ xhtml " +
      EntryLine(f, "OEBPS/text/chapter1.xhtml") + "\n+ xhtml " + EntryLine(f, "OEBPS/text/chapter2.xhtml") +
      "\n- xhtml " + EntryLine(f, "OEBPS/text/notes.xhtml") + "\nunknown: 0\ncut short: 0\n";
  EXPECT_EQ(f.Checksum(), ChecksumOf(lines)) << lines;
  // The lines write numbers in the usual way: a number with all its digits,
  // and a checksum with its leading zeros.
  EXPECT_NE(lines.find(" 20 "), std::string::npos) << "the cover picture is 20 bytes long: " << lines;
}

TEST(PackageChecksum, CoversEveryPartOfABookWithLittleInIt) {
  // No title, author or language, no cover, an EPUB 3 table of contents, a
  // document that is not in the book, two that the manifest lacks, and a
  // package file that becomes invalid after its spine.
  const std::string opf =
      "<package><metadata/><manifest>"
      "<item id=\"a\" href=\"a.xhtml\" media-type=\"application/xhtml+xml\"/>"
      "<item id=\"gone\" href=\"gone.xhtml\" media-type=\"text/css\"/>"
      "<item id=\"n\" href=\"nav.xhtml\" media-type=\"application/xhtml+xml\" properties=\"nav\"/>"
      "</manifest><spine><itemref idref=\"x\"/><itemref idref=\"gone\" linear=\"no\"/><itemref idref=\"a\"/>"
      "<itemref idref=\"y\"/></spine><oops>";
  PackageFixture f;
  ASSERT_EQ(f.Read({{"META-INF/container.xml", Container("p.opf")},
                    {"p.opf", opf},
                    {"a.xhtml", std::string(123'456, 'a')},
                    {"nav.xhtml", "n"}}),
            PackageStatus::kOk);
  const std::string lines =
      "title: -\nauthor: -\nlanguage: -\npackage: p.opf\nmanifest: 3\ncover: -\nnav: " + EntryLine(f, "nav.xhtml") +
      "\nncx: -\nspine: 2\n- css ?\n+ xhtml " + EntryLine(f, "a.xhtml") + "\nunknown: 2\ncut short: 1\n";
  EXPECT_EQ(f.Checksum(), ChecksumOf(lines)) << lines;
  EXPECT_NE(lines.find(" 123456 "), std::string::npos) << lines;
}

TEST(PackageChecksum, ChangesWithAnythingThePackageContains) {
  const std::string item =
      "<item id=\"a\" href=\"a.xhtml\" media-type=\"application/xhtml+xml\"/>"
      "<item id=\"b\" href=\"b.xhtml\" media-type=\"application/xhtml+xml\"/>";
  const auto checksumOf = [](const std::string& opf, const std::string& chapter = "a") {
    PackageFixture f;
    EXPECT_EQ(f.Read({{"META-INF/container.xml", Container("content.opf")},
                      {"content.opf", opf},
                      {"a.xhtml", chapter},
                      {"b.xhtml", "b"}}),
              PackageStatus::kOk);
    return f.Checksum();
  };
  const std::string spine = "<itemref idref=\"a\"/><itemref idref=\"b\"/>";
  const std::uint32_t book = checksumOf(Opf(kMetadata, item, spine));
  EXPECT_EQ(checksumOf(Opf(kMetadata, item, spine)), book) << "the same book twice";
  const std::vector<std::string> others = {
      Opf("<dc:title>The Boot</dc:title><dc:creator>A. Writer</dc:creator><dc:language>en</dc:language>", item, spine),
      Opf("<dc:title>The Book</dc:title><dc:creator>B. Writer</dc:creator><dc:language>en</dc:language>", item, spine),
      Opf("<dc:title>The Book</dc:title><dc:creator>A. Writer</dc:creator><dc:language>fr</dc:language>", item, spine),
      Opf(kMetadata, item + "<item id=\"c\" href=\"c.css\" media-type=\"text/css\"/>", spine),
      Opf(kMetadata, item, "<itemref idref=\"b\"/><itemref idref=\"a\"/>"),
      Opf(kMetadata, item, "<itemref idref=\"a\"/><itemref idref=\"b\" linear=\"no\"/>"),
      Opf(kMetadata, item, spine + "<itemref idref=\"nothing\"/>"),
      Opf(kMetadata, item, "<itemref idref=\"a\"/>"),
      Opf(kMetadata, item + "<item id=\"p\" href=\"b.xhtml\" media-type=\"image/png\" properties=\"cover-image\"/>",
          spine),
      Opf(kMetadata, item + "<item id=\"n\" href=\"b.xhtml\" media-type=\"text/html\" properties=\"nav\"/>", spine),
      Opf(kMetadata, item + "<item id=\"ncx\" href=\"b.xhtml\" media-type=\"text/html\"/>", spine),
      Opf(kMetadata, item, spine) + "<oops>",
  };
  std::vector<std::uint32_t> seen = {book};
  for (const std::string& other : others) {
    const std::uint32_t checksum = checksumOf(other);
    EXPECT_EQ(std::count(seen.begin(), seen.end(), checksum), 0) << other;
    seen.push_back(checksum);
  }
  // And with a document's contents, which its entry's checksum covers.
  EXPECT_NE(checksumOf(Opf(kMetadata, item, spine), "A"), book);
}

// ---- A piece at a time ----

TEST(Package, ReadsInStepsAndReportsNothingAboutTheBookUntilTheEnd) {
  PackageFixture f;
  ASSERT_EQ(f.Read(Epub2Book()), PackageStatus::kOk);
  const std::uint32_t whole = f.Checksum();
  // Finding two files, parsing each, matching, and finding the rest: no
  // fewer steps than that.
  EXPECT_GE(f.steps, 6u);

  // Again by hand, checking what Package reports about the book at every step.
  ASSERT_EQ(f.package->Begin(f.archive, f.entries, f.reader, f.xml), PackageStatus::kOk);
  std::size_t steps = 0;
  bool more = true;
  while (more) {
    EXPECT_EQ(f.package->Status(), PackageStatus::kOk);
    EXPECT_TRUE(f.package->Spine().empty());
    EXPECT_EQ(f.package->Cover(), nullptr);
    EXPECT_EQ(f.package->Nav(), nullptr);
    EXPECT_EQ(f.package->Ncx(), nullptr);
    EXPECT_EQ(f.package->SpineIndexOf("OEBPS/text/chapter1.xhtml"), Package::kNotInSpine);
    more = f.package->Step();
    ++steps;
  }
  EXPECT_EQ(steps, f.steps);
  EXPECT_EQ(f.package->Status(), PackageStatus::kOk);
  EXPECT_EQ(f.package->Spine().size(), 4u);
  EXPECT_EQ(f.package->SpineIndexOf("OEBPS/text/chapter1.xhtml"), 1u);
  EXPECT_EQ(f.Checksum(), whole);

  // Once the reading is over, Step() has nothing more to do, and calling it
  // changes nothing.
  EXPECT_FALSE(f.package->Step());
  EXPECT_EQ(f.Checksum(), whole);

  // Reading the whole package in one call yields the same result.
  EXPECT_EQ(f.package->Read(f.archive, f.entries, f.reader, f.xml), PackageStatus::kOk);
  EXPECT_EQ(f.Checksum(), whole);
}

TEST(Package, BeginsAgainCleanlyPartWayThroughAReading) {
  PackageFixture f;
  ASSERT_EQ(f.Read(Epub2Book()), PackageStatus::kOk);
  const std::uint32_t whole = f.Checksum();
  // Drops the reading after each number of steps it can be dropped after,
  // and begins it again: nothing that the dropped reading did appears in
  // the result.
  for (std::size_t dropAfter = 0; dropAfter < f.steps; ++dropAfter) {
    ASSERT_EQ(f.package->Begin(f.archive, f.entries, f.reader, f.xml), PackageStatus::kOk);
    for (std::size_t step = 0; step < dropAfter; ++step) {
      ASSERT_TRUE(f.package->Step()) << dropAfter;
    }
    ASSERT_EQ(f.ReadInSteps(), PackageStatus::kOk) << dropAfter;
    ASSERT_EQ(f.Checksum(), whole) << dropAfter;
  }
}

TEST(Package, TakesShortStepsThroughAZipFileOfThousandsOfEntries) {
  // A book that lists a file that its ZIP file lacks, in a ZIP file with
  // five thousand others: Package has to read the directory to its
  // end to know that the file is not there. However many entries there are,
  // a step looks at only so many of them.
  Files files = Epub2Book();
  files[2].second = Opf(kMetadata,
                        "<item id=\"ch1\" href=\"text/chapter1.xhtml\" media-type=\"application/xhtml+xml\"/>\n"
                        "<item id=\"gone\" href=\"text/gone.xhtml\" media-type=\"application/xhtml+xml\"/>\n",
                        "<itemref idref=\"ch1\"/><itemref idref=\"gone\"/>");
  ZipBuilder builder;
  for (const auto& [path, contents] : files) {
    builder.Add(path, BytesOf(contents), {.deflate = true});
  }
  for (int i = 0; i < 5'000; ++i) {
    builder.Add("OEBPS/images/picture-" + std::to_string(i) + ".jpg", BytesOf("p"));
  }
  PackageFixture f;
  f.countRecords = true;
  ASSERT_EQ(f.ReadZip(builder.Finish()), PackageStatus::kOk);
  ASSERT_EQ(f.package->Spine().size(), 2u);
  EXPECT_TRUE(f.package->Spine()[0].present);
  EXPECT_FALSE(f.package->Spine()[1].present);
  EXPECT_LE(f.mostRecordsByAStep, Package::kEntriesPerStep);
  EXPECT_GE(f.steps, 5'000 / Package::kEntriesPerStep);
  // The names here are short: a step that looks at sixteen entries reads
  // one block of the directory, or none.
  EXPECT_LE(f.mostReadByAStep, 2u * 4096u);
}

TEST(Package, TakesShortStepsThroughADirectoryWhoseRecordsLieFarApart) {
  // Each record of the directory is followed by 40 KB that belongs to it
  // and means nothing, so that each record is in a separate block of the
  // file. A step that looked at sixteen of these records would read sixteen
  // blocks, but a step stops when it has gone 4 KB through the directory.
  const Files files = Epub2Book();
  ZipBuilder builder;
  for (int i = 0; i < 20; ++i) {
    builder.Add("padding/before-" + std::to_string(i), BytesOf("p"), {.recordExtra = Bytes(40'000, 0)});
  }
  for (const auto& [path, contents] : files) {
    builder.Add(path, BytesOf(contents), {.deflate = true, .recordExtra = Bytes(40'000, 0)});
  }
  PackageFixture reference;
  ASSERT_EQ(reference.Read(files), PackageStatus::kOk);
  PackageFixture f;
  f.countRecords = true;
  ASSERT_EQ(f.ReadZip(builder.Finish()), PackageStatus::kOk);
  EXPECT_EQ(f.Spine(), reference.Spine());
  EXPECT_EQ(f.PathOf(f.package->Cover()), "OEBPS/images/cover.jpg");
  EXPECT_EQ(f.PathOf(f.package->Ncx()), "OEBPS/toc.ncx");
  EXPECT_LE(f.mostRecordsByAStep, 2u);
  EXPECT_LE(f.mostReadByAStep, 3u * 4096u);
}

TEST(Package, MatchesALongSpineToALongManifestInManySteps) {
  // Fifteen hundred documents, and Package looks for each one's id through
  // a manifest of fifteen hundred files: over two million comparisons, of
  // which a step makes only so many. The matching reads nothing, so the
  // test shows it by the number of steps. That number is at least the steps
  // that the matching needs, on top of the fewest the rest can take: one
  // for each kilobyte of the package file and one for each sixteen entries
  // of the directory.
  constexpr std::size_t kFiles = 1'500;
  const Files files = BigBook(static_cast<int>(kFiles), static_cast<int>(kFiles));
  PackageFixture f;
  ASSERT_EQ(f.Read(files, 131'072), PackageStatus::kOk);
  EXPECT_EQ(f.package->Spine().size(), kFiles);
  EXPECT_EQ(f.package->UnknownSpineItems(), 0u);
  const std::size_t parsing = files[1].second.size() / 1024;
  const std::size_t finding = files.size() / Package::kEntriesPerStep;
  const std::size_t matching = kFiles * kFiles / Package::kComparesPerStep;
  EXPECT_GT(matching, 100u);
  EXPECT_GE(f.steps, parsing + finding + matching);
}

TEST(Package, FindsAFileThatHundredsOfIdsNameInOneWalkOfTheSpine) {
  // A manifest that gives one file six hundred ids, the first of them marked
  // as the nav, and a spine that lists each id twice: twelve hundred
  // documents that are all one entry of the ZIP file. Package finds them all
  // in one walk of the spine, not in one walk for each id, so the step that
  // reaches the entry makes no more comparisons than a step may
  // (ReadInSteps() checks every step).
  constexpr int kIds = 600;
  std::string manifest;
  std::string spine;
  for (int i = 0; i < kIds; ++i) {
    const std::string id = "id" + std::to_string(i);
    manifest += "<item id=\"" + id + "\" href=\"text/same.xhtml\" media-type=\"application/xhtml+xml\"" +
                (i == 0 ? " properties=\"nav\"" : "") + "/>\n";
    spine += "<itemref idref=\"" + id + "\"/>";
  }
  PackageFixture f;
  ASSERT_EQ(f.Read({{"META-INF/container.xml", Container("OEBPS/content.opf")},
                    {"OEBPS/content.opf", Opf(kMetadata, manifest, spine + spine)},
                    {"OEBPS/text/same.xhtml", "the one file"}}),
            PackageStatus::kOk);
  ASSERT_EQ(f.package->Spine().size(), 2u * kIds);
  for (const bn::epub::SpineItem& document : f.package->Spine()) {
    EXPECT_TRUE(document.present);
    EXPECT_EQ(document.record, f.package->Spine().front().record);
  }
  EXPECT_EQ(f.EntryOf(f.package->Spine().front()).size, 12u);
  EXPECT_EQ(f.PathOf(f.EntryOf(f.package->Spine().back())), "OEBPS/text/same.xhtml");
  EXPECT_EQ(f.PathOf(f.package->Nav()), "OEBPS/text/same.xhtml");
}

TEST(Package, LooksOnForTheRestOfTheBookAfterAFileThatThePackageNamesTwice) {
  // In the first book the spine lists a.xhtml twice; in the second the nav,
  // toc.xhtml, is also in the spine. Either way it is one file to find. Had
  // Package counted it as found once for each time the package names it, it
  // would end its search early, before b.xhtml, which comes later in the
  // ZIP file.
  const std::string manifest =
      "<item id=\"toc\" href=\"toc.xhtml\" media-type=\"application/xhtml+xml\" properties=\"nav\"/>\n"
      "<item id=\"a\" href=\"a.xhtml\" media-type=\"application/xhtml+xml\"/>\n"
      "<item id=\"b\" href=\"b.xhtml\" media-type=\"application/xhtml+xml\"/>\n";
  for (const std::string spine : {"<itemref idref=\"a\"/><itemref idref=\"a\"/><itemref idref=\"b\"/>",
                                  "<itemref idref=\"toc\"/><itemref idref=\"b\"/>"}) {
    PackageFixture f;
    ASSERT_EQ(f.Read({{"META-INF/container.xml", Container("content.opf")},
                      {"content.opf", Opf(kMetadata, manifest, spine)},
                      {"toc.xhtml", "t"},
                      {"a.xhtml", "a"},
                      {"b.xhtml", "b"}}),
              PackageStatus::kOk)
        << spine;
    ASSERT_FALSE(f.package->Spine().empty()) << spine;
    EXPECT_EQ(f.Spine().back(), "+ xhtml b.xhtml") << spine;
    EXPECT_EQ(f.PathOf(f.package->Nav()), "toc.xhtml") << spine;
  }
}

TEST(Package, TakesShortStepsThroughAPackageFileOfAMegabyte) {
  // A megabyte of comment inside the metadata, which costs the parser no
  // memory, so the parser never rejects it for lack of memory. The test runs
  // once with text that compresses to almost nothing, so that the megabyte
  // is work for the inflater and the parser and not for storage, and once
  // with text that does not.
  std::string sameThing;
  std::string noise;
  std::uint32_t state = 12345;
  while (sameThing.size() < (1U << 20U)) {
    sameThing += "<!-- nothing to see here, nothing to see here, nothing to see here -->\n";
    noise += "<!-- ";
    for (int i = 0; i < 60; ++i) {
      state = (state * 1664525U) + 1013904223U;
      noise += static_cast<char>('a' + ((state >> 24U) % 26));
    }
    noise += " -->\n";
  }
  for (const std::string& padding : {sameThing, noise}) {
    Files files = Epub2Book();
    const std::string plain = files[2].second;
    const std::size_t at = plain.find("</metadata>");
    ASSERT_NE(at, std::string::npos);
    files[2].second = plain.substr(0, at) + padding + plain.substr(at);
    PackageFixture reference;
    ASSERT_EQ(reference.Read(Epub2Book()), PackageStatus::kOk);
    PackageFixture f;
    ASSERT_EQ(f.Read(files), PackageStatus::kOk);
    EXPECT_EQ(f.Spine(), reference.Spine());
    EXPECT_EQ(f.package->Title(), "The Book");
    // A step parses 1 KB of the file.
    EXPECT_GE(f.steps, 1'000u);
    EXPECT_LE(f.mostReadByAStep, 3u * 4096u);
  }
}

// What the trace holds, in order: each record's id and its number.
std::vector<std::pair<bn::core::SpanId, std::uint32_t>> Recorded(bn::test::TraceFixture<32>& trace) {
  std::array<bn::core::TraceRecord, 32> records{};
  const std::size_t count = trace.tracer.Drain(records);
  std::vector<std::pair<bn::core::SpanId, std::uint32_t>> out;
  for (std::size_t i = 0; i < count; ++i) {
    EXPECT_EQ(records[i].kind, bn::core::TraceKind::kSpan);
    out.emplace_back(records[i].id, records[i].arg);
  }
  return out;
}

TEST(Package, RecordsItsReadingAndTheFourPartsOfItInTheTrace) {
  using Records = std::vector<std::pair<bn::core::SpanId, std::uint32_t>>;
  bn::test::TraceFixture<32> trace;
  PackageFixture f;
  ASSERT_EQ(f.Read(Epub2Book()), PackageStatus::kOk);
  // Package records each part as it ends, and the whole reading last: four
  // documents in the spine, seven files in the manifest, and kOk as the status.
  EXPECT_EQ(Recorded(trace), (Records{{bn::epub::kSpanPackageContainer, 0},
                                      {bn::epub::kSpanPackageFile, 0},
                                      {bn::epub::kSpanPackageResolve, 4},
                                      {bn::epub::kSpanPackageFindFiles, 7},
                                      {bn::epub::kSpanPackageRead, 0}}));

  // A reading that fails records how, and records only the parts it reached.
  ASSERT_EQ(f.Read({{"META-INF/container.xml", Container("missing.opf")}}), PackageStatus::kNoPackage);
  EXPECT_EQ(Recorded(trace),
            (Records{{bn::epub::kSpanPackageContainer, 0},
                     {bn::epub::kSpanPackageFile, 0},
                     {bn::epub::kSpanPackageRead, std::uint32_t{std::to_underlying(PackageStatus::kNoPackage)}}}));
  ASSERT_EQ(f.Read({{"mimetype", "nothing else"}}), PackageStatus::kNoContainer);
  EXPECT_EQ(Recorded(trace),
            (Records{{bn::epub::kSpanPackageContainer, 0},
                     {bn::epub::kSpanPackageRead, std::uint32_t{std::to_underlying(PackageStatus::kNoContainer)}}}));
}

TEST(MediaType, IsKnownByAFilesEndingWhereThePackageDeclaresNone) {
  using bn::epub::MediaTypeOfPath;
  EXPECT_EQ(MediaTypeOfPath("OEBPS/one.xhtml"), MediaType::kXhtml);
  EXPECT_EQ(MediaTypeOfPath("OEBPS/ONE.HTML"), MediaType::kXhtml);
  EXPECT_EQ(MediaTypeOfPath("one.htm"), MediaType::kXhtml);
  EXPECT_EQ(MediaTypeOfPath("a/b.css"), MediaType::kCss);
  EXPECT_EQ(MediaTypeOfPath("toc.ncx"), MediaType::kNcx);
  EXPECT_EQ(MediaTypeOfPath("p.jpg"), MediaType::kJpeg);
  EXPECT_EQ(MediaTypeOfPath("p.JPEG"), MediaType::kJpeg);
  EXPECT_EQ(MediaTypeOfPath("p.png"), MediaType::kPng);
  EXPECT_EQ(MediaTypeOfPath("p.gif"), MediaType::kGif);
  EXPECT_EQ(MediaTypeOfPath("a.b/c.xhtml"), MediaType::kXhtml);
  for (const char* other :
       {"", ".xhtml", "OEBPS/.xhtml", "a.xhtml/", "xhtml", "one.xml", "one.xhtml.bak", "one.svg", "one.otf", "one"}) {
    EXPECT_EQ(MediaTypeOfPath(other), MediaType::kOther) << other;
  }
}

TEST(MediaType, IsKnownByTheNamesBooksUse) {
  using bn::epub::MediaTypeOf;
  EXPECT_EQ(MediaTypeOf("application/xhtml+xml"), MediaType::kXhtml);
  EXPECT_EQ(MediaTypeOf("Application/XHTML+XML"), MediaType::kXhtml);
  EXPECT_EQ(MediaTypeOf("text/html"), MediaType::kXhtml);
  EXPECT_EQ(MediaTypeOf("text/css"), MediaType::kCss);
  EXPECT_EQ(MediaTypeOf("application/x-dtbncx+xml"), MediaType::kNcx);
  EXPECT_EQ(MediaTypeOf("image/jpeg"), MediaType::kJpeg);
  EXPECT_EQ(MediaTypeOf("image/jpg"), MediaType::kJpeg);
  EXPECT_EQ(MediaTypeOf("image/png"), MediaType::kPng);
  EXPECT_EQ(MediaTypeOf("image/gif"), MediaType::kGif);
  EXPECT_EQ(MediaTypeOf("image/svg+xml"), MediaType::kSvg);
  for (const char* font :
       {"font/otf", "font/ttf", "application/vnd.ms-opentype", "application/x-font-otf", "application/x-font-ttf",
        "application/font-sfnt", "application/x-font-truetype", "font/opentype", "FONT/WOFF2"}) {
    EXPECT_EQ(MediaTypeOf(font), MediaType::kFont) << font;
  }
  for (const char* other :
       {"", "text/plain", "application/xml", "application/vnd.adobe-page-template+xml", "image/webp",
        "application/xhtml+xml2", "text/htm", "image/jpeg2", "fon", ";", " ", "; text/html"}) {
    EXPECT_EQ(MediaTypeOf(other), MediaType::kOther) << other;
  }
  // Spaces around the name and parameters after it make no difference.
  EXPECT_EQ(MediaTypeOf("application/xhtml+xml "), MediaType::kXhtml);
  EXPECT_EQ(MediaTypeOf(" \tapplication/xhtml+xml\n"), MediaType::kXhtml);
  EXPECT_EQ(MediaTypeOf("application/xhtml+xml; charset=utf-8"), MediaType::kXhtml);
  EXPECT_EQ(MediaTypeOf("text/css ;charset=utf-8"), MediaType::kCss);
  // The Open eBook types that EPUB 2 allows.
  EXPECT_EQ(MediaTypeOf("text/x-oeb1-document"), MediaType::kXhtml);
  EXPECT_EQ(MediaTypeOf("text/x-oeb1-css"), MediaType::kCss);
  EXPECT_STREQ(bn::epub::MediaTypeName(MediaType::kOther), "other");
  EXPECT_STREQ(bn::epub::MediaTypeName(MediaType::kXhtml), "xhtml");
  EXPECT_STREQ(bn::epub::MediaTypeName(MediaType::kCss), "css");
  EXPECT_STREQ(bn::epub::MediaTypeName(MediaType::kNcx), "ncx");
  EXPECT_STREQ(bn::epub::MediaTypeName(MediaType::kJpeg), "jpeg");
  EXPECT_STREQ(bn::epub::MediaTypeName(MediaType::kPng), "png");
  EXPECT_STREQ(bn::epub::MediaTypeName(MediaType::kGif), "gif");
  EXPECT_STREQ(bn::epub::MediaTypeName(MediaType::kSvg), "svg");
  EXPECT_STREQ(bn::epub::MediaTypeName(MediaType::kFont), "font");
}

TEST(PackageStatus, EveryStatusHasAName) {
  EXPECT_STREQ(bn::epub::PackageStatusName(PackageStatus::kOk), "ok");
  EXPECT_STREQ(bn::epub::PackageStatusName(PackageStatus::kNoContainer), "no container");
  EXPECT_STREQ(bn::epub::PackageStatusName(PackageStatus::kNoPackage), "no package");
  EXPECT_STREQ(bn::epub::PackageStatusName(PackageStatus::kNotPackage), "not a package");
  EXPECT_STREQ(bn::epub::PackageStatusName(PackageStatus::kNoMemory), "no memory");
  EXPECT_STREQ(bn::epub::PackageStatusName(PackageStatus::kUnreadable), "unreadable");
}

// The code does not trust the book: whatever is done to its package file,
// the reading ends with a status, and the spine it returns is sound.
TEST(Package, SurvivesDamageAnywhereInAPackageFile) {
  const Files book = Epub2Book();
  const std::string good = book[2].second;
  PackageFixture f;
  int read = 0;
  int refused = 0;
  const auto tryIt = [&](const std::string& opf) {
    ZipBuilder builder;
    builder.Add("META-INF/container.xml", BytesOf(book[1].second));
    builder.Add("OEBPS/content.opf", BytesOf(opf));
    for (std::size_t i = 3; i < book.size(); ++i) {
      builder.Add(book[i].first, BytesOf(book[i].second));
    }
    const PackageStatus status = f.ReadZip(builder.Finish(), 1024);
    if (status == PackageStatus::kOk) {
      ++read;
      EXPECT_FALSE(f.package->Spine().empty());
      for (const bn::epub::SpineItem& item : f.package->Spine()) {
        if (item.present) {
          EXPECT_LT(f.EntryOf(item).headerOffset, f.entries.Size());
        } else {
          EXPECT_EQ(item.record, 0u);
        }
      }
    } else {
      ++refused;
      EXPECT_TRUE(f.package->Spine().empty());
      EXPECT_TRUE(status == PackageStatus::kNotPackage || status == PackageStatus::kNoMemory)
          << bn::epub::PackageStatusName(status);
    }
  };
  // Flips every bit, one at a time.
  for (std::size_t at = 0; at < good.size(); ++at) {
    for (unsigned bit = 0; bit < 8; ++bit) {
      std::string damaged = good;
      damaged[at] = static_cast<char>(static_cast<unsigned char>(damaged[at]) ^ (1U << bit));
      tryIt(damaged);
    }
  }
  // Cuts the file short at every length.
  for (std::size_t length = 0; length < good.size(); ++length) {
    tryIt(good.substr(0, length));
  }
  EXPECT_GT(read, 1'000);
  EXPECT_GT(refused, 1'000);
}

}  // namespace

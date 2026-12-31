#include "checks/import_check.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <expected>
#include <memory>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "book_paths.h"
#include "byte_map_fakes.h"
#include "clock_fakes.h"
#include "core/block_file.h"
#include "core/checksum.h"
#include "core/inflate.h"
#include "core/storage.h"
#include "core/trace_stream.h"
#include "draw/picture_size.h"
#include "epub/book_bundle.h"
#include "epub/book_files.h"
#include "epub/bundle.h"
#include "epub/chapter_import.h"
#include "epub/character_set.h"
#include "epub/css.h"
#include "epub/css_rules.h"
#include "epub/document_sheets.h"
#include "epub/memory_budget.h"
#include "epub/package.h"
#include "epub/segment.h"
#include "epub/xml.h"
#include "epub/zip.h"
#include "font_image.h"
#include "job_fakes.h"
#include "reader/card_paths.h"
#include "reader/trace_ids.h"
#include "storage_fakes.h"
#include "stream_fakes.h"
#include "test_books.h"
#include "trace_fakes.h"

namespace {

// The path of the bundle that the check makes of the EPUB at `epub`, in
// `folder`: the name the book viewer gives it.
std::string Imported(const std::string& epub, const std::string& folder = "/imported") {
  return folder + "/" + bn::reader::BundleName(epub);
}

using bn::checks::ImportCheck;
using bn::core::BlockFile;
using bn::core::OpenMode;
using bn::core::StorageStatus;
using bn::epub::Bundle;
using bn::epub::BundleChapter;
using bn::epub::BundleStatus;
using bn::epub::ChapterState;
using bn::epub::kBudgetWithoutPsram;
using bn::test::BookOfEveryKind;
using bn::test::Epub;
using bn::test::FakeStorage;
using bn::test::SteppingClock;
using Bytes = std::vector<std::uint8_t>;
using State = ImportCheck::State;

// Storage that passes everything on to another, and that a test can set to
// report each write as done while it writes nothing: a card that loses what it
// was last given.
class ForgetfulStorage final : public bn::core::Storage {
 public:
  explicit ForgetfulStorage(FakeStorage& storage) noexcept : storage_(storage) {}

  bool forgets = false;
  // It also spoils whatever the code writes between these offsets of any
  // file, whenever that happens: it writes something else there instead.
  std::uint32_t spoilsFrom = 0;
  std::uint32_t spoilsTo = 0;

  [[nodiscard]] StorageStatus Start() noexcept override { return storage_.Start(); }
  [[nodiscard]] std::expected<bn::core::FileHandle, StorageStatus> Open(std::string_view path,
                                                                        OpenMode mode) noexcept override {
    return storage_.Open(path, mode);
  }
  void Close(bn::core::FileHandle file) noexcept override { storage_.Close(file); }
  [[nodiscard]] std::expected<std::uint32_t, StorageStatus> Size(bn::core::FileHandle file) noexcept override {
    return storage_.Size(file);
  }
  [[nodiscard]] std::expected<std::size_t, StorageStatus> ReadAt(bn::core::FileHandle file, std::uint32_t offset,
                                                                 std::span<std::uint8_t> dst) noexcept override {
    return storage_.ReadAt(file, offset, dst);
  }
  [[nodiscard]] StorageStatus WriteAt(bn::core::FileHandle file, std::uint32_t offset,
                                      std::span<const std::uint8_t> src) noexcept override {
    if (forgets) {
      return StorageStatus::kOk;
    }
    if (offset < spoilsTo && offset + src.size() > spoilsFrom) {
      std::vector<std::uint8_t> spoiled(src.begin(), src.end());
      for (std::uint8_t& byte : spoiled) {
        byte = static_cast<std::uint8_t>(byte ^ 0x5AU);
      }
      return storage_.WriteAt(file, offset, spoiled);
    }
    return storage_.WriteAt(file, offset, src);
  }
  [[nodiscard]] StorageStatus Sync(bn::core::FileHandle file) noexcept override { return storage_.Sync(file); }
  [[nodiscard]] std::expected<bn::core::FileInfo, StorageStatus> Stat(std::string_view path) noexcept override {
    return storage_.Stat(path);
  }
  [[nodiscard]] StorageStatus Remove(std::string_view path) noexcept override { return storage_.Remove(path); }
  [[nodiscard]] StorageStatus Rename(std::string_view from, std::string_view to) noexcept override {
    return storage_.Rename(from, to);
  }
  [[nodiscard]] StorageStatus MakeDirectory(std::string_view path) noexcept override {
    return storage_.MakeDirectory(path);
  }
  [[nodiscard]] std::expected<bn::core::DirectoryHandle, StorageStatus> OpenDirectory(
      std::string_view path) noexcept override {
    return storage_.OpenDirectory(path);
  }
  [[nodiscard]] StorageStatus NextInDirectory(bn::core::DirectoryHandle directory, std::span<char> name,
                                              std::size_t& length, bn::core::FileInfo& info) noexcept override {
    return storage_.NextInDirectory(directory, name, length, info);
  }
  void CloseDirectory(bn::core::DirectoryHandle directory) noexcept override { storage_.CloseDirectory(directory); }

 private:
  FakeStorage& storage_;
};

bool StartsWith(const std::string& text, const std::string& start) { return text.rfind(start, 0) == 0; }

// The number that follows `before` in `line`; 0 if `before` is not in it.
unsigned long NumberAfter(const std::string& line, const std::string& before) {
  const std::size_t at = line.find(before);
  return at == std::string::npos ? 0 : std::strtoul(line.c_str() + at + before.size(), nullptr, 10);
}

std::string Hex8(std::uint32_t value) {
  std::array<char, 9> text{};
  std::snprintf(text.data(), text.size(), "%08x", static_cast<unsigned>(value));
  return text.data();
}

// ---- A book imported without the check, as `bn-bundle` imports it ----

struct ByHand {
  std::vector<BundleChapter> records;
  std::size_t parserBytes = 0;  // The most memory the parser used while importing.
  std::size_t rulesBytes = 0;
  std::uint32_t rulesLeftOut = 0;    // Rules that a chapter can use and the table had no room for.
  std::uint32_t rulesChosen = 0;     // Chapters for which the table held only the rules that they can use.
  std::uint64_t leftOut = 0;         // The total that the chapters' records report as left out.
  bn::epub::Bundle::Place contents;  // Where the table of contents is in the bundle.
  std::size_t steps = 0;             // Of the importer, over every chapter.
  std::size_t dropped = 0;           // Blocks that begin with a drop cap.
  // Pictures written: all of them, those that the book lacks, and those that
  // stand by themselves.
  std::size_t pictures = 0;
  std::size_t picturesUnknown = 0;
  std::size_t picturesAlone = 0;
  // Each of the book's pictures, by its number: the kind BundlePictures
  // opened it as, or -1 where it opened none; and one past the last.
  std::vector<int> opened;
  std::uint32_t recordsChecksum = 0;
  std::uint32_t restChecksum = 0;  // Of the bundle after its header page.
};

// Makes the bundle of the book at `book` at `bundlePath`, and imports every
// chapter of it, driving the maker and the importer directly.
ByHand ImportByHand(FakeStorage& storage, const std::string& book, const std::string& bundlePath) {
  using bn::epub::ImportStatus;
  ByHand result;
  alignas(4) std::array<std::uint8_t, 4096> directoryBuffer{};
  alignas(4) std::array<std::uint8_t, 4096> entriesBuffer{};
  alignas(4) std::array<std::uint8_t, 4096> bundleBuffer{};
  alignas(4) std::array<std::uint8_t, 4096> page{};
  alignas(4) std::array<std::uint8_t, 4096> records{};
  BlockFile directory{directoryBuffer};
  BlockFile entries{entriesBuffer};
  BlockFile bundleFile{bundleBuffer};
  EXPECT_EQ(directory.Open(storage, book, OpenMode::kRead), StorageStatus::kOk);
  EXPECT_EQ(entries.Open(storage, book, OpenMode::kRead), StorageStatus::kOk);
  bn::epub::ZipArchive archive;
  EXPECT_EQ(archive.Open(directory), bn::epub::ZipStatus::kOk);
  std::vector<std::uint8_t> window(bn::core::Inflater::kWindowBytes);
  bn::epub::ZipEntryReader reader(window);
  std::vector<std::uint8_t> packageXmlMemory(kBudgetWithoutPsram.xmlBytes);
  bn::epub::XmlParser packageXml(packageXmlMemory);
  std::vector<std::uint8_t> packageMemory(kBudgetWithoutPsram.packageBytes);
  bn::epub::Package package(packageMemory);
  EXPECT_EQ(package.Read(archive, entries, reader, packageXml), bn::epub::PackageStatus::kOk);

  EXPECT_EQ(bundleFile.Open(storage, bundlePath, OpenMode::kCreate), StorageStatus::kOk);
  bn::epub::BundleBook about;
  about.textRules = bn::epub::kImportTextRules;
  about.importer = bn::epub::kImportVersion;
  about.epubModified = storage.entries.at(book).modified;
  std::ranges::copy(ImportCheck::kMadeBy, about.madeBy.begin());
  bn::epub::BookBundler bundler(page, records);
  EXPECT_EQ(bundler.Make(package, archive, entries, reader, packageXml, bundleFile, about),
            bn::epub::BookBundleStatus::kOk);
  bundleFile.Close();

  EXPECT_EQ(bundleFile.Open(storage, bundlePath, OpenMode::kUpdate), StorageStatus::kOk);
  Bundle bundle(page);
  EXPECT_EQ(bundle.Open(bundleFile), BundleStatus::kOk);
  bn::epub::ZipBookFiles files(archive, entries, reader);
  const std::vector<std::uint8_t> pathTable = bn::test::PathsOf(package);
  bn::epub::BookPaths paths;
  EXPECT_TRUE(paths.Use(bundle.Book().documents, bundle.Book().pictures, pathTable));
  {
    bn::epub::BundlePictures pictures(paths, bundle, files);
    for (std::uint32_t number = 0; number <= bundle.Book().pictures; ++number) {
      bn::core::PictureKind kind = bn::core::PictureKind::kOther;
      const bn::core::ByteSource* const source = pictures.OpenPicture(static_cast<std::uint16_t>(number), kind);
      result.opened.push_back(source == nullptr ? -1 : int{std::to_underlying(kind)});
    }
  }
  // A separate parser for importing, as the tool that imports has.
  std::vector<std::uint8_t> xmlMemory(kBudgetWithoutPsram.xmlBytes);
  bn::epub::XmlParser xml(xmlMemory);
  std::vector<std::uint8_t> rulesMemory(kBudgetWithoutPsram.rulesBytes);
  bn::epub::CssRules rules(rulesMemory);
  bn::epub::CssReader css;
  std::vector<char> names(bn::epub::DocumentSheets::kNamesBytes);
  std::vector<std::uint8_t> style(bn::epub::DocumentSheets::kStyleBytes);
  bn::epub::DocumentSheets sheets(files, xml, css, rules, names, style);
  sheets.BeginBook();
  std::vector<std::uint8_t> work(bn::epub::ChapterImporter::kWorkBytes);
  std::vector<std::uint8_t> characters(bn::epub::kCharacterSetBytes);
  bn::epub::ChapterImporter importer(rules, work, characters);
  const auto sizer = std::make_unique<bn::draw::PictureSizes>();
  const std::size_t documents = bundle.Book().documents;
  for (std::size_t number = 0; number < documents; ++number) {
    const std::expected<bn::epub::BundleFile, BundleStatus> spine = bundle.ReadSpine(number);
    if (!spine) {
      ADD_FAILURE() << "a document's record could not be read";
      return {};
    }
    BundleChapter record;
    if (!bn::epub::ChapterWithoutDocument(*spine, record)) {
      bn::epub::ZipChapterDocument document(files, spine->entry);
      bn::epub::BundlePictures pictures(paths, bundle, files);
      ImportStatus status = importer.Begin(document, sheets, xml, bundleFile, bundle.DataEnd(), package.Language(),
                                           &pictures, sizer.get(), &paths);
      while (status == ImportStatus::kOk && importer.Step()) {
        ++result.steps;
      }
      status = importer.Status();
      EXPECT_EQ(status, ImportStatus::kOk);
      record = importer.Chapter();
      if (record.state == ChapterState::kWhole || record.state == ChapterState::kCutShort) {
        result.dropped += importer.Dropped();
        result.pictures += importer.PicturesWritten();
        result.picturesUnknown += importer.PicturesUnknown();
        result.picturesAlone += importer.PicturesAlone();
        result.rulesLeftOut += importer.RulesLeftOut();
        result.rulesChosen += importer.ChoseRules() ? 1 : 0;
      }
      result.rulesBytes = std::max(result.rulesBytes, rules.Bytes());
    }
    EXPECT_EQ(bundle.Commit(number, record), BundleStatus::kOk);
    result.records.push_back(record);
    std::array<std::uint8_t, bn::epub::kBundleChapterBytes> stored{};
    bn::epub::StoreBundleChapter(record, stored);
    result.recordsChecksum = bn::core::Crc32(stored, result.recordsChecksum);
  }
  result.parserBytes = xml.Memory().HighWater();
  for (const BundleChapter& record : result.records) {
    result.leftOut += record.leftOut;
  }
  result.contents = bundle.Table(bn::epub::BundleTable::kContents);
  bundleFile.Close();
  const Bytes& made = storage.Contents(bundlePath);
  result.restChecksum = bn::core::Crc32(std::span(made).subspan(bn::epub::kBundlePageBytes));
  return result;
}

// ---- The check, run by a test ----

struct CheckFixture {
  // The card is present and started, as it is in the application by the time a
  // check begins.
  CheckFixture() { EXPECT_EQ(storage.Start(), StorageStatus::kOk); }

  // Makes the check again, so that it puts its bundles in `folder`.
  void MakeCheck(std::string_view folder) { check = std::make_unique<ImportCheck>(storage, clock, stream, folder); }

  // Runs turns until the check is no longer running. Returns how many it ran.
  // NOLINTNEXTLINE(readability-make-member-function-const): it changes the check, which is only pointed to.
  int RunToTheEnd() {
    int turns = 0;
    while (check->CurrentState() == State::kRunning && turns < 2'000'000) {
      check->Tick();
      ++turns;
    }
    return turns;
  }

  std::vector<std::string> Lines() const {
    std::vector<std::string> lines;
    for (const bn::test::StreamItem& item : bn::test::ParseStream(sink.received)) {
      if (item.isFrame && item.type == bn::core::FrameType::kText) {
        lines.push_back(item.Text());
      }
    }
    return lines;
  }
  std::string LineWith(const std::string& part) const {
    for (const std::string& line : Lines()) {
      if (line.find(part) != std::string::npos) {
        return line;
      }
    }
    return {};
  }
  int LinesWith(const std::string& part) const {
    int count = 0;
    for (const std::string& line : Lines()) {
      count += line.find(part) != std::string::npos ? 1 : 0;
    }
    return count;
  }
  std::string AllLines() const {
    std::string all;
    for (const std::string& line : Lines()) {
      all += line + "\n";
    }
    return all;
  }

  // What the trace holds under `id`, in order.
  // The ring holds every record a test's books make, the importer's steps
  // among them; one too small would lose the first books' records.
  std::vector<std::uint32_t> Recorded(bn::core::SpanId id) {
    EXPECT_EQ(trace.tracer.DroppedCount(), 0U) << "the trace ring is too small for what the check recorded";
    std::vector<bn::core::TraceRecord> records(trace.tracer.Capacity());
    const std::size_t count = trace.tracer.Drain(records);
    std::vector<std::uint32_t> numbers;
    for (std::size_t i = 0; i < count; ++i) {
      if (records[i].id == id) {
        numbers.push_back(records[i].arg);
      }
    }
    return numbers;
  }

  bn::test::TraceFixture<1024> trace;
  bn::test::FakeSink sink;
  bn::core::TraceStream stream{trace.tracer, sink};
  FakeStorage storage;
  SteppingClock clock{50};
  // On the heap, where the application keeps it.
  std::unique_ptr<ImportCheck> check = std::make_unique<ImportCheck>(storage, clock, stream);
};

// A folder for the bundles a test makes by hand.
void MakeByHandFolder(FakeStorage& storage) { storage.Put("/by-hand/.keep", {}); }

// ---- Tests ----

TEST(ImportCheck, YieldsAtTheFirstWaitAndSleepsOnlyWithAWakeup) {
  bn::test::ControlledJobs worker;
  worker.held = true;
  worker.wakes = true;
  CheckFixture fixture;
  fixture.storage.Put("/books/a.epub", Epub(BookOfEveryKind(750)));
  fixture.check->UseJobs(worker);
  fixture.check->Begin();
  for (int turn = 0; worker.polls == 0 && turn < 1000; ++turn) {
    fixture.check->Tick();
  }
  ASSERT_EQ(worker.polls, 1U);
  EXPECT_FALSE(fixture.check->WorkWaiting());
  worker.wakes = false;
  fixture.check->Tick();
  EXPECT_EQ(worker.polls, 2U);
  EXPECT_TRUE(fixture.check->WorkWaiting());
  worker.held = false;
  fixture.RunToTheEnd();
  EXPECT_EQ(fixture.check->CurrentState(), State::kPassed);
  EXPECT_EQ(worker.pending, nullptr);
}

TEST(ImportCheck, DoesNothingUntilItIsBegun) {
  CheckFixture fixture;
  fixture.storage.Put("/books/a.epub", Epub(BookOfEveryKind()));
  const std::size_t readsBefore = fixture.storage.reads.size();
  for (int turn = 0; turn < 10; ++turn) {
    fixture.check->Tick();
  }
  EXPECT_EQ(fixture.check->CurrentState(), State::kIdle);
  EXPECT_TRUE(fixture.Lines().empty());
  EXPECT_EQ(fixture.storage.reads.size(), readsBefore);
  EXPECT_EQ(fixture.storage.changes, 0);
}

TEST(ImportCheck, MakesABundleOfABookImportsEveryChapterAndLogsTheFigures) {
  CheckFixture fixture;
  fixture.storage.Put("/books/a.epub", Epub(BookOfEveryKind()));
  MakeByHandFolder(fixture.storage);
  const ByHand byHand = ImportByHand(fixture.storage, "/books/a.epub", "/by-hand/a.bundle");
  ASSERT_EQ(byHand.records.size(), 5U);

  fixture.check->Begin();
  fixture.RunToTheEnd();
  ASSERT_EQ(fixture.check->CurrentState(), State::kPassed) << fixture.AllLines();
  EXPECT_EQ(fixture.check->Books(), 1U);
  EXPECT_EQ(fixture.check->FailedBooks(), 0U);
  EXPECT_EQ(fixture.storage.OpenCount(), 0);
  EXPECT_EQ(fixture.storage.ListedCount(), 0);

  // The bundle matches, byte for byte and header page included, the one that
  // the maker and the importer make when a test drives them.
  ASSERT_TRUE(fixture.storage.Has(Imported("/books/a.epub")));
  EXPECT_EQ(fixture.storage.Contents(Imported("/books/a.epub")), fixture.storage.Contents("/by-hand/a.bundle"));

  // One of each way a document ends.
  const ImportCheck::Figures& book = fixture.check->LastBook();
  EXPECT_EQ(book.documents, 5U);
  EXPECT_EQ(book.pictures, 2U);
  EXPECT_EQ(book.contents, 3U);
  EXPECT_EQ(book.states[std::to_underlying(ChapterState::kWhole)], 2U);
  EXPECT_EQ(book.states[std::to_underlying(ChapterState::kCutShort)], 1U);
  EXPECT_EQ(book.states[std::to_underlying(ChapterState::kRefused)], 1U);
  EXPECT_EQ(book.states[std::to_underlying(ChapterState::kNotDocument)], 1U);
  EXPECT_EQ(book.states[std::to_underlying(ChapterState::kNotImported)], 0U);
  std::uint64_t blocks = 0;
  std::uint64_t characters = 0;
  std::uint64_t segmentBytes = 0;
  for (const BundleChapter& record : byHand.records) {
    blocks += record.blocks;
    characters += record.characters;
    segmentBytes += record.segmentBytes;
  }
  EXPECT_EQ(book.blocks, blocks);
  EXPECT_EQ(book.characters, characters);
  EXPECT_EQ(book.segmentBytes, segmentBytes);
  EXPECT_GT(book.blocks, 8U);
  EXPECT_EQ(book.dropped, byHand.dropped);
  EXPECT_EQ(book.dropped, 1U);
  // The importer left an id too long to keep out of the notes, and counted it.
  EXPECT_EQ(book.leftOut, byHand.leftOut);
  EXPECT_GT(book.leftOut, 0U);
  EXPECT_EQ(book.steps, byHand.steps);
  EXPECT_EQ(book.bundleBytes, fixture.storage.Contents(Imported("/books/a.epub")).size());
  EXPECT_EQ(book.recordsChecksum, byHand.recordsChecksum);
  EXPECT_EQ(book.bundleChecksum, byHand.restChecksum);
  // How much the import used of the memory it is given.
  EXPECT_EQ(book.parserBytes, byHand.parserBytes);
  EXPECT_EQ(book.rulesBytes, byHand.rulesBytes);
  EXPECT_GT(book.rulesBytes, 0U);
  EXPECT_EQ(book.rulesLeftOut, 0U);
  EXPECT_GT(book.namesBytes, 0U);
  EXPECT_GT(book.packageBytes, 0U);
  EXPECT_LE(book.packageBytes, kBudgetWithoutPsram.packageBytes);

  // What the check logs, in the words that `bn-bundle figures` uses for a
  // bundle.
  const std::vector<std::string> lines = fixture.Lines();
  ASSERT_GT(lines.size(), 20U);
  EXPECT_EQ(lines[0],
            "import check: builds a bundle in /imported of every EPUB under /books and imports every chapter; "
            "the parser has 24576 bytes, the table of rules 24576, the package reader 50576.");
  EXPECT_EQ(lines[1],
            "book 1: " + std::to_string(fixture.storage.Contents("/books/a.epub").size()) + " bytes, /books/a.epub");
  EXPECT_TRUE(StartsWith(fixture.LineWith("book 1: bundle: "),
                         "book 1: bundle: 5 documents, 2 pictures, 3 entries of the contents; package "))
      << fixture.AllLines();
  EXPECT_NE(fixture.LineWith("book 1: made in "), "");
  EXPECT_NE(fixture.LineWith(" 2 of its pictures in the book, found in 1 pass."), "") << fixture.AllLines();
  EXPECT_EQ(fixture.LineWith("its bundle is"), "book 1: its bundle is " + Imported("/books/a.epub"));
  const auto chapterLine = [&fixture](int number) {
    const std::string line = fixture.LineWith("book 1: chapter " + std::to_string(number) + ": ");
    return line.substr(0, line.find(';'));
  };
  const BundleChapter& one = byHand.records[0];
  EXPECT_EQ(chapterLine(0), "book 1: chapter 0: whole, " + std::to_string(one.blocks) + " blocks, " +
                                std::to_string(one.characters) + " characters, " + std::to_string(one.segmentBytes) +
                                " bytes, 0 left out, directory " + Hex8(one.directoryChecksum));
  EXPECT_EQ(chapterLine(1), "book 1: chapter 1: refused (no file)");
  const BundleChapter& broken = byHand.records[2];
  EXPECT_EQ(chapterLine(2), "book 1: chapter 2: cut short (not XML), 2 blocks, " + std::to_string(broken.characters) +
                                " characters, " + std::to_string(broken.segmentBytes) +
                                " bytes, 0 left out, directory " + Hex8(broken.directoryChecksum));
  EXPECT_EQ(chapterLine(3), "book 1: chapter 3: no document");
  EXPECT_TRUE(StartsWith(chapterLine(4), "book 1: chapter 4: whole, 3 blocks, ")) << chapterLine(4);
  EXPECT_NE(fixture.LineWith("book 1: chapter 0: ").find("; 1 dropped, "), std::string::npos) << fixture.AllLines();
  EXPECT_NE(fixture.LineWith("book 1: chapter 4: ").find("; 0 dropped, "), std::string::npos);
  EXPECT_EQ(fixture.LineWith("book 1: chapters: "),
            "book 1: chapters: 2 whole, 1 cut short, 1 refused, 1 no document; " + std::to_string(blocks) +
                " blocks, " + std::to_string(characters) + " characters, " + std::to_string(byHand.leftOut) +
                " left out; segments of " + std::to_string(segmentBytes) + " bytes.");
  // The book shows a picture in a line, one that stands by itself, and one that
  // the book lacks.
  EXPECT_EQ(byHand.pictures, 3U);
  EXPECT_EQ(byHand.picturesUnknown, 1U);
  EXPECT_EQ(byHand.picturesAlone, 1U);
  EXPECT_EQ(fixture.LineWith("with a drop cap"),
            "book 1: 1 block begins with a drop cap; the importer took " + std::to_string(byHand.steps) +
                " steps; 3 pictures, 1 of them none of the book's, 1 standing by themselves; 1 size read.");
  EXPECT_EQ(fixture.LineWith("book 1: memory: "),
            "book 1: memory: the parser " + std::to_string(byHand.parserBytes) +
                " bytes at the most, the table of rules " + std::to_string(byHand.rulesBytes) +
                " (0 rules left out), the names of its sheets " + std::to_string(book.namesBytes) + ".");
  EXPECT_EQ(fixture.LineWith("book 1: read back: "), "book 1: read back: " + std::to_string(book.bundleBytes) +
                                                         " bytes; records " + Hex8(byHand.recordsChecksum) +
                                                         ", bundle " + Hex8(byHand.restChecksum) + ".");
  EXPECT_NE(fixture.LineWith("book 1: read back in "), "");
  EXPECT_EQ(fixture.LineWith("import check: 1 book, "),
            "import check: 1 book, 5 documents: 2 whole, 1 cut short, 1 refused, 1 no document; " +
                std::to_string(blocks) + " blocks, " + std::to_string(characters) + " characters.");
  EXPECT_EQ(lines[lines.size() - 2], "import check: passed.");
  EXPECT_TRUE(StartsWith(lines.back(), "import check: the longest step: ")) << lines.back();

  // A span for the book and one for the run, each recording that it passed.
  EXPECT_EQ(fixture.Recorded(bn::reader::kSpanImportCheckBook), std::vector<std::uint32_t>({1}));
}

TEST(BundlePictures, OpensEachPictureByTheNumberTheBundleRecords) {
  // The book's pictures: a drawing, a PNG, and one that the manifest lists and
  // the ZIP file lacks.
  CheckFixture fixture;
  std::vector<bn::test::BookFile> files = BookOfEveryKind();
  for (bn::test::BookFile& file : files) {
    if (file.name == "OPS/content.opf") {
      const std::string item = "<item id=\"notes\"";
      file.contents.insert(file.contents.find(item),
                           "<item id=\"gone-picture\" href=\"images/gone.png\" media-type=\"image/png\"/>\n");
    }
  }
  fixture.storage.Put("/books/a.epub", Epub(files));
  MakeByHandFolder(fixture.storage);
  const ByHand byHand = ImportByHand(fixture.storage, "/books/a.epub", "/by-hand/a.bundle");
  using bn::core::PictureKind;
  EXPECT_EQ(byHand.opened, (std::vector<int>{int{std::to_underlying(PictureKind::kSvg)},
                                             int{std::to_underlying(PictureKind::kPng)}, -1, -1}));
}

TEST(ImportCheck, WritesABundleThatBundleAndSegmentReaderCanRead) {
  CheckFixture fixture;
  fixture.storage.Put("/books/a.epub", Epub(BookOfEveryKind(40)));
  fixture.check->Begin();
  fixture.RunToTheEnd();
  ASSERT_EQ(fixture.check->CurrentState(), State::kPassed) << fixture.AllLines();

  // The chapter of notes, read back with a SegmentReader.
  alignas(4) std::array<std::uint8_t, 4096> fileBuffer{};
  alignas(4) std::array<std::uint8_t, 4096> page{};
  alignas(4) std::array<std::uint8_t, 4096> readerPage{};
  BlockFile file{fileBuffer};
  Bundle bundle{page};
  bn::epub::SegmentReader reader{readerPage};
  ASSERT_EQ(file.Open(fixture.storage, Imported("/books/a.epub"), OpenMode::kRead), StorageStatus::kOk);
  ASSERT_EQ(bundle.Open(file), BundleStatus::kOk);
  for (const bn::epub::BundleTable table :
       {bn::epub::BundleTable::kStrings, bn::epub::BundleTable::kSpine, bn::epub::BundleTable::kPictures,
        bn::epub::BundleTable::kContents, bn::epub::BundleTable::kPaths}) {
    EXPECT_EQ(bundle.Check(table), BundleStatus::kOk);
  }
  const std::expected<BundleChapter, BundleStatus> notes = bundle.ReadChapter(4);
  ASSERT_TRUE(notes.has_value());
  EXPECT_EQ(notes->state, ChapterState::kWhole);
  EXPECT_EQ(notes->blocks, 40U);
  ASSERT_EQ(reader.Open(file, *notes), bn::epub::SegmentStatus::kOk);
  EXPECT_EQ(reader.Blocks(), 40U);
}

TEST(ImportCheck, LogsTheCharactersABooksChaptersUseAndWhichOfThemNoFaceOfTheFontsHas) {
  // The characters of the bundle's imported chapters, which this reads from
  // their pages of characters; and, of those that a page draws, the ones that
  // are a small letter or a space, which the image below has.
  const auto charactersOf = [](FakeStorage& storage) {
    alignas(4) std::array<std::uint8_t, 4096> fileBuffer{};
    alignas(4) std::array<std::uint8_t, 4096> page{};
    alignas(4) std::array<std::uint8_t, 4096> readerPage{};
    std::array<std::uint8_t, bn::epub::kCharacterSetBytes> memory{};
    BlockFile file{fileBuffer};
    Bundle bundle{page};
    bn::epub::SegmentReader reader{readerPage};
    bn::epub::CharacterSet set{memory};
    EXPECT_EQ(file.Open(storage, Imported("/books/a.epub"), OpenMode::kRead), StorageStatus::kOk);
    EXPECT_EQ(bundle.Open(file), BundleStatus::kOk);
    std::vector<std::uint32_t> all;
    for (std::size_t i = 0; i < bundle.Book().documents; ++i) {
      const std::expected<BundleChapter, BundleStatus> chapter = bundle.ReadChapter(i);
      EXPECT_TRUE(chapter.has_value());
      if (chapter && (chapter->state == ChapterState::kWhole || chapter->state == ChapterState::kCutShort)) {
        EXPECT_EQ(reader.Open(file, *chapter), bn::epub::SegmentStatus::kOk);
        EXPECT_EQ(reader.ReadCharacters(set), bn::epub::SegmentStatus::kOk);
      }
    }
    for (std::size_t row = 0; row < set.Rows(); ++row) {
      for (std::uint32_t i = 0; i < 256; ++i) {
        if (((std::uint32_t{set.RowBits(row)[i / 8]} >> (i % 8)) & 1U) != 0) {
          all.push_back((set.RowNumber(row) << 8U) + i);
        }
      }
    }
    return std::make_pair(all, set.Rows());
  };

  // With no fonts image: how many, and in how many rows.
  CheckFixture plain;
  plain.storage.Put("/books/a.epub", Epub(BookOfEveryKind()));
  plain.check->Begin();
  plain.RunToTheEnd();
  ASSERT_EQ(plain.check->CurrentState(), State::kPassed) << plain.AllLines();
  const auto [characters, rows] = charactersOf(plain.storage);
  ASSERT_GT(characters.size(), 26U);
  const std::string inRows = " in " + std::to_string(rows) + (rows == 1 ? " row" : " rows");
  EXPECT_EQ(plain.LineWith(": characters: "),
            "book 1: characters: " + std::to_string(characters.size()) + inRows + ".");

  // With an image whose one face has a space and the small letters.
  bn::test::ImageFace face = bn::test::EmptyFace(0, 0);
  face.glyphs[' '] = bn::test::Blank(20);
  for (std::uint32_t letter = 'a'; letter <= 'z'; ++letter) {
    face.glyphs[letter] = bn::test::Block(40, 8, 10);
  }
  const std::vector<std::uint8_t> image = bn::test::FontImageBytes({face});
  bn::test::CopyingByteMap fonts(image);
  CheckFixture fixture;
  fixture.check = std::make_unique<ImportCheck>(fixture.storage, fixture.clock, fixture.stream, ImportCheck::kFolder,
                                                bn::epub::kBudgetWithoutPsram, &fonts);
  fixture.storage.Put("/books/a.epub", Epub(BookOfEveryKind()));
  fixture.check->Begin();
  fixture.RunToTheEnd();
  ASSERT_EQ(fixture.check->CurrentState(), State::kPassed) << fixture.AllLines();
  std::size_t drawn = 0;
  std::size_t had = 0;
  for (const std::uint32_t character : characters) {
    const bool counts = character >= 0x20 && (character < 0x7F || character > 0x9F) && character != 0xAD;
    drawn += counts ? 1 : 0;
    had += counts && (character == ' ' || (character >= 'a' && character <= 'z')) ? 1 : 0;
  }
  EXPECT_EQ(fixture.LineWith(": characters: "), "book 1: characters: " + std::to_string(characters.size()) + inRows +
                                                    "; " + std::to_string(drawn) + " drawn, " +
                                                    std::to_string(drawn - had) + " of them in no face of the fonts.");
}

TEST(ImportCheck, NamesABundleAfterItsBooksPathAndSkipsWhatIsNotABook) {
  CheckFixture fixture;
  const Bytes book = Epub(BookOfEveryKind());
  fixture.storage.Put("/books/a.epub", book);
  fixture.storage.Put("/books/core/b.EPUB", book);
  fixture.storage.Put("/books/core/deep/c.epub", book);
  fixture.storage.Put("/books/.hidden/d.epub", book);
  fixture.storage.Put("/books/._a.epub", book);
  fixture.storage.Put("/books/notes.txt", {'x'});
  fixture.storage.Put("/books/epub", {'x'});
  fixture.check->Begin();
  fixture.RunToTheEnd();
  ASSERT_EQ(fixture.check->CurrentState(), State::kPassed) << fixture.AllLines();
  EXPECT_EQ(fixture.check->Books(), 2U);
  EXPECT_TRUE(fixture.storage.Has(Imported("/books/a.epub")));
  EXPECT_TRUE(fixture.storage.Has(Imported("/books/core/b.EPUB")));
  EXPECT_EQ(fixture.storage.Contents(Imported("/books/a.epub")).size(),
            fixture.storage.Contents(Imported("/books/core/b.EPUB")).size());
  EXPECT_EQ(fixture.LinesWith("its bundle is"), 2);
  EXPECT_NE(fixture.LineWith("its bundle is " + Imported("/books/core/b.EPUB")), "") << fixture.AllLines();
  EXPECT_EQ(fixture.LineWith("inside a folder"),
            "import check: skipped 1 folder inside a folder: the check looks only one level down.");
  EXPECT_EQ(fixture.check->Totals().documents, 10U);
  EXPECT_TRUE(StartsWith(fixture.LineWith("import check: 2 books, "), "import check: 2 books, 10 documents: "))
      << fixture.AllLines();
  // The two are the same book: their totals are twice one book's figures, and
  // the most that either used of anything is what one book used.
  const ImportCheck::Figures& totals = fixture.check->Totals();
  const ImportCheck::Figures& one = fixture.check->LastBook();
  EXPECT_EQ(totals.pictures, 2 * one.pictures);
  EXPECT_EQ(totals.contents, 2 * one.contents);
  for (std::size_t state = 0; state < totals.states.size(); ++state) {
    EXPECT_EQ(totals.states[state], 2 * one.states[state]) << state;
  }
  EXPECT_EQ(totals.blocks, 2 * one.blocks);
  EXPECT_EQ(totals.characters, 2 * one.characters);
  EXPECT_EQ(totals.leftOut, 2 * one.leftOut);
  EXPECT_EQ(totals.dropped, 2 * one.dropped);
  EXPECT_EQ(totals.segmentBytes, 2 * one.segmentBytes);
  EXPECT_EQ(totals.steps, 2 * one.steps);
  EXPECT_EQ(one.picturesWritten, 3U);
  EXPECT_EQ(totals.picturesWritten, 2 * one.picturesWritten);
  EXPECT_EQ(totals.picturesUnknown, 2 * one.picturesUnknown);
  EXPECT_EQ(totals.picturesAlone, 2 * one.picturesAlone);
  EXPECT_EQ(one.picturesSized, 1U);
  EXPECT_EQ(totals.picturesSized, 2 * one.picturesSized);
  EXPECT_EQ(totals.bundleBytes, 2 * one.bundleBytes);
  EXPECT_EQ(totals.make.writes, 2 * one.make.writes);
  EXPECT_EQ(totals.make.writeBytes, 2 * one.make.writeBytes);
  EXPECT_EQ(totals.make.syncs, 2 * one.make.syncs);
  EXPECT_EQ(totals.import.writes, 2 * one.import.writes);
  EXPECT_EQ(totals.import.writeBytes, 2 * one.import.writeBytes);
  EXPECT_EQ(totals.import.syncs, 2 * one.import.syncs);
  EXPECT_EQ(totals.import.syncUs, 2 * one.import.syncUs);
  EXPECT_EQ(totals.import.writeUs, 2 * one.import.writeUs);
  EXPECT_EQ(totals.readBack.reads, 2 * one.readBack.reads);
  EXPECT_EQ(totals.readBack.readBytes, 2 * one.readBack.readBytes);
  EXPECT_GT(totals.open.us, one.open.us);
  EXPECT_GT(totals.make.us, one.make.us);
  EXPECT_GT(totals.import.us, one.import.us);
  EXPECT_GT(totals.import.readUs, one.import.readUs);
  EXPECT_GT(totals.readBack.us, one.readBack.us);
  EXPECT_GT(totals.open.reads, one.open.reads);
  EXPECT_GT(totals.open.readBytes, one.open.readBytes);
  EXPECT_EQ(totals.parserBytes, one.parserBytes);
  EXPECT_EQ(totals.rulesBytes, one.rulesBytes);
  EXPECT_EQ(totals.namesBytes, one.namesBytes);
  EXPECT_EQ(totals.packageBytes, one.packageBytes);
  EXPECT_EQ(totals.rulesLeftOut, 0U);
  EXPECT_GE(totals.longestChapterUs, one.longestChapterUs);
  EXPECT_GE(totals.longestStepUs, one.longestStepUs);
  EXPECT_NE(fixture.LineWith("import check: opened in "), "");
  EXPECT_NE(fixture.LineWith("import check: the card's share of importing: reading "), "");
  EXPECT_EQ(fixture.LineWith("import check: memory: "),
            "import check: memory: the parser " + std::to_string(one.parserBytes) +
                " bytes at the most, the table of rules " + std::to_string(one.rulesBytes) +
                " (0 rules left out), the package reader " + std::to_string(one.packageBytes) + "; bundles of " +
                std::to_string(totals.bundleBytes / 1024) + " KB.");
}

TEST(ImportCheck, LooksInTheTopDirectoryWhereBooksHasNoBook) {
  for (const bool withFolder : {false, true}) {
    CheckFixture fixture;
    const Bytes book = Epub(BookOfEveryKind());
    if (withFolder) {
      fixture.storage.Put("/books/readme.txt", {'x'});
    }
    fixture.storage.Put("/x.epub", book);
    fixture.storage.Put("/shelf/y.epub", book);
    fixture.check->Begin();
    fixture.RunToTheEnd();
    ASSERT_EQ(fixture.check->CurrentState(), State::kPassed) << fixture.AllLines();
    EXPECT_EQ(fixture.check->Books(), 2U);
    EXPECT_TRUE(fixture.storage.Has(Imported("/x.epub"))) << fixture.AllLines();
    EXPECT_TRUE(fixture.storage.Has(Imported("/shelf/y.epub"))) << fixture.AllLines();
    EXPECT_NE(fixture.LineWith(withFolder ? "import check: no book in /books. Looking in the top directory."
                                          : "import check: there is no /books. Looking in the top directory."),
              "")
        << fixture.AllLines();
  }
}

TEST(ImportCheck, FailsWithNoBookAtAll) {
  CheckFixture fixture;
  fixture.storage.Put("/books/readme.txt", {'x'});
  fixture.check->Begin();
  fixture.RunToTheEnd();
  EXPECT_EQ(fixture.check->CurrentState(), State::kFailed);
  EXPECT_EQ(fixture.check->Books(), 0U);
  EXPECT_EQ(fixture.LineWith("FAILED"), "import check: FAILED. No book found: put a file ending in .epub in /books.");
  EXPECT_EQ(fixture.LinesWith("passed"), 0);
  EXPECT_EQ(fixture.storage.OpenCount(), 0);
  EXPECT_EQ(fixture.storage.ListedCount(), 0);
}

TEST(ImportCheck, MakesItsBundlesInTheFolderItIsGiven) {
  CheckFixture fixture;
  fixture.storage.Put("/books/a.epub", Epub(BookOfEveryKind()));
  fixture.MakeCheck(bn::reader::kBundleFolder);
  EXPECT_EQ(fixture.check->Folder(), bn::reader::kBundleFolder);
  fixture.check->Begin();
  fixture.RunToTheEnd();
  ASSERT_EQ(fixture.check->CurrentState(), State::kPassed) << fixture.AllLines();
  EXPECT_TRUE(fixture.storage.Has(Imported("/books/a.epub", std::string(bn::reader::kBundleFolder))));
  EXPECT_FALSE(fixture.storage.Has("/imported"));
  EXPECT_TRUE(StartsWith(
      fixture.Lines()[0],
      "import check: builds a bundle in /.biblionaut/bundles of every EPUB under /books and imports every chapter; "))
      << fixture.Lines()[0];

  // The check uses a folder that already exists as it is, and leaves alone
  // whatever else the folder holds.
  fixture.storage.Put(std::string(bn::reader::kBundleFolder) + "/other.bundle", {'o'});
  fixture.check->Begin();
  fixture.RunToTheEnd();
  ASSERT_EQ(fixture.check->CurrentState(), State::kPassed) << fixture.AllLines();
  EXPECT_EQ(fixture.storage.Contents(std::string(bn::reader::kBundleFolder) + "/other.bundle"), Bytes({'o'}));

  // Given no folder, or one with too long a name, the check uses its own.
  fixture.MakeCheck({});
  EXPECT_EQ(fixture.check->Folder(), ImportCheck::kFolder);
  fixture.MakeCheck(std::string(ImportCheck::kMostFolder + 1, 'f'));
  EXPECT_EQ(fixture.check->Folder(), ImportCheck::kFolder);
  const std::string longest = "/" + std::string(ImportCheck::kMostFolder - 1, 'f');
  fixture.MakeCheck(longest);
  EXPECT_EQ(fixture.check->Folder(), longest);
}

TEST(ImportCheck, FailsWhenItCannotMakeItsFolder) {
  CheckFixture fixture;
  fixture.storage.Put("/books/a.epub", Epub(BookOfEveryKind()));
  // A file is where the folder should be.
  fixture.storage.Put("/imported", {'x'});
  fixture.check->Begin();
  fixture.RunToTheEnd();
  EXPECT_EQ(fixture.check->CurrentState(), State::kFailed);
  EXPECT_EQ(fixture.LineWith("FAILED"),
            "import check: FAILED. There is a file where the folder for the bundles should be: exists.");
  EXPECT_EQ(fixture.check->Books(), 0U);

  // The check cannot make a folder inside a file.
  CheckFixture other;
  other.storage.Put("/books/a.epub", Epub(BookOfEveryKind()));
  other.storage.Put("/no", {'x'});
  other.MakeCheck("/no/such");
  other.check->Begin();
  other.RunToTheEnd();
  EXPECT_EQ(other.check->CurrentState(), State::kFailed);
  EXPECT_EQ(other.LineWith("FAILED"),
            "import check: FAILED. The check cannot create the folder for the bundles: not found.");
}

TEST(ImportCheck, ReportsWhichBookItCannotImportMakesNoBundleForItAndGoesOn) {
  CheckFixture fixture;
  fixture.storage.Put("/books/a.epub", Bytes(3000, 'x'));
  // A ZIP file with no package in it.
  fixture.storage.Put("/books/b.epub", Epub({{"mimetype", "application/epub+zip"}}));
  fixture.storage.Put("/books/c.epub", Epub(BookOfEveryKind()));
  // The check must not remove what was there before for a book that fails.
  fixture.storage.Put(Imported("/books/a.epub"), {'o', 'l', 'd'});
  fixture.check->Begin();
  fixture.RunToTheEnd();
  EXPECT_EQ(fixture.check->CurrentState(), State::kFailed);
  EXPECT_EQ(fixture.check->Books(), 3U);
  EXPECT_EQ(fixture.check->FailedBooks(), 2U);
  EXPECT_EQ(fixture.LinesWith(": FAILED. the importer cannot read the EPUB as a ZIP file: "), 1) << fixture.AllLines();
  EXPECT_EQ(fixture.LinesWith(": FAILED. the importer cannot read the book's package: "), 1) << fixture.AllLines();
  EXPECT_EQ(fixture.storage.Contents(Imported("/books/a.epub")), Bytes({'o', 'l', 'd'}));
  EXPECT_FALSE(fixture.storage.Has(Imported("/books/b.epub")));
  ASSERT_TRUE(fixture.storage.Has(Imported("/books/c.epub")));
  // Only the book that the check imported counts in the totals.
  EXPECT_EQ(fixture.check->Totals().documents, 5U);
  EXPECT_EQ(fixture.LineWith("import check: FAILED: "),
            "import check: FAILED: 2 of 3 books failed: the check could not import each, or could not read its bundle "
            "back as written.");
  EXPECT_EQ(fixture.LinesWith("import check: passed."), 0);
  EXPECT_EQ(fixture.storage.OpenCount(), 0);
  const std::vector<std::uint32_t> spans = fixture.Recorded(bn::reader::kSpanImportCheckBook);
  EXPECT_EQ(std::count(spans.begin(), spans.end(), 0U), 2);
  EXPECT_EQ(std::count(spans.begin(), spans.end(), 1U), 1);
}

TEST(ImportCheck, ImportsWithPsramABookThatIsTooBigWithoutIt) {
  // A book whose manifest lists so many files that its package needs more
  // memory than the importer of a device without PSRAM has for the package
  // reader.
  std::vector<bn::test::BookFile> files = BookOfEveryKind();
  std::string items;
  for (int file = 0; file < 3300; ++file) {
    const std::string name = "extra/" + std::to_string(file) + ".xhtml";
    items +=
        "<item id=\"x" + std::to_string(file) + "\" href=\"" + name + "\" media-type=\"application/xhtml+xml\"/>\n";
    files.push_back({"OPS/" + name, "<p/>"});
  }
  std::string& opf = files[2].contents;
  opf.insert(opf.find("</manifest>"), items);
  const Bytes book = Epub(files);

  CheckFixture small;
  small.storage.Put("/books/a.epub", book);
  small.check->Begin();
  small.RunToTheEnd();
  EXPECT_EQ(small.check->CurrentState(), State::kFailed);
  EXPECT_EQ(small.LinesWith(": FAILED. the importer cannot read the book's package: "), 1) << small.AllLines();
  EXPECT_FALSE(small.storage.Has(Imported("/books/a.epub")));

  CheckFixture large;
  large.check = std::make_unique<ImportCheck>(large.storage, large.clock, large.stream, ImportCheck::kFolder,
                                              bn::epub::kBudgetWithPsram);
  ASSERT_TRUE(large.check->HasMemory());
  large.storage.Put("/books/a.epub", book);
  large.check->Begin();
  large.RunToTheEnd();
  ASSERT_EQ(large.check->CurrentState(), State::kPassed) << large.AllLines();
  EXPECT_GT(large.check->LastBook().packageBytes,
            kBudgetWithoutPsram.packageBytes + bn::epub::ChapterImporter::kWorkBytes);
  EXPECT_LE(large.check->LastBook().packageBytes, bn::epub::kBudgetWithPsram.packageBytes);
  EXPECT_EQ(large.Lines()[0],
            "import check: builds a bundle in /imported of every EPUB under /books and imports every chapter; "
            "the parser has 65536 bytes, the table of rules 65536, the package reader " +
                std::to_string(131072 + bn::epub::ChapterImporter::kWorkBytes) + ".");
}

TEST(ImportCheck, NamesTheBundleOfABookWithALongNameWithinWhatACardAccepts) {
  CheckFixture fixture;
  const std::string epub = "/books/" + std::string(240, 'n') + ".epub";
  fixture.storage.Put(epub, Epub(BookOfEveryKind()));
  fixture.check->Begin();
  fixture.RunToTheEnd();
  EXPECT_EQ(fixture.check->CurrentState(), State::kPassed) << fixture.AllLines();
  EXPECT_TRUE(fixture.storage.Has(Imported(epub)));
}
TEST(ImportCheck, ImportsEachBookWithItsOwnSheets) {
  // Two books whose sheets have the same name and different contents.
  CheckFixture fixture;
  fixture.storage.Put("/books/a.epub",
                      Epub(BookOfEveryKind(4, "Another",
                                           "p { font-weight: bold; font-style: italic; margin-left: 2em }\n"
                                           ".first::first-letter { float: none }\n")));
  fixture.storage.Put("/books/b.epub", Epub(BookOfEveryKind()));
  MakeByHandFolder(fixture.storage);
  const ByHand first = ImportByHand(fixture.storage, "/books/a.epub", "/by-hand/a.bundle");
  const ByHand second = ImportByHand(fixture.storage, "/books/b.epub", "/by-hand/b.bundle");
  ASSERT_NE(first.records[0].directoryChecksum, second.records[0].directoryChecksum);
  ASSERT_GT(first.rulesBytes, second.rulesBytes) << "the first has the larger table";
  fixture.check->Begin();
  fixture.RunToTheEnd();
  ASSERT_EQ(fixture.check->CurrentState(), State::kPassed) << fixture.AllLines();
  EXPECT_EQ(fixture.storage.Contents(Imported("/books/a.epub")), fixture.storage.Contents("/by-hand/a.bundle"));
  EXPECT_EQ(fixture.storage.Contents(Imported("/books/b.epub")), fixture.storage.Contents("/by-hand/b.bundle"));
  // The most that either book used of the table of rules is the larger book's
  // figure.
  EXPECT_EQ(fixture.check->Totals().rulesBytes, std::max(first.rulesBytes, second.rulesBytes));
  EXPECT_EQ(fixture.check->Totals().dropped, first.dropped + second.dropped);
  EXPECT_EQ(fixture.check->Totals().leftOut, first.leftOut + second.leftOut);
}

TEST(ImportCheck, ReportsHowManyRulesDidNotFitInTheTableOfRules) {
  // 4,000 rules for classes that the book does not use, and 2,000 for one of its
  // elements, which every chapter can use.
  std::ostringstream made;
  for (int rule = 0; rule < 2000; ++rule) {
    made << ".c" << rule << " { width: 1px } .d" << rule << " { width: 2px }\np { margin-left: " << rule % 40
         << "px; text-indent: 70000px }\n";
  }
  const std::string rules = made.str();
  CheckFixture fixture;
  fixture.storage.Put("/books/a.epub", Epub(BookOfEveryKind(3, "Many rules", rules)));
  fixture.storage.Put("/books/b.epub", Epub(BookOfEveryKind(3, "Many rules again", rules)));
  MakeByHandFolder(fixture.storage);
  const ByHand byHand = ImportByHand(fixture.storage, "/books/a.epub", "/by-hand/a.bundle");
  ASSERT_GT(byHand.rulesLeftOut, 1000U);
  fixture.check->Begin();
  fixture.RunToTheEnd();
  ASSERT_EQ(fixture.check->CurrentState(), State::kPassed) << fixture.AllLines();
  EXPECT_EQ(fixture.storage.Contents(Imported("/books/a.epub")), fixture.storage.Contents("/by-hand/a.bundle"));
  EXPECT_EQ(fixture.check->LastBook().rulesLeftOut, byHand.rulesLeftOut);
  EXPECT_EQ(byHand.rulesChosen, 3U);
  EXPECT_EQ(fixture.check->LastBook().rulesChosen, byHand.rulesChosen);
  EXPECT_EQ(fixture.check->Totals().rulesChosen, 2 * byHand.rulesChosen);
  EXPECT_EQ(fixture.LinesWith(": 3 chapters kept only the rules that they can use: the table of rules has no room for "
                              "all of the book's."),
            2)
      << fixture.AllLines();
  EXPECT_EQ(fixture.check->LastBook().rulesBytes, byHand.rulesBytes);
  EXPECT_LE(fixture.check->LastBook().rulesBytes, kBudgetWithoutPsram.rulesBytes);
  EXPECT_EQ(fixture.check->Totals().rulesLeftOut, 2 * byHand.rulesLeftOut);
  EXPECT_EQ(fixture.LinesWith("the table of rules " + std::to_string(byHand.rulesBytes) + " (" +
                              std::to_string(byHand.rulesLeftOut) + " rules left out), the names of its sheets "),
            2)
      << fixture.AllLines();
  EXPECT_NE(fixture.LineWith("(" + std::to_string(2 * byHand.rulesLeftOut) + " rules left out), the package reader "),
            "")
      << fixture.AllLines();
}

TEST(ImportCheck, ReportsWhatIsAmissWithABookWhoseBundleItStillMakes) {
  // A table of contents that goes wrong partway through: the bundle keeps the
  // entries before that point, and records that its contents are not the whole
  // of the book's.
  std::vector<bn::test::BookFile> files = BookOfEveryKind();
  for (bn::test::BookFile& file : files) {
    if (file.name == "OPS/toc.ncx") {
      file.contents =
          "<?xml version=\"1.0\"?>\n<ncx xmlns=\"http://www.daisy.org/z3986/2005/ncx/\"><navMap>\n"
          "<navPoint><navLabel><text>One</text></navLabel><content src=\"text/one.xhtml\"/></navPoint>\n"
          "<navPoint><navLabel><text>Two</wrong></navLabel>";
    }
  }
  CheckFixture fixture;
  fixture.storage.Put("/books/a.epub", Epub(files));
  MakeByHandFolder(fixture.storage);
  ImportByHand(fixture.storage, "/books/a.epub", "/by-hand/a.bundle");
  fixture.check->Begin();
  fixture.RunToTheEnd();
  ASSERT_EQ(fixture.check->CurrentState(), State::kPassed) << fixture.AllLines();
  EXPECT_EQ(fixture.storage.Contents(Imported("/books/a.epub")), fixture.storage.Contents("/by-hand/a.bundle"));
  EXPECT_EQ(fixture.check->LastBook().amiss, bn::epub::kBundleContentsNotWhole);
  EXPECT_EQ(fixture.check->LastBook().contents, 1U);
  const std::string line = fixture.LineWith("book 1: bundle: ");
  EXPECT_TRUE(StartsWith(line, "book 1: bundle: 5 documents, 2 pictures, 1 entry of the contents; package ")) << line;
  const std::string ending = " Amiss: 1.";
  ASSERT_GT(line.size(), ending.size());
  EXPECT_EQ(line.substr(line.size() - ending.size()), ending) << line;

  // And for a book with nothing amiss, the check logs nothing about that.
  CheckFixture sound;
  sound.storage.Put("/books/a.epub", Epub(BookOfEveryKind()));
  sound.check->Begin();
  sound.RunToTheEnd();
  EXPECT_EQ(sound.LinesWith("Amiss"), 0) << sound.AllLines();
  EXPECT_EQ(sound.check->LastBook().amiss, 0U);
}

TEST(ImportCheck, FailsARunWhoseListingStopsEvenIfItHasImportedBooks) {
  CheckFixture fixture;
  fixture.storage.Put("/books/a.epub", Epub(BookOfEveryKind()));
  fixture.storage.Put("/books/b.epub", Epub(BookOfEveryKind()));
  // The listing returns one book, and then the card stops listing.
  fixture.storage.failListingAfter = 1;
  fixture.check->Begin();
  fixture.RunToTheEnd();
  EXPECT_EQ(fixture.check->CurrentState(), State::kFailed) << fixture.AllLines();
  EXPECT_EQ(fixture.check->Books(), 1U);
  EXPECT_EQ(fixture.LinesWith("import check: FAILED. The listing stopped: "), 1) << fixture.AllLines();
  EXPECT_EQ(fixture.LinesWith("import check: passed."), 0);
  EXPECT_EQ(fixture.storage.ListedCount(), 0);
}

TEST(ImportCheck, LooksInBooksAgainOnARunAfterOneThatLookedInTheTopDirectory) {
  CheckFixture fixture;
  fixture.storage.Put("/x.epub", Epub(BookOfEveryKind()));
  fixture.check->Begin();
  fixture.RunToTheEnd();
  ASSERT_EQ(fixture.check->CurrentState(), State::kPassed) << fixture.AllLines();
  ASSERT_TRUE(fixture.storage.Has(Imported("/x.epub")));
  // The card now has a books folder, and the next run uses it.
  fixture.storage.Put("/books/a.epub", Epub(BookOfEveryKind()));
  fixture.check->Begin();
  fixture.RunToTheEnd();
  ASSERT_EQ(fixture.check->CurrentState(), State::kPassed) << fixture.AllLines();
  EXPECT_EQ(fixture.check->Books(), 1U);
  EXPECT_TRUE(fixture.storage.Has(Imported("/books/a.epub")));
  EXPECT_EQ(fixture.LinesWith("Looking in the top directory."), 1) << fixture.AllLines();
}

TEST(ImportCheck, CountsAChaptersCommitInTheChaptersCost) {
  // With this clock, every request to the card takes a millisecond: a write
  // takes one, and so does a sync.
  CheckFixture fixture;
  fixture.clock.step = 1000;
  fixture.storage.Put("/books/a.epub", Epub(BookOfEveryKind()));
  fixture.check->Begin();
  fixture.RunToTheEnd();
  ASSERT_EQ(fixture.check->CurrentState(), State::kPassed) << fixture.AllLines();
  // During importing, the only writes come from importing a chapter or
  // committing it. So the card's time that the chapters' lines report, added
  // up, is no less than the time of every write and sync of importing, and no
  // more than all the card's time in importing.
  unsigned long cardOfChapters = 0;
  unsigned long tookOfChapters = 0;
  int chapters = 0;
  for (const std::string& line : fixture.Lines()) {
    if (StartsWith(line, "book 1: chapter ")) {
      const unsigned long took = NumberAfter(line, " steps, ") + NumberAfter(line, " step, ");
      const unsigned long card = NumberAfter(line, " ms, the card ");
      EXPECT_GE(took, card) << line;
      cardOfChapters += card;
      tookOfChapters += took;
      ++chapters;
    }
  }
  ASSERT_EQ(chapters, 5);
  const ImportCheck::Cost& import = fixture.check->LastBook().import;
  EXPECT_GE(cardOfChapters, (import.writeUs + import.syncUs) / 1000) << fixture.AllLines();
  EXPECT_LE(cardOfChapters, (import.readUs + import.writeUs + import.syncUs) / 1000) << fixture.AllLines();
  EXPECT_LE(tookOfChapters, import.us / 1000);
  EXPECT_GT(import.writes + import.syncs, 10U);
}

TEST(ImportCheck, FailsABookWhoseTableDoesNotReadBackAsItWasWritten) {
  // A book with a long table of contents, which here fills several pages. The
  // card spoils the last page that holds nothing else: the page after it can
  // hold the start of the table of paths, which the importer checks before it
  // imports a chapter. So the bundle opens, the check imports every chapter,
  // and the table of contents does not match what the bundle's first page
  // records.
  std::vector<bn::test::BookFile> files = BookOfEveryKind();
  std::string ncx = "<?xml version=\"1.0\"?>\n<ncx xmlns=\"http://www.daisy.org/z3986/2005/ncx/\"><navMap>\n";
  for (int entry = 0; entry < 400; ++entry) {
    ncx += "<navPoint><navLabel><text>Entry " + std::to_string(entry) +
           " of the contents of this book</text></navLabel><content src=\"text/one.xhtml\"/></navPoint>\n";
  }
  ncx += "</navMap></ncx>\n";
  for (bn::test::BookFile& file : files) {
    if (file.name == "OPS/toc.ncx") {
      file.contents = ncx;
    }
  }
  CheckFixture fixture;
  ForgetfulStorage forgetful(fixture.storage);
  fixture.storage.Put("/books/a.epub", Epub(files));
  MakeByHandFolder(fixture.storage);
  const ByHand byHand = ImportByHand(fixture.storage, "/books/a.epub", "/by-hand/a.bundle");
  ASSERT_GT(byHand.contents.bytes, 3U * bn::epub::kBundlePageBytes);
  const auto pageBytes = static_cast<std::uint32_t>(bn::epub::kBundlePageBytes);
  const std::uint32_t wholePagesEnd = ((byHand.contents.offset + byHand.contents.bytes) / pageBytes) * pageBytes;
  forgetful.spoilsFrom = wholePagesEnd - pageBytes;
  forgetful.spoilsTo = wholePagesEnd;
  fixture.check = std::make_unique<ImportCheck>(forgetful, fixture.clock, fixture.stream);
  fixture.check->Begin();
  fixture.RunToTheEnd();
  EXPECT_EQ(fixture.check->CurrentState(), State::kFailed) << fixture.AllLines();
  EXPECT_EQ(fixture.LineWith("FAILED. "),
            "book 1: FAILED. a table of its bundle does not read back as written: damaged.")
      << fixture.AllLines();
  EXPECT_EQ(fixture.LinesWith("book 1: chapter "), 5) << "the check imported every chapter first";
  EXPECT_FALSE(fixture.storage.Has(Imported("/books/a.epub")));

  // With a card that writes what it is given, the same book passes.
  forgetful.spoilsTo = 0;
  fixture.check->Begin();
  fixture.RunToTheEnd();
  EXPECT_EQ(fixture.check->CurrentState(), State::kPassed) << fixture.AllLines();
  EXPECT_EQ(fixture.storage.Contents(Imported("/books/a.epub")), fixture.storage.Contents("/by-hand/a.bundle"));
}

TEST(ImportCheck, FailsABookWhoseBundleCannotBeWrittenAndRemovesWhatItMade) {
  CheckFixture fixture;
  fixture.storage.Put("/books/a.epub", Epub(BookOfEveryKind()));
  fixture.storage.failWrites = StorageStatus::kFailed;
  fixture.check->Begin();
  fixture.RunToTheEnd();
  EXPECT_EQ(fixture.check->CurrentState(), State::kFailed);
  EXPECT_EQ(fixture.LinesWith("book 1: FAILED. the importer cannot build its bundle: "), 1) << fixture.AllLines();
  EXPECT_FALSE(fixture.storage.Has(Imported("/books/a.epub")));
  EXPECT_EQ(fixture.storage.OpenCount(), 0);

  // The card accepts writes again: Power runs the check afresh, and it passes.
  fixture.storage.failWrites = StorageStatus::kOk;
  fixture.check->Begin();
  fixture.RunToTheEnd();
  EXPECT_EQ(fixture.check->CurrentState(), State::kPassed) << fixture.AllLines();
  EXPECT_TRUE(fixture.storage.Has(Imported("/books/a.epub")));
}

TEST(ImportCheck, FailsABookWhoseChapterCannotBeWritten) {
  // Writes fail once the check has logged the first chapter.
  CheckFixture fixture;
  fixture.storage.Put("/books/a.epub", Epub(BookOfEveryKind(60)));
  fixture.check->Begin();
  int turns = 0;
  while (fixture.LineWith("book 1: chapter 3: ").empty() && turns < 2'000'000) {
    fixture.check->Tick();
    ++turns;
  }
  ASSERT_EQ(fixture.check->CurrentState(), State::kRunning);
  fixture.storage.failWrites = StorageStatus::kFailed;
  fixture.RunToTheEnd();
  EXPECT_EQ(fixture.check->CurrentState(), State::kFailed);
  EXPECT_TRUE(StartsWith(fixture.LineWith("book 1: FAILED. "), "book 1: FAILED. Chapter 4: ")) << fixture.AllLines();
  EXPECT_FALSE(fixture.storage.Has(Imported("/books/a.epub")));
  EXPECT_EQ(fixture.storage.OpenCount(), 0);
}

TEST(ImportCheck, FailsABookWhoseBundleDoesNotReadBackAsItWasCommitted) {
  // The card reports that it has written the last chapter, but has not: the
  // bundle opens, and the chapter is not imported.
  CheckFixture fixture;
  ForgetfulStorage forgetful(fixture.storage);
  fixture.storage.Put("/books/a.epub", Epub(BookOfEveryKind()));
  fixture.check = std::make_unique<ImportCheck>(forgetful, fixture.clock, fixture.stream);
  fixture.check->Begin();
  int turns = 0;
  while (fixture.LineWith("book 1: chapter 3: ").empty() && turns < 2'000'000) {
    fixture.check->Tick();
    ++turns;
  }
  ASSERT_EQ(fixture.check->CurrentState(), State::kRunning);
  forgetful.forgets = true;
  fixture.RunToTheEnd();
  EXPECT_EQ(fixture.check->CurrentState(), State::kFailed) << fixture.AllLines();
  EXPECT_EQ(fixture.LineWith("FAILED. "),
            "book 1: FAILED. its chapters' records do not read back as committed: damaged.")
      << fixture.AllLines();
  EXPECT_FALSE(fixture.storage.Has(Imported("/books/a.epub")));
}

TEST(ImportCheck, EndsWithItsFilesClosedWhereverTheCardStopsRespondingAndPassesOnceItAnswers) {
  // Count how many turns a whole run takes; then make the card fail after each
  // of several numbers of turns. A run whose card fails after the check has
  // finished with it passes, so the test requires only that many runs fail.
  // With this clock a turn holds a few steps and no more.
  constexpr std::uint64_t kClockStep = 2000;
  int whole = 0;
  {
    CheckFixture fixture;
    fixture.clock.step = kClockStep;
    fixture.storage.Put("/books/a.epub", Epub(BookOfEveryKind(30)));
    fixture.check->Begin();
    whole = fixture.RunToTheEnd();
    ASSERT_EQ(fixture.check->CurrentState(), State::kPassed) << fixture.AllLines();
  }
  ASSERT_GT(whole, 30);
  int failed = 0;
  for (int after = 0; after < whole - 1; after += std::max(1, whole / 29)) {
    CheckFixture fixture;
    fixture.clock.step = kClockStep;
    fixture.storage.Put("/books/a.epub", Epub(BookOfEveryKind(30)));
    fixture.check->Begin();
    for (int turn = 0; turn < after; ++turn) {
      fixture.check->Tick();
    }
    fixture.storage.failReads = true;
    fixture.storage.failWrites = StorageStatus::kFailed;
    fixture.storage.failSyncs = true;
    fixture.storage.failListing = true;
    fixture.storage.failListingAfter = 0;
    const int turns = fixture.RunToTheEnd();
    EXPECT_LT(turns, 2'000'000) << "after " << after;
    if (fixture.check->CurrentState() == State::kFailed) {
      ++failed;
      EXPECT_NE(fixture.LineWith("FAILED"), "") << "after " << after;
    }
    EXPECT_NE(fixture.check->CurrentState(), State::kRunning) << "after " << after;
    EXPECT_EQ(fixture.storage.OpenCount(), 0) << "after " << after;
    EXPECT_EQ(fixture.storage.ListedCount(), 0) << "after " << after;
    // And once the card answers again, a run from the start passes.
    fixture.storage.failReads = false;
    fixture.storage.failWrites = StorageStatus::kOk;
    fixture.storage.failSyncs = false;
    fixture.storage.failListing = false;
    fixture.storage.failListingAfter = -1;
    fixture.check->Begin();
    fixture.RunToTheEnd();
    EXPECT_EQ(fixture.check->CurrentState(), State::kPassed) << "after " << after << "\n" << fixture.AllLines();
  }
  EXPECT_GT(failed, 20);
}

TEST(ImportCheck, ClosesItsFilesAndDirectoriesWhenDestroyedPartway) {
  CheckFixture fixture;
  fixture.clock.step = 5'000;  // A step or two per turn.
  fixture.storage.Put("/books/a.epub", Epub(BookOfEveryKind(30)));
  fixture.check->Begin();
  while (fixture.storage.OpenCount() == 0 && fixture.check->CurrentState() == State::kRunning) {
    fixture.check->Tick();
  }
  ASSERT_EQ(fixture.check->CurrentState(), State::kRunning) << fixture.AllLines();
  EXPECT_GT(fixture.storage.ListedCount(), 0);
  fixture.check.reset();
  EXPECT_EQ(fixture.storage.OpenCount(), 0);
  EXPECT_EQ(fixture.storage.ListedCount(), 0);
}

TEST(ImportCheck, StopsATurnOnceItHasWorkedASliceAndLogsNoMoreThanTheSerialLineHolds) {
  CheckFixture fixture;
  fixture.clock.step = 400;
  fixture.storage.Put("/books/a.epub", Epub(BookOfEveryKind(200)));
  fixture.storage.Put("/books/b.epub", Epub(BookOfEveryKind(5)));
  fixture.check->Begin();
  int turns = 0;
  std::uint64_t longestTurnUs = 0;
  // The check may log lines in turns that follow one another without a pause.
  // The serial line gets time to send them only while the loop pauses.
  std::size_t bytesSinceAPause = 0;
  std::size_t mostBytesBeforeAPause = 0;
  int turnsWithoutAPause = 0;
  while (fixture.check->CurrentState() == State::kRunning && turns < 2'000'000) {
    const std::uint64_t before = fixture.clock.now;
    const std::size_t sent = fixture.sink.received.size();
    fixture.check->Tick();
    longestTurnUs = std::max(longestTurnUs, fixture.clock.now - before);
    bytesSinceAPause += fixture.sink.received.size() - sent;
    mostBytesBeforeAPause = std::max(mostBytesBeforeAPause, bytesSinceAPause);
    if (fixture.check->WorkWaiting()) {
      ++turnsWithoutAPause;
    } else {
      bytesSinceAPause = 0;
    }
    ++turns;
  }
  ASSERT_EQ(fixture.check->CurrentState(), State::kPassed) << fixture.AllLines();
  EXPECT_GT(turns, 40);
  EXPECT_GT(turnsWithoutAPause, 5) << "a turn that used up its slice needs no pause after it";
  EXPECT_FALSE(fixture.check->WorkWaiting());
  // A turn runs past its slice by no more than the step it was in, plus the
  // clock's reads on either side of that step.
  EXPECT_LE(longestTurnUs, ImportCheck::kSliceUs + fixture.check->LongestStepUs() + (3 * fixture.clock.step));
  // The device's serial line has 2,048 bytes for what waits to go out.
  EXPECT_LT(mostBytesBeforeAPause, 1600U);
  EXPECT_GT(fixture.Lines().size(), 40U);
  EXPECT_GT(fixture.check->LongestStepUs(), 0U);
  EXPECT_STRNE(fixture.check->LongestStepName(), "none");
}

TEST(ImportCheck, CountsEachPartsCostAndRequestsToTheCard) {
  CheckFixture fixture;
  fixture.storage.Put("/books/a.epub", Epub(BookOfEveryKind(120)));
  const std::uint64_t began = fixture.clock.now;
  fixture.check->Begin();
  fixture.RunToTheEnd();
  ASSERT_EQ(fixture.check->CurrentState(), State::kPassed) << fixture.AllLines();
  const ImportCheck::Figures& book = fixture.check->LastBook();
  // Opening reads and does not write; making and importing write; reading back
  // only reads, and reads the whole bundle except its first page, along with
  // the tables and the records before that.
  EXPECT_GT(book.open.reads, 0U);
  EXPECT_EQ(book.open.writes, 0U);
  EXPECT_GT(book.make.writes, 0U);
  EXPECT_GT(book.make.syncs, 0U);
  EXPECT_GT(book.import.reads, 0U);
  EXPECT_GT(book.import.writes, 5U);
  EXPECT_GE(book.import.syncs, 5U) << "the check syncs each chapter it commits";
  EXPECT_GE(book.import.writeBytes, book.segmentBytes);
  EXPECT_EQ(book.readBack.writes, 0U);
  EXPECT_EQ(book.readBack.syncs, 0U);
  EXPECT_GE(book.readBack.readBytes, book.bundleBytes - bn::epub::kBundlePageBytes);
  // Every write and sync of the run is in the making or the importing,
  // and every read in one part or another.
  EXPECT_EQ(book.make.writes + book.import.writes, static_cast<std::uint32_t>(fixture.storage.writes));
  EXPECT_EQ(book.make.syncs + book.import.syncs, static_cast<std::uint32_t>(fixture.storage.syncs));
  EXPECT_EQ(book.open.reads + book.make.reads + book.import.reads + book.readBack.reads,
            static_cast<std::uint32_t>(fixture.storage.reads.size()));
  std::uint64_t written = 0;
  for (const auto& [path, entry] : fixture.storage.entries) {
    written += path == Imported("/books/a.epub") ? entry.data.size() : 0;
  }
  EXPECT_GE(book.make.writeBytes + book.import.writeBytes, written) << "the check wrote every byte of the bundle";
  EXPECT_GT(book.make.writeBytes, 3U * bn::epub::kBundlePageBytes);
  EXPECT_LT(book.make.writeBytes + book.import.writeBytes, 3U * written);
  EXPECT_GT(book.open.readBytes, 0U);
  EXPECT_GT(book.import.readBytes, 0U);
  // The card took some of each part's time, for each kind of request it handled
  // in that part.
  EXPECT_GT(book.open.readUs, 0U);
  EXPECT_GT(book.make.writeUs, 0U);
  EXPECT_GT(book.make.syncUs, 0U);
  EXPECT_GT(book.import.readUs, 0U);
  EXPECT_GT(book.import.writeUs, 0U);
  EXPECT_GT(book.import.syncUs, 0U);
  EXPECT_GT(book.readBack.readUs, 0U);
  EXPECT_EQ(book.open.writeUs + book.open.syncUs + book.readBack.writeUs + book.readBack.syncUs, 0U);
  // The clock advances by its step each time code reads it, and the code that
  // passes a write on reads it twice: so a write takes one step, and so does a
  // sync.
  EXPECT_EQ(book.import.writeUs, book.import.writes * fixture.clock.step);
  EXPECT_EQ(book.import.syncUs, book.import.syncs * fixture.clock.step);
  EXPECT_EQ(book.make.writeUs, book.make.writes * fixture.clock.step);
  // The card's time is within each part's, and the parts within the run's.
  for (const ImportCheck::Cost* cost : {&book.open, &book.make, &book.import, &book.readBack}) {
    EXPECT_GT(cost->us, 0U);
    EXPECT_LE(cost->readUs + cost->writeUs + cost->syncUs, cost->us);
  }
  EXPECT_LE(book.open.us + book.make.us + book.import.us + book.readBack.us, fixture.clock.now - began);
  // The longest chapter is the long one, and the longest step of the
  // importer is no longer than a chapter.
  EXPECT_EQ(book.longestChapter, 4U);
  EXPECT_GT(book.longestChapterUs, 0U);
  EXPECT_GT(book.longestStepUs, 0U);
  EXPECT_LE(book.longestStepUs, book.longestChapterUs);
  EXPECT_LE(book.longestChapterUs, book.import.us);
  EXPECT_TRUE(StartsWith(fixture.LineWith("the slowest chapter, "), "book 1: the slowest chapter, 4, took "))
      << fixture.AllLines();
  // The totals for all the books are this one book's figures.
  const ImportCheck::Figures& totals = fixture.check->Totals();
  EXPECT_EQ(totals.import.writes, book.import.writes);
  EXPECT_EQ(totals.import.us, book.import.us);
  EXPECT_EQ(totals.make.us, book.make.us);
  EXPECT_EQ(totals.open.reads, book.open.reads);
  EXPECT_EQ(totals.readBack.readBytes, book.readBack.readBytes);
  EXPECT_EQ(totals.longestChapterUs, book.longestChapterUs);
  EXPECT_EQ(totals.longestStepUs, book.longestStepUs);
  EXPECT_EQ(totals.steps, book.steps);
  EXPECT_EQ(totals.bundleBytes, book.bundleBytes);
  EXPECT_EQ(totals.parserBytes, book.parserBytes);
  EXPECT_EQ(totals.rulesBytes, book.rulesBytes);
  EXPECT_EQ(totals.packageBytes, book.packageBytes);
}

TEST(ImportCheck, MakesTheSameBundleAgainAndIgnoresBeginWhileItRuns) {
  CheckFixture fixture;
  fixture.storage.Put("/books/a.epub", Epub(BookOfEveryKind(20)));
  fixture.check->Begin();
  for (int turn = 0; turn < 12; ++turn) {
    fixture.check->Tick();
  }
  ASSERT_EQ(fixture.check->CurrentState(), State::kRunning);
  const std::size_t linesSoFar = fixture.Lines().size();
  fixture.check->Begin();  // Does nothing: the check is running.
  EXPECT_EQ(fixture.Lines().size(), linesSoFar);
  fixture.RunToTheEnd();
  ASSERT_EQ(fixture.check->CurrentState(), State::kPassed) << fixture.AllLines();
  EXPECT_EQ(fixture.LinesWith("import check: builds a bundle in "), 1);
  const Bytes first = fixture.storage.Contents(Imported("/books/a.epub"));
  const ImportCheck::Figures once = fixture.check->LastBook();

  // Power: the check runs in full again, and makes the bundle from nothing.
  fixture.check->Begin();
  EXPECT_EQ(fixture.check->CurrentState(), State::kRunning);
  EXPECT_EQ(fixture.check->Books(), 0U);
  fixture.RunToTheEnd();
  ASSERT_EQ(fixture.check->CurrentState(), State::kPassed) << fixture.AllLines();
  EXPECT_EQ(fixture.storage.Contents(Imported("/books/a.epub")), first);
  EXPECT_EQ(fixture.check->Books(), 1U);
  EXPECT_EQ(fixture.check->LastBook().recordsChecksum, once.recordsChecksum);
  EXPECT_EQ(fixture.check->LastBook().bundleChecksum, once.bundleChecksum);
  EXPECT_EQ(fixture.check->Totals().documents, 5U);
  EXPECT_EQ(fixture.LinesWith("import check: passed."), 2);
}

TEST(ImportCheck, LogsEachFindingInOneCompleteLine) {
  CheckFixture fixture;
  fixture.storage.Put("/books/core/a-book-with-a-longer-name.epub", Epub(BookOfEveryKind(400)));
  fixture.check->Begin();
  fixture.RunToTheEnd();
  ASSERT_EQ(fixture.check->CurrentState(), State::kPassed) << fixture.AllLines();
  for (const std::string& line : fixture.Lines()) {
    EXPECT_LT(line.size(), bn::core::kMaxTextLength) << line;
    EXPECT_FALSE(line.empty());
    const bool whole = line.back() == '.' || line.find(" bytes, /books/") != std::string::npos ||
                       line.find("its bundle is /") != std::string::npos;
    EXPECT_TRUE(whole) << line;
  }
}

}  // namespace

#include "epub/chapter_import.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <expected>
#include <map>
#include <optional>
#include <random>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "book_fakes.h"
#include "book_paths.h"
#include "core/block_file.h"
#include "core/byte_source.h"
#include "core/picture_size.h"
#include "core/storage.h"
#include "epub/book_bundle.h"
#include "epub/bundle.h"
#include "epub/css.h"
#include "epub/css_rules.h"
#include "epub/document_sheets.h"
#include "epub/html_entities.h"
#include "epub/package.h"
#include "epub/segment.h"
#include "epub/trace_ids.h"
#include "epub/xml.h"
#include "storage_fakes.h"
#include "trace_fakes.h"

namespace {

using bn::core::BlockFile;
using bn::core::OpenMode;
using bn::core::StorageStatus;
using bn::epub::BlockStyle;
using bn::epub::Bundle;
using bn::epub::BundleBook;
using bn::epub::BundleChapter;
using bn::epub::BundleFile;
using bn::epub::BundleMaker;
using bn::epub::BundleStatus;
using bn::epub::BundleTable;
using bn::epub::ChapterImporter;
using bn::epub::ChapterStart;
using bn::epub::ChapterState;
using bn::epub::HtmlEntity;
using bn::epub::ImportLeftOut;
using bn::epub::ImportReason;
using bn::epub::ImportStatus;
using bn::epub::ItemKind;
using bn::epub::SegmentAnchor;
using bn::epub::SegmentBlock;
using bn::epub::SegmentBlockKind;
using bn::epub::SegmentItem;
using bn::epub::SegmentReader;
using bn::epub::SegmentStatus;
using bn::epub::StyleLength;
using bn::epub::XmlParser;
using bn::test::FakeBook;
using bn::test::FakeStorage;

const char* const kBundle = "/book.bundle";
const char* const kChapter = "text/chapter.xhtml";

// A document of the fake book, by its name.
class FakeDocument final : public bn::epub::ChapterDocument {
 public:
  FakeDocument(FakeBook& book, std::string name) : book_(book), name_(std::move(name)) {}

  [[nodiscard]] bn::core::ByteSource* Open(std::span<char> path, std::size_t& length) noexcept override {
    ++opens;
    if (name_.size() > path.size() || opens == failsAtOpen) {
      return nullptr;
    }
    std::ranges::copy(name_, path.begin());
    length = name_.size();
    return book_.Open(name_);
  }

  int opens = 0;
  int failsAtOpen = 0;  // The call to Open() that fails, counted from 1. 0 for none.

 private:
  FakeBook& book_;
  std::string name_;
};

// The pictures of a made-up book, which the importer looks up by their paths.
class FakePictures final : public bn::epub::BookPictures {
 public:
  [[nodiscard]] std::uint16_t PictureNumber(std::string_view path) const noexcept override {
    asked.emplace_back(path);
    const auto found = numbers.find(std::string(path));
    return found == numbers.end() ? bn::epub::kSegmentNoPicture : found->second;
  }

  // Opens a picture's file by its number, and returns its bytes and its kind.
  // Returns null for a picture that has no file.
  [[nodiscard]] bn::core::ByteSource* OpenPicture(std::uint16_t number, bn::core::PictureKind& kind) noexcept override {
    opened.push_back(number);
    if (book != nullptr) {
      bookReadAt.push_back(book->bytesRead);
    }
    const auto found = files.find(number);
    if (found == files.end()) {
      return nullptr;
    }
    kind = found->second.second;
    source.emplace(std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(found->second.first.data()),
                                                 found->second.first.size()));
    return &*source;
  }

  std::map<std::string, std::uint16_t> numbers;
  std::map<std::uint16_t, std::pair<std::string, bn::core::PictureKind>> files;
  mutable std::vector<std::string> asked;
  std::vector<std::uint16_t> opened;
  // If a test sets `book`, each opening records how many bytes of the book's
  // files the importer had already read.
  const FakeBook* book = nullptr;
  std::vector<std::uint64_t> bookReadAt;
  std::optional<bn::core::MemoryByteSource> source;
};

// The chapters of a made-up book: the number of each, by its path, and whether
// the spine marks it as not linear. Records each path that the importer looks
// up.
class FakeChapters final : public bn::epub::BookChapters {
 public:
  [[nodiscard]] std::uint16_t ChapterNumber(std::string_view path, bool& linear) const noexcept override {
    asked.emplace_back(path);
    const auto found = numbers.find(std::string(path));
    if (found == numbers.end()) {
      return bn::epub::kNoChapterNumber;
    }
    linear = aside.count(found->second) == 0;
    return found->second;
  }

  std::map<std::string, std::uint16_t> numbers;
  std::set<std::uint16_t> aside;
  mutable std::vector<std::string> asked;
};

// Reads the size of a made-up picture, whose file holds its width and height as
// "WxH". It reads three bytes a step and accepts only the kind PNG. It counts
// the pictures it begins and the steps it takes.
class FakeSizer final : public bn::core::PictureSizer {
 public:
  void Begin(bn::core::ByteSource& source, bn::core::PictureKind kind) noexcept override {
    source_ = &source;
    kind_ = kind;
    text_.clear();
    more_ = true;
    ++begun;
  }
  [[nodiscard]] bool Step() noexcept override {
    ++steps;
    std::array<std::uint8_t, 3> bytes{};
    const std::ptrdiff_t read = more_ ? source_->Read(bytes) : 0;
    if (read <= 0) {
      more_ = false;
      return false;
    }
    text_.append(reinterpret_cast<const char*>(bytes.data()), static_cast<std::size_t>(read));
    return true;
  }
  [[nodiscard]] bool Size(std::uint32_t& width, std::uint32_t& height) const noexcept override {
    const std::size_t cross = text_.find('x');
    if (more_ || kind_ != bn::core::PictureKind::kPng || cross == std::string::npos) {
      return false;
    }
    char* end = nullptr;
    const unsigned long long across = std::strtoull(text_.c_str(), &end, 10);
    if (end != text_.c_str() + cross) {
      return false;
    }
    const unsigned long long down = std::strtoull(text_.c_str() + cross + 1, &end, 10);
    if (end != text_.c_str() + text_.size() || across == 0 || down == 0) {
      return false;
    }
    width = static_cast<std::uint32_t>(across);
    height = static_cast<std::uint32_t>(down);
    return true;
  }
  std::size_t MostBytesPerStep() const noexcept override { return 3; }

  int begun = 0;
  int steps = 0;

 private:
  bn::core::ByteSource* source_ = nullptr;
  bn::core::PictureKind kind_ = bn::core::PictureKind::kOther;
  std::string text_;
  bool more_ = false;
};

// Returns a page of XHTML that has `body` in its body, and links the sheet that
// the fixture puts in the book. The page names a DTD, so that the parser
// reports a name such as &nbsp; instead of failing on it.
std::string Page(std::string_view body, std::string_view html = "") {
  std::string page = "<!DOCTYPE html PUBLIC \"-//W3C//DTD XHTML 1.1//EN\" \"xhtml11.dtd\">\n<html";
  page += html;
  page += "><head><title>A title</title><link rel=\"stylesheet\" href=\"book.css\"/></head><body>";
  page += body;
  page += "</body></html>";
  return page;
}

// Returns whether `bits` has `bit` set.
bool Has(std::uint16_t bits, std::uint16_t bit) { return (std::uint32_t{bits} & bit) != 0; }

// A block, as the fixture read it from the bundle.
struct GotBlock {
  SegmentBlockKind kind = SegmentBlockKind::kParagraph;
  std::uint8_t level = 0;
  BlockStyle style;
  std::uint32_t source = 0;
  std::uint32_t characters = 0;
  bool carriedOn = false;  // Its end item records that the next block continues it.
  // The block's items as text:
  // - Text appears as it is, with \n for a line feed.
  // - A style item appears as {bits/the book's/family/language/size}, with a
  //   star after the family if the book named it.
  // - A picture appears as [alternative text], with = before the text if the
  //   picture is alone in its block, and #N for its number if the book has it.
  // - A link appears as <, a letter for its kind, the chapter, # and the place
  //   if the link names one, a colon, its text, and >. The letters are i for a
  //   link inside the book, n for a marked note reference, r for an inferred
  //   one, b for a backlink, and o for a link out of the book.
  std::string items;
  // Each picture's width and height, as declared.
  std::vector<std::pair<bn::epub::StyleLength, bn::epub::StyleLength>> sizes;
};

struct ImportFixture {
  // `parserBytes` is the parser's memory: a device's 24 KB, unless a test has a
  // document that needs more. `rulesBytes` is the size of the table of rules.
  explicit ImportFixture(std::size_t parserBytes = 24576, std::size_t rulesBytes = 16384)
      : xmlMemory(parserBytes), rulesMemory(rulesBytes) {
    EXPECT_EQ(storage.Start(), StorageStatus::kOk);
    MakeBundle(4);
  }

  void MakeBundle(std::uint16_t documents) {
    BundleMaker maker(page);
    ASSERT_EQ(file.Open(storage, kBundle, OpenMode::kCreate), StorageStatus::kOk);
    ASSERT_EQ(maker.Begin(file), BundleStatus::kOk);
    ASSERT_EQ(maker.BeginTable(BundleTable::kStrings), BundleStatus::kOk);
    ASSERT_EQ(maker.BeginTable(BundleTable::kSpine), BundleStatus::kOk);
    for (std::uint32_t n = 0; n < documents; ++n) {
      ASSERT_EQ(maker.WriteFile(BundleFile{}), BundleStatus::kOk);
    }
    ASSERT_EQ(maker.BeginTable(BundleTable::kPictures), BundleStatus::kOk);
    ASSERT_EQ(maker.BeginTable(BundleTable::kContents), BundleStatus::kOk);
    ASSERT_EQ(bn::test::WriteBlankPaths(maker, documents), BundleStatus::kOk);
    BundleBook made;
    made.documents = documents;
    ASSERT_EQ(maker.Finish(made), BundleStatus::kOk);
    while (maker.Step()) {
    }
    ASSERT_EQ(maker.Status(), BundleStatus::kOk);
    file.Close();
    ASSERT_EQ(file.Open(storage, kBundle, OpenMode::kUpdate), StorageStatus::kOk);
    ASSERT_EQ(bundle.Open(file), BundleStatus::kOk);
  }

  // Imports `document` as chapter `number`, with `sheet` as the sheet that it
  // links, and checks that no step reads or writes more than a step may. Then
  // commits the chapter, and reads it back if the importer imported it.
  ImportStatus Import(std::string_view document, std::string_view sheet = {}, std::size_t number = 0) {
    book.Put(kChapter, document);
    book.Put("text/book.css", sheet);
    return ImportNamed(kChapter, number);
  }

  ImportStatus ImportNamed(const std::string& name, std::size_t number = 0) {
    if (newBook) {
      sheets.BeginBook();
    }
    FakeDocument document(book, name);
    blocks.clear();
    anchors.clear();
    languages.clear();
    directory.clear();
    steps = 0;
    readingSteps = 0;
    mostPages = 0;
    mostRead = 0;
    mostWork = 0;
    const std::size_t writesBefore = storage.written.size();
    ImportStatus status =
        importer.Begin(document, sheets, xml, file, bundle.DataEnd(), language, pictures, sizer, chapters);
    if (start && startAtStep == 0) {
      importer.StopAfter(*start);
    }
    for (bool more = status == ImportStatus::kOk; more;) {
      if (start && startAtStep != 0 && steps == startAtStep) {
        importer.StopAfter(*start);
      }
      const std::size_t written = storage.written.size();
      const std::uint64_t read = book.bytesRead;
      const std::size_t opens = book.opens;
      more = importer.Step();
      ++steps;
      readingSteps += book.bytesRead > read ? 1 : 0;
      mostPages = std::max(mostPages, storage.written.size() - written);
      mostRead = std::max<std::size_t>(mostRead, static_cast<std::size_t>(book.bytesRead - read));
      EXPECT_LE(storage.written.size() - written, ChapterImporter::kMostPagesPerStep) << "step " << steps;
      EXPECT_LE(book.bytesRead - read, ChapterImporter::kMostBytesPerStep) << "step " << steps;
      // A step opens a file or reads, never both.
      EXPECT_TRUE(book.opens - opens == 0 || book.bytesRead == read) << "step " << steps;
      EXPECT_LE(book.opens - opens, 1U) << "step " << steps;
      mostWork = std::max(mostWork, importer.CascadeWorkOfStep());
      EXPECT_LT(importer.CascadeWorkOfStep(), ChapterImporter::kCascadeWorkPerStep + importer.MostCascadeWork())
          << "step " << steps;
    }
    status = importer.Status();
    chapter = importer.Chapter();
    importWrites = storage.written.size() - writesBefore;
    if (status == ImportStatus::kOk) {
      EXPECT_EQ(bundle.Commit(number, chapter), BundleStatus::kOk);
      if (bn::epub::HoldsText(chapter.state)) {
        ReadBack();
      }
    }
    return status;
  }

  void ReadBack() {
    ASSERT_EQ(reader.Open(file, chapter), SegmentStatus::kOk);
    for (std::size_t index = 0; index < reader.Pictures(); ++index) {
      const std::expected<bn::epub::SegmentPicture, SegmentStatus> picture = reader.ReadPictureAt(index);
      if (!picture) {
        FAIL() << SegmentStatusName(picture.error());
      }
      directory.push_back(*picture);
    }
    for (std::size_t number = 1; number <= reader.Languages(); ++number) {
      languages.emplace_back(reader.Language(number));
    }
    for (std::size_t anchorPage = 0; anchorPage < reader.AnchorPages(); ++anchorPage) {
      ASSERT_EQ(reader.BeginReadAnchors(anchorPage), SegmentStatus::kOk);
      while (reader.Step()) {
      }
      ASSERT_EQ(reader.Status(), SegmentStatus::kOk);
      SegmentAnchor anchor;
      while (reader.NextAnchor(anchor)) {
        anchors.push_back(std::string(anchor.name) + " " + std::to_string(anchor.block) + " " +
                          std::to_string(anchor.into));
      }
    }
    // Only the index records where each block began.
    std::vector<std::uint32_t> sources;
    for (std::uint32_t number = 0; number < reader.Blocks(); ++number) {
      ASSERT_EQ(reader.FindBlock(number), SegmentStatus::kOk);
      sources.push_back(reader.Place().source);
    }
    ASSERT_EQ(reader.SeekStart(), SegmentStatus::kOk);
    for (;;) {
      SegmentBlock block;
      SegmentStatus status = SegmentStatus::kMore;
      while (status == SegmentStatus::kMore) {
        status = reader.ReadBlock(block);
      }
      if (status == SegmentStatus::kEnd) {
        break;
      }
      ASSERT_EQ(status, SegmentStatus::kOk);
      GotBlock read;
      read.kind = static_cast<SegmentBlockKind>(block.kind);
      read.level = block.level;
      read.style = block.style;
      read.source = sources.at(blocks.size());
      for (bool ended = false; !ended;) {
        SegmentItem item;
        status = reader.NextItem(item);
        if (status == SegmentStatus::kMore) {
          continue;
        }
        ASSERT_EQ(status, SegmentStatus::kOk);
        switch (item.kind) {
          case ItemKind::kText:
            for (const char ch : item.text) {
              read.items += ch == '\n' ? std::string("\\n") : std::string(1, ch);
            }
            break;
          case ItemKind::kStyle:
            familyKeys.push_back(item.style.familyKey);
            read.items += "{" + std::to_string(item.style.bits) + "/" + std::to_string(item.style.fromBook) + "/" +
                          std::to_string(item.style.familyClass) + (item.style.familyFromBook ? "*" : "") + "/" +
                          std::to_string(item.style.language) + "/" + std::to_string(item.style.size) +
                          (item.style.letterSpacing != 0 ? "/" + std::to_string(item.style.letterSpacing) : "") + "}";
            break;
          case ItemKind::kPicture:
            read.items += '[';
            if (item.pictureBits != bn::epub::kPictureInLine) {
              EXPECT_EQ(item.pictureBits, 0);
              read.items += '=';
            }
            if (item.picture != bn::epub::kSegmentNoPicture) {
              read.items += "#" + std::to_string(item.picture) + " ";
            }
            read.items += std::string(item.text) + "]";
            read.sizes.emplace_back(item.width, item.height);
            break;
          case ItemKind::kLinkStart:
            read.items += std::string("<") +
                          (item.link == bn::epub::LinkKind::kNote           ? "n"
                           : item.link == bn::epub::LinkKind::kInferredNote ? "r"
                           : item.link == bn::epub::LinkKind::kBacklink     ? "b"
                           : item.link == bn::epub::LinkKind::kOutside      ? "o"
                                                                            : "i") +
                          std::to_string(item.chapter) + (item.text.empty() ? "" : "#") + std::string(item.text) + ":";
            break;
          case ItemKind::kLinkEnd:
            read.items += '>';
            break;
          case ItemKind::kEnd:
            read.characters = item.characters;
            read.carriedOn = item.carriedOn;
            ended = true;
            break;
          default:
            ADD_FAILURE() << "an item that the importer does not write";
            break;
        }
      }
      blocks.push_back(read);
    }
    EXPECT_EQ(blocks.size(), reader.Blocks());
    EXPECT_EQ(chapter.blocks, reader.Blocks());
    reader.Close();
  }

  // Returns the items of each block, one string for each.
  std::vector<std::string> Texts() const {
    std::vector<std::string> texts;
    texts.reserve(blocks.size());
    for (const GotBlock& block : blocks) {
      texts.push_back(block.items);
    }
    return texts;
  }

  // Returns how many of a block's first characters its style marks as a drop
  // cap.
  unsigned Dropped(std::size_t block) const {
    return (std::uint32_t{blocks.at(block).style.breaking} & bn::epub::kBreakDropped) >> bn::epub::kBreakDroppedShift;
  }

  FakeStorage storage;
  FakeBook book;
  alignas(4) std::array<std::uint8_t, 4096> fileBuffer{};
  alignas(4) std::array<std::uint8_t, 4096> page{};
  alignas(4) std::array<std::uint8_t, 4096> readerPage{};
  BlockFile file{fileBuffer};
  Bundle bundle{page};
  SegmentReader reader{readerPage};

  std::vector<std::uint8_t> xmlMemory;
  bn::epub::XmlParser xml{xmlMemory};
  std::vector<std::uint8_t> rulesMemory;
  bn::epub::CssRules rules{rulesMemory};
  bn::epub::CssReader css;
  std::vector<char> names = std::vector<char>(bn::epub::DocumentSheets::kNamesBytes);
  std::vector<std::uint8_t> style = std::vector<std::uint8_t>(bn::epub::DocumentSheets::kStyleBytes);
  bn::epub::DocumentSheets sheets{book, xml, css, rules, names, style};
  alignas(4) std::array<std::uint8_t, ChapterImporter::kWorkBytes> work{};
  ChapterImporter importer{rules, work};

  std::string language = "en";
  bn::epub::BookPictures* pictures = nullptr;        // The book's pictures, if it has any.
  bn::core::PictureSizer* sizer = nullptr;           // Reads the pictures' sizes, if the test sets it.
  const bn::epub::BookChapters* chapters = nullptr;  // Finds the chapters that links lead to, if the test sets it.
  bool newBook = true;  // Whether each document belongs to a new book, so that the importer reads its sheet again.
  std::optional<ChapterStart> start;  // The start that the test requests. If not set, the whole chapter.
  std::size_t startAtStep = 0;        // The number of steps before the test requests it.
  BundleChapter chapter;
  std::vector<std::uint32_t> familyKeys;
  std::vector<GotBlock> blocks;
  std::vector<std::string> anchors;  // "name block characters-into-it"
  std::vector<std::string> languages;
  std::vector<bn::epub::SegmentPicture> directory;  // The records of the pictures in the chapter's directory.
  std::size_t steps = 0;
  std::size_t readingSteps = 0;  // The number of steps that read from the book.
  std::size_t mostPages = 0;
  std::size_t mostRead = 0;
  std::uint64_t mostWork = 0;    // The most work of the cascade in one step.
  std::size_t importWrites = 0;  // The number of writes that the import made before the commit.
};

using Strings = std::vector<std::string>;

// ---- More rules than the table has room for.

// Returns the bytes of the segment of the last chapter that the fixture
// imported.
std::vector<std::uint8_t> SegmentOf(const ImportFixture& f) {
  const std::vector<std::uint8_t>& file = f.storage.Contents(std::string(kBundle));
  const auto begin = file.begin() + static_cast<std::ptrdiff_t>(f.chapter.segmentOffset);
  return {begin, begin + static_cast<std::ptrdiff_t>(f.chapter.segmentBytes)};
}

// Returns a sheet of `count` rules for classes that no document here has, and
// after them the rules for the documents. A table with too little room loses
// the last rules.
std::string SheetOfManyRules(int count) {
  std::string sheet = "p { margin: 0 }\n";
  for (int i = 0; i < count; ++i) {
    const std::string number = std::to_string(i);
    sheet.append(".x").append(number).append(", div > #y").append(number).append(" { margin-left: 1px; width: 2em }\n");
  }
  return sheet +
         "p { text-indent: 2em } .bold { font-weight: bold } .gone { display: none } h2 + p { text-indent: 0 }\n"
         ".first::first-letter { float: left; font-size: 3em } #only { text-align: center }\n"
         "q { quotes: none } .upper { text-transform: uppercase }\n";
}

// ---- The start of a chapter.

// A document size so large that the importer may stop anywhere in a test's
// document, which is far shorter.
constexpr std::uint32_t kLongDocument = 1U << 30U;

// Returns `count` paragraphs of ten characters each.
std::string TenLetters(std::size_t count) {
  std::string body;
  for (std::size_t i = 0; i < count; ++i) {
    body += "<p>ten letter</p>";
  }
  return body;
}

// Checks that the blocks and ids of `start` are the first ones of `whole`.
void ExpectStartOf(const ImportFixture& whole, const ImportFixture& start) {
  ASSERT_EQ(start.chapter.state, ChapterState::kStarted);
  EXPECT_EQ(start.chapter.reason, 0);
  ASSERT_FALSE(start.blocks.empty());
  ASSERT_LE(start.blocks.size(), whole.blocks.size());
  for (std::size_t i = 0; i < start.blocks.size(); ++i) {
    const GotBlock& got = start.blocks[i];
    const GotBlock& want = whole.blocks[i];
    EXPECT_EQ(got.items, want.items) << "block " << i;
    EXPECT_EQ(got.kind, want.kind) << "block " << i;
    EXPECT_TRUE(got.style == want.style) << "block " << i;
    EXPECT_EQ(got.source, want.source) << "block " << i;
    EXPECT_EQ(got.characters, want.characters) << "block " << i;
    EXPECT_EQ(got.carriedOn, want.carriedOn) << "block " << i;
  }
  ASSERT_LE(start.anchors.size(), whole.anchors.size());
  EXPECT_TRUE(std::ranges::equal(start.anchors, std::span(whole.anchors).first(start.anchors.size())));
}

TEST(ChapterImport, StopsAtTheFirstBlockEndByWhichItHasTheCharactersAskedFor) {
  ImportFixture f;
  f.start = {.characters = 95, .documentBytes = kLongDocument, .id = {}};
  const std::string document = Page(TenLetters(300));
  ASSERT_EQ(f.Import(document), ImportStatus::kOk);
  EXPECT_EQ(f.chapter.state, ChapterState::kStarted);
  EXPECT_EQ(f.chapter.reason, 0);
  EXPECT_EQ(f.blocks.size(), 10U);
  EXPECT_EQ(f.chapter.characters, 100U);
  // The segment records how much of the document the importer read for it: up
  // to the end tag of the tenth paragraph.
  EXPECT_EQ(f.reader.SourceBytes(), document.find("<p>") + (std::size_t{17} * 10) - 4);
  // The request applies to one chapter only.
  f.start.reset();
  ASSERT_EQ(f.Import(document), ImportStatus::kOk);
  EXPECT_EQ(f.chapter.state, ChapterState::kWhole);
  EXPECT_EQ(f.blocks.size(), 300U);
}

TEST(ChapterImport, StopsWhereABlockElementOpensInsideTheBlockThatHasTheCharacters) {
  ImportFixture f;
  f.start = {.characters = 10, .documentBytes = kLongDocument, .id = {}};
  ASSERT_EQ(f.Import(Page("<div>ten letter<p>ten letter</p></div>" + TenLetters(10))), ImportStatus::kOk);
  EXPECT_EQ(f.chapter.state, ChapterState::kStarted);
  EXPECT_EQ(f.blocks.size(), 1U);
}

TEST(ChapterImport, ImportsAStartAsTheFirstBlocksOfTheWholeChapterWhereverItStops) {
  // The document has everything that the importer holds from one element to the
  // next: pictures, a drop cap, white space, links, ids, list markers, and
  // paragraphs that each need several blocks.
  std::string body = "<h1 id='top'>One</h1><p class='first'><span class='cap'>A</span> paragraph.</p>";
  for (int i = 0; i < 12; ++i) {
    const std::string n = std::to_string(i);
    body += "<p id='p" + n + "'>Text <i>of a <a href='#top'>link ";
    body += n + "</a></i>, <b>bold</b>.</p>";
    body += "<p><img src='p" + n + ".png' alt='a'/></p><p>Two<br/><img src='q.png' alt='b'/><br/>lines.</p>";
    body += "<ol start='3'><li>one<ul><li>inner</li></ul></li><li id='l" + n + "'></li><li>three</li></ol>";
    body += "<div style='float:left'><img src='c.png' alt='T'/></div><p>he rest of it.</p>";
    body += "<table><tr><td>a</td><td>b</td></tr><tr><td>c</td><td>d<p>e</p></td></tr></table>";
    body += "<blockquote><p>He said <q>yes</q></p>loose text</blockquote><pre> as\n  written</pre><hr/>";
  }
  std::string words = "<p>";
  for (int i = 0; i < 9000; ++i) {
    words += "word ";
  }
  body += words + "</p>" + TenLetters(20);
  constexpr std::string_view kSheet =
      "h1 { page-break-before: always } .cap { float: left; font-size: 3em } p { text-indent: 1em }";

  FakePictures pictures;
  pictures.numbers = {{"text/p3.png", 3}, {"text/q.png", 7}, {"text/c.png", 9}};
  ImportFixture whole;
  whole.pictures = &pictures;
  ASSERT_EQ(whole.Import(Page(body), kSheet), ImportStatus::kOk);
  ASSERT_EQ(whole.chapter.state, ChapterState::kWhole);

  ImportFixture f;
  f.pictures = &pictures;
  std::set<std::size_t> lengths;
  std::uint32_t characters = 1;
  for (; characters < whole.chapter.characters; characters += characters < 1500 ? 7 : 4001) {
    SCOPED_TRACE(characters);
    f.start = {.characters = characters, .documentBytes = kLongDocument, .id = {}};
    ASSERT_EQ(f.Import(Page(body), kSheet), ImportStatus::kOk);
    ASSERT_NO_FATAL_FAILURE(ExpectStartOf(whole, f));
    EXPECT_GE(f.chapter.characters, characters);
    // The importer never stops among the cells of a table, because the pager
    // needs the whole table.
    const std::size_t blocks = f.blocks.size();
    EXPECT_FALSE(blocks < whole.blocks.size() && f.blocks.back().kind == SegmentBlockKind::kTableCell &&
                 whole.blocks[blocks].kind == SegmentBlockKind::kTableCell);
    lengths.insert(blocks);
  }
  EXPECT_GT(lengths.size(), 80U) << "the starts end at many different blocks";
}

TEST(ChapterImport, StopsOnlyWhereItLeavesEnoughOfTheDocumentUnread) {
  // The importer would stop after ten paragraphs of 17 bytes each. It learns
  // that a paragraph has ended at the paragraph's end tag.
  const std::string document = Page(TenLetters(300));
  const auto read = static_cast<std::uint32_t>(document.find("<p>") + (std::size_t{17} * 10) - 4);
  ImportFixture f;
  for (const auto& [left, state] : {std::pair{ChapterImporter::kStartLeavesBytes, ChapterState::kStarted},
                                    std::pair{ChapterImporter::kStartLeavesBytes - 1, ChapterState::kWhole}}) {
    f.start = {.characters = 100, .documentBytes = read + left, .id = {}};
    ASSERT_EQ(f.Import(document), ImportStatus::kOk);
    EXPECT_EQ(f.chapter.state, state) << left;
  }
  // The caller states a size that is less than what the importer has read.
  f.start = {.characters = 100, .documentBytes = 10, .id = {}};
  ASSERT_EQ(f.Import(document), ImportStatus::kOk);
  EXPECT_EQ(f.chapter.state, ChapterState::kWhole);
  // The importer does not stop after it has read more than half of a long
  // document.
  const std::string longer = Page(TenLetters(6000));
  const auto bytes = static_cast<std::uint32_t>(longer.size());
  f.start = {.characters = 20000, .documentBytes = bytes, .id = {}};
  ASSERT_EQ(f.Import(longer), ImportStatus::kOk);
  EXPECT_EQ(f.chapter.state, ChapterState::kStarted);
  f.start = {.characters = 31000, .documentBytes = bytes, .id = {}};
  ASSERT_EQ(f.Import(longer), ImportStatus::kOk);
  EXPECT_EQ(f.chapter.state, ChapterState::kWhole);
}

TEST(ChapterImport, StopsAfterTheTextThatFollowsTheIdAskedFor) {
  const std::string document =
      Page(TenLetters(50) + "<p>before <a id='here'></a>after it</p>" + TenLetters(100), " id='page'");
  ImportFixture f;
  f.start = {.characters = 40, .documentBytes = kLongDocument, .id = "here"};
  ASSERT_EQ(f.Import(document), ImportStatus::kOk);
  EXPECT_EQ(f.chapter.state, ChapterState::kStarted);
  // The id is 6 characters into block 50, and the 9 characters after the id
  // count toward the start.
  EXPECT_EQ(f.blocks.size(), 55U);
  EXPECT_EQ(f.anchors, (Strings{"page 0 0", "here 50 6"}));
  // The next chapter also has the id, but the test requests no start.
  f.start.reset();
  ASSERT_EQ(f.Import(document), ImportStatus::kOk);
  EXPECT_EQ(f.chapter.state, ChapterState::kWhole);
  // The document does not have the id.
  f.start = {.characters = 40, .documentBytes = kLongDocument, .id = "elsewhere"};
  ASSERT_EQ(f.Import(document), ImportStatus::kOk);
  EXPECT_EQ(f.chapter.state, ChapterState::kWhole);
}

TEST(ChapterImport, ImportsAllOfAChapterThatHasAReversedListBeforeThePlaceToStop) {
  const std::string list = "<ol reversed='reversed'><li>last</li><li>first</li></ol>";
  ImportFixture f;
  f.start = {.characters = 100, .documentBytes = kLongDocument, .id = {}};
  ASSERT_EQ(f.Import(Page(list + TenLetters(100))), ImportStatus::kOk);
  EXPECT_EQ(f.chapter.state, ChapterState::kWhole);
  // A reversed list after the place to stop has no effect.
  ASSERT_EQ(f.Import(Page(TenLetters(100) + list)), ImportStatus::kOk);
  EXPECT_EQ(f.chapter.state, ChapterState::kStarted);
  EXPECT_EQ(f.blocks.size(), 10U);
}

TEST(ChapterImport, StopsAnImportOfTheWholeChapterOnceTheReaderNeedsOnlyItsStart) {
  const std::string document = Page(TenLetters(3000));
  ImportFixture whole;
  ASSERT_EQ(whole.Import(document), ImportStatus::kOk);
  std::size_t steps = 0;
  for (const std::size_t after : {std::size_t{1}, std::size_t{20}}) {
    ImportFixture f;
    f.start = {.characters = 100, .documentBytes = kLongDocument, .id = {}};
    f.startAtStep = after;
    ASSERT_EQ(f.Import(document), ImportStatus::kOk);
    ASSERT_NO_FATAL_FAILURE(ExpectStartOf(whole, f));
    EXPECT_GT(f.blocks.size(), steps);  // The importer stops immediately if it has passed the place.
    steps = f.blocks.size();
  }
  EXPECT_LT(steps, 3000U);
}

const std::string kManyRulesDocument = Page(
    "<h2>Two</h2><p class='first'>After a heading.</p><p>Plain <b class='upper'>text</b>, <span class='bold'>bold"
    "</span>.</p><p class='gone'>Not shown.</p><div><p id='only'>In the middle.</p></div><p><q>Said</q></p>");

TEST(ChapterImport, GivesAChapterEveryRuleThatItCanUseWhereTheTableHasNoRoomForAll) {
  const std::string sheet = SheetOfManyRules(400);
  ImportFixture all(24576, bn::epub::CssRules::kMaxBytes);
  ASSERT_EQ(all.Import(kManyRulesDocument, sheet), ImportStatus::kOk);
  EXPECT_FALSE(all.importer.ChoseRules());
  ASSERT_EQ(all.chapter.state, ChapterState::kWhole);
  ASSERT_EQ(all.Texts().size(), 5U) << "a rule hides one of the six blocks";

  ImportFixture few(24576, 2048);
  ASSERT_EQ(few.Import(kManyRulesDocument, sheet), ImportStatus::kOk);
  EXPECT_TRUE(few.importer.ChoseRules());
  EXPECT_EQ(few.importer.RulesLeftOut(), 0U);
  EXPECT_EQ(few.chapter, all.chapter);
  EXPECT_EQ(SegmentOf(few), SegmentOf(all));
  EXPECT_EQ(few.Texts(), all.Texts());
  // The table holds only the rules that the chapter can use, and not the 400
  // others.
  EXPECT_LT(few.rules.Rules(), 15U);

  // The rules in the document's `<style>` come last, so they are the first to
  // have no room.
  std::string own = Page("<p class='own'>Set apart.</p>");
  own.insert(own.find("</head>"), "<style>.own { text-align: right }</style>");
  ASSERT_EQ(all.Import(own, sheet, 1), ImportStatus::kOk);
  ASSERT_EQ(few.Import(own, sheet, 1), ImportStatus::kOk);
  EXPECT_TRUE(few.importer.ChoseRules());
  EXPECT_EQ(SegmentOf(few), SegmentOf(all));
}

TEST(ChapterImport, GivesEachChapterOfABookItsOwnRulesInWhateverOrderTheyAreImported) {
  const std::string sheet = SheetOfManyRules(400);
  const std::vector<std::string> documents = {Page("<p class='bold'>One</p><p class='gone'>hidden</p>"),
                                              kManyRulesDocument,
                                              Page("<p id='only'>Three</p><p class='x7 upper'>and a half</p>")};
  ImportFixture all(24576, bn::epub::CssRules::kMaxBytes);
  std::vector<std::vector<std::uint8_t>> segments;
  for (const std::string& document : documents) {
    ASSERT_EQ(all.Import(document, sheet, segments.size()), ImportStatus::kOk);
    segments.push_back(SegmentOf(all));
  }
  for (const std::array<std::size_t, 3>& order : {std::array<std::size_t, 3>{0, 1, 2}, {2, 1, 0}, {1, 0, 2}}) {
    ImportFixture few(24576, 2048);
    few.sheets.BeginBook();
    few.newBook = false;
    for (const std::size_t number : order) {
      // Simulates other code that used the importer's memory between two
      // chapters.
      std::ranges::fill(few.work, std::uint8_t{0xEE});
      ASSERT_EQ(few.Import(documents[number], sheet, number), ImportStatus::kOk);
      EXPECT_LT(few.rules.Rules(), 15U) << number;
      EXPECT_TRUE(few.importer.ChoseRules());
      EXPECT_EQ(SegmentOf(few), segments[number]) << number;
    }
  }
}

TEST(ChapterImport, ReadsTheDocumentForItsNamesOnlyWhereTheTableHasNoRoomForEveryRule) {
  const std::string sheet = SheetOfManyRules(400);
  ImportFixture all(24576, bn::epub::CssRules::kMaxBytes);
  all.sheets.BeginBook();
  all.newBook = false;
  ASSERT_EQ(all.Import(kManyRulesDocument, sheet), ImportStatus::kOk);
  // The importer opens the head, the sheet, and the document.
  EXPECT_EQ(all.book.opens, 3U);
  ImportFixture few(24576, 2048);
  few.sheets.BeginBook();
  few.newBook = false;
  ASSERT_EQ(few.Import(kManyRulesDocument, sheet), ImportStatus::kOk);
  // The importer opens the head, the sheet (which does not fit), the document
  // for its names, the head, the sheet, and the document.
  EXPECT_EQ(few.book.opens, 6U);
  // For the next chapter, the importer begins with the names: it opens the
  // document, the head, the sheet, and the document.
  ASSERT_EQ(few.Import(kManyRulesDocument, sheet, 1), ImportStatus::kOk);
  EXPECT_EQ(few.book.opens, 10U);
}

TEST(ChapterImport, CountsTheRulesThatAChapterCanUseAndThatHaveNoRoomEvenSo) {
  std::string sheet;
  for (int i = 0; i < 100; ++i) {
    sheet += "p.a { margin-left: " + std::to_string(i) + "px; text-indent: 70000px } .unused { width: 1px }\n";
  }
  ImportFixture f(24576, 512);
  ASSERT_EQ(f.Import(Page("<p class='a'>Text.</p>"), sheet), ImportStatus::kOk);
  EXPECT_TRUE(f.importer.ChoseRules());
  EXPECT_GT(f.importer.RulesLeftOut(), 50U);
  EXPECT_EQ(f.importer.RulesLeftOut() + f.rules.Rules(), 100U);
  EXPECT_EQ(f.chapter.leftOut, f.importer.RulesLeftOut());
  // If the table has enough room, the importer counts no rules.
  ImportFixture all;
  ASSERT_EQ(all.Import(Page("<p class='a'>Text.</p>"), sheet), ImportStatus::kOk);
  EXPECT_EQ(all.importer.RulesLeftOut(), 0U);
  EXPECT_EQ(all.chapter.leftOut, 0U);
}

TEST(ChapterImport, RefusesToUseIncompleteNamesForTheRestOfADocument) {
  const std::string page = Page("<p>Visible.</p><p class='gone'>Hidden.</p>");
  const std::size_t beforeHidden = page.find("<p class=");
  // The pass for the names fails before the hidden paragraph. The pass over the
  // content either reads to the end or fails after that paragraph.
  for (const std::size_t end : {FakeBook::kNever, page.find("</body>")}) {
    ImportFixture f(24576, 2048);
    f.book.Put(kChapter, page);
    f.book.Put("text/book.css", SheetOfManyRules(400));
    FakeDocument document(f.book, kChapter);
    ASSERT_EQ(f.importer.Begin(document, f.sheets, f.xml, f.file, f.bundle.DataEnd(), "en", nullptr, nullptr, nullptr),
              ImportStatus::kOk);
    while (f.importer.Step()) {
      // The fake applies the limit when the importer opens the document. The
      // importer opens it for the second time to read the names.
      f.book.FailAfter(kChapter, document.opens == 1 ? beforeHidden : end);
    }
    EXPECT_EQ(f.importer.Status(), ImportStatus::kOk);
    EXPECT_TRUE(f.importer.ChoseRules());
    EXPECT_EQ(f.importer.Chapter().state, ChapterState::kRefused);
    EXPECT_EQ(f.importer.Reason(), ImportReason::kUnreadable);
    EXPECT_EQ(f.importer.Chapter().segmentBytes, 0U);
  }
}

TEST(ChapterImport, StopsNowhereInADocumentWhoseNamesAreIncomplete) {
  // The pass for the names fails before the hidden paragraph, and the pass over
  // the content does not. A start that reached past that paragraph would show
  // it.
  const std::string page = Page("<p>Visible.</p><p class='gone'>Hidden.</p>" + TenLetters(50));
  ImportFixture f(24576, 2048);
  f.book.Put(kChapter, page);
  f.book.Put("text/book.css", SheetOfManyRules(400));
  FakeDocument document(f.book, kChapter);
  ASSERT_EQ(f.importer.Begin(document, f.sheets, f.xml, f.file, f.bundle.DataEnd(), "en", nullptr, nullptr, nullptr),
            ImportStatus::kOk);
  f.importer.StopAfter({.characters = 100, .documentBytes = kLongDocument, .id = {}});
  while (f.importer.Step()) {
    f.book.FailAfter(kChapter, document.opens == 1 ? page.find("<p class=") : FakeBook::kNever);
  }
  EXPECT_EQ(f.importer.Status(), ImportStatus::kOk);
  EXPECT_TRUE(f.importer.ChoseRules());
  EXPECT_EQ(f.importer.Chapter().state, ChapterState::kRefused);
  EXPECT_EQ(f.importer.Reason(), ImportReason::kUnreadable);
}

TEST(ChapterImport, KeepsTheReadablePartWhenBothPassesFailAtTheSamePlace) {
  ImportFixture f(24576, 2048);
  const std::string page = Page("<p>Visible.</p><p class='gone'>Hidden.</p><p>Unreadable.</p>");
  f.book.FailAfter(kChapter, page.find("<p>Unreadable."));
  ASSERT_EQ(f.Import(page, SheetOfManyRules(400)), ImportStatus::kOk);
  EXPECT_TRUE(f.importer.ChoseRules());
  EXPECT_EQ(f.chapter.state, ChapterState::kCutShort);
  EXPECT_EQ(f.importer.Reason(), ImportReason::kUnreadable);
  EXPECT_EQ(f.Texts(), Strings({"Visible."}));
}

TEST(ChapterImport, GivesADocumentThatFailsPartwayTheRulesForWhatComesBefore) {
  const std::string sheet = SheetOfManyRules(400);
  const std::string broken =
      Page("<p class='upper'>One</p><p class='bold'>Two</p><p id='only'>Three<i a='1' a='2'><p class='first'>Four</p>");
  ImportFixture all(24576, bn::epub::CssRules::kMaxBytes);
  ASSERT_EQ(all.Import(broken, sheet), ImportStatus::kOk);
  ASSERT_EQ(all.chapter.state, ChapterState::kCutShort);
  ImportFixture few(24576, 2048);
  ASSERT_EQ(few.Import(broken, sheet), ImportStatus::kOk);
  EXPECT_TRUE(few.importer.ChoseRules());
  EXPECT_EQ(few.chapter, all.chapter);
  EXPECT_EQ(SegmentOf(few), SegmentOf(all));
}

TEST(ChapterImport, GivesADocumentWithMistakesThatTheParserRepairsTheRulesForAllOfIt) {
  // Both passes repair the document in the same way, so the names after a
  // mistake count too.
  const std::string sheet = SheetOfManyRules(400);
  const std::string mended = Page(
      "<p class='upper'>One<br></p><p class=bold>Two</P><p id='only'>Three &amp T</b></p><p class='first'>Four</p>");
  ImportFixture all(24576, bn::epub::CssRules::kMaxBytes);
  ASSERT_EQ(all.Import(mended, sheet), ImportStatus::kOk);
  ASSERT_EQ(all.chapter.state, ChapterState::kWhole);
  ImportFixture few(24576, 2048);
  ASSERT_EQ(few.Import(mended, sheet), ImportStatus::kOk);
  EXPECT_TRUE(few.importer.ChoseRules());
  EXPECT_EQ(few.chapter, all.chapter);
  EXPECT_EQ(SegmentOf(few), SegmentOf(all));
}

// ---- White space.

TEST(ChapterImport, CollapsesARunOfWhiteSpaceIntoOneSpace) {
  ImportFixture f;
  ASSERT_EQ(f.Import(Page("<p>Runs  of \t white\n   space\r\n are\n\n one.</p><p>a&#13;b &#13;&#13; c&#9;d</p>")),
            ImportStatus::kOk);
  EXPECT_EQ(f.chapter.state, ChapterState::kWhole);
  // A carriage return and a tab are white space even as character references.
  EXPECT_EQ(f.Texts(), Strings({"Runs of white space are one.", "a b c d"}));
  EXPECT_EQ(f.blocks.at(0).characters, 28U);
  EXPECT_EQ(f.chapter.characters, 35U);
}

TEST(ChapterImport, KeepsNoWhiteSpaceAtABlocksStartOrEnd) {
  ImportFixture f;
  ASSERT_EQ(f.Import(Page("<p>  \n One. </p>\n<p><b> </b> Two<i> </i></p> <div> Three\n</div>")), ImportStatus::kOk);
  EXPECT_EQ(f.Texts(), Strings({"One.", "Two", "Three"}));
}

TEST(ChapterImport, CollapsesWhiteSpaceAcrossElementsInTheStyleOfItsFirstCharacter) {
  ImportFixture f;
  // The space after "one" is bold, because the first character of its white
  // space is bold. The space after "two" is plain, although italic white space
  // follows it.
  ASSERT_EQ(f.Import(Page("<p>one<b> </b> <i> two</i> <i> </i>three</p>")), ImportStatus::kOk);
  EXPECT_EQ(f.Texts(), Strings({"one{1/0/0/0/1000} {2/0/0/0/1000}two{0/0/0/0/1000} three"}));
}

TEST(ChapterImport, WritesALineFeedForABrAndNoWhiteSpaceBesideIt) {
  ImportFixture f;
  ASSERT_EQ(f.Import(Page("<p>One <br/> two<br/><br/>three<br/></p><p><br/>After an empty line.</p>"
                          "<div><br/></div><div> <br/> </div>")),
            ImportStatus::kOk);
  EXPECT_EQ(f.Texts(), Strings({"One\\ntwo\\n\\nthree\\n", "\\nAfter an empty line.", "\\n", "\\n"}));
  EXPECT_EQ(f.blocks.at(2).characters, 1U);
}

TEST(ChapterImport, WritesAZeroWidthSpaceForAWbrAfterTheBlocksFirstText) {
  ImportFixture f;
  ASSERT_EQ(f.Import(Page("<p><wbr/>super<wbr/>cali <wbr/>fragi<b><wbr/>listic</b><wbr/></p><div><wbr/></div>"
                          "<pre>  <wbr/>as<wbr/> written</pre><p>a<br/><wbr/>b<span style='display: none'><wbr/></span>"
                          "c</p>")),
            ImportStatus::kOk);
  // The importer writes none before the block's first text or in a hidden
  // element. White space before a `wbr` becomes a space, and the U+200B has the
  // style of the text around it.
  EXPECT_EQ(f.Texts(), Strings({"super\xE2\x80\x8B"
                                "cali \xE2\x80\x8B"
                                "fragi{1/0/0/0/1000}\xE2\x80\x8Blistic{0/0/0/0/1000}\xE2\x80\x8B",
                                "{0/0/3/0/1000}  as\xE2\x80\x8B written",
                                "a\\n\xE2\x80\x8B"
                                "bc"}));
}

TEST(ChapterImport, WritesEachOptionOfASelectAsABlockOfItsOwn) {
  ImportFixture f;
  ASSERT_EQ(
      f.Import(Page("<p>Pick <select><option>one</option><optgroup label='more'><option>two</option>"
                    "<option>three</option></optgroup></select> now.</p><datalist><option>none</option></datalist>")),
      ImportStatus::kOk);
  EXPECT_EQ(f.Texts(), Strings({"Pick", "one", "two", "three", "now."}));
}

TEST(ChapterImport, WritesTheMarkersOfOuterItemsAndABlockForAnEmptyItem) {
  ImportFixture f;
  ASSERT_EQ(f.Import(Page("<ol><li><ul><li>one</li></ul></li><li></li><li>three</li></ol>")), ImportStatus::kOk);
  EXPECT_EQ(f.Texts(), Strings({"one", "\\n", "three"}));
  ASSERT_EQ(f.blocks.size(), 3U);
  // The first block belongs to both items, so it has both markers: a circle,
  // and the outer item's "1.", which is further out by the inner list's
  // padding.
  const BlockStyle& first = f.blocks[0].style;
  EXPECT_EQ(first.marker, 2);  // Circle.
  EXPECT_EQ(first.markerNumber, 1U);
  ASSERT_EQ(first.outerMarkers, 1);
  EXPECT_EQ(first.outer[0].marker, 4);  // Decimal.
  EXPECT_EQ(first.outer[0].number, 1U);
  EXPECT_TRUE(first.outer[0].offset == (StyleLength{.em = 0, .px = 320, .percent = 0}));
  EXPECT_EQ(f.blocks[1].kind, SegmentBlockKind::kListItem);
  EXPECT_EQ(f.blocks[1].style.marker, 4);
  EXPECT_EQ(f.blocks[1].style.markerNumber, 2U);
  EXPECT_EQ(f.blocks[1].style.outerMarkers, 0);
  EXPECT_EQ(f.blocks[2].style.markerNumber, 3U);
}

TEST(ChapterImport, BeginsAnEmptyItemsBlockAtTheLastTagBeforeTheItemsEndTag) {
  // The last tag is the item's start tag, or the last tag inside the item. The
  // parser reports the end of an empty-element tag (`<li/>`) where the tag
  // ends, so the block of such an item begins where the tag begins.
  ImportFixture f;
  const std::string page = Page("<ol><li></li><li><b></b></li><li/></ol>");
  ASSERT_EQ(f.Import(page), ImportStatus::kOk);
  ASSERT_EQ(f.blocks.size(), 3U);
  EXPECT_EQ(f.blocks[0].source, page.find("<li></li>"));
  EXPECT_EQ(f.blocks[1].source, page.find("</b>"));
  EXPECT_EQ(f.blocks[2].source, page.find("<li/>"));
  // If the document ends with such an item, the item's block still begins
  // inside the document.
  ASSERT_EQ(f.Import("<li/>"), ImportStatus::kOk);
  EXPECT_EQ(f.Texts(), Strings({"\\n"}));
  ASSERT_EQ(f.blocks.size(), 1U);
  EXPECT_EQ(f.blocks[0].source, 0U);
}

TEST(ChapterImport, KeepsAPresTextAsWrittenExceptWhiteSpaceBeforeItsFirstText) {
  ImportFixture f;
  ASSERT_EQ(f.Import(Page("<pre>\n\n  first line\n    second\tline  \n\n  third\n</pre><pre>one</pre>"
                          "<pre>   <b>bold</b>  </pre><pre>  </pre><pre>\n</pre>")),
            ImportStatus::kOk);
  // Before the first text, the importer keeps only the white space after the
  // last line end. It keeps everything after that, including the white space at
  // the end.
  EXPECT_EQ(f.Texts(), Strings({"{0/0/3/0/1000}  first line\\n    second\tline  \\n\\n  third\\n", "{0/0/3/0/1000}one",
                                "{1/0/3/0/1000}   bold{0/0/3/0/1000}  "}));
  EXPECT_TRUE(Has(f.blocks.at(0).style.breaking, bn::epub::kBreakSpaceAsWritten));
}

TEST(ChapterImport, LimitsTheWhiteSpaceBeforeAPresFirstTextAndCountsTheRest) {
  ImportFixture f;
  const std::string spaces(ChapterImporter::kMostHeld + 5, ' ');
  ASSERT_EQ(f.Import(Page("<pre>" + spaces + "text</pre>")), ImportStatus::kOk);
  EXPECT_EQ(f.Texts(), Strings({"{0/0/3/0/1000}" + std::string(ChapterImporter::kMostHeld, ' ') + "text"}));
  EXPECT_EQ(f.importer.LeftOut(ImportLeftOut::kHeld), 5U);
  EXPECT_EQ(f.chapter.leftOut, 5U);

  // White space that the importer would not write in any case does not count as
  // left out: white space before a line end, and white space in a block without
  // text.
  ASSERT_EQ(f.Import(Page("<pre>" + spaces + "\n  text</pre><pre>" + spaces + "</pre><pre>" + spaces + "<br/>x</pre>")),
            ImportStatus::kOk);
  EXPECT_EQ(f.Texts(), Strings({"{0/0/3/0/1000}  text", "\\n{0/0/3/0/1000}x"}));
  EXPECT_EQ(f.importer.LeftOut(ImportLeftOut::kHeld), 0U);
  EXPECT_EQ(f.chapter.leftOut, 0U);
}

TEST(ChapterImport, DoesNotCarryHeldWhiteSpacePastAnElementThatIsABlock) {
  ImportFixture f;
  ASSERT_EQ(f.Import(Page("<pre>   <div>in a block</div>   <p>and another</p>   </pre>after it")), ImportStatus::kOk);
  EXPECT_EQ(f.Texts(), Strings({"{0/0/3/0/1000}in a block", "{0/0/3/0/1000}and another", "after it"}));
}

TEST(ChapterImport, WritesASpaceBetweenTextAsWrittenAndTextThatIsNot) {
  ImportFixture f;
  ASSERT_EQ(f.Import(Page("<p>Before <pre class='in'>  x  </pre>  after <pre class='in'>y</pre></p>"),
                     ".in { display: inline }"),
            ImportStatus::kOk);
  EXPECT_EQ(f.Texts(), Strings({"Before {0/0/3/0/1000}  x  {0/0/0/0/1000} after {0/0/3/0/1000}y"}));
}

TEST(ChapterImport, KeepsTextAsWrittenWhereTheBooksWhiteSpaceSaysSo) {
  ImportFixture f;
  ASSERT_EQ(f.Import(Page("<p class='pw'>  kept  as\nwritten  </p><p class='bs'>a  b</p>"
                          "<pre class='n'>  collapsed\n  again </pre><p class='nw'>no  wrap\nhere</p>"),
                     ".pw { white-space: pre-wrap } .bs { white-space: break-spaces } .n { white-space: normal } "
                     ".nw { white-space: nowrap }"),
            ImportStatus::kOk);
  // `pre-wrap` and `break-spaces` preserve white space as a `pre` does. It
  // collapses in a `pre` that the book declares `normal`, and under `nowrap`.
  EXPECT_EQ(f.Texts(), Strings({"  kept  as\\nwritten  ", "a  b", "{0/0/3/0/1000}collapsed again", "no wrap here"}));
  EXPECT_TRUE(Has(f.blocks.at(0).style.breaking, bn::epub::kBreakSpaceAsWritten));
  EXPECT_TRUE(Has(f.blocks.at(1).style.breaking, bn::epub::kBreakSpaceAsWritten));
  EXPECT_FALSE(Has(f.blocks.at(2).style.breaking, bn::epub::kBreakSpaceAsWritten));
  EXPECT_FALSE(Has(f.blocks.at(3).style.breaking, bn::epub::kBreakSpaceAsWritten));
}

TEST(ChapterImport, KeepsTheLineEndsOfTextThatTheBookDeclaresPreLine) {
  ImportFixture f;
  ASSERT_EQ(f.Import(Page("<address>\n\n  Line  one, \n  line two.\n\n  After an empty line.\n</address>"
                          "<p class='pl'>a <i>\n</i> b<span class='n'>\nc</span>\n<b class='pw'> d </b></p>"
                          "<div class='pl'>\n<p>\ninside\n</p>\n</div>"),
                     "address { white-space: pre-line } .pl { white-space: pre-line } .n { white-space: normal } "
                     ".pw { white-space: pre-wrap }"),
            ImportStatus::kOk);
  // The importer keeps each line end, and turns each run of other white space
  // into one space, except beside a line end. It drops the line ends before a
  // block's first text.
  EXPECT_EQ(f.Texts(), Strings({"{2/0/0/0/1000}Line one,\\nline two.\\n\\nAfter an empty line.\\n",
                                "a\\nb c\\n{1/0/0/0/1000} d ", "inside\\n"}));
  EXPECT_FALSE(Has(f.blocks.at(0).style.breaking, bn::epub::kBreakSpaceAsWritten));
}

TEST(ChapterImport, MakesAnEmptyLineOfALineFeedAfterABrWhereLineEndsAreKept) {
  ImportFixture f;
  ASSERT_EQ(f.Import(Page("<p class='pl'>a<br/>\nb</p><pre>c<br/>\nd</pre><p>e<br/>\nf</p>"),
                     ".pl { white-space: pre-line }"),
            ImportStatus::kOk);
  // As in a browser, a line feed after a `br` is a second line end if line ends
  // are preserved, and otherwise collapses.
  EXPECT_EQ(f.Texts(), Strings({"a\\n\\nb", "{0/0/3/0/1000}c\\n\\nd", "e\\nf"}));
}

TEST(ChapterImport, ImportsTheSameChapterFromPiecesOfAnySize) {
  const std::string document = Page(
      "<p>Runs  of   white <b> space </b> and <i>more</i>.</p><pre>\n   as\n  written  \n</pre>"
      "<p class='f'>&ldquo;A capital, and&nbsp;a name.</p><p><span class='d'>T</span>he end. <br/> </p>"
      "<address>\n  One  line,\n\n  another. \n</address>"
      "<p class='u'>stra\xC3\x9F"
      "e \xCE\x90 <span class='c'>don't jean-paul \xC7\x86</span></p>");
  const std::string_view sheet =
      ".f::first-letter { float: left; font-size: 3em } .d { float: left } address { white-space: pre-line } "
      ".u { text-transform: uppercase } .c { text-transform: capitalize }";
  ImportFixture whole;
  ASSERT_EQ(whole.Import(document, sheet), ImportStatus::kOk);
  ASSERT_EQ(whole.blocks.size(), 6U);
  // In uppercase, the iota with a diaeresis and an acute becomes three
  // characters, of which the composer makes two.
  EXPECT_EQ(whole.Texts().back(), "STRASSE \xCE\xAA\xCC\x81 Don't Jean-Paul \xC7\x85");
  for (const std::size_t piece : {1U, 2U, 3U, 7U, 64U}) {
    ImportFixture f;
    f.book.pieceBytes = piece;
    ASSERT_EQ(f.Import(document, sheet), ImportStatus::kOk) << piece;
    EXPECT_EQ(f.Texts(), whole.Texts()) << piece;
    EXPECT_EQ(f.anchors, whole.anchors) << piece;
    for (std::size_t block = 0; block < f.blocks.size() && block < whole.blocks.size(); ++block) {
      EXPECT_TRUE(f.blocks[block].style == whole.blocks[block].style) << piece << " " << block;
      EXPECT_EQ(f.blocks[block].source, whole.blocks[block].source) << piece << " " << block;
    }
  }
}

// ---- Characters.

TEST(ChapterImport, WritesTheCharacterAnHtmlNameStandsForAndCountsAnUnknownName) {
  ImportFixture f;
  ASSERT_EQ(f.Import(Page("<p>caf&eacute; &mdash; &ldquo;so&rdquo;&hellip; &euro;5 &nosuch; &Eacute;&amp;&lt;&#233;</p>"
                          "<p>&nbsp;</p><p>&nosuch;</p><p> &nbsp; </p>")),
            ImportStatus::kOk);
  EXPECT_EQ(f.Texts(), Strings({"caf\xC3\xA9 \xE2\x80\x94 \xE2\x80\x9Cso\xE2\x80\x9D\xE2\x80\xA6 \xE2\x82\xAC"
                                "5 \xC3\x89&<\xC3\xA9",
                                "\xC2\xA0", "\xC2\xA0"}));
  // An unknown name is not text, so it begins no block.
  EXPECT_EQ(f.importer.LeftOut(ImportLeftOut::kEntity), 2U);
  EXPECT_EQ(f.chapter.leftOut, 2U);
}

TEST(ChapterImport, KeepsASoftHyphenAndANoBreakSpaceAsTheyAre) {
  ImportFixture f;
  ASSERT_EQ(f.Import(Page("<p>hy&#173;phen  no&#160; &#160;break &#x2003; wide</p>")), ImportStatus::kOk);
  EXPECT_EQ(f.Texts(), Strings({"hy\xC2\xADphen no\xC2\xA0 \xC2\xA0"
                                "break \xE2\x80\x83 wide"}));
}

TEST(ChapterImport, ComposesALetterWithTheMarksAfterItAndKeepsPrecomposedCharacters) {
  ImportFixture f;
  // The marks are an acute accent, as a character and as a character reference,
  // and a circumflex and a dot below, which are not in Unicode's order. The
  // angle brackets and the Greek letter with oxia are single characters, which
  // NFC would replace with others.
  ASSERT_EQ(f.Import(Page("<p>cafe\xCC\x81 a&#x301; e&#x302;&#x323; \xE2\x8C\xA9x\xE2\x8C\xAA \xE1\xBD\xB7</p>")),
            ImportStatus::kOk);
  EXPECT_EQ(f.Texts(), Strings({"caf\xC3\xA9 \xC3\xA1 \xE1\xBB\x87 \xE2\x8C\xA9x\xE2\x8C\xAA \xE1\xBD\xB7"}));
  EXPECT_EQ(f.blocks.at(0).characters, 24U);
}

TEST(ChapterImport, ComposesNothingAcrossAnElementAndComposesTheSameFromPiecesOfAnySize) {
  // The acute after the a is in another element. The importer puts the e's
  // marks in order: the dot below composes with the e, and the acute then
  // cannot.
  const std::string document = Page("<p>a<i>&#x301;b</i>e\xCC\x81\xCC\xA3 o\xCC\x88</p>");
  const Strings expected = {
      "a{2/0/0/0/1000}\xCC\x81"
      "b{0/0/0/0/1000}\xE1\xBA\xB9\xCC\x81 \xC3\xB6"};
  for (const std::size_t piece : {0U, 1U, 2U, 3U, 7U}) {
    ImportFixture f;
    if (piece != 0) {
      f.book.pieceBytes = piece;  // With 0, the document comes in one piece.
    }
    ASSERT_EQ(f.Import(document), ImportStatus::kOk) << piece;
    EXPECT_EQ(f.Texts(), expected) << piece;
  }
}

TEST(ChapterImport, WritesTextInTheCaseThatTheBookDeclares) {
  ImportFixture f;
  // In uppercase, the sharp s becomes two letters, and the dz with a caron
  // becomes its capital. In lowercase, a capital sigma always becomes the sigma
  // that is not final, and the capital I with a dot above becomes an i and a
  // combining dot above.
  ASSERT_EQ(f.Import(Page("<p class='u'>stra\xC3\x9F"
                          "e and \xC7\x86<span class='n'> none</span></p>"
                          "<p class='l'>\xCE\x91\xCE\xA3 HELLO \xC4\xB0</p><h2>title</h2>"),
                     ".u { text-transform: uppercase } .n { text-transform: none } .l { text-transform: lowercase } "
                     "h2 { text-transform: uppercase }"),
            ImportStatus::kOk);
  EXPECT_EQ(f.Texts(),
            Strings({"STRASSE AND \xC7\x84 none", "\xCE\xB1\xCF\x83 hello i\xCC\x87", "{1/0/0/0/1000}TITLE"}));
}

TEST(ChapterImport, CapitalizesTheFirstLetterOfEachWord) {
  ImportFixture f;
  // An apostrophe and a middle dot between letters are part of a word, and a
  // hyphen and a parenthesis are not. A word that begins with a digit has no
  // first letter to capitalize, and the dz with a caron becomes its titlecase
  // form.
  //
  // A word can cross the elements of a block, but not a line end or the end of
  // a block. A generated quotation mark ends a word. A space ends a word even
  // in text without a `text-transform`. Hidden text does not end a word.
  ASSERT_EQ(f.Import(Page("<p class='c'>don't jean-paul 3rd (hello) l\xC2\xB7l\xC3\xAD \xC7\x86ungla ABC</p>"
                          "<p class='c'><i>wor</i>ld two<br/>lines<span class='n'> no</span>t</p>"
                          "<div class='c'>a<p>b</p>c</div>"
                          "<p>plain <span class='c'>cap</span>, mid<span class='c'>dle</span></p>"
                          "<p class='c'><q>hello</q>world x<span class='h'>hidden </span>y</p>"
                          "<p><span class='c'>one</span> <span class='c'>two</span></p>"),
                     ".c { text-transform: capitalize } .n { text-transform: none } .h { display: none }"),
            ImportStatus::kOk);
  EXPECT_EQ(f.Texts(), Strings({"Don't Jean-Paul 3rd (Hello) L\xC2\xB7l\xC3\xAD \xC7\x85ungla ABC",
                                "{2/0/0/0/1000}Wor{0/0/0/0/1000}ld Two\\nLines not", "A", "B", "C", "plain Cap, middle",
                                "\xE2\x80\x9CHello\xE2\x80\x9DWorld Xy", "One Two"}));
}

// ---- The style of text.

TEST(ChapterImport, WritesTheSpaceThatTheBookAddsAfterEachCharacter) {
  ImportFixture f;
  // The amount is a fraction of the reader's text size. Text with another
  // amount begins a style item.
  ASSERT_EQ(f.Import(Page("<p class='s'>one <i>two</i> <span class='n'>three</span></p>"
                          "<p>four<span class='t'>five</span><span class='t'>six</span></p>"),
                     "p { font-size: 1.5em } .s { letter-spacing: 0.1em } .n { letter-spacing: normal } "
                     ".t { letter-spacing: -1px; font-size: 2em }"),
            ImportStatus::kOk);
  EXPECT_EQ(f.Texts(), Strings({"{0/0/0/0/1000/150}one {2/0/0/0/1000/150}two{0/0/0/0/1000/150} {0/0/0/0/1000}three",
                                "four{0/0/0/0/2000/-63}fivesix"}));
}

TEST(ChapterImport, WritesTheOrnamentsThatABlockBeginsWithWithNoLetterSpacing) {
  ImportFixture f;
  // The spacing starts at the block's first character that is neither a blank
  // nor an ornament. Later ornaments have the spacing of their text.
  ASSERT_EQ(f.Import(Page("<p>* * *</p><p>*&#160;*<br/>* *</p><p>* Word *</p><p>&#8212; <i>&#8226;</i> x</p>"
                          "<p>\xE2\x80\x9C* Word</p><p>(*)</p><p><a href='http://a.b/'>* one</a></p>"
                          "<p class='n'>Plain <span class='s'>* *</span></p><p><img alt='x'/> * y</p>"
                          "<p>Word<br/><img alt='x'/><br/>* * z</p><pre class='s'>- -\n  -a</pre><p>*<wbr/>*b</p>"
                          "<p class='f'>A* b</p><p class='f'>\xE2\x80\x9C* c</p>"),
                     "p, .s { letter-spacing: 0.1em } .n { letter-spacing: normal } "
                     ".f::first-letter { font-weight: bold }"),
            ImportStatus::kOk);
  EXPECT_EQ(f.Texts(),
            Strings({"* * *", "*\xC2\xA0*\\n* *", "* {0/0/0/0/1000/100}Word *",
                     "\xE2\x80\x94 {2/0/0/0/1000}\xE2\x80\xA2{0/0/0/0/1000} {0/0/0/0/1000/100}x",
                     "{0/0/0/0/1000/100}\xE2\x80\x9C* Word", "{0/0/0/0/1000/100}(*)", "<o0:* {0/0/0/0/1000/100}one>",
                     "Plain {0/0/0/0/1000/100}* *", "[x] * {0/0/0/0/1000/100}y", "{0/0/0/0/1000/100}Word\\n", "[=x]",
                     "* * {0/0/0/0/1000/100}z", "{0/0/3/0/1000}- -\\n  -{0/0/3/0/1000/100}a",
                     "*\xE2\x80\x8B*{0/0/0/0/1000/100}b",
                     // An ornament after a first letter that has its own style,
                     // and after a mark.
                     "{1/1/0/0/1000/100}A{0/0/0/0/1000/100}* b", "{0/0/0/0/1000/100}\xE2\x80\x9C* c"}));
}

TEST(ChapterImport, TellsAnOrnamentFromACharacterOfAWord) {
  const auto imported = [](std::uint32_t character) {
    ImportFixture f;
    EXPECT_EQ(f.Import(Page("<p>*&#" + std::to_string(character) + ";*</p>"), "p { letter-spacing: 0.1em }"),
              ImportStatus::kOk);
    return f.Texts().at(0);
  };
  // First both ends of each range of ornaments, and then the characters beside
  // each range.
  for (const std::uint32_t character : {0x2AU,   0x2BU,   0x2DU,   0x3DU,   0x5FU,   0x7EU,   0xA0U,   0xADU,   0xB7U,
                                        0x2000U, 0x2015U, 0x2020U, 0x202FU, 0x2042U, 0x2043U, 0x204EU, 0x2053U, 0x2055U,
                                        0x206FU, 0x2190U, 0x2766U, 0x2BFFU, 0x3000U, 0xFE00U, 0xFE0FU, 0xFEFFU}) {
    EXPECT_EQ(imported(character).find('{'), std::string::npos) << std::hex << character;
  }
  for (const std::uint32_t character :
       {0x21U,   0x22U,   0x23U,   0x24U,   0x29U,   0x2CU,   0x2EU,   0x2FU,   0x30U,   0x39U,   0x3EU,
        0x41U,   0x5EU,   0x60U,   0x61U,   0x7DU,   0xA1U,   0xA7U,   0xAEU,   0xB6U,   0xB8U,   0xE9U,
        0x1FFEU, 0x2016U, 0x201CU, 0x2030U, 0x2041U, 0x2044U, 0x204DU, 0x2054U, 0x2070U, 0x2160U, 0x218FU,
        0x2C00U, 0x3001U, 0x5B57U, 0xFDFFU, 0xFE10U, 0xFEFEU, 0xFF00U, 0x1F600U}) {
    EXPECT_TRUE(imported(character).starts_with("*{0/0/0/0/1000/100}")) << std::hex << character;
  }
}

TEST(ChapterImport, PreservesNamedFamiliesAcrossInheritanceAndGenericResets) {
  ImportFixture f;
  ASSERT_EQ(f.Import(Page("<p>One<b>two</b><i>three</i><span>four</span>five</p>"),
                     "p {font-family:'DejaVu Sans', sans-serif} i {font-family: Other, sans-serif}"
                     "span {font-family:sans-serif}"),
            ImportStatus::kOk);
  const auto key = bn::epub::CssFamilyKey("dejavu sans");
  ASSERT_NE(key, 0U);
  EXPECT_EQ(f.familyKeys, (std::vector<std::uint32_t>{key, key, bn::epub::CssFamilyKey("other"), 0, key}));
}

TEST(ChapterImport, WritesAStyleItemWhereTheStyleOfTheTextChanges) {
  ImportFixture f;
  ASSERT_EQ(f.Import(Page("<p>Plain <b>bold <i>both</i></b> <span class='s'>small capitals</span> <code>code</code>"
                          " x<sup>2</sup> <u>under</u><u>lined</u></p><h2>A heading</h2>"),
                     ".s { font-variant: small-caps } code { font-family: Courier, monospace }"),
            ImportStatus::kOk);
  EXPECT_EQ(f.Texts(),
            Strings({"Plain {1/0/0/0/1000}bold {3/0/0/0/1000}both{0/0/0/0/1000} {16/16/0/0/1000}small capitals"
                     "{0/0/0/0/1000} {0/0/3*/0/1000}code{0/0/0/0/1000} x{32/0/0/0/833}2{0/0/0/0/1000} "
                     "{4/0/0/0/1000}underlined",
                     "{1/0/0/0/1000}A heading"}));
}

TEST(ChapterImport, RecordsNothingOfWhatTheBookStatesTextIsNot) {
  ImportFixture f;
  // Many sheets declare for every paragraph the style that it would have
  // anyway. This sheet also declares `b` and `sup` elements that are neither
  // bold nor raised.
  ASSERT_EQ(f.Import(Page("<p>Plain <b class='n'>not bold</b> <b>bold</b> <span class='b'>the book's</span>"
                          " x<sup class='v'>2</sup></p><h2 class='n'>Nor a heading</h2>"),
                     "p { font-weight: normal; font-style: normal; font-variant: normal }"
                     " .n { font-weight: 400 } .b { font-weight: bold } .v { vertical-align: baseline }"),
            ImportStatus::kOk);
  EXPECT_EQ(f.Texts(), Strings({"Plain not bold {1/0/0/0/1000}bold{0/0/0/0/1000} {1/1/0/0/1000}the book's"
                                "{0/0/0/0/1000} x{0/0/0/0/833}2",
                                "Nor a heading"}));
}

TEST(ChapterImport, RecordsARunsSizeAsAFractionOfItsBlocksSize) {
  ImportFixture f;
  ASSERT_EQ(
      f.Import(Page("<p class='big'>Twice, <span class='half'>once,</span> <span class='big'>four times</span></p>"
                    "<p class='more'>Half as big again, <span class='own'>the reader's own</span></p>"),
               ".big { font-size: 2em } .half { font-size: 50% } .more { font-size: 1.5em } .own { font-size: 1rem }"),
      ImportStatus::kOk);
  EXPECT_EQ(f.blocks.at(0).style.size, 2000);
  EXPECT_EQ(f.blocks.at(1).style.size, 1500);
  // Two thirds, to the nearest thousandth.
  EXPECT_EQ(f.Texts(), Strings({"Twice, {0/0/0/0/500}once,{0/0/0/0/1000} {0/0/0/0/2000}four times",
                                "Half as big again, {0/0/0/0/667}the reader's own"}));
}

TEST(ChapterImport, NumbersLanguagesInTheOrderTheirTextFirstAppearsAndTheBooksOwnAsZero) {
  ImportFixture f;
  f.language = "en-GB";
  ASSERT_EQ(f.Import(Page("<p>English <span xml:lang='de'> </span><span xml:lang='fr'>fran&ccedil;ais "
                          "<i lang='la'>latina</i></span> <span lang='EN-gb'>own</span> <span lang='en'>not own</span>"
                          "</p><p xml:lang='la'>Lingua latina.</p>",
                          " xml:lang='en-gb'")),
            ImportStatus::kOk);
  // The document declares German but has no German text, so German has no
  // number.
  EXPECT_EQ(f.languages, Strings({"fr", "la", "en"}));
  EXPECT_EQ(f.Texts(), Strings({"English {0/0/0/1/1000}fran\xC3\xA7"
                                "ais {2/0/0/2/1000}latina{0/0/0/0/1000} own {0/0/0/3/1000}not own",
                                "{0/0/0/2/1000}Lingua latina."}));
}

TEST(ChapterImport, NamesEveryLanguageWhereTheBookHasNoneOfItsOwn) {
  ImportFixture f;
  f.language = "";
  ASSERT_EQ(f.Import(Page("<p>English <span lang='fr'>fran&ccedil;ais</span></p>", " lang='en'")), ImportStatus::kOk);
  EXPECT_EQ(f.languages, Strings({"en", "fr"}));
  EXPECT_EQ(f.Texts(), Strings({"{0/0/0/1/1000}English {0/0/0/2/1000}fran\xC3\xA7"
                                "ais"}));
  // A tag for the book that is longer than kSegmentMostLanguage names no
  // language: the importer does not shorten it.
  f.language = std::string(bn::epub::kSegmentMostLanguage + 1, 'x');
  const std::string longest(bn::epub::kSegmentMostLanguage, 'x');
  ASSERT_EQ(f.Import(Page("<p>Text</p><p lang='" + longest + "'>More</p>", " lang='en'")), ImportStatus::kOk);
  EXPECT_EQ(f.languages, Strings({"en", longest}));
  // A tag of exactly that length names the book's language.
  f.language = longest;
  ASSERT_EQ(f.Import(Page("<p>Text</p><p lang='" + longest + "'>More</p>", " lang='en'")), ImportStatus::kOk);
  EXPECT_EQ(f.languages, Strings({"en"}));
}

// ---- Ids and pictures.

TEST(ChapterImport, WritesAnAnchorForEveryIdWhereItsElementOpens) {
  ImportFixture f;
  ASSERT_EQ(f.Import(Page("<h1 id='top'>One</h1><div id='outer'><p id='p'>Some <a id='a'/>text <b id='b'>here</b>"
                          "<a name='named'>.</a><a id='both' name='not'/><a id=''/><i name='no'/><A name='capital'/>"
                          "</p></div>"
                          "<p class='gone' id='hidden'>Not <i id='inside'>shown</i></p><hr id='rule'/>"
                          "<p>Last<br id='br'/>line<span id='end'/></p><a id='after'/>",
                          " id='html'"),
                     ".gone { display: none }"),
            ImportStatus::kOk);
  EXPECT_EQ(f.Texts(),
            Strings({"{1/0/0/0/1000}One", "Some text {1/0/0/0/1000}here{0/0/0/0/1000}.", "", "Last\\nline"}));
  // An id before a block's text is at the block's start. An id in hidden
  // content is at the start of the next block, and an id after the last block
  // is at the chapter's end. An id comes before white space that has not yet
  // become a space, and an id on a `br` comes before its line feed.
  EXPECT_EQ(f.anchors,
            Strings({"html 0 0", "top 0 0", "outer 1 0", "p 1 0", "a 1 4", "b 1 9", "named 1 14", "both 1 15",
                     "capital 1 15", "hidden 2 0", "inside 2 0", "rule 2 0", "br 3 4", "end 3 9", "after 4 0"}));
}

TEST(ChapterImport, LeavesOutAnIdTooLongToKeepAndCountsIt) {
  ImportFixture f;
  const std::string longest(bn::epub::kSegmentMostName, 'n');
  ASSERT_EQ(f.Import(Page("<p id='" + longest + "'>One</p><p id='" + longest + "x'>Two</p>")), ImportStatus::kOk);
  EXPECT_EQ(f.anchors, Strings({longest + " 0 0"}));
  EXPECT_EQ(f.chapter.leftOut, 1U);
}

TEST(ChapterImport, WritesAPictureWithItsAlternativeTextAndAsUnknownWithoutBookPictures) {
  ImportFixture f;
  const std::string longAlt = "ab" + [] {
    std::string text;
    for (int i = 0; i < 127; ++i) {
      text += "\xC3\xA9";
    }
    return text;
  }();
  const std::string most(bn::epub::kSegmentMostName, 'm');
  ASSERT_EQ(f.Import(Page("<p>A <img src='a.png' alt='small picture'/> here, <img src='b.png'/> <IMG alt=''/>.</p>"
                          "<div> <img src='c.png' alt='alone'/> </div><p>x<img alt='" +
                          longAlt + "'/></p><p>None: <img class='gone' alt='hidden'/></p><p>x<img alt='" + most +
                          "'/></p><p>x<img alt='" + most + "x'/></p>"),
                     ".gone { display: none }"),
            ImportStatus::kOk);
  // The importer cuts alternative text at the end of a character, and keeps at
  // most kSegmentMostName bytes of it.
  EXPECT_EQ(f.Texts(), Strings({"A [small picture] here, [] [].", "[=alone]", "x[" + longAlt.substr(0, 254) + "]",
                                "None:", "x[" + most + "]", "x[" + most + "]"}));
  // A picture counts as one character of its block.
  EXPECT_EQ(f.blocks.at(1).characters, 1U);
  EXPECT_EQ(f.blocks.at(0).characters, 14U);
  EXPECT_EQ(f.importer.PicturesWritten(), 7U);
  EXPECT_EQ(f.importer.PicturesUnknown(), 7U);
  EXPECT_EQ(f.importer.PicturesAlone(), 1U);
}

TEST(ChapterImport, FindsEachOfTheBooksPicturesByThePathItsAddressResolvesTo) {
  ImportFixture f;
  FakePictures pictures;
  pictures.numbers = {{"text/a.png", 3}, {"pictures/b.jpg", 7}, {"text/c d.svg", 0}, {"e.gif", 65534}};
  f.pictures = &pictures;
  // The document is text/chapter.xhtml, so its addresses are relative to text/.
  ASSERT_EQ(f.Import(Page("<p>x<img src='a.png'/><img src='../pictures/b.jpg'/><img src='/pictures/b.jpg'/>"
                          "<img src='c%20d.svg'/><img src='a.png#part'/><img src='./a.png?x'/><img src='../../e.gif'/>"
                          "</p><p>x<img src='missing.png'/><img src='https://example.com/a.png'/><img src=''/><img/>"
                          "<img src='data:image/png;base64,AA'/><img href='a.png'/><img SRC='a.png'/></p>"
                          "<p>x<svg><image href='a.png'/><image xlink:href='../pictures/b.jpg'/>"
                          "<image href='a.png' xlink:href='c%20d.svg'/><image xlink:href='c%20d.svg' href='a.png'/>"
                          "<svg:image svg:href='c%20d.svg'/><IMAGE href='a.png'/><image/><image src='a.png'/>"
                          "<image xlink:href='a.png' svg:href='c%20d.svg'/></svg><h:img src='a.png'/></p>")),
            ImportStatus::kOk);
  EXPECT_EQ(f.Texts(), Strings({"x[#3 ][#7 ][#7 ][#0 ][#3 ][#3 ][#65534 ]", "x[][][][][][][]",
                                "x[#3 ][#7 ][#3 ][#3 ][#0 ][#3 ][][][#3 ]"}));
  // The importer looks up no address that leads outside the book, is empty, or
  // is missing.
  EXPECT_EQ(pictures.asked, Strings({"text/a.png", "pictures/b.jpg", "pictures/b.jpg", "text/c d.svg", "text/a.png",
                                     "text/a.png", "e.gif", "text/missing.png", "text/a.png", "pictures/b.jpg",
                                     "text/a.png", "text/a.png", "text/c d.svg", "text/a.png", "text/a.png"}));
  // An `img` with a prefix is not a picture, because it is not an HTML element.
  EXPECT_EQ(f.importer.PicturesWritten(), 23U);
  EXPECT_EQ(f.importer.PicturesUnknown(), 9U);
}

TEST(ChapterImport, ReadsAPicturesSizeFromTheBooksStylesOrElseFromItsAttributes) {
  ImportFixture f;
  ASSERT_EQ(f.Import(Page("<p>x<img width='300' height='200.5'/><img width='50%' height=' 12px '/>"
                          "<img width='12PX' height='.25'/><img width='auto' height='1e3'/><img width='x' height=''/>"
                          "<img width='99999999' height='2.0625%'/><img width='1.' height='0'/>"
                          "<img width='4294967296' height='px'/>"
                          "<img class='sized' width='1' height='2'/><img style='width: 10em' height='40'/>"
                          "<img class='high' width='7'/><svg><image width='600' height='800'/></svg></p>"),
                     ".sized { width: 20px; height: 50% } .high { height: 3em }"),
            ImportStatus::kOk);
  using bn::epub::StyleLength;
  using Size = std::pair<StyleLength, StyleLength>;
  const auto px = [](int eighths) {
    return StyleLength{.em = 0, .px = static_cast<std::int16_t>(eighths), .percent = 0};
  };
  const auto percent = [](int parts) {
    return StyleLength{.em = 0, .px = 0, .percent = static_cast<std::int16_t>(parts)};
  };
  const auto em = [](int parts) { return StyleLength{.em = static_cast<std::int16_t>(parts), .px = 0, .percent = 0}; };
  ASSERT_EQ(f.blocks.size(), 1U);
  EXPECT_EQ(f.blocks[0].sizes, (std::vector<Size>{{px(2400), px(1604)},
                                                  {percent(3200), px(96)},
                                                  {px(96), px(2)},
                                                  {{}, {}},
                                                  {{}, {}},
                                                  {px(32767), percent(131)},
                                                  {px(8), {}},
                                                  {px(32767), {}},
                                                  {px(160), percent(3200)},
                                                  {em(640), px(320)},
                                                  {px(56), em(192)},
                                                  {px(4800), px(6400)}}));
}

TEST(ChapterImport, TurnsAParagraphOrAHeadingWithOnlyOnePictureIntoAPictureThatStandsAlone) {
  ImportFixture f;
  FakePictures pictures;
  pictures.numbers = {{"text/a.png", 5}};
  f.pictures = &pictures;
  ASSERT_EQ(f.Import(Page("<div><img src='a.png' alt='a'/></div>"
                          "<div> <a id='before'/> <b><img src='a.png' alt='b'/></b> <a id='after'/> </div>"
                          "<figure><img alt='c'/><figcaption>A caption</figcaption></figure>"
                          "<pre><img alt='d'/></pre><div><svg><image href='a.png'/></svg></div>"
                          "<p><img alt='e'/>, and text</p><p><img alt='f'/><a id='between'/>g</p>"
                          "<p><img alt='h'/><br/></p><p><img alt='i'/><img alt='j'/></p><div><img alt='k'/>\n</div>"
                          "<h2><img alt='l'/></h2><ul><li><img alt='m'/></li></ul>"
                          "<table><tr><td><img alt='n'/></td></tr></table><pre>  <img alt='o'/></pre>"
                          "<p class='first'><img alt='p'/></p><p><span class='drop'><img alt='q'/></span></p>"
                          "<div><img alt='r'/><span class='gone'>hidden</span></div>"),
                     ".first::first-letter { font-weight: bold } .drop { float: left } .gone { display: none }"),
            ImportStatus::kOk);
  EXPECT_EQ(f.Texts(),
            Strings({"[=#5 a]", "[=#5 b]", "[=c]", "A caption", "[=d]", "[=#5 ]", "[e], and text", "[f]g", "[=h]",
                     "[i][j]", "[=k]", "[=l]", "[m]", "[n]", "{0/0/3/0/1000}  [o]", "[p]", "[q]", "[=r]"}));
  using bn::epub::SegmentBlockKind;
  // A line end after the picture makes no difference.
  const std::vector<std::size_t> alone = {0, 1, 2, 4, 5, 8, 10, 11, 17};
  for (std::size_t i = 0; i < f.blocks.size(); ++i) {
    const bool isAlone = std::ranges::find(alone, i) != alone.end();
    EXPECT_EQ(f.blocks[i].kind == SegmentBlockKind::kPicture, isAlone) << "block " << i;
    EXPECT_TRUE(!isAlone || f.blocks[i].level == 0) << "block " << i;
  }
  // The picture's block keeps the style record of the element: the space around
  // a figure, and preserved white space in a `pre`.
  EXPECT_NE(f.blocks[2].style.marginLeft, bn::epub::StyleLength{});
  EXPECT_TRUE(Has(f.blocks[4].style.breaking, bn::epub::kBreakSpaceAsWritten));
  EXPECT_EQ(f.blocks[12].kind, SegmentBlockKind::kListItem);
  EXPECT_EQ(f.blocks[13].kind, SegmentBlockKind::kTableCell);
  // An id around the picture is at the block's start. So is an id between a
  // paragraph's first picture and what follows it.
  EXPECT_EQ(f.anchors, Strings({"before 1 0", "after 1 0", "between 7 0"}));
  EXPECT_EQ(f.importer.PicturesWritten(), 18U);
  EXPECT_EQ(f.importer.PicturesAlone(), 9U);
  EXPECT_EQ(f.importer.PicturesUnknown(), 15U);
}

TEST(ChapterImport, WritesAPictureThatIsAloneOnItsLineAsABlockOfItsOwn) {
  ImportFixture f;
  const std::string page = Page(
      "<h2 id='h'><img alt='a'/><br/><br/>CHAPTER IV.</h2>"
      "<p>Before.<br/><img alt='b'/><br/>After.</p>"
      "<p>Text, then<br/> <img alt='c'/> </p>"
      "<p><img alt='d'/><br/><img alt='e'/><br/><img alt='f'/></p>"
      "<h3><img alt='g'/><br/></h3>"
      "<p><br/><img alt='h'/><br/>x</p>"
      "<p class='lines'>One\n<img alt='i'/>\nTwo</p>");
  ASSERT_EQ(f.Import(page, ".lines { white-space: pre-line }"), ImportStatus::kOk);
  EXPECT_EQ(f.Texts(), Strings({"[=a]", "\\n{1/0/0/0/1000}CHAPTER IV.", "Before.\\n", "[=b]", "After.", "Text, then\\n",
                                "[=c]", "[=d]", "[=e]", "[=f]", "[=g]", "\\n", "[=h]", "x", "One\\n", "[=i]", "Two"}));
  using bn::epub::SegmentBlockKind;
  // The text after the picture is a block of its element's kind.
  EXPECT_EQ(f.blocks[1].kind, SegmentBlockKind::kHeading);
  EXPECT_EQ(f.blocks[1].level, 2);
  EXPECT_EQ(f.blocks[4].kind, SegmentBlockKind::kParagraph);
  for (const std::size_t block : {0U, 3U, 6U, 7U, 8U, 9U, 10U, 12U, 15U}) {
    EXPECT_EQ(f.blocks[block].kind, SegmentBlockKind::kPicture) << block;
    EXPECT_EQ(f.blocks[block].level, 0) << block;
  }
  // No block continues another, because each begins a new line.
  for (std::size_t block = 0; block < f.blocks.size(); ++block) {
    EXPECT_FALSE(f.blocks[block].carriedOn) << block;
    EXPECT_FALSE(Has(f.blocks[block].style.breaking, bn::epub::kBreakCarriesOn)) << block;
  }
  // The heading's id is at the start of the heading's first block, which is the
  // picture's.
  EXPECT_EQ(f.anchors, Strings({"h 0 0"}));
  // The picture's block begins at the picture's own tag. The next block begins
  // at the tag of the line end that the importer dropped.
  EXPECT_EQ(f.blocks[0].source, page.find("<img alt='a'"));
  EXPECT_EQ(f.blocks[1].source, page.find("<br/><br/>CHAPTER"));
  EXPECT_EQ(f.blocks[2].source, page.find("<p>Before."));
  EXPECT_EQ(f.blocks[3].source, page.find("<img alt='b'"));
  EXPECT_EQ(f.blocks[4].source, page.find("<br/>After."));
  EXPECT_EQ(f.blocks[6].source, page.find("<img alt='c'"));
  EXPECT_EQ(f.importer.PicturesWritten(), 9U);
  EXPECT_EQ(f.importer.PicturesAlone(), 9U);
}

TEST(ChapterImport, GivesOnlyAnElementsFirstBlockItsSpaceBeforeItsPageBreakAndItsIndent) {
  ImportFixture f;
  ASSERT_EQ(f.Import(Page("<h2><img alt='a'/><br/>A title</h2>"
                          "<p class='in'>Before.<br/><img alt='b'/><br/>After.</p>"),
                     "h2 { margin-top: 2em; margin-left: 1em; page-break-before: always; text-align: center }"
                     " .in { text-indent: 2em; margin-top: 1em; margin-left: 3em }"),
            ImportStatus::kOk);
  ASSERT_EQ(f.Texts(), Strings({"[=a]", "{1/0/0/0/1000}A title", "Before.\\n", "[=b]", "After."}));
  using bn::epub::StyleLength;
  // The heading's picture is the heading's first block.
  EXPECT_TRUE(Has(f.blocks[0].style.breaking, bn::epub::kBreakPageBefore));
  EXPECT_NE(f.blocks[0].style.spaceBefore, StyleLength{});
  // The heading's text has the heading's margins and alignment, and is kept
  // with what follows. It has nothing that belongs only to the first block.
  EXPECT_FALSE(Has(f.blocks[1].style.breaking, bn::epub::kBreakPageBefore));
  EXPECT_TRUE(Has(f.blocks[1].style.breaking, bn::epub::kBreakKeepWithNext));
  EXPECT_EQ(f.blocks[1].style.spaceBefore, StyleLength{});
  EXPECT_EQ(f.blocks[1].style.marginLeft, f.blocks[0].style.marginLeft);
  EXPECT_EQ(f.blocks[1].style.align, f.blocks[0].style.align);
  // The paragraph's first block has its indent and its space. The picture and
  // the text after it have neither.
  EXPECT_NE(f.blocks[2].style.indent, StyleLength{});
  EXPECT_NE(f.blocks[2].style.spaceBefore, StyleLength{});
  for (const std::size_t block : {3U, 4U}) {
    EXPECT_EQ(f.blocks[block].style.indent, StyleLength{}) << block;
    EXPECT_TRUE(Has(f.blocks[block].style.has, bn::epub::kBlockIndent)) << block;
    EXPECT_EQ(f.blocks[block].style.spaceBefore, StyleLength{}) << block;
    EXPECT_EQ(f.blocks[block].style.marginLeft, f.blocks[2].style.marginLeft) << block;
  }
}

TEST(ChapterImport, LeavesAPictureInItsLineWhereSomethingSharesTheLine) {
  ImportFixture f;
  ASSERT_EQ(f.Import(Page("<p>One<br/><img alt='a'/> and text</p>"
                          "<p>Two<br/><img alt='b'/><img alt='c'/><br/>x</p>"
                          "<p>Three <img alt='d'/><br/>x</p>"
                          "<h2><img alt='e'/> A caption<br/>A title</h2>"
                          "<p>Four<br/><img alt='f'/><i>x</i></p>"
                          "<p>Five<br/><i><img alt='g'/></i><br/>x</p>"),
                     ""),
            ImportStatus::kOk);
  // The importer keeps the space between a picture and the text after it. An
  // inline element around the picture makes no difference.
  EXPECT_EQ(f.Texts(),
            Strings({"One\\n[a] and text", "Two\\n[b][c]\\nx", "Three [d]\\nx", "[e]{1/0/0/0/1000} A caption\\nA title",
                     "Four\\n[f]{2/0/0/0/1000}x", "Five\\n", "[=g]", "x"}));
  EXPECT_EQ(f.importer.PicturesAlone(), 1U);
}

TEST(ChapterImport, LeavesAPictureInItsLineInAListItemACellAndALinkThatItDoesNotBegin) {
  ImportFixture f;
  ASSERT_EQ(f.Import(Page("<ul><li>An item<br/><img alt='a'/><br/>x</li></ul>"
                          "<table><tr><td><p>A cell<br/><img alt='b'/><br/>x</p></td></tr></table>"
                          "<p>A link<br/><a href='#x'><img alt='c'/></a><br/>x</p>"
                          "<p><a href='#x'><img alt='d'/></a><br/>After the link.</p>"
                          "<p><a href='#x'><img alt='e'/><br/>In the link.</a></p>"),
                     ""),
            ImportStatus::kOk);
  // A picture that begins its block becomes a separate block even inside a
  // link, and the link ends with that block.
  EXPECT_EQ(f.Texts(), Strings({"An item\\n[a]\\nx", "A cell\\n[b]\\nx", "A link\\n<o0:[c]>\\nx", "<o0:[=d]>",
                                "After the link.", "<o0:[=e]>", "In the link."}));
  EXPECT_EQ(f.importer.PicturesAlone(), 2U);
}

TEST(ChapterImport, ReadsEachPicturesSizeFromItsFileAfterTheDocumentEnds) {
  ImportFixture f;
  FakePictures pictures;
  pictures.numbers = {{"text/a.png", 3},  {"text/b.png", 7},  {"text/c.png", 9}, {"text/d.png", 11},
                      {"text/e.svg", 12}, {"text/f.png", 14}, {"text/g.png", 15}};
  using bn::core::PictureKind;
  pictures.files = {{3, {"40x30", PictureKind::kPng}},      {7, {"70000x5", PictureKind::kPng}},
                    {9, {"not a size", PictureKind::kPng}}, {12, {"5x5", PictureKind::kSvg}},
                    {14, {"65535x1", PictureKind::kPng}},   {15, {"1x65536", PictureKind::kPng}}};
  FakeSizer sizer;
  f.pictures = &pictures;
  f.sizer = &sizer;
  pictures.book = &f.book;
  ASSERT_EQ(f.Import(Page("<p>x<img src='a.png'/><img src='b.png'/><img src='c.png'/><img src='d.png'/>"
                          "<img src='e.svg'/><img src='a.png'/><img src='missing.png'/><img src='g.png'/>"
                          "<img src='f.png'/></p>")),
            ImportStatus::kOk);
  // The importer opens each picture of the directory once, in the order of the
  // numbers. Two pictures have a size. The others have no file, no size that
  // the sizer could read, or a side longer than 65,535.
  EXPECT_EQ(pictures.opened, (std::vector<std::uint16_t>{3, 7, 9, 11, 12, 14, 15}));
  EXPECT_EQ(sizer.begun, 6);
  // The importer opens the first picture after it has read everything that it
  // needs from the book's other files.
  EXPECT_EQ(pictures.bookReadAt, std::vector<std::uint64_t>(7, f.book.bytesRead));
  ASSERT_EQ(f.directory.size(), 7U);
  std::vector<std::string> sizes;
  sizes.reserve(f.directory.size());
  for (const bn::epub::SegmentPicture& picture : f.directory) {
    sizes.push_back(std::to_string(picture.number) +
                    (picture.sized ? " " + std::to_string(picture.width) + "x" + std::to_string(picture.height)
                                   : std::string(" -")));
  }
  EXPECT_EQ(sizes, Strings({"3 40x30", "7 -", "9 -", "11 -", "12 -", "14 65535x1", "15 -"}));
  EXPECT_EQ(f.importer.PicturesSized(), 2U);
  // A step of the importer makes at most one step of the sizer.
  EXPECT_GE(f.steps, static_cast<std::size_t>(sizer.steps));

  // Without a sizer, or without pictures, the importer opens and sizes nothing.
  ImportFixture g;
  FakePictures only;
  only.numbers = pictures.numbers;
  only.files = pictures.files;
  g.pictures = &only;
  ASSERT_EQ(g.Import(Page("<p>x<img src='a.png'/></p>")), ImportStatus::kOk);
  EXPECT_TRUE(only.opened.empty());
  ASSERT_EQ(g.directory.size(), 1U);
  EXPECT_FALSE(g.directory[0].sized);
  ImportFixture h;
  FakeSizer unused;
  h.sizer = &unused;
  ASSERT_EQ(h.Import(Page("<p>x<img src='a.png'/></p>")), ImportStatus::kOk);
  EXPECT_EQ(unused.begun, 0);
}

TEST(ChapterImport, ReadsPictureSizesForAChapterThatIsCutShort) {
  ImportFixture f;
  FakePictures pictures;
  pictures.numbers = {{"text/a.png", 2}};
  pictures.files = {{2, {"8x9", bn::core::PictureKind::kPng}}};
  FakeSizer sizer;
  f.pictures = &pictures;
  f.sizer = &sizer;
  ASSERT_EQ(f.Import(Page("<p>x<img src='a.png'/></p><p>and then <i a='1' a='2'> no more")), ImportStatus::kOk);
  EXPECT_EQ(f.chapter.state, ChapterState::kCutShort);
  ASSERT_EQ(f.directory.size(), 1U);
  EXPECT_TRUE(f.directory[0].sized && f.directory[0].width == 8 && f.directory[0].height == 9);
}

TEST(ChapterImport, TreatsAFloatedPictureAsADropCapAndNotAsAPictureThatStandsAlone) {
  ImportFixture f;
  FakePictures pictures;
  pictures.numbers = {{"text/a.png", 2}};
  f.pictures = &pictures;
  ASSERT_EQ(f.Import(Page("<p><span class='drop'><img src='a.png' alt='A'/></span>nd more.</p>"
                          "<p><img class='drop' src='a.png' alt='B' width='30'/>ut floated itself.</p>"),
                     ".drop { float: left; font-size: 3em }"),
            ImportStatus::kOk);
  EXPECT_EQ(f.Texts(), Strings({"[#2 A]nd more.", "[#2 B]ut floated itself."}));
  EXPECT_EQ(f.Dropped(0), 1U);
  EXPECT_EQ(f.Dropped(1), 1U);
  EXPECT_EQ(f.blocks[1].sizes.at(0).first.px, 240);
  EXPECT_EQ(f.importer.PicturesAlone(), 0U);

  // The importer holds a picture as a drop cap if its alternative text is at
  // most kMostFirst bytes long.
  ImportFixture g;
  const std::string most(ChapterImporter::kMostFirst, 'm');
  ASSERT_EQ(g.Import(Page("<p><span class='drop'><img alt='" + most +
                          "'/></span>x</p><p><span class='drop'><img alt='" + most + "n'/></span>y</p>"),
                     ".drop { float: left; font-size: 3em }"),
            ImportStatus::kOk);
  EXPECT_EQ(g.Dropped(0), 1U);
  EXPECT_EQ(g.Dropped(1), 0U);
}

// ---- Links.

// Returns the chapters of the fixture's book. The fixture's chapter is chapter
// 0, its notes are chapter 4, and another document is chapter 2. The spine
// marks the notes as not linear if `aside` is true.
FakeChapters BookOfChapters(bool aside = false) {
  FakeChapters chapters;
  chapters.numbers = {{kChapter, 0}, {"text/notes.xhtml", 4}, {"other.xhtml", 2}};
  if (aside) {
    chapters.aside = {4};
  }
  return chapters;
}

TEST(ChapterImport, WritesALinkAroundItsTextWithTheChapterAndThePlaceItLeadsTo) {
  ImportFixture f;
  const FakeChapters chapters = BookOfChapters();
  f.chapters = &chapters;
  ASSERT_EQ(f.Import(Page("<p>See <a href='notes.xhtml#n1'>the note</a>, <a href='../other.xhtml'>another</a>"
                          " and <a href='notes.xhtml#%6Ee'>a third</a>.</p>")),
            ImportStatus::kOk);
  EXPECT_EQ(f.Texts(), Strings({"See <i4#n1:the note>, <i2:another> and <i4#ne:a third>."}));
  EXPECT_EQ(f.importer.LinksWritten(), 3U);
  EXPECT_EQ(f.importer.LinksToNotes(), 0U);
  EXPECT_EQ(f.importer.LinksOutside(), 0U);
  // A link adds no characters to its block.
  EXPECT_EQ(f.blocks.at(0).characters, 34U);
  EXPECT_EQ(chapters.asked, Strings({"text/notes.xhtml", "other.xhtml", "text/notes.xhtml"}));
}

TEST(ChapterImport, ResolvesAReferenceThatNamesNoFileToItsOwnDocument) {
  ImportFixture f;
  const FakeChapters chapters = BookOfChapters();
  f.chapters = &chapters;
  ASSERT_EQ(f.Import(Page("<p><a href='#top'>up</a> <a href='chapter.xhtml#top'>up</a> <a href='#'>start</a>"
                          " <a href='?x'>start</a></p>")),
            ImportStatus::kOk);
  EXPECT_EQ(f.Texts(), Strings({"<i0#top:up> <i0#top:up> <i0:start> <i0:start>"}));
}

TEST(ChapterImport, WritesALinkToItsOwnDocumentAsOutOfTheBookWhenNoReferenceCanResolveToItsPath) {
  // The importer cannot resolve a reference to a document whose name in the ZIP
  // file begins with '/', so it does not look up the path of such a document.
  ImportFixture f;
  FakeChapters chapters = BookOfChapters();
  chapters.numbers["/odd.xhtml"] = 3;
  f.chapters = &chapters;
  f.book.Put("/odd.xhtml", Page("<p><a href='#x'>here</a> <a href='text/chapter.xhtml#y'>there</a></p>"));
  ASSERT_EQ(f.ImportNamed("/odd.xhtml"), ImportStatus::kOk);
  EXPECT_EQ(f.Texts(), Strings({"<o0:here> <i0#y:there>"}));
  EXPECT_EQ(chapters.asked, Strings({"text/chapter.xhtml"}));
}

TEST(ChapterImport, LeavesWhiteSpaceAtALinksEdgesOutsideIt) {
  ImportFixture f;
  const FakeChapters chapters = BookOfChapters();
  f.chapters = &chapters;
  ASSERT_EQ(f.Import(Page("<p>See<a href='#top'>  the \n top </a>now, <a href='#x'>\n<b>bold</b></a>.</p>")),
            ImportStatus::kOk);
  EXPECT_EQ(f.Texts(), Strings({"See <i0#top:the top> now, <i0#x:{1/0/0/0/1000}bold>{0/0/0/0/1000}."}));
}

TEST(ChapterImport, WritesALinkThatLeadsToNoChapterOfTheBookAsALinkOutOfTheBook) {
  const std::string page = Page(
      "<p><a href='https://example.com/a#b'>web</a> <a href='mailto:x@example.com'>mail</a>"
      " <a href='../images/a.png'>picture</a> <a href='gone.xhtml#n'>gone</a> <a href='notes.xhtml#n'>note</a></p>");
  ImportFixture f;
  const FakeChapters chapters = BookOfChapters();
  f.chapters = &chapters;
  ASSERT_EQ(f.Import(page), ImportStatus::kOk);
  EXPECT_EQ(f.Texts(), Strings({"<o0:web> <o0:mail> <o0:picture> <o0:gone> <i4#n:note>"}));
  EXPECT_EQ(f.importer.LinksOutside(), 4U);
  // Without BookChapters, every link leads out of the book.
  ImportFixture none;
  ASSERT_EQ(none.Import(page), ImportStatus::kOk);
  EXPECT_EQ(none.Texts(), Strings({"<o0:web> <o0:mail> <o0:picture> <o0:gone> <o0:note>"}));
}

TEST(ChapterImport, MarksALinkAsANoteReferenceByItsTypeRoleRaisedTextOrNonLinearChapter) {
  ImportFixture f;
  const FakeChapters chapters = BookOfChapters(true);
  f.chapters = &chapters;
  ASSERT_EQ(f.Import(Page("<p>a<a epub:type='noteref' href='#n1'>1</a> b<a role='doc-noteref' href='#n2'>2</a>"
                          " c<sup><a href='#n3'>3</a></sup> d<a href='#n4'><sup>4</sup></a>"
                          " e<a href='#n5' class='r'>5</a> f<a href='notes.xhtml#n6'>6</a>"
                          " g<a ops:type='biblioref noteref' href='#n7'>7</a></p>"
                          "<p>Not: <a type='noteref' href='#x'>a type with no prefix</a>, <a role='doc-noterefs'"
                          " href='#x'>another word</a>, <a href='#x'>raised <sup>later</sup></a>.</p>"),
                     ".r { vertical-align: super }"),
            ImportStatus::kOk);
  EXPECT_EQ(f.Texts(), Strings({"a<n0#n1:1> b<n0#n2:2> c<r0#n3:{32/0/0/0/833}3>{0/0/0/0/1000} d<r0#n4:{32/0/0/0/833}4>"
                                "{0/0/0/0/1000} e<r0#n5:{32/32/0/0/1000}5>{0/0/0/0/1000} f<r4#n6:6> g<n0#n7:7>",
                                "Not: <i0#x:a type with no prefix>, <i0#x:another word>, <i0#x:raised "
                                "{32/0/0/0/833}later>{0/0/0/0/1000}."}));
  EXPECT_EQ(f.importer.LinksWritten(), 10U);
  EXPECT_EQ(f.importer.LinksToNotes(), 7U);
}

TEST(ChapterImport, ExplicitBacklinksTakePrecedenceOverRaisedTextAndNonLinearDestinations) {
  ImportFixture f;
  const FakeChapters chapters = BookOfChapters(true);
  f.chapters = &chapters;
  ASSERT_EQ(f.Import(Page("<p><a epub:type='noteref' role='doc-backlink' href='notes.xhtml#first'>1</a>"
                          "<a epub:type='backlink' href='#second'><sup>2</sup></a></p>")),
            ImportStatus::kOk);
  EXPECT_EQ(f.Texts(), Strings({"<b4#first:1><b0#second:{32/0/0/0/833}2>"}));
  EXPECT_EQ(f.importer.LinksToNotes(), 0U);
}

TEST(ChapterImport, EndsALinkWithTheBlockItBeganIn) {
  ImportFixture f;
  const FakeChapters chapters = BookOfChapters();
  f.chapters = &chapters;
  ASSERT_EQ(f.Import(Page("<a href='#x'><hr/><p>One<br/>line</p> <p>Two</p></a><p>After <a href='#y'>a</a></p>")),
            ImportStatus::kOk);
  // A rule has no content, so the link begins in the next block.
  EXPECT_EQ(f.Texts(), Strings({"", "<i0#x:One\\nline>", "Two", "After <i0#y:a>"}));
  EXPECT_EQ(f.importer.LinksWritten(), 2U);
}

TEST(ChapterImport, WritesNoLinkInsideAnother) {
  ImportFixture f;
  const FakeChapters chapters = BookOfChapters();
  f.chapters = &chapters;
  ASSERT_EQ(f.Import(Page("<p><a href='#a'>one <i>two</i> <a href='#b'>three</a> four</a> five</p>")),
            ImportStatus::kOk);
  EXPECT_EQ(f.Texts(), Strings({"<i0#a:one {2/0/0/0/1000}two{0/0/0/0/1000} three four> five"}));
}

TEST(ChapterImport, WritesNoLinkWithNothingShownInIt) {
  ImportFixture f;
  const FakeChapters chapters = BookOfChapters();
  f.chapters = &chapters;
  ASSERT_EQ(f.Import(Page("<p>a<a href='#x'></a>b<a href='#x'> </a>c<a href=''>d</a><a href=' '>e</a>"
                          "<a name='n'>f</a><a href='#x' style='display: none'>g</a></p>")),
            ImportStatus::kOk);
  // An `href` that is empty or only white space makes no link.
  EXPECT_EQ(f.Texts(), Strings({"ab cdef"}));
  EXPECT_EQ(f.importer.LinksWritten(), 0U);
}

TEST(ChapterImport, KeepsAPictureThatIsAllOfALinkStandingAloneOrInline) {
  ImportFixture f;
  FakePictures pictures;
  pictures.numbers = {{"text/a.png", 2}};
  f.pictures = &pictures;
  const FakeChapters chapters = BookOfChapters();
  f.chapters = &chapters;
  ASSERT_EQ(f.Import(Page("<p><a href='notes.xhtml#p'><img src='a.png' alt='A'/></a></p>"
                          "<p> <a href='#q'> <img src='a.png' alt='B'/> </a> </p>"
                          "<p>x <a href='#r'><img src='a.png' alt='C'/></a></p>"
                          "<p><a href='#s'><img src='a.png' alt='D'/></a> and text</p>")),
            ImportStatus::kOk);
  EXPECT_EQ(f.Texts(), Strings({"<i4#p:[=#2 A]>", "<i0#q:[=#2 B]>", "x <i0#r:[#2 C]>", "<i0#s:[#2 D]> and text"}));
  EXPECT_EQ(f.blocks.at(0).kind, SegmentBlockKind::kPicture);
  EXPECT_EQ(f.blocks.at(1).kind, SegmentBlockKind::kPicture);
  EXPECT_EQ(f.importer.PicturesAlone(), 2U);
}

TEST(ChapterImport, MarksADropCapThatIsALinkOrIsInOne) {
  ImportFixture f;
  const FakeChapters chapters = BookOfChapters();
  f.chapters = &chapters;
  ASSERT_EQ(f.Import(Page("<p class='f'><a href='#x'>The first</a> words.</p>"
                          "<p class='f'>\xE2\x80\x9C<a href='#y'>T</a>wo.\xE2\x80\x9D</p>"
                          "<p><span class='d'><a href='#z'>A</a></span>nd floated.</p>"
                          "<p class='f'><a href='#w'>\xE2\x80\x9C</a>Wait.</p>"),
                     ".f::first-letter { float: left; font-size: 3em; font-weight: bold }"
                     ".d { float: left; font-size: 3em }"),
            ImportStatus::kOk);
  EXPECT_EQ(f.Texts(), Strings({"<i0#x:{1/1/0/0/3000}T{0/0/0/0/1000}he first> words.",
                                "{1/1/0/0/3000}\xE2\x80\x9C<i0#y:T>{0/0/0/0/1000}wo.\xE2\x80\x9D",
                                "<i0#z:{0/0/0/0/3000}A>{0/0/0/0/1000}nd floated.", "<i0#w:\xE2\x80\x9C>Wait."}));
  EXPECT_EQ(f.Dropped(0), 1U);
  EXPECT_EQ(f.Dropped(1), 2U);
  EXPECT_EQ(f.Dropped(2), 1U);
  // If the link has only the mark before a capital, the capital is not a drop
  // cap, because the importer holds no characters after the end of a link.
  EXPECT_EQ(f.Dropped(3), 0U);
}

TEST(ChapterImport, WritesALinkThatItHoldsBeforeAnotherLinkBegins) {
  // When the second link of each block opens, the importer holds only the
  // content of the first: a quotation mark, or a picture.
  ImportFixture f;
  const FakeChapters chapters = BookOfChapters();
  f.chapters = &chapters;
  ASSERT_EQ(f.Import(Page("<p class='f'><a href='#x'>\xE2\x80\x9C</a><a href='#y'>T</a>wo.</p>"
                          "<p><a href='#z'><img alt='A'/></a><a href='#w'>Text</a></p>"),
                     ".f::first-letter { float: left; font-size: 3em }"),
            ImportStatus::kOk);
  EXPECT_EQ(f.Texts(), Strings({"<i0#x:\xE2\x80\x9C><i0#y:T>wo.", "<i0#z:[A]><i0#w:Text>"}));
  EXPECT_EQ(f.Dropped(0), 0U);
  EXPECT_EQ(f.importer.LinksWritten(), 4U);
}

TEST(ChapterImport, LeadsALinkToTheChaptersStartWhenItsPlaceNameIsTooLongAndCountsTheNameAsLeftOut) {
  ImportFixture f;
  const FakeChapters chapters = BookOfChapters();
  f.chapters = &chapters;
  const std::string longest(bn::epub::kSegmentMostName, 'n');
  ASSERT_EQ(f.Import(Page("<p><a href='notes.xhtml#" + longest + "'>kept</a> <a href='notes.xhtml#" + longest +
                          "n'>too long</a></p>")),
            ImportStatus::kOk);
  EXPECT_EQ(f.Texts(), Strings({"<i4#" + longest + ":kept> <i4:too long>"}));
  EXPECT_EQ(f.chapter.leftOut, 1U);
}

// ---- Blocks.

TEST(ChapterImport, RecordsForEachBlockInACellWhereTheCellIsInItsTable) {
  ImportFixture f;
  ASSERT_EQ(f.Import(Page("<p>Before</p><table><tr><th rowspan='2'>Head</th><td colspan='2'>Wide<p>More</p></td></tr>"
                          "<tr><td><table><tr><td>Inner</td></tr></table></td></tr></table>"),
                     ""),
            ImportStatus::kOk);
  ASSERT_EQ(f.blocks.size(), 5U);
  const auto has = [&f](std::size_t block) { return Has(f.blocks.at(block).style.has, bn::epub::kBlockTable); };
  const auto cell = [&f](std::size_t block) {
    const bn::epub::BlockStyle& s = f.blocks.at(block).style;
    return std::vector<int>{s.table, s.row, s.column, s.rowSpan, s.columnSpan, s.tableBits, s.tableDepth};
  };
  EXPECT_FALSE(has(0));
  ASSERT_TRUE(has(1) && has(2) && has(3) && has(4));
  // The records do not mark these fields as the book's.
  for (std::size_t block = 1; block < 5; ++block) {
    EXPECT_FALSE(Has(f.blocks[block].style.fromBook, bn::epub::kBlockTable)) << "block " << block;
  }
  EXPECT_EQ(cell(1), (std::vector<int>{0, 0, 0, 2, 1, 1, 1}));
  EXPECT_EQ(cell(2), (std::vector<int>{0, 0, 1, 1, 2, 0, 1}));
  EXPECT_EQ(cell(3), (std::vector<int>{0, 0, 1, 1, 2, 0, 1}));
  EXPECT_EQ(f.blocks[3].kind, bn::epub::SegmentBlockKind::kParagraph);
  EXPECT_EQ(cell(4), (std::vector<int>{1, 0, 0, 1, 1, 0, 2}));
}

TEST(ChapterImport, RecordsForEachBlockInACellHowFarBackItsRowAndTableBegin) {
  ImportFixture f;
  // A table has a row of three blocks, and a row with a table inside a cell.
  // Another table of two rows follows directly, and then a paragraph.
  ASSERT_EQ(f.Import(Page("<p>Before</p><table><tr><th>Head</th><td>Wide<p>More</p></td></tr>"
                          "<tr><td><table><tr><td>Inner</td></tr></table></td></tr></table>"
                          "<table><tr><td>A</td></tr><tr><td>B</td></tr></table><p>After</p>"),
                     ""),
            ImportStatus::kOk);
  ASSERT_EQ(f.blocks.size(), 8U);
  const auto starts = [&f](std::size_t block) {
    const bn::epub::BlockStyle& s = f.blocks.at(block).style;
    return Has(s.has, bn::epub::kBlockTableStart) ? std::vector<int>{s.rowStart, s.tableStart, s.tableColumns}
                                                  : std::vector<int>{};
  };
  EXPECT_EQ(starts(0), (std::vector<int>{}));
  // Blocks after the first row record how many columns that row reaches, which
  // is two. The blocks of the first row cannot.
  EXPECT_EQ(starts(1), (std::vector<int>{0, 0, 0}));
  EXPECT_EQ(starts(2), (std::vector<int>{1, 1, 0}));
  EXPECT_EQ(starts(3), (std::vector<int>{2, 2, 0}));
  // This block is in an inner table, and its record refers to the outer table's
  // second row.
  EXPECT_EQ(starts(4), (std::vector<int>{0, 3, 2}));
  EXPECT_EQ(starts(5), (std::vector<int>{0, 0, 0}));
  EXPECT_EQ(starts(6), (std::vector<int>{0, 1, 1}));
  EXPECT_EQ(starts(7), (std::vector<int>{}));
  EXPECT_FALSE(Has(f.blocks[1].style.fromBook, bn::epub::kBlockTableStart));
}

TEST(ChapterImport, WritesEachBlocksKindAndRecord) {
  ImportFixture f;
  ASSERT_EQ(f.Import(Page("<h2>Heading</h2><p class='c'>Centred</p><ol start='4'><li>Four</li><li><p>Five</p></li></ol>"
                          "<blockquote><p>Quoted</p></blockquote><hr/><table><tr><td>Cell</td></tr></table>"
                          "<p class='w'>Narrow</p><p dir='rtl'>Right to left</p><pre>As written</pre>"
                          "<div class='pb'><p>On a new page</p></div><div class='fl'>Floated</div>"),
                     "p { text-indent: 1.5em; margin: 0 } .c { text-align: center; line-height: 1.5; font-size: 120% }"
                     ".w { width: 50%; margin: 1em auto } .pb { page-break-before: always; margin-left: 2em }"
                     ".fl { float: right; break-inside: avoid }"),
            ImportStatus::kOk);
  ASSERT_EQ(f.blocks.size(), 12U);
  const auto has = [&f](std::size_t block, std::uint16_t field) { return Has(f.blocks.at(block).style.has, field); };
  const auto book = [&f](std::size_t block, std::uint16_t field) {
    return Has(f.blocks.at(block).style.fromBook, field);
  };

  // A heading is kept with what follows by default.
  EXPECT_EQ(f.blocks[0].kind, SegmentBlockKind::kHeading);
  EXPECT_EQ(f.blocks[0].level, 2);
  EXPECT_EQ(f.blocks[0].style.breaking, bn::epub::kBreakKeepWithNext);
  EXPECT_FALSE(book(0, bn::epub::kBlockBreaking));
  EXPECT_FALSE(has(0, bn::epub::kBlockAlign));

  // The book's sheet declares these for a paragraph.
  EXPECT_EQ(f.blocks[1].kind, SegmentBlockKind::kParagraph);
  EXPECT_EQ(f.blocks[1].level, 0);
  EXPECT_EQ(f.blocks[1].style.align, 2);
  EXPECT_TRUE(book(1, bn::epub::kBlockAlign));
  EXPECT_EQ(f.blocks[1].style.size, 1200);
  EXPECT_TRUE(book(1, bn::epub::kBlockSize));
  EXPECT_EQ(f.blocks[1].style.lineMultiple, 1500);
  // The indent is 1.5 em of text that is a fifth larger than the reader's: 1.8
  // of the reader's, in 64ths.
  EXPECT_TRUE(f.blocks[1].style.indent == (StyleLength{.em = 115, .px = 0, .percent = 0}));
  EXPECT_TRUE(book(1, bn::epub::kBlockIndent));
  EXPECT_TRUE(has(1, bn::epub::kBlockSpaceBefore));

  // The first block of a list item has the marker and the number, whatever its
  // kind.
  EXPECT_EQ(f.blocks[2].kind, SegmentBlockKind::kListItem);
  EXPECT_EQ(f.blocks[2].style.marker, 4);  // Decimal.
  EXPECT_EQ(f.blocks[2].style.markerNumber, 4U);
  EXPECT_EQ(f.blocks[2].style.listDepth, 1);
  EXPECT_FALSE(book(2, bn::epub::kBlockMarker));
  EXPECT_EQ(f.blocks[3].kind, SegmentBlockKind::kListItem);
  EXPECT_EQ(f.blocks[3].style.markerNumber, 5U);

  EXPECT_EQ(f.blocks[4].style.quoteDepth, 1);
  EXPECT_TRUE(has(4, bn::epub::kBlockMarginLeft));

  EXPECT_EQ(f.blocks[5].kind, SegmentBlockKind::kRule);
  EXPECT_EQ(f.blocks[5].items, "");
  EXPECT_EQ(f.blocks[5].characters, 1U);
  // A rule has a line by HTML's default, so the line is not the book's.
  EXPECT_EQ(f.blocks[5].style.breaking, bn::epub::kBreakRuleLine);
  EXPECT_FALSE(book(5, bn::epub::kBlockBreaking));
  EXPECT_EQ(f.blocks[6].kind, SegmentBlockKind::kTableCell);

  EXPECT_TRUE(Has(f.blocks[7].style.breaking, bn::epub::kBreakCentred));
  EXPECT_TRUE(f.blocks[7].style.width == (StyleLength{.em = 0, .px = 0, .percent = 3200}));
  EXPECT_TRUE(book(7, bn::epub::kBlockWidth));

  EXPECT_EQ(f.blocks[8].style.direction, 1);
  EXPECT_TRUE(has(8, bn::epub::kBlockDirection));
  EXPECT_FALSE(has(1, bn::epub::kBlockDirection));

  // The `pre` element preserves white space by default, so that is not the
  // book's.
  EXPECT_EQ(f.blocks[9].style.breaking, bn::epub::kBreakSpaceAsWritten);
  EXPECT_FALSE(book(9, bn::epub::kBlockBreaking));

  EXPECT_EQ(f.blocks[10].style.breaking, bn::epub::kBreakPageBefore);
  EXPECT_TRUE(book(10, bn::epub::kBlockBreaking));
  EXPECT_TRUE(f.blocks[10].style.marginLeft == (StyleLength{.em = 128, .px = 0, .percent = 0}));
  EXPECT_TRUE(book(10, bn::epub::kBlockMarginLeft));

  EXPECT_EQ(f.blocks[11].style.breaking, std::uint32_t{bn::epub::kBreakFloated} | bn::epub::kBreakKeepTogether);
  EXPECT_TRUE(book(11, bn::epub::kBlockBreaking));
}

TEST(ChapterImport, RecordsWhetherTheBookShowsARuleAsALine) {
  ImportFixture f;
  ASSERT_EQ(f.Import(Page("<hr/><hr class='space'/><hr class='break'/><p class='break'>Text</p>"),
                     "hr.space { border: none } .break { border: none; border-top: 1px solid; width: 25%; "
                     "margin: 1em auto }"),
            ImportStatus::kOk);
  ASSERT_EQ(f.blocks.size(), 4U);
  const auto book = [&f](std::size_t block, std::uint16_t field) {
    return Has(f.blocks.at(block).style.fromBook, field);
  };
  for (std::size_t block = 0; block < 3; ++block) {
    EXPECT_EQ(f.blocks[block].kind, SegmentBlockKind::kRule) << block;
  }
  // Every rule has a line by HTML's default.
  EXPECT_EQ(f.blocks[0].style.breaking, bn::epub::kBreakRuleLine);
  EXPECT_FALSE(book(0, bn::epub::kBlockBreaking));
  // The book removes the line, so the rule is only a space.
  EXPECT_FALSE(Has(f.blocks[1].style.breaking, bn::epub::kBreakRuleLine));
  // The book declares a line for a centered rule that is a quarter as wide as
  // the text.
  EXPECT_EQ(f.blocks[2].style.breaking, std::uint32_t{bn::epub::kBreakRuleLine} | bn::epub::kBreakCentred);
  EXPECT_TRUE(book(2, bn::epub::kBlockBreaking));
  EXPECT_TRUE(f.blocks[2].style.width == (StyleLength{.em = 0, .px = 0, .percent = 1600}));
  // A paragraph's border is not a rule's line.
  EXPECT_EQ(f.blocks[3].kind, SegmentBlockKind::kParagraph);
  EXPECT_FALSE(Has(f.blocks[3].style.breaking, bn::epub::kBreakRuleLine));
}

TEST(ChapterImport, RecordsThatABlockIsANotesTextAndKeepsItWhereTheBookPutsIt) {
  ImportFixture f;
  ASSERT_EQ(f.Import(Page("<p>A reference<a epub:type='noteref' href='#n1'>1</a>.</p>"
                          "<aside epub:type='footnote' id='n1'><p>The note.</p></aside><p>After it.</p>"),
                     ""),
            ImportStatus::kOk);
  ASSERT_EQ(f.blocks.size(), 3U);
  EXPECT_FALSE(Has(f.blocks[0].style.breaking, bn::epub::kBreakNote));
  EXPECT_EQ(f.blocks[1].style.breaking, bn::epub::kBreakNote | bn::epub::kBreakNoteStart);
  EXPECT_EQ(f.blocks[1].items, "The note.");
  EXPECT_FALSE(Has(f.blocks[2].style.breaking, bn::epub::kBreakNote));
}

TEST(ChapterImport, RecordsTextAlignInitialAsStartOnlyWhereTheBookStatesIt) {
  ImportFixture f;
  ASSERT_EQ(f.Import(Page("<p>Nothing said</p><p class='i'>Said to be nothing</p><p class='s'>Start</p>"),
                     ".i { text-align: initial } .s { text-align: start }"),
            ImportStatus::kOk);
  EXPECT_FALSE(Has(f.blocks.at(0).style.has, bn::epub::kBlockAlign));
  EXPECT_TRUE(Has(f.blocks.at(1).style.has, bn::epub::kBlockAlign));
  EXPECT_EQ(f.blocks.at(1).style.align, 4);
  EXPECT_EQ(f.blocks.at(2).style.align, 4);
}

TEST(ChapterImport, RecordsWhatTheBookStatesEvenWhereItChangesNothing) {
  ImportFixture f;
  ASSERT_EQ(f.Import(Page("<p>Lines as the reader has them</p><p class='n'>Lines the book calls normal</p>"
                          "<h2>Kept with what follows</h2><h2 class='loose'>Let go by the book</h2><p>Text</p>"
                          "<p class='same'>The reader's own size, said by the book</p>"
                          "<p class='keep'>Kept with the next by the book</p>"
                          "<p class='nothing'>No size at all: <img alt='a'/> <img alt='b'/></p>"),
                     ".n { line-height: normal } .loose { page-break-after: auto } .same { font-size: 100% }"
                     ".keep { page-break-after: avoid } .nothing { font-size: 0 }"),
            ImportStatus::kOk);
  ASSERT_EQ(f.blocks.size(), 8U);
  // The importer writes a size equal to the reader's if the book declared it.
  EXPECT_FALSE(Has(f.blocks[4].style.has, bn::epub::kBlockSize));
  EXPECT_TRUE(Has(f.blocks[5].style.has, bn::epub::kBlockSize));
  EXPECT_TRUE(Has(f.blocks[5].style.fromBook, bn::epub::kBlockSize));
  EXPECT_EQ(f.blocks[5].style.size, 1000);
  // If the book keeps a block with the next, the record marks that as the
  // book's. A heading is kept with the next by default.
  EXPECT_EQ(f.blocks[6].style.breaking, bn::epub::kBreakKeepWithNext);
  EXPECT_TRUE(Has(f.blocks[6].style.fromBook, bn::epub::kBlockBreaking));
  // A block of size zero has only pictures, because that size hides its text.
  // No size is a fraction of zero, so the importer writes no style item in the
  // block.
  EXPECT_EQ(f.blocks[7].style.size, 0);
  EXPECT_EQ(f.blocks[7].items, "[a][b]");
  // `line-height: normal` is the reader's line spacing, marked as the book's.
  EXPECT_FALSE(Has(f.blocks[0].style.has, bn::epub::kBlockLineHeight));
  EXPECT_TRUE(Has(f.blocks[1].style.has, bn::epub::kBlockLineHeight));
  EXPECT_TRUE(Has(f.blocks[1].style.fromBook, bn::epub::kBlockLineHeight));
  EXPECT_EQ(f.blocks[1].style.lineMultiple, 0);
  EXPECT_TRUE(f.blocks[1].style.lineHeight == StyleLength{});
  // If the book declares that a heading is not kept with the next, the record
  // marks that as the book's.
  EXPECT_EQ(f.blocks[2].style.breaking, bn::epub::kBreakKeepWithNext);
  EXPECT_FALSE(Has(f.blocks[2].style.fromBook, bn::epub::kBlockBreaking));
  EXPECT_TRUE(Has(f.blocks[3].style.has, bn::epub::kBlockBreaking));
  EXPECT_EQ(f.blocks[3].style.breaking, 0);
  EXPECT_TRUE(Has(f.blocks[3].style.fromBook, bn::epub::kBlockBreaking));
  EXPECT_FALSE(Has(f.blocks[4].style.has, bn::epub::kBlockBreaking));
}

TEST(ChapterImport, RecordsWhereABlockBeganByTheTagBeforeIt) {
  ImportFixture f;
  const std::string document = Page(
      "<div>Straight in. <p>In  a paragraph</p> After it.<hr/><br/></div><p><i>x</i></p>"
      "<p><img alt='p'/></p>");
  ASSERT_EQ(f.Import(document), ImportStatus::kOk);
  const auto at = [&document](std::string_view what) { return static_cast<std::uint32_t>(document.find(what)); };
  ASSERT_EQ(f.blocks.size(), 7U);
  EXPECT_EQ(f.blocks[0].source, at("<div>"));
  EXPECT_EQ(f.blocks[1].source, at("<p>In"));
  EXPECT_EQ(f.blocks[2].source, at("</p> After"));
  EXPECT_EQ(f.blocks[3].source, at("<hr/>"));
  EXPECT_EQ(f.blocks[4].source, at("<br/>"));
  EXPECT_EQ(f.blocks[5].source, at("<i>"));
  EXPECT_EQ(f.blocks[6].source, at("<img"));
  EXPECT_EQ(f.chapter.blocks, 7U);
}

// ---- Drop caps.

const std::string_view kCapitals =
    ".f::first-letter { float: left; font-size: 3em; font-weight: bold }"
    ".r::first-letter { font-size: 2em } .d { float: left; font-size: 3em }";

TEST(ChapterImport, StylesABlocksFirstLetterAsItsRuleStatesAndMarksADropCapIfTheRuleFloatsIt) {
  ImportFixture f;
  ASSERT_EQ(f.Import(Page("<p class='f'>The first.</p><p class='r'>Raised.</p><p>No rule.</p>"
                          "<div class='f'><p>Inside.</p><p>Second inside.</p></div>"),
                     kCapitals),
            ImportStatus::kOk);
  EXPECT_EQ(f.Texts(), Strings({"{1/1/0/0/3000}T{0/0/0/0/1000}he first.", "{0/0/0/0/2000}R{0/0/0/0/1000}aised.",
                                "No rule.", "{1/1/0/0/3000}I{0/0/0/0/1000}nside.", "Second inside."}));
  EXPECT_EQ(f.Dropped(0), 1U);
  EXPECT_TRUE(Has(f.blocks[0].style.fromBook, bn::epub::kBlockBreaking));
  EXPECT_EQ(f.Dropped(1), 0U);  // The rule does not float the letter.
  EXPECT_EQ(f.Dropped(2), 0U);
  EXPECT_EQ(f.Dropped(3), 1U);
  EXPECT_EQ(f.Dropped(4), 0U);
  EXPECT_EQ(f.importer.Dropped(), 2U);
}

TEST(ChapterImport, IncludesOneOrTwoMarksBeforeAFirstLetterAndTreatsADigitAsALetter) {
  ImportFixture f;
  ASSERT_EQ(f.Import(Page("<p class='f'>&ldquo;Quoted.</p><p class='f'>&ldquo;&lsquo;Twice.</p>"
                          "<p class='f'>&ldquo;&lsquo;'Three.</p><p class='f'>1900.</p><p class='f'>&hellip;no.</p>"
                          "<p class='f'> <b> B</b>old.</p><p class='f'>&laquo;<b>S</b>et apart.</p>"
                          "<p class='f'>&#201;cole</p><p class='f'>&#937;mega</p><p class='f'>&#1046;ivago</p>"
                          "<p class='f'>&#215; is a sign</p><p class='f'>&#7842;</p><p class='f'>'</p>"),
                     kCapitals),
            ImportStatus::kOk);
  const std::string letter = "{1/1/0/0/3000}";
  const std::string plain = "{0/0/0/0/1000}";
  EXPECT_EQ(
      f.Texts(),
      Strings({letter + "\xE2\x80\x9CQ" + plain + "uoted.", letter + "\xE2\x80\x9C\xE2\x80\x98T" + plain + "wice.",
               "\xE2\x80\x9C\xE2\x80\x98'Three.", letter + "1" + plain + "900.", "\xE2\x80\xA6no.",
               letter + "B" + plain + "old.", "\xC2\xAB{1/0/0/0/1000}S" + plain + "et apart.",
               letter + "\xC3\x89" + plain + "cole", letter + "\xCE\xA9" + plain + "mega",
               letter + "\xD0\x96" + plain + "ivago", "\xC3\x97 is a sign", letter + "\xE1\xBA\xA2", "'"}));
  const std::vector<unsigned> dropped = {2, 3, 0, 1, 0, 1, 0, 1, 1, 1, 0, 1, 0};
  for (std::size_t block = 0; block < dropped.size(); ++block) {
    EXPECT_EQ(f.Dropped(block), dropped[block]) << block;
  }
}

// Returns text of at least `bytes` bytes, made of `piece` repeated.
std::string Repeated(std::string_view piece, std::size_t bytes) {
  std::string text;
  while (text.size() < bytes) {
    text += piece;
  }
  return text;
}

// Two letters with an acute accent that Unicode does not compose: the Yoruba
// letter O with a dot below, and the Cyrillic A.
const std::string kAcute = "\xCC\x81";
const std::string kYoruba = "\xE1\xBB\x8C" + kAcute;
const std::string kStressed = "\xD0\x90" + kAcute;

TEST(ChapterImport, KeepsTheCombiningMarksOnAFirstLetterWithIt) {
  const std::string document =
      Page("<p class='f'>" + kYoruba + "l\xC3\xA1.</p><p class='r'>" + kStressed + "ist.</p><p class='f'>&ldquo;" +
           kStressed + "ist.</p><p class='f'>" + kYoruba + "</p><p class='f'>E" + kAcute + "cole.</p>" +
           "<p class='f'>" + kYoruba + " space.</p><p class='f'>" + kStressed + "<b id='in'>bold</b></p>" +
           "<p class='f'>A<b>" + kAcute + "b</b></p><p class='l'>" + kStressed + "\nline.</p>" + "<p class='f'>" +
           kStressed + "&hellip;</p><p class='f'>1" + kAcute + "2</p>");
  const std::string sheet = std::string(kCapitals) + " .l { white-space: pre-line } .l::first-letter { float: left }";
  const std::string letter = "{1/1/0/0/3000}";
  const std::string plain = "{0/0/0/0/1000}";
  const std::vector<std::string> texts = {
      letter + kYoruba + plain + "l\xC3\xA1.", "{0/0/0/0/2000}" + kStressed + plain + "ist.",
      letter + "\xE2\x80\x9C" + kStressed + plain + "ist.", letter + kYoruba, letter + "\xC3\x89" + plain + "cole.",
      letter + kYoruba + plain + " space.", letter + kStressed + "{1/0/0/0/1000}bold",
      // A mark in another element does not belong to the letter.
      letter + "A{1/0/0/0/1000}" + kAcute + "b", kStressed + "\\nline.", letter + kStressed + plain + "\xE2\x80\xA6",
      letter + "1" + kAcute + plain + "2"};
  // The parser reports the text whole, or a byte at a time.
  for (const std::size_t piece : {0U, 1U}) {
    ImportFixture f;
    if (piece != 0) {
      f.book.pieceBytes = piece;
    }
    ASSERT_EQ(f.Import(document, sheet), ImportStatus::kOk);
    EXPECT_EQ(f.Texts(), texts);
    const std::vector<unsigned> dropped = {2, 0, 3, 2, 1, 2, 2, 1, 2, 2, 2};
    for (std::size_t block = 0; block < dropped.size(); ++block) {
      EXPECT_EQ(f.Dropped(block), dropped[block]) << block;
    }
    // The id after the letter and its mark is after both characters.
    EXPECT_EQ(f.anchors, Strings({"in 6 4"}));
  }
}

TEST(ChapterImport, KeepsTheCombiningMarksOnAFloatedLetterWithIt) {
  ImportFixture f;
  const FakeChapters chapters = BookOfChapters();
  f.chapters = &chapters;
  ASSERT_EQ(f.Import(Page("<p><span class='d'>" + kYoruba + "</span>l\xC3\xA1.</p><p><span class='d'>&ldquo;" +
                          kStressed + "</span>ist.</p><p><span class='d'><b>A</b><b>" + kAcute + "</b></span>b.</p>" +
                          "<p><span class='d'><b>A</b>" + kAcute + "</span>c.</p>" + "<p><span class='d'>" + kStressed +
                          "i</span>st.</p><p><span class='d'><a href='#x'>" + kStressed +
                          "</a></span>d.</p><p><span class='d'>A</span>" + kAcute + "e.</p>"),
                     kCapitals),
            ImportStatus::kOk);
  const std::string big = "{0/0/0/0/3000}";
  const std::string plain = "{0/0/0/0/1000}";
  EXPECT_EQ(f.Texts(), Strings({big + kYoruba + plain + "l\xC3\xA1.", big + "\xE2\x80\x9C" + kStressed + plain + "ist.",
                                "{1/0/0/0/3000}A" + kAcute + plain + "b.",
                                "{1/0/0/0/3000}A" + big + kAcute + plain + "c.", big + kStressed + "i" + plain + "st.",
                                "<i0#x:" + big + kStressed + ">" + plain + "d.", big + "A" + plain + kAcute + "e."}));
  const std::vector<unsigned> dropped = {2, 3, 2, 0, 0, 2, 1};
  for (std::size_t block = 0; block < dropped.size(); ++block) {
    EXPECT_EQ(f.Dropped(block), dropped[block]) << block;
  }
}

TEST(ChapterImport, DropsNoLetterWithMoreCombiningMarksThanABlockRecordsAndHoldsOnlySoMany) {
  // A letter and its marks that have more than kMostDropped characters keep their
  // style, but are not a drop cap.
  const std::string dot = "\xCC\xA3";
  const std::string q = "Q" + dot + kAcute;
  ImportFixture f;
  ASSERT_EQ(f.Import(Page("<p class='f'>" + q + "a.</p><p class='f'>&ldquo;" + q + "b.</p><p class='f'>" + q + kAcute +
                          "c.</p><p><span class='d'>" + q + kAcute + "</span>d.</p>"),
                     kCapitals),
            ImportStatus::kOk);
  const std::string letter = "{1/1/0/0/3000}";
  const std::string plain = "{0/0/0/0/1000}";
  EXPECT_EQ(f.Texts(), Strings({letter + q + plain + "a.", letter + "\xE2\x80\x9C" + q + plain + "b.",
                                letter + q + kAcute + plain + "c.", "{0/0/0/0/3000}" + q + kAcute + plain + "d."}));
  EXPECT_EQ(f.Dropped(0), 3U);
  EXPECT_EQ(f.Dropped(1), 0U);
  EXPECT_EQ(f.Dropped(2), 0U);
  EXPECT_EQ(f.Dropped(3), 0U);

  // Of thousands of marks, the first letter keeps only as many as fit in
  // kMostFirst bytes. The others are text after it.
  const std::string marks = Repeated(kAcute, 6000);
  const std::size_t held = (ChapterImporter::kMostFirst - 1) / 2 * 2;
  const std::string longDocument =
      Page("<p class='f'>Q" + marks + "x</p><p><span class='d'>Q" + marks + "</span>x</p>");
  const std::vector<std::string> longTexts = {letter + "Q" + marks.substr(0, held) + plain + marks.substr(held) + "x",
                                              "{0/0/0/0/3000}Q" + marks + plain + "x"};
  for (const std::size_t piece : {0U, 1U}) {
    ImportFixture g;
    if (piece != 0) {
      g.book.pieceBytes = piece;
    }
    ASSERT_EQ(g.Import(longDocument, kCapitals), ImportStatus::kOk);
    EXPECT_EQ(g.Texts(), longTexts);
    EXPECT_EQ(g.importer.Dropped(), 0U);
  }
}

TEST(ChapterImport, StylesNoFirstLetterWhereSomethingElseComesFirst) {
  ImportFixture f;
  ASSERT_EQ(f.Import(Page("<p class='f'><img alt='p'/><a id='after'/>Picture.</p><p class='f'><br/>Line.</p>"
                          "<pre class='f'>  Held white space.</pre>"),
                     kCapitals),
            ImportStatus::kOk);
  EXPECT_EQ(f.Texts(), Strings({"[p]Picture.", "\\nLine.", "{0/0/3/0/1000}  Held white space."}));
  EXPECT_EQ(f.importer.Dropped(), 0U);
  // The importer does not hold the picture, so an id after the picture is
  // placed after it.
  EXPECT_EQ(f.anchors, Strings({"after 0 1"}));
}

TEST(ChapterImport, IncludesEveryKindOfQuotationMarkBeforeAFirstLetter) {
  ImportFixture f;
  const std::vector<std::string> marks = {"&quot;",  "'",       "&#161;",  "&#171;",  "&#187;",  "&#191;",  "&#8216;",
                                          "&#8217;", "&#8218;", "&#8220;", "&#8221;", "&#8222;", "&#8249;", "&#8250;"};
  std::string body;
  for (const std::string& mark : marks) {
    body += "<p class='f'>" + mark + "A</p>";
  }
  // A dash, an opening bracket, and an asterisk are not quotation marks.
  body += "<p class='f'>&#8212;A</p><p class='f'>(A</p><p class='f'>*A</p>";
  ASSERT_EQ(f.Import(Page(body), kCapitals), ImportStatus::kOk);
  ASSERT_EQ(f.blocks.size(), marks.size() + 3);
  for (std::size_t block = 0; block < f.blocks.size(); ++block) {
    EXPECT_EQ(f.Dropped(block), block < marks.size() ? 2U : 0U) << block;
  }
}

TEST(ChapterImport, RecognizesALetterOnlyInTheLatinGreekOrCyrillicAlphabets) {
  ImportFixture f;
  // The first and the last letter of each range, and then the characters beside
  // each range and the signs inside it.
  const std::vector<std::uint32_t> letters = {'A',   'Z',   'a',   'z',   0xC0,   0xD6,  0xD8,  0xF6,
                                              0xF8,  0x24F, 0x370, 0x37D, 0x37F,  0x386, 0x388, 0x3FF,
                                              0x400, 0x481, 0x48A, 0x52F, 0x1E00, 0x1FFF};
  const std::vector<std::uint32_t> others = {'@',   '[',   '`',   '{',   '~',   0xBE,   0xD7,   0xF7,   0x250,  0x36F,
                                             0x37E, 0x387, 0x482, 0x489, 0x530, 0x1DFF, 0x2000, 0x4E00, 0x1F600};
  std::string body;
  for (const std::vector<std::uint32_t>* group : {&letters, &others}) {
    for (const std::uint32_t character : *group) {
      body += "<p><span class='d'>&#" + std::to_string(character) + ";</span>text</p>";
    }
  }
  ASSERT_EQ(f.Import(Page(body), kCapitals), ImportStatus::kOk);
  ASSERT_EQ(f.blocks.size(), letters.size() + others.size());
  for (std::size_t block = 0; block < f.blocks.size(); ++block) {
    EXPECT_EQ(f.Dropped(block), block < letters.size() ? 1U : 0U) << block;
  }
}

TEST(ChapterImport, PrefersFloatedTextToAFirstLetterRuleWhereABlockHasBoth) {
  ImportFixture f;
  ASSERT_EQ(f.Import(Page("<p class='f'><span class='d'>T</span>wo ways at once.</p>"
                          "<p class='f'><span class='d'>No</span> capital.</p>"),
                     kCapitals),
            ImportStatus::kOk);
  // The floated letter has its element's style, and not the style of the rule.
  EXPECT_EQ(f.Texts(),
            Strings({"{0/0/0/0/3000}T{0/0/0/0/1000}wo ways at once.", "{0/0/0/0/3000}No{0/0/0/0/1000} capital."}));
  EXPECT_EQ(f.Dropped(0), 1U);
  EXPECT_EQ(f.Dropped(1), 0U);
}

TEST(ChapterImport, MarksADropCapWhenABlocksFloatedTextIsOneLetter) {
  ImportFixture f;
  ASSERT_EQ(
      f.Import(
          Page("<p><span class='d'>T</span>he letter.</p><p><span class='d'>&ldquo;T</span>he mark.</p>"
               "<p><span class='d'>T </span>he space.</p><p><span class='d'>Th</span>e two.</p>"
               "<p><span class='d'>7</span> is a digit.</p><p><span class='d'>&ldquo;</span>A mark alone.</p>"
               "<p><span class='d'></span>Nothing.</p><p><span class='d'><b>&ldquo;</b>S</span>et apart.</p>"
               "<p><span class='d'>E<br/></span>A line end.</p><p><span class='d'>F</span></p>"
               "<p>Not <span class='d'>A</span>t the start.</p><p><span class='d'>&ldquo;&ldquo;&ldquo;T</span></p>"),
          kCapitals),
      ImportStatus::kOk);
  const std::string big = "{0/0/0/0/3000}";
  const std::string plain = "{0/0/0/0/1000}";
  EXPECT_EQ(
      f.Texts(),
      Strings({big + "T" + plain + "he letter.", big + "\xE2\x80\x9CT" + plain + "he mark.",
               big + "T " + plain + "he space.", big + "Th" + plain + "e two.", big + "7" + plain + " is a digit.",
               big + "\xE2\x80\x9C" + plain + "A mark alone.", "Nothing.",
               "{1/0/0/0/3000}\xE2\x80\x9C" + big + "S" + plain + "et apart.", big + "E\\n" + plain + "A line end.",
               big + "F", "Not " + big + "A" + plain + "t the start.", big + "\xE2\x80\x9C\xE2\x80\x9C\xE2\x80\x9CT"}));
  const std::vector<unsigned> dropped = {1, 2, 1, 0, 0, 0, 0, 0, 0, 1, 0, 0};
  for (std::size_t block = 0; block < dropped.size(); ++block) {
    EXPECT_EQ(f.Dropped(block), dropped[block]) << block;
  }
  EXPECT_EQ(f.importer.Dropped(), 4U);
}

TEST(ChapterImport, TreatsAFloatedPictureAsADropCapIfItIsAllThatIsFloated) {
  ImportFixture f;
  const std::string longAlt(ChapterImporter::kMostFirst + 1, 'a');
  ASSERT_EQ(
      f.Import(
          Page("<p><span class='d'><img alt='J'/></span>ust.</p><p><img class='d' alt='K'/>Itself.</p>"
               "<p><span class='d'><img alt='L'/>x</span>More.</p><p><span class='d'><img alt='M'/><img/></span></p>"
               "<p><span class='d'><img alt='" +
               longAlt +
               "'/></span>Long.</p><p><span class='d'> <img/> </span>Spaces.</p>"
               "<p><span class='d'>&ldquo;<img alt='N'/></span>After a mark.</p>"
               "<p><span class='d'><img/><img alt='P'/></span></p>"
               "<pre>  <span class='d'><img alt='Q'/></span>after white space that is held</pre>"),
          kCapitals),
      ImportStatus::kOk);
  EXPECT_EQ(f.Texts(), Strings({"[J]ust.", "[K]Itself.", "[L]{0/0/0/0/3000}x{0/0/0/0/1000}More.", "[M][]",
                                "[" + longAlt + "]Long.", "[]{0/0/0/0/3000} {0/0/0/0/1000}Spaces.",
                                "{0/0/0/0/3000}\xE2\x80\x9C[N]{0/0/0/0/1000}After a mark.", "[][P]",
                                "{0/0/3/0/3000}  [Q]{0/0/3/0/1000}after white space that is held"}));
  const std::vector<unsigned> dropped = {1, 1, 0, 0, 0, 1, 0, 0, 0};
  for (std::size_t block = 0; block < dropped.size(); ++block) {
    EXPECT_EQ(f.Dropped(block), dropped[block]) << block;
  }
}

// The style sheet for the tests of a floated block that holds one picture.
const std::string kFloatedBlocks =
    std::string(kCapitals) + " .gone { display: none } p { text-indent: 1em } .c { text-align: center }";

TEST(ChapterImport, MakesAFloatedPictureThatStandsForALetterTheDropCapOfTheParagraphAfterIt) {
  ImportFixture f;
  FakePictures pictures;
  pictures.numbers = {{"text/a.png", 3}};
  f.pictures = &pictures;
  ASSERT_EQ(f.Import(Page("<div class='d c' id='block'><img src='a.png' alt='A' id='picture' width='71'/></div>"
                          "<a id='between'/><p id='paragraph'>LICE was beginning.</p>"
                          "<div class='d'> <img alt='&#8220;C'/> </div> <div> URIOUSER and curiouser.</div>"
                          "<div class='d'><img alt='&#8220;&#8216;T'/></div><p></p><p class='gone'>Hidden.</p>"
                          "<p>HEY were.</p>"
                          "<div class='d'><a id='anchor'><img alt='&#201;'/></a></div><p>COLE.</p>"
                          "<div class='d'><img alt='&#937;'/></div><p>MEGA.</p>"
                          "<div class='d'><img alt='&#1046;'/></div><p>IVAGO.</p>"
                          "<div class='d'><img alt='&#8220;&#1040;&#769;'/></div><p>IST.</p>"),
                     kFloatedBlocks),
            ImportStatus::kOk);
  EXPECT_EQ(f.Texts(), Strings({"[#3 A]LICE was beginning.", "[\u201CC]URIOUSER and curiouser.",
                                "[\xE2\x80\x9C\xE2\x80\x98T]HEY were.", "[\xC3\x89]COLE.", "[\xCE\xA9]MEGA.",
                                "[\xD0\x96]IVAGO.", "[\xE2\x80\x9C\xD0\x90\xCC\x81]IST."}));
  for (std::size_t block = 0; block < f.blocks.size(); ++block) {
    EXPECT_EQ(f.Dropped(block), 1U) << block;
    // The block has the paragraph's record, and nothing of the picture's block.
    EXPECT_EQ(f.blocks[block].kind, SegmentBlockKind::kParagraph) << block;
    EXPECT_FALSE(Has(f.blocks[block].style.breaking, bn::epub::kBreakFloated)) << block;
    EXPECT_NE(f.blocks[block].style.align, 2) << block;
  }
  EXPECT_EQ(f.blocks.at(0).style.indent.em, 64);
  EXPECT_EQ(f.blocks.at(1).style.indent.em, 0);
  EXPECT_EQ(f.blocks.at(0).sizes.at(0).first.px, 568);
  // The ids in the picture's block and between the two blocks are at the start
  // of the paragraph.
  EXPECT_EQ(f.anchors, Strings({"block 0 0", "picture 0 0", "between 0 0", "paragraph 0 0", "anchor 3 0"}));
  EXPECT_EQ(f.importer.PicturesWritten(), 7U);
  EXPECT_EQ(f.importer.PicturesAlone(), 0U);
}

TEST(ChapterImport, BeginsAParagraphWhereTheFloatedPictureThatIsItsDropCapBegan) {
  // The picture becomes the drop cap of a paragraph, but not of a heading.
  ImportFixture f;
  ASSERT_EQ(f.Import(Page("<p>Before.</p><div class='d'><img alt='A'/></div><p>LICE.</p>"), kFloatedBlocks),
            ImportStatus::kOk);
  ImportFixture g;
  ASSERT_EQ(g.Import(Page("<p>Before.</p><div class='d'><img alt='A'/></div><h3>LICE.</h3>"), kFloatedBlocks),
            ImportStatus::kOk);
  ASSERT_EQ(f.blocks.size(), 2U);
  ASSERT_EQ(g.blocks.size(), 3U);
  EXPECT_EQ(g.blocks[1].kind, SegmentBlockKind::kPicture);
  EXPECT_EQ(f.blocks[1].source, g.blocks[1].source);
  EXPECT_LT(f.blocks[1].source, g.blocks[2].source);
}

TEST(ChapterImport, KeepsAParagraphWithTheBlockBeforeAsThePictureThatIsItsDropCapWas) {
  // The picture's block comes directly after the heading.
  const std::string sheet = std::string(kFloatedBlocks) + " h2 span { display: block } .k { break-before: avoid }";
  ImportFixture f;
  ASSERT_EQ(
      f.Import(Page("<h2><span>One</span></h2><div class='d'><img alt='A'/></div><p>LICE.</p><p>After.</p>"), sheet),
      ImportStatus::kOk);
  ASSERT_EQ(f.blocks.size(), 3U);
  EXPECT_EQ(f.Dropped(1), 1U);
  EXPECT_TRUE(Has(f.blocks[1].style.breaking, bn::epub::kBreakKeepWithPrevious));
  EXPECT_FALSE(Has(f.blocks[1].style.fromBook, bn::epub::kBlockBreaking));
  EXPECT_FALSE(Has(f.blocks[2].style.breaking, bn::epub::kBreakKeepWithPrevious));
  // A paragraph that is kept with its picture is not kept with the block before
  // the picture.
  ImportFixture g;
  ASSERT_EQ(g.Import(Page("<p>One</p><div class='d'><img alt='A'/></div><p class='k'>LICE.</p>"), sheet),
            ImportStatus::kOk);
  ASSERT_EQ(g.blocks.size(), 2U);
  EXPECT_EQ(g.Dropped(1), 1U);
  EXPECT_FALSE(Has(g.blocks[1].style.breaking, bn::epub::kBreakKeepWithPrevious));
}

TEST(ChapterImport, RecordsWhetherABlockIsKeptWithTheOneBeforeAndWhoDeclaredIt) {
  ImportFixture f;
  ASSERT_EQ(f.Import(Page("<h2><span>One</span><span>Two</span></h2><p>Three</p>"
                          "<div class='t'><p>Four</p><p>Five<br/><img alt='a'/><br/>Six</p></div>"
                          "<p class='k'>Seven<br/><img alt='b'/><br/>Eight</p>"),
                     "span { display: block } .t { page-break-inside: avoid } .k { page-break-before: avoid }"),
            ImportStatus::kOk);
  ASSERT_EQ(f.Texts(), Strings({"{1/0/0/0/1000}One", "{1/0/0/0/1000}Two", "Three", "Four", "Five\\n", "[=a]", "Six",
                                "Seven\\n", "[=b]", "Eight"}));
  std::string kept;
  std::string together;
  std::string book;
  for (const auto& block : f.blocks) {
    kept += Has(block.style.breaking, bn::epub::kBreakKeepWithPrevious) ? 'x' : '.';
    together += Has(block.style.breaking, bn::epub::kBreakKeepTogether) ? 'x' : '.';
    book += Has(block.style.fromBook, bn::epub::kBlockBreaking) ? 'x' : '.';
  }
  // These blocks are kept with the previous one: the paragraph under the
  // heading, every block but the first in the element that is kept together,
  // and the first block of the paragraph that the book keeps with the previous
  // block. Only a paragraph's first block marks its breaking bits as the book's.
  EXPECT_EQ(kept, "..x.xxxx..");
  EXPECT_EQ(together, "...xxxx...");
  EXPECT_EQ(book, "...xx..x..");
}

TEST(ChapterImport, WritesAFloatedPictureAsItsOwnBlockUnlessAPlainParagraphOfTextFollowsIt) {
  ImportFixture f;
  const FakeChapters chapters = BookOfChapters();
  f.chapters = &chapters;
  ASSERT_EQ(f.Import(Page(
                         // The next block is not a paragraph, does not begin
                         // with text, has its own drop cap, is floated, or is
                         // in a cell.
                         "<div class='d'><img alt='B'/></div><h3 id='heading'>Heading.</h3>"
                         "<div class='d'><img alt='D'/></div><ul><li>Item.</li></ul>"
                         "<div class='d'><img alt='E'/></div><p><img alt='x'/>Picture.</p>"
                         "<div class='d'><img alt='F'/></div><p><br/>Line end.</p>"
                         "<div class='d'><img alt='G'/></div><p class='f'>First letter.</p>"
                         "<div class='d'><img alt='H'/></div><p><span class='d'>B</span>egins floated.</p>"
                         "<div class='d'><img alt='I'/></div><p class='d'>Floated.</p>"
                         "<div class='d'><img alt='J'/></div><table><tr><td>Cell.</td></tr></table>"
                         // The picture is in a cell, or in a link.
                         "<table><tr><td><div class='d'><img alt='K'/></div><p>In a cell.</p></td></tr></table>"
                         "<div class='d'><a href='#q'><img alt='L'/></a></div><p>In a link.</p>"
                         // The alternative text is not one letter.
                         "<div class='d'><img alt='Gryphon'/></div><p>A word.</p>"
                         "<div class='d'><img alt='7'/></div><p>A digit.</p>"
                         "<div class='d'><img alt=''/></div><p>Nothing.</p>"
                         "<div class='d'><img alt='&#8220;'/></div><p>A mark.</p>"
                         "<div class='d'><img alt='&#8220;&#8216;&#8217;T'/></div><p>Three marks.</p>"
                         "<div class='d'><img alt='&#215;'/></div><p>A sign.</p>"
                         "<div class='d'><img alt='A '/></div><p>A space.</p>"
                         // Another floated picture follows, or nothing follows.
                         "<div class='d'><img alt='O'/></div><div class='d'><img alt='P'/></div><p>NLY the second.</p>"
                         "<div class='d'><img alt='Z'/></div>"),
                     kFloatedBlocks),
            ImportStatus::kOk);
  EXPECT_EQ(f.Texts(), Strings({"[=B]",
                                "{1/0/0/0/1000}Heading.",
                                "[=D]",
                                "Item.",
                                "[=E]",
                                "[x]Picture.",
                                "[=F]",
                                "\\nLine end.",
                                "[=G]",
                                "{1/1/0/0/3000}F{0/0/0/0/1000}irst letter.",
                                "[=H]",
                                "{0/0/0/0/3000}B{0/0/0/0/1000}egins floated.",
                                "[=I]",
                                "Floated.",
                                "[=J]",
                                "Cell.",
                                "[K]",
                                "In a cell.",
                                "<i0#q:[=L]>",
                                "In a link.",
                                "[=Gryphon]",
                                "A word.",
                                "[=7]",
                                "A digit.",
                                "[=]",
                                "Nothing.",
                                "[=\xE2\x80\x9C]",
                                "A mark.",
                                "[=\xE2\x80\x9C\xE2\x80\x98\xE2\x80\x99T]",
                                "Three marks.",
                                "[=\xC3\x97]",
                                "A sign.",
                                "[=A ]",
                                "A space.",
                                "[=O]",
                                "[P]NLY the second.",
                                "[=Z]"}));
  ASSERT_EQ(f.blocks.size(), 37U);
  for (std::size_t block = 0; block < f.blocks.size(); block += 2) {
    if (block == 16) {
      continue;  // The first block of a cell keeps its kind, so its picture is inline.
    }
    EXPECT_EQ(f.blocks[block].kind, SegmentBlockKind::kPicture) << block;
    EXPECT_TRUE(Has(f.blocks[block].style.breaking, bn::epub::kBreakFloated)) << block;
    EXPECT_EQ(f.Dropped(block), 0U) << block;
  }
  for (const std::size_t block : {1U, 3U, 5U, 7U, 13U, 15U, 17U, 19U, 21U, 23U, 25U, 27U, 29U, 31U, 33U}) {
    EXPECT_EQ(f.Dropped(block), 0U) << block;
  }
  EXPECT_EQ(f.Dropped(9), 1U);
  EXPECT_EQ(f.Dropped(11), 1U);
  EXPECT_EQ(f.Dropped(35), 1U);
  // The heading's id is at the start of the picture's block, because the
  // importer reads the id before it writes that block.
  EXPECT_EQ(f.anchors, Strings({"heading 0 0"}));
  EXPECT_EQ(f.importer.PicturesAlone(), 18U);
}

TEST(ChapterImport, HoldsNoFloatedPictureThatSharesItsBlockOrHasADropCapOfItsOwn) {
  ImportFixture f;
  ASSERT_EQ(f.Import(Page("<div class='d'><img alt='R'/>x</div><p>Text beside it.</p>"
                          "<div class='d'><img alt='S'/><br/></div><p>A line end beside it.</p>"
                          "<div class='d'><img alt='T'/><img alt='U'/></div><p>Two pictures.</p>"
                          "<div class='d f'><img alt='V'/></div><p>A first letter.</p>"
                          "<pre class='d'>  <img alt='W'/></pre><p>White space as written.</p>"
                          "<div><img alt='X'/></div><p>Not floated.</p>"
                          "<p><span class='d'><img alt='Y'/></span></p><p>An inline element floated.</p>"),
                     kFloatedBlocks),
            ImportStatus::kOk);
  // A picture with a line end after it is alone on its line, so it becomes a
  // separate block. The importer does not hold it for the next paragraph.
  EXPECT_EQ(f.Texts(), Strings({"[R]x", "Text beside it.", "[=S]", "A line end beside it.", "[T][U]", "Two pictures.",
                                "[V]", "A first letter.", "{0/0/3/0/1000}  [W]", "White space as written.", "[=X]",
                                "Not floated.", "[Y]", "An inline element floated."}));
  for (std::size_t block = 1; block < f.blocks.size(); block += 2) {
    EXPECT_EQ(f.Dropped(block), 0U) << block;
  }
}

TEST(ChapterImport, PlacesAnIdAtTheStartOfABlockWhoseFirstCharactersMayYetBeADropCap) {
  ImportFixture f;
  ASSERT_EQ(f.Import(Page("<p class='f' id='p'>&ldquo;<a id='a'/>A<a id='b'/> capital.</p>"
                          "<p><span class='d' id='s'>D<a id='c'/></span><a id='d'/>ropped.</p>"
                          "<p class='f'>&ldquo;<a id='e'/>&hellip;<a id='g'/>none.</p>"),
                     kCapitals),
            ImportStatus::kOk);
  EXPECT_EQ(f.Dropped(0), 2U);
  EXPECT_EQ(f.Dropped(1), 1U);
  EXPECT_EQ(f.Dropped(2), 0U);
  EXPECT_EQ(f.anchors, Strings({"p 0 0", "a 0 0", "b 0 4", "s 1 0", "c 1 0", "d 1 1", "e 2 0", "g 2 6"}));
}

// ---- Quotations.

// The quotation marks the tests expect, in UTF-8.
const std::string kLdquo = "\u201C";
const std::string kRdquo = "\u201D";
const std::string kLsquo = "\u2018";
const std::string kRsquo = "\u2019";
const std::string kBdquo = "\u201E";
const std::string kSbquo = "\u201A";
const std::string kLaquo = "\u00AB";
const std::string kRaquo = "\u00BB";
const std::string kLeftCorner = "\u300C";
const std::string kRightCorner = "\u300D";

TEST(ChapterImport, WritesTheQuotationMarksOfTheQuotationsLanguageAroundIt) {
  ImportFixture f;
  ASSERT_EQ(f.Import(Page("<p>He said <q>go <q>now</q></q>.</p><p lang='fr'><q>Oui <q>non</q></q></p>"
                          "<p><q lang='de'>Ja <q>nein</q></q> <q lang='ja-JP'>A</q> <q lang='xx'>B</q><q/></p>")),
            ImportStatus::kOk);
  EXPECT_EQ(f.languages, Strings({"fr", "de", "ja-JP", "xx"}));
  // The marks of English (the book's language), French, German, and Japanese. A
  // language that has no marks in the table has those of English.
  EXPECT_EQ(f.Texts(), Strings({"He said " + kLdquo + "go " + kLsquo + "now" + kRsquo + kRdquo + ".",
                                "{0/0/0/1/1000}" + kLaquo + "Oui " + kLaquo + "non" + kRaquo + kRaquo,
                                "{0/0/0/2/1000}" + kBdquo + "Ja " + kSbquo + "nein" + kLsquo + kLdquo +
                                    "{0/0/0/0/1000} {0/0/0/3/1000}" + kLeftCorner + "A" + kRightCorner +
                                    "{0/0/0/0/1000} {0/0/0/4/1000}" + kLdquo + "B" + kRdquo + "{0/0/0/0/1000}" +
                                    kLdquo + kRdquo}));
}

TEST(ChapterImport, WritesTheQuotationMarksThatALanguagesRegionOrScriptGivesIt) {
  ImportFixture f;
  ASSERT_EQ(f.Import(Page("<p lang='pt-PT'><q>Sim</q></p><p lang='zh-TW'><q>A</q></p><p lang='pt-BR'><q>B</q></p>")),
            ImportStatus::kOk);
  EXPECT_EQ(f.Texts(),
            Strings({"{0/0/0/1/1000}" + kLaquo + "Sim" + kRaquo, "{0/0/0/2/1000}" + kLeftCorner + "A" + kRightCorner,
                     "{0/0/0/3/1000}" + kLdquo + "B" + kRdquo}));
}

TEST(ChapterImport, CountsHowDeeplyQuotationsAreNestedAcrossTheWholeDocument) {
  ImportFixture f;
  // One quotation opens before a paragraph and closes after another. A close
  // quote without an open quotation writes nothing.
  ASSERT_EQ(f.Import(Page("<div class='o'><p><q>a</q></p><p class='c'>b</p></div><p class='c'><q>c</q></p>"),
                     ".o::before { content: open-quote } .c::after { content: close-quote }"),
            ImportStatus::kOk);
  EXPECT_EQ(f.Texts(), Strings({kLdquo, kLsquo + "a" + kRsquo, "b" + kRdquo, kLdquo + "c" + kRdquo}));
}

TEST(ChapterImport, WritesNoMarksWhereTheBooksRulesGenerateNoneOrHideThem) {
  ImportFixture f;
  // Some books, such as those of Standard Ebooks, write their own marks and
  // make the content that a `q` generates empty.
  ASSERT_EQ(f.Import(Page("<p>" + kLdquo + "<q>Marks</q>" + kRdquo + " of its own</p>"),
                     "q::before, q::after { content: \"\" }"),
            ImportStatus::kOk);
  EXPECT_EQ(f.Texts(), Strings({kLdquo + "Marks" + kRdquo + " of its own"}));
  // Quotes that show no marks still count toward the depth.
  ASSERT_EQ(f.Import(Page("<p class='n'><q>a <span class='s'><q>b</q></span></q> <q>c</q></p><p><q>d</q></p>"),
                     ".n { quotes: none } .s { quotes: auto }"),
            ImportStatus::kOk);
  EXPECT_EQ(f.Texts(), Strings({"a " + kLsquo + "b" + kRsquo + " c", kLdquo + "d" + kRdquo}));
  // A quotation with `display: none` generates nothing, and does not count
  // toward the depth.
  ASSERT_EQ(f.Import(Page("<p><q hidden=''>x</q>y<span class='g'> <q>z</q></span></p><p><q>w</q></p>"),
                     ".g { display: none }"),
            ImportStatus::kOk);
  EXPECT_EQ(f.Texts(), Strings({"y", kLdquo + "w" + kRdquo}));
  // A line end and a picture generate nothing, whatever the rules declare. A
  // hidden element inside a quotation does not close it.
  ASSERT_EQ(f.Import(Page("<p>a<br/>b<img alt='c'/></p><p><q>d<span class='g'>e</span></q></p>"),
                     "br::before, img::before { content: open-quote } br::after, img::after { content: close-quote } "
                     ".g { display: none }"),
            ImportStatus::kOk);
  EXPECT_EQ(f.Texts(), Strings({"a\\nb[c]", kLdquo + "d" + kRdquo}));
}

TEST(ChapterImport, IncludesAGeneratedMarkInADropCap) {
  ImportFixture f;
  ASSERT_EQ(f.Import(Page("<p class='f'><q>Quoted.</q></p>"), kCapitals), ImportStatus::kOk);
  EXPECT_EQ(f.Texts(), Strings({"{1/1/0/0/3000}" + kLdquo + "Q{0/0/0/0/1000}uoted." + kRdquo}));
  EXPECT_EQ(f.Dropped(0), 2U);
}

// ---- Omissions and failures.

TEST(ChapterImport, WritesNothingThatIsNotShown) {
  ImportFixture f;
  ASSERT_EQ(f.Import(Page("<p>Before <span class='gone'> hidden <br/><img alt='x'/></span> after.</p>"
                          "<p class='gone'>Nothing</p><p hidden=''>Nor this</p><script>var x;</script>"
                          "<pre><span class='gone'>   </span>shown</pre>"),
                     ".gone { display: none }"),
            ImportStatus::kOk);
  // The importer also leaves out the title in the head, and preserved white
  // space in hidden content.
  EXPECT_EQ(f.Texts(), Strings({"Before after.", "{0/0/3/0/1000}shown"}));
  EXPECT_EQ(f.chapter.characters, 18U);
}

// The declarations that hide an element's text and leave the element in the
// document.
constexpr std::array<std::string_view, 4> kHidingStyles = {"visibility: hidden", "visibility: collapse", "opacity: 0",
                                                           "font-size: 0"};

TEST(ChapterImport, WritesNoTextThatTheBooksStylesHide) {
  for (const std::string_view hiding : kHidingStyles) {
    ImportFixture f;
    // Some books put the page numbers of their printed edition inside
    // sentences. The page also has a hidden paragraph, and hidden text with
    // elements inside it.
    ASSERT_EQ(f.Import(Page("<p>It was <span class='gone' id='page12'>12</span>late, and the la<span "
                            "class='gone'>13</span>mp was lit.</p><p class='gone'>The end</p>"
                            "<div class='gone'>A <b>b</b><p>c <i>d</i></p>e</div><p>After.</p>"),
                       ".gone { " + std::string(hiding) + " }"),
              ImportStatus::kOk)
        << hiding;
    EXPECT_EQ(f.Texts(), Strings({"It was late, and the lamp was lit.", "After."})) << hiding;
    EXPECT_EQ(f.chapter.characters, 40U) << hiding;
    EXPECT_EQ(f.chapter.leftOut, 0U) << hiding;
  }
}

TEST(ChapterImport, CasesAndSpacesTextAsIfNoHiddenTextWereBesideIt) {
  for (const std::string_view hiding : kHidingStyles) {
    ImportFixture f;
    // A letter after a hidden letter can begin a word, and hidden white space
    // that is preserved is not at the start of the text after it.
    ASSERT_EQ(
        f.Import(Page("<p class='c'><i class='gone'>x</i>one t<i class='gone'>x</i>wo</p>"
                      "<p><span class='gone pre'>  </span>Three</p>"),
                 ".c { text-transform: capitalize } .pre { white-space: pre } .gone { " + std::string(hiding) + " }"),
        ImportStatus::kOk)
        << hiding;
    EXPECT_EQ(f.Texts(), Strings({"One Two", "Three"})) << hiding;
  }
}

TEST(ChapterImport, KeepsEveryIdOfHiddenTextWhereItStands) {
  // The table of contents, the list of pages, and the book's links can lead to
  // the ids of hidden text.
  for (const std::string_view hiding : kHidingStyles) {
    ImportFixture f;
    ASSERT_EQ(f.Import(Page("<p id='first'>One <span class='gone' id='page1'>1</span>two</p>"
                            "<h2 class='gone' id='chapter'>Two <i id='inside'>2</i></h2><p>Three</p>"
                            "<p><a class='gone' id='page2'>2</a>Four</p><p class='gone' id='last'>End</p>"),
                       ".gone { " + std::string(hiding) + " }"),
              ImportStatus::kOk)
        << hiding;
    EXPECT_EQ(f.Texts(), Strings({"One two", "Three", "Four"})) << hiding;
    EXPECT_EQ(f.anchors, Strings({"first 0 0", "page1 0 3", "chapter 1 0", "inside 1 0", "page2 2 0", "last 3 0"}))
        << hiding;
  }
}

TEST(ChapterImport, ShowsTextThatIsVisibleInsideAHiddenElement) {
  ImportFixture f;
  ASSERT_EQ(f.Import(Page("<div class='hidden'>a <b class='shown'>b</b> c<p>d</p><p class='shown'>e <i>f</i></p></div>"
                          "<div class='clear'>g <b class='shown'>h</b></div>"),
                     ".hidden { visibility: hidden } .shown { visibility: visible } .clear { opacity: 0 }"),
            ImportStatus::kOk);
  // An element with an opacity of 0 hides everything inside it, whatever the
  // elements inside declare.
  EXPECT_EQ(f.Texts(), Strings({"{1/0/0/0/1000}b", "e {2/0/0/0/1000}f"}));
}

TEST(ChapterImport, ShowsTextThatHasASizeOfItsOwnInsideTextOfSizeZero) {
  ImportFixture f;
  // If the container's size is zero, a block has the size of its first text,
  // and the sizes of the later text are relative to that.
  ASSERT_EQ(
      f.Import(Page("<div class='gone'>a <span class='px'>b</span> <span class='small'>c</span> d "
                    "<em class='em'>e</em></div><p>f</p>"),
               ".gone { font-size: 0 } .px { font-size: 20px } .small { font-size: 10px } .em { font-size: 2em }"),
      ImportStatus::kOk);
  EXPECT_EQ(f.Texts(), Strings({"b{0/0/0/0/500}c", "f"}));
  EXPECT_EQ(f.blocks.at(0).style.size, 1250U);
}

TEST(ChapterImport, WritesNoPictureLinkOrQuotationMarkOfAHiddenElement) {
  for (const std::string_view hiding : {"visibility: hidden", "opacity: 0"}) {
    ImportFixture f;
    const FakeChapters chapters = BookOfChapters();
    f.chapters = &chapters;
    ASSERT_EQ(f.Import(Page("<p>a <img class='gone' alt='b'/>c <a class='gone' href='#x'>d <img alt='e'/></a>f</p>"
                            "<div class='gone'><img alt='g'/></div><p><q class='gone'>h</q><q>i <q class='gone'>j <q "
                            "class='shown'>k</q></q></q></p>"),
                       ".gone { " + std::string(hiding) + " } .shown { visibility: visible }"),
              ImportStatus::kOk)
        << hiding;
    // A hidden quotation writes no marks, but counts toward the depth of the
    // quotations inside it.
    std::string quotation(kLdquo);
    quotation.append("i ");
    if (hiding != "opacity: 0") {
      quotation.append(kLsquo).append("k").append(kRsquo);
    }
    quotation.append(kRdquo);
    EXPECT_EQ(f.Texts(), Strings({"a c f", quotation})) << hiding;
    EXPECT_EQ(f.importer.LinksWritten(), 0U) << hiding;
    EXPECT_EQ(f.importer.PicturesWritten(), 0U) << hiding;
  }
  // As in a browser, a picture inside text of size zero shows. Some books
  // remove the gaps between pictures this way.
  ImportFixture f;
  ASSERT_EQ(f.Import(Page("<div style='font-size: 0'><img alt='a'/> <img alt='b'/></div>")), ImportStatus::kOk);
  EXPECT_EQ(f.Texts(), Strings({"[a][b]"}));
}

TEST(ChapterImport, WritesNothingOfADrawingButItsPictures) {
  ImportFixture f;
  ASSERT_EQ(f.Import(Page("<p>Before <svg><desc>What it shows</desc><text>A <tspan>label</tspan> <q>quoted</q></text>"
                          "<g><image alt='a'/></g></svg> after.</p><div><svg><path d='M 0 0 L 1 1'/></svg></div>"
                          "<div><svg>\n<image alt='b'/>\n</svg></div>"
                          "<pre><svg>   <text>as written</text><br/></svg>shown</pre>")),
            ImportStatus::kOk);
  // The importer leaves out the quotation marks of a `q` in a drawing, with its
  // text. A drawing that has only shapes writes nothing, and a drawing around a
  // cover writes only the picture. In a `pre`, the importer does not hold the
  // white space of a drawing for the next block.
  EXPECT_EQ(f.Texts(), Strings({"Before [a] after.", "[=b]", "{0/0/3/0/1000}shown"}));
  // Every drawing except the one around the cover counts as left out, because
  // it has text, a line end, or a rule, or has no picture.
  EXPECT_EQ(f.chapter.leftOut, 3U);
}

TEST(ChapterImport, PutsWhatADocumentWritesInsideARuleAfterIt) {
  ImportFixture f;
  ASSERT_EQ(f.Import(Page(
                "<p>Before</p><hr>Inside <b id='in'>a rule</b><br/><img alt='x'/> <pre>  y</pre></hr><p>After</p>")),
            ImportStatus::kOk);
  // In HTML, a rule is an empty element, so the parser moves what the document
  // has inside it to after it (epub/xml_repair.h).
  EXPECT_EQ(f.Texts(), Strings({"Before", "", "Inside {1/0/0/0/1000}a rule\\n", "[=x]", "{0/0/3/0/1000}  y", "After"}));
  EXPECT_EQ(f.blocks.at(1).kind, SegmentBlockKind::kRule);
  EXPECT_EQ(f.blocks.at(1).characters, 1U);
  EXPECT_EQ(f.anchors, Strings({"in 2 6"}));
}

TEST(ChapterImport, ImportsADocumentWithNothingInItAsAWholeChapterOfNoBlocks) {
  ImportFixture f;
  ASSERT_EQ(f.Import(Page(" <div> <p></p> </div> ")), ImportStatus::kOk);
  EXPECT_EQ(f.chapter.state, ChapterState::kWhole);
  EXPECT_EQ(f.chapter.blocks, 0U);
  EXPECT_EQ(f.chapter.characters, 0U);
  EXPECT_TRUE(f.blocks.empty());
}

TEST(ChapterImport, UsesTheSheetsTheDocumentLinksAndItsOwnStyle) {
  ImportFixture f;
  f.book.Put("text/more.css", "p { text-align: right }");
  ASSERT_EQ(f.Import("<html><head><link rel='stylesheet' href='book.css'/><link rel='stylesheet' href='more.css'/>"
                     "<style>i { font-weight: bold }</style></head><body><p>One <i>two</i></p></body></html>",
                     "p { text-indent: 2em }"),
            ImportStatus::kOk);
  EXPECT_EQ(f.blocks.at(0).style.align, 1);
  EXPECT_TRUE(f.blocks.at(0).style.indent == (StyleLength{.em = 128, .px = 0, .percent = 0}));
  EXPECT_EQ(f.Texts(), Strings({"One {3/1/0/0/1000}two"}));
  EXPECT_EQ(f.importer.Path(), kChapter);
}

TEST(ChapterImport, ImportsOneChapterAfterAnotherWithTheBooksSheetsReadOnce) {
  ImportFixture f;
  f.newBook = false;
  f.sheets.BeginBook();
  f.book.Put("text/second.xhtml", Page("<p>The second.</p>"));
  ASSERT_EQ(f.Import(Page("<p>The first.</p>"), "p { text-align: center }", 0), ImportStatus::kOk);
  const BundleChapter first = f.chapter;
  EXPECT_EQ(f.blocks.at(0).style.align, 2);
  const std::size_t opens = f.book.opens;
  ASSERT_EQ(f.ImportNamed("text/second.xhtml", 1), ImportStatus::kOk);
  EXPECT_EQ(f.Texts(), Strings({"The second."}));
  EXPECT_EQ(f.blocks.at(0).style.align, 2);
  EXPECT_EQ(f.book.opens - opens, 2U);  // The document twice. The importer does not read the sheet again.
  EXPECT_GT(f.chapter.segmentOffset, first.segmentOffset);

  // The bundle has both chapters.
  std::expected<BundleChapter, BundleStatus> read = f.bundle.ReadChapter(0);
  ASSERT_TRUE(read.has_value());
  EXPECT_EQ(read->state, ChapterState::kWhole);
  EXPECT_EQ(read->segmentOffset, first.segmentOffset);
  read = f.bundle.ReadChapter(1);
  ASSERT_TRUE(read.has_value());
  EXPECT_EQ(read->blocks, 1U);
  read = f.bundle.ReadChapter(2);
  ASSERT_TRUE(read.has_value());
  EXPECT_EQ(read->state, ChapterState::kNotImported);
}

TEST(ChapterImport, ReadsADocumentAgainToNumberAReversedListDownFromHowManyItemsItHas) {
  // The same page with the list's first number as its `start` needs no second
  // pass.
  const auto page = [](std::string_view start) {
    return Page(
        "<h1 id='top'>Title</h1><p>A <a href='#top'>link</a> and <img src='p.png' alt='a picture'/>.</p>"
        "<ol reversed=''" +
        std::string(start) + "><li id='three'>Three</li><li>Two</li><li>One</li></ol><p>After</p>");
  };
  ImportFixture once;
  ASSERT_EQ(once.Import(page(" start='3'")), ImportStatus::kOk);
  EXPECT_FALSE(once.importer.ReadAgain());
  ImportFixture twice;
  ASSERT_EQ(twice.Import(page("")), ImportStatus::kOk);
  EXPECT_TRUE(twice.importer.ReadAgain());

  ASSERT_EQ(twice.blocks.size(), 6U);
  EXPECT_EQ(twice.blocks[2].style.markerNumber, 3U);
  EXPECT_EQ(twice.blocks[3].style.markerNumber, 2U);
  EXPECT_EQ(twice.blocks[4].style.markerNumber, 1U);
  // The second pass writes the same chapter as a single pass: nothing of the
  // first pass remains, and nothing counts twice.
  EXPECT_EQ(twice.Texts(), once.Texts());
  EXPECT_EQ(twice.anchors, once.anchors);
  EXPECT_EQ(twice.anchors, Strings({"top 0 0", "three 2 0"}));
  for (std::size_t block = 0; block < twice.blocks.size(); ++block) {
    EXPECT_TRUE(twice.blocks[block].style == once.blocks[block].style) << "block " << block;
  }
  EXPECT_EQ(twice.chapter.segmentOffset, once.chapter.segmentOffset);
  EXPECT_EQ(twice.chapter.segmentBytes, once.chapter.segmentBytes);
  EXPECT_EQ(twice.chapter.characters, once.chapter.characters);
  EXPECT_EQ(twice.chapter.leftOut, 0U);
  EXPECT_EQ(twice.importer.LinksWritten(), 1U);
  EXPECT_EQ(twice.importer.PicturesWritten(), 1U);
  // The second pass adds steps.
  EXPECT_GT(twice.steps, once.steps);
}

TEST(ChapterImport, ReadsAgainADocumentThatStopsBeingXmlPartWayAndCutsItShortTheSame) {
  ImportFixture f;
  ASSERT_EQ(f.Import(Page("<ol reversed=''><li>a</li><li>b</li></ol><p>The second, <b>and  <i a='1' a='2'> no more")),
            ImportStatus::kOk);
  EXPECT_TRUE(f.importer.ReadAgain());
  EXPECT_EQ(f.chapter.state, ChapterState::kCutShort);
  EXPECT_EQ(f.chapter.reason, std::to_underlying(ImportReason::kNotXml));
  EXPECT_EQ(f.Texts(), Strings({"a", "b", "The second, {1/0/0/0/1000}and"}));
  ASSERT_EQ(f.blocks.size(), 3U);
  EXPECT_EQ(f.blocks[0].style.markerNumber, 2U);
  EXPECT_EQ(f.blocks[1].style.markerNumber, 1U);
}

TEST(ChapterImport, CutsShortADocumentThatStopsBeingXmlPartWay) {
  ImportFixture f;
  // The parser does not repair an attribute that is written twice.
  const std::string document = Page("<p id='a'>The first.</p><p>The second, <b>and  <i a='1' a='2'> no more");
  ASSERT_EQ(f.Import(document), ImportStatus::kOk);
  EXPECT_EQ(f.chapter.state, ChapterState::kCutShort);
  EXPECT_EQ(f.chapter.reason, std::to_underlying(ImportReason::kNotXml));
  EXPECT_EQ(f.importer.Reason(), ImportReason::kNotXml);
  // The importer keeps what came before the mistake, and ends the open block.
  EXPECT_EQ(f.Texts(), Strings({"The first.", "The second, {1/0/0/0/1000}and"}));
  EXPECT_EQ(f.anchors, Strings({"a 0 0"}));
}

TEST(ChapterImport, RepairsTheMistakesThatBooksCommonlyMakeAndImportsTheDocumentWhole) {
  ImportFixture f;
  // The mistakes: a tag closed out of order, an HTML name in a page that names
  // no DTD, an empty element without its slash, an "&" and a "<" that begin
  // nothing, and elements left open at the end.
  ASSERT_EQ(f.Import("<!DOCTYPE html><html><body><p>a <b>b <i>c</b> d</i> e</p>"
                     "<p>AT&T&nbsp;x<br>y < z</p><p>The end"),
            ImportStatus::kOk);
  EXPECT_EQ(f.chapter.state, ChapterState::kWhole);
  EXPECT_EQ(f.importer.Reason(), ImportReason::kNone);
  // The end tag of the bold also closes the italic.
  EXPECT_EQ(f.Texts(),
            Strings({"a {1/0/0/0/1000}b {3/0/0/0/1000}c{0/0/0/0/1000} d e", "AT&T\xC2\xA0x\\ny < z", "The end"}));
}

TEST(ChapterImport, KeepsTheTextAfterAnEmptyElementWithALongEndTagOrAnUnquotedValue) {
  ImportFixture f;
  const std::string document =
      Page("<p>before<br></br" + std::string(100, ' ') + ">after</p><p>A<span hidden=x/>B</p><p>last</p>");
  ASSERT_EQ(f.Import(document), ImportStatus::kOk);
  EXPECT_EQ(f.chapter.state, ChapterState::kWhole);
  EXPECT_EQ(f.Texts(), Strings({"before\\nafter", "AB", "last"}));
}

TEST(ChapterImport, CutsShortADocumentThatCannotBeReadToItsEnd) {
  ImportFixture f;
  const std::string document = Page("<p>The first.</p><p>The second.</p><p>The third.</p>");
  f.book.FailAfter(kChapter, document.find("<p>The third"));
  ASSERT_EQ(f.Import(document), ImportStatus::kOk);
  EXPECT_EQ(f.chapter.state, ChapterState::kCutShort);
  EXPECT_EQ(f.chapter.reason, std::to_underlying(ImportReason::kUnreadable));
  EXPECT_EQ(f.Texts(), Strings({"The first.", "The second."}));
}

TEST(ChapterImport, RefusesADocumentThatFailsBeforeItsFirstBlock) {
  {
    ImportFixture f;
    ASSERT_EQ(f.Import("This is not XML. <"), ImportStatus::kOk);
    EXPECT_EQ(f.chapter.state, ChapterState::kRefused);
    EXPECT_EQ(f.chapter.reason, std::to_underlying(ImportReason::kNotXml));
    EXPECT_EQ(f.chapter.blocks, 0U);
    EXPECT_EQ(f.chapter.segmentBytes, 0U);
    const std::expected<BundleChapter, BundleStatus> read = f.bundle.ReadChapter(0);
    ASSERT_TRUE(read.has_value());
    EXPECT_EQ(read->state, ChapterState::kRefused);
  }
  {
    ImportFixture f;
    ASSERT_EQ(f.ImportNamed("text/no-such-file.xhtml"), ImportStatus::kOk);
    EXPECT_EQ(f.chapter.state, ChapterState::kRefused);
    EXPECT_EQ(f.chapter.reason, std::to_underlying(ImportReason::kNoFile));
    EXPECT_EQ(f.importer.Reason(), ImportReason::kNoFile);
    // The next document does not have the reason of the previous one.
    ASSERT_EQ(f.Import(Page("<p>Text</p>")), ImportStatus::kOk);
    EXPECT_EQ(f.chapter.state, ChapterState::kWhole);
    EXPECT_EQ(f.chapter.reason, 0);
    EXPECT_EQ(f.importer.Reason(), ImportReason::kNone);
  }
  {
    ImportFixture f;
    const std::string document = Page("<p>Never reached.</p>");
    f.book.FailAfter(kChapter, document.find("<body>"));
    ASSERT_EQ(f.Import(document), ImportStatus::kOk);
    EXPECT_EQ(f.chapter.state, ChapterState::kRefused);
    EXPECT_EQ(f.chapter.reason, std::to_underlying(ImportReason::kUnreadable));
  }
}

TEST(ChapterImport, RecordsThatTheParserHadTooLittleMemoryForADocument) {
  ImportFixture f;
  // The element's name is longer than the parser's memory.
  ASSERT_EQ(f.Import(Page("<p>Before.</p><" + std::string(40000, 'x') + "/><p>After.</p>")), ImportStatus::kOk);
  EXPECT_EQ(f.chapter.state, ChapterState::kCutShort);
  EXPECT_EQ(f.chapter.reason, std::to_underlying(ImportReason::kNoMemory));
  EXPECT_EQ(f.Texts(), Strings({"Before."}));
}

TEST(ChapterImport, CountsWhatWasLeftOutForBeingTooDeep) {
  ImportFixture f;
  std::string deep;
  for (std::size_t depth = 0; depth < ChapterImporter::kLevels + 3; ++depth) {
    deep += "<span>";
  }
  deep += "deep";
  for (std::size_t depth = 0; depth < ChapterImporter::kLevels + 3; ++depth) {
    deep += "</span>";
  }
  ASSERT_EQ(f.Import(Page("<p>" + deep + "</p>")), ImportStatus::kOk);
  EXPECT_EQ(f.Texts(), Strings({"deep"}));
  EXPECT_EQ(f.importer.Blocks().Styles().LeftOut(bn::epub::StyleLeftOut::kTooDeep), 6U);
  EXPECT_EQ(f.importer.CascadeTooDeep(), 0U);
  EXPECT_EQ(f.chapter.leftOut, 6U);

  // With enough rules whose selectors test an element's ancestors, the cascade
  // keeps fewer open elements than the document has. The chapter also counts
  // those that the cascade does not keep.
  std::string sheet;
  for (int rule = 0; rule < 250; ++rule) {
    sheet += ".a" + std::to_string(rule) + " .c" + std::to_string(rule) + " { margin: 0 } ";
  }
  ASSERT_EQ(f.Import(Page("<p>" + deep + "</p>"), sheet), ImportStatus::kOk);
  EXPECT_GT(f.importer.CascadeTooDeep(), 0U);
  EXPECT_EQ(f.chapter.leftOut, 6U + f.importer.CascadeTooDeep());
}

TEST(ChapterImport, CountsALanguageThereWasNoRoomFor) {
  ImportFixture f;
  std::string body;
  for (int language = 0; language < 20; ++language) {
    body += "<p xml:lang='x" + std::to_string(language) + "'>Text.</p>";
  }
  ASSERT_EQ(f.Import(Page(body, " lang='en'")), ImportStatus::kOk);
  // The StyleStack has room for the book's language and fourteen more.
  EXPECT_EQ(f.languages.size(), 14U);
  EXPECT_EQ(f.importer.Blocks().Styles().LeftOut(bn::epub::StyleLeftOut::kLanguage), 6U);
  EXPECT_EQ(f.chapter.leftOut, 6U);
}

TEST(ChapterImport, BeginsAfreshAfterAnImportThatFailedPartWay) {
  // The importer holds something of every kind wherever the import of this
  // document stops: a space that waits, held white space, text with its own
  // style and language, and a block that may begin with a drop cap.
  std::string body;
  for (int i = 0; i < 300; ++i) {
    body += "<p xml:lang='fr' id='p" + std::to_string(i) +
            "'><b>gras</b> et <i>italique </i></p><pre>   <b>x  </b>  </pre>"
            "<p class='f'>&ldquo;<a id='a" +
            std::to_string(i) + "'/></p><p><span class='d'>T</span>exte &nosuch; </p>";
  }
  const std::string second = Page(
      "<p>Plain <i xml:lang='de'>kursiv</i> </p><pre>  as written</pre>"
      "<p class='f'>Capital.</p><p id='z'>End</p>");
  ImportFixture clean;
  ASSERT_EQ(clean.Import(second, kCapitals), ImportStatus::kOk);

  for (const int failing : {2, 3, 5, 7, 11, 13}) {
    ImportFixture f;
    f.book.Put(kChapter, Page(body));
    f.book.Put("text/book.css", kCapitals);
    FakeDocument document(f.book, kChapter);
    const std::size_t before = f.storage.written.size();
    ASSERT_EQ(f.importer.Begin(document, f.sheets, f.xml, f.file, f.bundle.DataEnd(), "en", nullptr, nullptr, nullptr),
              ImportStatus::kOk);
    for (bool more = true; more;) {
      if (f.storage.written.size() - before == static_cast<std::size_t>(failing)) {
        f.storage.failWrites = StorageStatus::kFailed;
      }
      more = f.importer.Step();
    }
    ASSERT_EQ(f.importer.Status(), ImportStatus::kStoreFailed) << failing;

    // Uses the same importer, after the test makes storage work again and opens
    // the bundle's file again.
    f.storage.failWrites = StorageStatus::kOk;
    ASSERT_EQ(f.file.Reopen(f.storage, kBundle), StorageStatus::kOk);
    ASSERT_EQ(f.Import(second, kCapitals), ImportStatus::kOk) << failing;
    EXPECT_EQ(f.Texts(), clean.Texts()) << failing;
    EXPECT_EQ(f.anchors, clean.anchors) << failing;
    EXPECT_EQ(f.languages, clean.languages) << failing;
    EXPECT_EQ(f.chapter.leftOut, clean.chapter.leftOut) << failing;
    EXPECT_EQ(f.importer.Dropped(), clean.importer.Dropped()) << failing;
    EXPECT_EQ(f.importer.LeftOut(ImportLeftOut::kEntity), 0U) << failing;
    for (std::size_t block = 0; block < f.blocks.size() && block < clean.blocks.size(); ++block) {
      EXPECT_TRUE(f.blocks[block].style == clean.blocks[block].style) << failing << " " << block;
      EXPECT_EQ(f.blocks[block].source, clean.blocks[block].source) << failing << " " << block;
    }
  }
}

// Imports a document once for each write of its chapter, with storage that
// fails at that write.
void FailAtEveryWrite(const std::string& document, std::uint32_t blocks) {
  ImportFixture sound;
  ASSERT_EQ(sound.Import(document), ImportStatus::kOk);
  EXPECT_EQ(sound.chapter.blocks, blocks);

  // The writes are those of the blocks, and then those of the index, the ids,
  // and the directory.
  const int all = static_cast<int>(sound.importWrites);
  ASSERT_GT(all, 4);
  for (int failing = 0; failing < all; ++failing) {
    ImportFixture f;
    const std::size_t before = f.storage.written.size();
    f.book.Put(kChapter, document);
    f.book.Put("text/book.css", "");
    FakeDocument source(f.book, kChapter);
    ASSERT_EQ(f.importer.Begin(source, f.sheets, f.xml, f.file, f.bundle.DataEnd(), "en", nullptr, nullptr, nullptr),
              ImportStatus::kOk);
    bool more = true;
    while (more) {
      if (f.storage.written.size() - before == static_cast<std::size_t>(failing)) {
        f.storage.failWrites = StorageStatus::kFailed;
      }
      more = f.importer.Step();
    }
    EXPECT_EQ(f.importer.Status(), ImportStatus::kStoreFailed) << failing;
    EXPECT_FALSE(f.importer.Step());
  }
}

TEST(ChapterImport, ReportsAStorageFailure) {
  // A chapter of many pages of blocks.
  std::string paragraphs;
  for (int i = 0; i < 400; ++i) {
    paragraphs += "<p>A paragraph of the chapter, long enough that a few make a page.</p>";
  }
  FailAtEveryWrite(Page(paragraphs), 400);
  // The blocks of this chapter are smaller than its index and its ids, which
  // the importer writes after the blocks end.
  std::string shortOnes;
  for (int i = 0; i < 255; ++i) {
    shortOnes += "<p id='a-paragraph-of-the-chapter-" + std::to_string(i) + "'>x</p>";
  }
  FailAtEveryWrite(Page(shortOnes), 255);
}

TEST(ChapterImport, RefusesADocumentThatOpensOnceAndNotAgain) {
  ImportFixture f;
  f.book.Put(kChapter, Page("<p>Text</p>"));
  f.book.Put("text/book.css", "");
  FakeDocument document(f.book, kChapter);
  document.failsAtOpen = 2;
  ASSERT_EQ(f.importer.Begin(document, f.sheets, f.xml, f.file, f.bundle.DataEnd(), "en", nullptr, nullptr, nullptr),
            ImportStatus::kOk);
  while (f.importer.Step()) {
  }
  EXPECT_EQ(f.importer.Status(), ImportStatus::kOk);
  EXPECT_EQ(f.importer.Chapter().state, ChapterState::kRefused);
  EXPECT_EQ(f.importer.Reason(), ImportReason::kNoFile);
  EXPECT_EQ(document.opens, 2);
}

TEST(ChapterImport, ReportsMisuseForAnOffsetWhereNoSegmentCanBegin) {
  ImportFixture f;
  f.book.Put(kChapter, Page("<p>Text</p>"));
  f.book.Put("text/book.css", "");
  FakeDocument document(f.book, kChapter);
  // The offset is not a multiple of the sector size.
  ASSERT_EQ(
      f.importer.Begin(document, f.sheets, f.xml, f.file, f.bundle.DataEnd() + 7, "en", nullptr, nullptr, nullptr),
      ImportStatus::kOk);
  const std::size_t written = f.storage.written.size();
  while (f.importer.Step()) {
  }
  EXPECT_EQ(f.importer.Status(), ImportStatus::kMisused);
  EXPECT_EQ(f.storage.written.size(), written);
}

TEST(ChapterImport, RejectsMemoryOfTheWrongSizeAtBegin) {
  ImportFixture f;
  alignas(4) std::array<std::uint8_t, ChapterImporter::kWorkBytes - 4> small{};
  ChapterImporter importer(f.rules, small);
  f.book.Put(kChapter, Page("<p>Text</p>"));
  FakeDocument document(f.book, kChapter);
  EXPECT_EQ(importer.Begin(document, f.sheets, f.xml, f.file, f.bundle.DataEnd(), "en", nullptr, nullptr, nullptr),
            ImportStatus::kMisused);
  EXPECT_FALSE(importer.Step());
  EXPECT_EQ(importer.Status(), ImportStatus::kMisused);
  EXPECT_EQ(document.opens, 0);
}

TEST(ChapterImport, DoesNothingAtAStepBeforeItHasBegun) {
  ImportFixture f;
  const std::size_t written = f.storage.written.size();
  EXPECT_FALSE(f.importer.Step());
  EXPECT_EQ(f.importer.Status(), ImportStatus::kMisused);
  EXPECT_EQ(f.storage.written.size(), written);
  EXPECT_EQ(f.book.opens, 0U);
}

TEST(ChapterImport, WritesNoMorePerStepThanItsStatedBoundForTheDensestBlocks) {
  // The blocks are as close together as a document can have them, and each has
  // the longest record that the sheet can produce.
  std::string body = "<div class='all'>";
  for (int i = 0; i < 3000; ++i) {
    body += "<hr/>a";
  }
  body += "</div>";
  ImportFixture f;
  ASSERT_EQ(f.Import(Page(body),
                     ".all { text-align: right; direction: rtl; font-size: 3em; line-height: 2em; text-indent: 1em;"
                     " margin: 1em 2em; padding: 0 1em; page-break-inside: avoid; float: left; width: 50%;"
                     " font-style: italic } hr { margin: 1em auto; width: 50%; page-break-before: always }"),
            ImportStatus::kOk);
  EXPECT_EQ(f.chapter.blocks, 6000U);
  // The fixture checked every step against kMostPagesPerStep. Because the
  // parser reports at most kMostTagsPerStep tags in a step, this document
  // writes far fewer pages than that, but more than one in some step.
  EXPECT_GE(f.mostPages, 2U);
  EXPECT_LE(f.mostPages, ChapterImporter::kMostPagesPerStep);
  EXPECT_LE(f.mostRead, ChapterImporter::kMostBytesPerStep);
}

// Returns the importer's records in the trace, in order: the ID and the number
// of each. Leaves out the records of the sheet finder and of the bundle's
// commit.
std::vector<std::pair<bn::core::SpanId, std::uint32_t>> ImportRecords(bn::test::TraceFixture<1024>& trace) {
  std::array<bn::core::TraceRecord, 1024> records{};
  const std::size_t count = trace.tracer.Drain(records);
  EXPECT_EQ(trace.tracer.DroppedCount(), 0U);
  std::vector<std::pair<bn::core::SpanId, std::uint32_t>> out;
  for (std::size_t i = 0; i < count; ++i) {
    const auto id = std::to_underlying(records[i].id);
    if (id >= std::to_underlying(bn::epub::kSpanImportChapter) &&
        id <= std::to_underlying(bn::epub::kSpanImportFinish)) {
      EXPECT_EQ(records[i].kind, bn::core::TraceKind::kSpan);
      out.emplace_back(records[i].id, records[i].arg);
    }
  }
  return out;
}

TEST(ChapterImport, TracesEachStepByWhatItDidAndTheWholeChapter) {
  bn::test::TraceFixture<1024> trace;
  ImportFixture f;
  // The document has enough paragraphs for several pieces.
  std::string body;
  for (int i = 0; i < 40; ++i) {
    body += "<p>A paragraph of the chapter, long enough that the document is read in several pieces.</p>";
  }
  ASSERT_EQ(f.Import(Page(body)), ImportStatus::kOk);
  ASSERT_EQ(f.chapter.blocks, 40U);
  const auto records = ImportRecords(trace);
  // Each step has a span, and the chapter's span comes after the last.
  ASSERT_EQ(records.size(), f.steps + 1);
  EXPECT_EQ(records.back(), std::make_pair(bn::epub::kSpanImportChapter, std::uint32_t{40}));
  // The steps come in the order of an import, and the steps that read the
  // document wrote all the blocks.
  const std::array<bn::core::SpanId, 6> order = {bn::epub::kSpanImportSheets, bn::epub::kSpanImportOpen,
                                                 bn::epub::kSpanImportPiece,  bn::epub::kSpanImportEndBlocks,
                                                 bn::epub::kSpanImportSizes,  bn::epub::kSpanImportFinish};
  std::size_t at = 0;
  std::map<bn::core::SpanId, std::size_t> steps;
  std::uint32_t blocks = 0;
  for (std::size_t i = 0; i + 1 < records.size(); ++i) {
    const auto [id, number] = records[i];
    while (at < order.size() && order[at] != id) {
      ++at;
    }
    ASSERT_LT(at, order.size()) << "step " << i << " is out of order";
    ++steps[id];
    if (id == bn::epub::kSpanImportPiece) {
      blocks += number;
    } else {
      EXPECT_EQ(number, 0U) << "step " << i;
    }
  }
  EXPECT_EQ(blocks, 40U);
  EXPECT_EQ(steps[bn::epub::kSpanImportOpen], 1U);
  EXPECT_GT(steps[bn::epub::kSpanImportPiece], 3U);
  EXPECT_GE(steps[bn::epub::kSpanImportFinish], 1U);

  // The span of a refused chapter also ends, with no blocks.
  ASSERT_EQ(f.Import("This is not XML. <"), ImportStatus::kOk);
  ASSERT_EQ(f.chapter.state, ChapterState::kRefused);
  const auto refused = ImportRecords(trace);
  ASSERT_EQ(refused.size(), f.steps + 1);
  EXPECT_EQ(refused.back(), std::make_pair(bn::epub::kSpanImportChapter, std::uint32_t{0}));
}

TEST(ChapterImport, HandlesNoMoreTagsInAStepThanItsStatedBound) {
  // One piece of the document holds about 128 of these paragraphs, which have
  // one character and two tags each. A step handles at most one tag more than
  // the bound. It therefore finishes at most half as many paragraphs as that,
  // and one that began in the previous step.
  bn::test::TraceFixture<1024> trace;
  ImportFixture f;
  std::string body;
  for (int i = 0; i < 1'000; ++i) {
    body += "<p>a</p>";
  }
  ASSERT_EQ(f.Import(Page(body)), ImportStatus::kOk);
  ASSERT_EQ(f.chapter.blocks, 1'000U);
  constexpr std::uint32_t kMostBlocks = ((ChapterImporter::kMostTagsPerStep + 1) / 2) + 1;
  std::uint32_t most = 0;
  std::uint32_t blocks = 0;
  for (const auto& [id, number] : ImportRecords(trace)) {
    if (id == bn::epub::kSpanImportPiece) {
      most = std::max(most, number);
      blocks += number;
    }
  }
  EXPECT_EQ(blocks, 1'000U);
  EXPECT_LE(most, kMostBlocks);
  // The steps are as large as the bound allows, so the test would notice a
  // larger one.
  EXPECT_GE(most, kMostBlocks - 1);
}

TEST(ChapterImport, WritesNoMorePerStepThanItsStatedBoundAfterADeclarationLongerThanAPiece) {
  // The parser holds a doctype whole until it ends, and this one is longer than
  // several pieces. Blocks follow it, as close together as a document can have
  // them. However much of the document arrives with the doctype's end, the
  // parser reports no more blocks to a step than one piece holds.
  std::string page = "<!DOCTYPE html PUBLIC '-//W3C//DTD XHTML 1.1//EN' '";
  page.append(6'000, 'x');
  page += "'><html><head><title>A title</title><link rel='stylesheet' href='book.css'/></head><body><div class='all'>";
  for (int i = 0; i < 3'000; ++i) {
    page += "<hr/>a";
  }
  page += "</div></body></html>";
  ImportFixture f;
  ASSERT_EQ(f.Import(page,
                     ".all { text-align: right; direction: rtl; font-size: 3em; line-height: 2em; text-indent: 1em;"
                     " margin: 1em 2em; padding: 0 1em; page-break-inside: avoid; float: left; width: 50%;"
                     " font-style: italic } hr { margin: 1em auto; width: 50%; page-break-before: always }"),
            ImportStatus::kOk);
  EXPECT_EQ(f.chapter.blocks, 6000U);
  EXPECT_LE(f.mostPages, ChapterImporter::kMostPagesPerStep);
  EXPECT_LE(f.mostRead, ChapterImporter::kMostBytesPerStep);
}

TEST(ChapterImport, LimitsTheTagsInEachStepAndResumesThePieceAtTheNextStep) {
  // One piece of the document holds about 128 of these paragraphs, which have
  // two tags each.
  std::string body;
  for (int i = 0; i < 1'000; ++i) {
    body += "<p>a</p>";
  }
  const std::string page = Page(body);
  ImportFixture f;
  ASSERT_EQ(f.Import(page), ImportStatus::kOk);
  EXPECT_EQ(f.chapter.blocks, 1'000U);
  // Each step receives at most kMostTagsPerStep + 1 tags. It reads from the
  // book only to start a piece, or to find the style sheets in the head.
  EXPECT_GE(f.steps, 2'000U / (ChapterImporter::kMostTagsPerStep + 1));
  EXPECT_LE(f.readingSteps, (page.size() / XmlParser::kChunkBytes) + 4);
  EXPECT_EQ(f.Texts(), Strings(1'000, "a"));
}

// Returns a page whose document type declares three long attributes for every
// `p`: `a:t`, `b:t`, and `c:t`. Only the last ends with the text that
// LongSearches() looks for.
std::string PageOfLongAttributes(std::string_view body) {
  const std::string as(900, 'a');
  std::string page = "<!DOCTYPE html [<!ATTLIST p a:t CDATA '";
  page += as + "' b:t CDATA '";
  page += as + "' c:t CDATA '";
  page += as + "b'>]><html><head><title>A title</title><link rel='stylesheet' href='book.css'/></head><body>";
  page += body;
  page += "</body></html>";
  return page;
}

// Returns rules that each look for 100 a's and `ending`, eight times, in every
// attribute named `t`, with any prefix.
std::string LongSearches(int rules, std::string_view ending, std::string_view declarations) {
  std::string sheet;
  for (int rule = 0; rule < rules; ++rule) {
    for (int test = 0; test < 8; ++test) {
      sheet += "[*|t*=";
      sheet += std::string(100, 'a');
      sheet += ending;
      sheet += ']';
    }
    sheet += " { ";
    sheet += declarations;
    sheet += " }\n";
  }
  return sheet;
}

TEST(ChapterImport, EndsAStepOnceTheCascadeHasDoneTheWorkOfOne) {
  // Each of the nested `div` elements has a paragraph. Without the limit on the
  // cascade's work, a step could begin several paragraphs. Each is more work for
  // the cascade than kCascadeWorkPerStep.
  std::string body;
  for (int i = 0; i < 24; ++i) {
    body += "<div><p>a</p>";
  }
  for (int i = 0; i < 24; ++i) {
    body += "</div>";
  }
  constexpr int kRules = 20;
  ImportFixture f;
  ASSERT_EQ(f.Import(PageOfLongAttributes(body), LongSearches(kRules, "b", "margin-top: 1em")), ImportStatus::kOk);
  ASSERT_EQ(f.chapter.state, ChapterState::kWhole);
  EXPECT_EQ(f.Texts(), Strings(24, "a"));
  EXPECT_EQ(f.rules.LeftOutForRoom(), 0U);
  EXPECT_GT(f.importer.MostCascadeWork(), ChapterImporter::kCascadeWorkPerStep);
  EXPECT_EQ(f.importer.CascadeTooManyTests(), 0U);
  EXPECT_EQ(f.chapter.leftOut, 0U);
  // The header states this bound: the budget of a step, and the most that one
  // of these elements can cost.
  const std::size_t bytes = 1 + (3 * (3 + 901));
  EXPECT_LT(f.mostWork, ChapterImporter::kCascadeWorkPerStep +
                            bn::epub::CssCascade::MostWorkFor(f.rules.Names(), f.rules.Nodes(), f.rules.Selectors(), 3,
                                                              bytes, ChapterImporter::kLevels));
  // Each paragraph therefore ends a step.
  EXPECT_GE(f.steps, 24U);
  EXPECT_LT(f.mostWork, f.importer.MostCascadeWork() * 2);
}

TEST(ChapterImport, EndsAStepInTheMiddleOfABatchOnceTheCascadeHasDoneTheWorkOfOne) {
  // The attributes are in the tags here, and one piece of the document holds
  // several paragraphs. The parser keeps them all before the importer handles
  // the first, and the importer still handles one in each step.
  std::string body;
  for (int i = 0; i < 24; ++i) {
    body += "<div><p t='" + std::string(150, 'a') + "b'>a</p></div>";
  }
  const std::string page = Page(body);
  ImportFixture plain;
  ASSERT_EQ(plain.Import(page, "p { margin-top: 1em }"), ImportStatus::kOk);
  ASSERT_EQ(plain.Texts(), Strings(24, "a"));
  const std::string sheet = LongSearches(30, "b", "margin-top: 1em");
  ImportFixture f;
  ASSERT_EQ(f.Import(page, sheet), ImportStatus::kOk);
  EXPECT_EQ(f.importer.CascadeTooManyTests(), 0U);
  EXPECT_GT(f.importer.MostCascadeWork(), ChapterImporter::kCascadeWorkPerStep);
  // Each paragraph ends a step, so a step does the work of one paragraph, and a
  // little more for the `div` elements beside it.
  EXPECT_LT(f.mostWork, f.importer.MostCascadeWork() * 11 / 10);
  EXPECT_GE(f.steps, plain.steps + 12);
  // The steps that finish a batch read nothing from the book.
  EXPECT_LE(f.readingSteps, plain.readingSteps + (sheet.size() / bn::epub::CssReader::kChunkBytes) + 1);
  EXPECT_EQ(f.Texts(), plain.Texts());
  EXPECT_TRUE(f.storage.Contents(kBundle) == plain.storage.Contents(kBundle));
}

TEST(ChapterImport, CountsTheElementsWhoseAttributesItsRulesTestTooMuch) {
  // The rules search the attributes of two paragraphs for more work than the
  // cascade allows for one element. The rule for all paragraphs still applies.
  ImportFixture f;
  ASSERT_EQ(f.Import(PageOfLongAttributes("<p>One</p><div>Two</div><p>Three</p>"),
                     "p { text-indent: 1em } " + LongSearches(200, "b", "margin-top: 1em")),
            ImportStatus::kOk);
  EXPECT_EQ(f.chapter.state, ChapterState::kWhole);
  EXPECT_EQ(f.Texts(), Strings({"One", "Two", "Three"}));
  EXPECT_EQ(f.rules.LeftOutForRoom(), 0U);
  EXPECT_EQ(f.importer.CascadeTooManyTests(), 2U);
  EXPECT_EQ(f.chapter.leftOut, 2U);
  EXPECT_EQ(f.blocks.at(0).style.indent.em, 64);
  EXPECT_EQ(f.blocks.at(1).style.indent.em, 0);
  EXPECT_EQ(f.blocks.at(2).style.indent.em, 64);
  // The sheet has ten times the rules of
  // EndsAStepOnceTheCascadeHasDoneTheWorkOfOne. A step still does less than
  // twice kMostTestWork, because no book's rules can raise that limit.
  EXPECT_LT(f.mostWork, ChapterImporter::kCascadeWorkPerStep + (bn::epub::CssCascade::kMostTestWork * 11 / 10));

  // The count starts again for the next chapter.
  ASSERT_EQ(f.Import(Page("<p>One</p>")), ImportStatus::kOk);
  EXPECT_EQ(f.importer.CascadeTooManyTests(), 0U);
  EXPECT_EQ(f.chapter.leftOut, 0U);
}

TEST(ChapterImport, ImportsTheSameChapterWhereTheCascadesWorkEndsItsSteps) {
  // The document has blocks, links, held first letters, a list that needs a
  // second pass, and white space that crosses elements. The second import adds
  // searches that find nothing, so that each paragraph costs the cascade a
  // step's work.
  std::string body;
  for (int i = 0; i < 6; ++i) {
    body +=
        "<p class='f' id='one'>Text,  <b> and <i>more</i> </b> of <a href='#one'>it</a>.<br/></p><p/>"
        "<ol reversed='reversed'><li><p>One</p></li><li/><li><p>Two <q>of</q></p></li></ol>"
        "<p><span class='d'>T</span>he end.</p><hr/><table><tr><td><p>In a cell</p></td></tr></table>";
  }
  const std::string document = PageOfLongAttributes(body);
  const std::string sheet =
      ".f::first-letter { float: left; font-size: 3em } .d { float: left } p { text-indent: 1em }";
  ImportFixture plain;
  ASSERT_EQ(plain.Import(document, sheet), ImportStatus::kOk);
  ASSERT_EQ(plain.chapter.state, ChapterState::kWhole);
  ASSERT_TRUE(plain.importer.ReadAgain());
  EXPECT_LT(plain.mostWork, ChapterImporter::kCascadeWorkPerStep);
  ImportFixture slow;
  ASSERT_EQ(slow.Import(document, LongSearches(40, "c", "margin-top: 1em") + sheet), ImportStatus::kOk);
  EXPECT_GT(slow.mostWork, ChapterImporter::kCascadeWorkPerStep);
  // Each of the 36 paragraphs ends a step, on both passes.
  EXPECT_GT(slow.steps, plain.steps + 36);
  EXPECT_EQ(slow.Texts(), plain.Texts());
  EXPECT_EQ(slow.chapter.segmentBytes, plain.chapter.segmentBytes);
  EXPECT_TRUE(slow.storage.Contents(kBundle) == plain.storage.Contents(kBundle));
}

// ---- Paragraphs longer than a block.

constexpr std::uint32_t kMost = bn::epub::kSegmentMostBlockCharacters;

// Checks that the `count` blocks from `from` are one paragraph, and returns
// their texts:
// - No block is longer than the limit.
// - Each block but the last records that the next block continues it, and ends
//   at most kCarryNear characters before the limit.
// - Each block after the first records that it continues the previous one, and
//   has nothing that only a paragraph's first block has.
Strings CarriedOn(const ImportFixture& f, std::size_t from, std::size_t count) {
  Strings texts;
  for (std::size_t i = from; i < from + count; ++i) {
    const GotBlock& block = f.blocks.at(i);
    const bool carries = Has(block.style.breaking, bn::epub::kBreakCarriesOn);
    EXPECT_LE(block.characters, kMost) << "block " << i;
    EXPECT_EQ(block.carriedOn, i + 1 < from + count) << "block " << i;
    EXPECT_EQ(carries, i > from) << "block " << i;
    if (block.carriedOn) {
      EXPECT_GE(block.characters + ChapterImporter::kCarryNear, kMost) << "block " << i;
    }
    if (carries) {
      EXPECT_FALSE(Has(block.style.has, bn::epub::kBlockSpaceBefore) || Has(block.style.has, bn::epub::kBlockMarker))
          << "block " << i;
      EXPECT_TRUE(Has(block.style.has, bn::epub::kBlockIndent) && block.style.indent.IsZero() &&
                  !Has(block.style.fromBook, bn::epub::kBlockIndent))
          << "block " << i;
      EXPECT_FALSE(Has(block.style.breaking, bn::epub::kBreakPageBefore) ||
                   Has(block.style.breaking, bn::epub::kBreakDropped))
          << "block " << i;
    }
    texts.push_back(block.items);
  }
  return texts;
}

std::string Joined(const Strings& texts, std::string_view between) {
  std::string joined;
  for (std::size_t i = 0; i < texts.size(); ++i) {
    joined += (i == 0 ? "" : std::string(between)) + texts[i];
  }
  return joined;
}

TEST(ChapterImport, MarksOnlyTheFirstBlockOfEachNoteEvenWhenAParagraphIsSplit) {
  ImportFixture f;
  const std::string text = Repeated("One sentence. ", std::size_t{2} * kMost);
  ASSERT_EQ(f.Import(Page("<aside role='doc-footnote'><p>" + text +
                          "</p><p id='continued'>More.</p></aside>"
                          "<aside role='doc-footnote'><p>Another.</p></aside>")),
            ImportStatus::kOk);
  ASSERT_GT(f.blocks.size(), 3U);
  const std::size_t parts = f.blocks.size() - 2;
  CarriedOn(f, 0, parts);
  for (std::size_t i = 0; i < f.blocks.size(); ++i) {
    EXPECT_TRUE(Has(f.blocks[i].style.breaking, bn::epub::kBreakNote)) << i;
    EXPECT_EQ(Has(f.blocks[i].style.breaking, bn::epub::kBreakNoteStart), i == 0 || i == parts + 1) << i;
  }
}

TEST(ChapterImport, CutsALongParagraphAfterASentenceEndNearTheLimit) {
  // The sentences have 24 bytes each. Within kCarryNear of the limit, the
  // importer cuts after the first full stop and drops the space after it, so
  // each later block begins with a sentence.
  const std::string text = Repeated("The words go on and on. ", 30000);
  ImportFixture f;
  const std::string page = Page("<p>" + text + "</p><p>After.</p>");
  ASSERT_EQ(f.Import(page), ImportStatus::kOk);
  ASSERT_GT(f.blocks.size(), 4U);
  const std::size_t parts = f.blocks.size() - 1;
  const Strings texts = CarriedOn(f, 0, parts);
  for (std::size_t i = 0; i + 1 < parts; ++i) {
    EXPECT_EQ(texts[i].back(), '.') << "block " << i;
    EXPECT_EQ(texts[i + 1].substr(0, 4), "The ") << "block " << i + 1;
    EXPECT_LE(f.blocks[i].characters, kMost - ChapterImporter::kCarryNear + 24) << "block " << i;
  }
  EXPECT_EQ(Joined(texts, " "), text.substr(0, text.size() - 1));
  EXPECT_EQ(f.importer.CarriedOn(), parts - 1);
  // Each block begins where the paragraph does, at the last tag before its
  // first text.
  for (std::size_t i = 0; i < parts; ++i) {
    EXPECT_EQ(f.blocks[i].source, page.find("<p>")) << "block " << i;
  }
  EXPECT_EQ(f.blocks.back().items, "After.");
  EXPECT_FALSE(f.blocks.back().carriedOn);
  EXPECT_FALSE(Has(f.blocks.back().style.breaking, bn::epub::kBreakCarriesOn));
}

TEST(ChapterImport, CutsALongParagraphAtASpaceWhereNoSentenceEnds) {
  // Without a full stop, the importer cuts at the first space within kCarrySoon
  // of the limit, and drops the space. It cuts preserved text after a space,
  // which it keeps, and each block of that text begins with its style item
  // again.
  const std::string text = Repeated("words and more words \xE2\x80\x94 ", 30000);
  ImportFixture f;
  ASSERT_EQ(f.Import(Page("<p>" + text + "</p><pre>" + text + "</pre>")), ImportStatus::kOk);
  std::size_t paragraph = 0;
  while (paragraph < f.blocks.size() && !Has(f.blocks[paragraph].style.breaking, bn::epub::kBreakSpaceAsWritten)) {
    ++paragraph;
  }
  ASSERT_GT(paragraph, 3U);
  const Strings words = CarriedOn(f, 0, paragraph);
  for (std::size_t i = 0; i + 1 < paragraph; ++i) {
    EXPECT_GE(f.blocks[i].characters + ChapterImporter::kCarrySoon, kMost) << "block " << i;
    EXPECT_NE(words[i].back(), ' ') << "block " << i;
  }
  EXPECT_EQ(Joined(words, " "), text.substr(0, text.size() - 1));

  Strings written = CarriedOn(f, paragraph, f.blocks.size() - paragraph);
  for (std::string& part : written) {
    const std::string style = "{0/0/3/0/1000}";
    EXPECT_EQ(part.substr(0, style.size()), style);
    part.erase(0, style.size());
  }
  for (std::size_t i = 0; i + 1 < written.size(); ++i) {
    EXPECT_EQ(written[i].back(), ' ') << "block " << paragraph + i;
  }
  EXPECT_EQ(Joined(written, ""), text);
}

TEST(ChapterImport, CutsChineseTextAfterAFullStopAndAnyClosingMarks) {
  // The text has no spaces. The importer cuts after a Chinese full stop and any
  // closing quotation mark after it, and drops nothing.
  std::string text;
  for (int sentence = 0; text.size() < 40000; ++sentence) {
    text +=
        "\xE5\xAF\xB6\xE7\x8E\x89\xE9\x81\x93\xEF\xBC\x8C\xE3\x80\x8C\xE4\xBD\xA0\xE5\xA5\xBD"
        "\xE3\x80\x82";                               // 寶玉道，「你好。
    text += sentence % 2 == 0 ? "\xE3\x80\x8D" : "";  // 」
  }
  ImportFixture f;
  ASSERT_EQ(f.Import(Page("<p>" + text + "</p>")), ImportStatus::kOk);
  ASSERT_GT(f.blocks.size(), 4U);
  const Strings texts = CarriedOn(f, 0, f.blocks.size());
  for (std::size_t i = 0; i + 1 < texts.size(); ++i) {
    const std::string& part = texts[i];
    const bool stop = part.ends_with("\xE3\x80\x82") || part.ends_with("\xE3\x80\x82\xE3\x80\x8D");
    EXPECT_TRUE(stop) << "block " << i;
    EXPECT_TRUE(texts[i + 1].starts_with("\xE5\xAF\xB6")) << "block " << i + 1;
  }
  EXPECT_EQ(Joined(texts, ""), text);
}

TEST(ChapterImport, CutsTextWithNoOtherPlaceToCutBetweenTwoCharacters) {
  // The importer cuts before the first character that has at most kCarryLast
  // characters before the limit.
  for (const std::string& text : {std::string(20000, 'x'), Repeated("\xE6\xBC\xA2", 20000)}) {
    ImportFixture f;
    ASSERT_EQ(f.Import(Page("<p>" + text + "</p>")), ImportStatus::kOk);
    ASSERT_EQ(f.blocks.size(), 3U);
    const Strings texts = CarriedOn(f, 0, 3);
    EXPECT_EQ(texts[0].size(), kMost - ChapterImporter::kCarryLast);
    EXPECT_EQ(Joined(texts, ""), text);
  }
}

TEST(ChapterImport, CutsALongParagraphBeforeALetterAndNotBeforeTheMarksOnIt) {
  // A Latin letter with two marks that do not compose, and a Thai consonant with
  // a vowel sign, whose combining class is 0, and a tone mark. `before` shifts the
  // text, so that the limit falls on each byte of the letter and its marks.
  const std::string latin = "q\xCC\xA3\xCC\x87";
  const std::string thai = "\xE0\xB8\x99\xE0\xB8\xB5\xE0\xB9\x89";
  for (const std::string& letter : {latin, thai}) {
    for (std::size_t before = 0; before < letter.size(); ++before) {
      for (const std::size_t piece : {0U, 1U}) {
        ImportFixture f;
        if (piece != 0) {
          f.book.pieceBytes = piece;
        }
        ASSERT_EQ(f.Import(Page("<p>" + std::string(before, 'x') + Repeated(letter, 20000) + "</p>")),
                  ImportStatus::kOk);
        const Strings texts = CarriedOn(f, 0, f.blocks.size());
        ASSERT_EQ(texts.size(), 3U);
        for (std::size_t i = 1; i < texts.size(); ++i) {
          EXPECT_TRUE(texts[i].starts_with(letter)) << "block " << i << " after " << before;
          EXPECT_LT(f.blocks[i - 1].characters, kMost - ChapterImporter::kCarryLast + letter.size());
        }
      }
    }
  }
  // If the block has no room for more marks, the importer cuts between two.
  ImportFixture f;
  ASSERT_EQ(f.Import(Page("<p>" + Repeated("\xCC\xA3", 10000) + "x</p>")), ImportStatus::kOk);
  const Strings texts = CarriedOn(f, 0, f.blocks.size());
  ASSERT_EQ(texts.size(), 2U);
  EXPECT_EQ(texts[0].size(), kMost - 2);
}

TEST(ChapterImport, CutsAParagraphOfLinesAfterALineEnd) {
  // The importer cuts after a line end, which stays in the block before the
  // cut. In preserved text, it cuts after a line feed in the same way.
  const std::string lines = Repeated("A line of verse that goes on<br/>", 40000);
  const std::string verse = Repeated("A line of verse that goes on\n", 20000);
  ImportFixture f;
  ASSERT_EQ(f.Import(Page("<p>" + lines + "</p>")), ImportStatus::kOk);
  const Strings texts = CarriedOn(f, 0, f.blocks.size());
  ASSERT_GT(texts.size(), 1U);
  for (std::size_t i = 0; i + 1 < texts.size(); ++i) {
    EXPECT_TRUE(texts[i].ends_with("goes on\\n")) << "block " << i;
    EXPECT_TRUE(texts[i + 1].starts_with("A line")) << "block " << i + 1;
  }
  std::string every;
  for (std::size_t line = 0; line < lines.size() / 33; ++line) {
    every += "A line of verse that goes on\\n";
  }
  EXPECT_EQ(Joined(texts, ""), every);

  ImportFixture g;
  ASSERT_EQ(g.Import(Page("<pre>" + verse + "</pre>")), ImportStatus::kOk);
  const Strings written = CarriedOn(g, 0, g.blocks.size());
  ASSERT_GT(written.size(), 1U);
  for (std::size_t i = 0; i + 1 < written.size(); ++i) {
    EXPECT_TRUE(written[i].ends_with("goes on\\n")) << "block " << i;
  }

  // If only the room for a line end is left, the line end is the block's last
  // character, and the text after it begins the next block. Only a letter with
  // many marks can fill a block that far.
  const std::string full = std::string(kMost - 33, 'x') + Repeated("\xCC\xA3", 32);
  ImportFixture h;
  ASSERT_EQ(h.Import(Page("<p>" + full + "<br/><br/>y</p>")), ImportStatus::kOk);
  ASSERT_EQ(h.blocks.size(), 2U);
  EXPECT_EQ(h.blocks[0].items, full + "\\n");
  EXPECT_EQ(h.blocks[0].characters, kMost);
  EXPECT_EQ(h.blocks[1].items, "\\ny");
}

TEST(ChapterImport, ContinuesAParagraphInTheStyleOfItsText) {
  const std::string text = Repeated("The words go on and on. ", 20000);
  ImportFixture f;
  const std::string page = Page("<p>Plain. <i>" + text + "</i></p>");
  ASSERT_EQ(f.Import(page), ImportStatus::kOk);
  const Strings texts = CarriedOn(f, 0, f.blocks.size());
  ASSERT_GT(texts.size(), 2U);
  EXPECT_TRUE(texts[0].starts_with("Plain. {2/0/0/0/1000}The"));
  for (std::size_t i = 1; i < texts.size(); ++i) {
    EXPECT_TRUE(texts[i].starts_with("{2/0/0/0/1000}The")) << "block " << i;
    // Each block begins at the last tag before its first text.
    EXPECT_EQ(f.blocks[i].source, page.find("<i>")) << "block " << i;
  }
}

TEST(ChapterImport, ContinuesAParagraphOfOrnamentsWithNoLetterSpacingUntilItsFirstWord) {
  const std::string ornaments = Repeated("* ", 20000);
  ImportFixture f;
  ASSERT_EQ(f.Import(Page("<p>" + ornaments + "Word " + ornaments + "</p>"), "p { letter-spacing: 0.1em }"),
            ImportStatus::kOk);
  const Strings texts = CarriedOn(f, 0, f.blocks.size());
  ASSERT_GT(texts.size(), 4U);
  std::size_t word = 0;
  while (word < texts.size() && texts[word].find("Word") == std::string::npos) {
    EXPECT_EQ(texts[word].find('{'), std::string::npos) << "block " << word;
    ++word;
  }
  ASSERT_GT(word, 0U);
  ASSERT_LT(word + 1, texts.size());
  EXPECT_NE(texts[word].find("* {0/0/0/0/1000/100}Word *"), std::string::npos);
  // After the word, each block begins with an ornament that has the letter
  // spacing.
  for (std::size_t i = word + 1; i < texts.size(); ++i) {
    EXPECT_TRUE(texts[i].starts_with("{0/0/0/0/1000/100}*")) << "block " << i;
  }
}

TEST(ChapterImport, AvoidsCuttingAParagraphInsideALinkOrAfterAnId) {
  // The first full stop near enough to the limit is inside a link, and the
  // second has an id after it. The importer therefore cuts after the third. The
  // text before them ends a few characters before full stops are near enough to
  // the limit.
  const std::uint32_t near = kMost - ChapterImporter::kCarryNear;
  std::string before = Repeated("The words go on and on. ", near - 40);
  while (before.size() + 7 < near) {
    before += "x ";
  }
  ASSERT_LT(before.size(), near);
  const std::string page = Page("<p>" + before + "<a href='https://example.org/'>Linked. Text.</a> " +
                                "<span id='mark'>Marked.</span> On. " + Repeated("More words. ", 10000) + "</p>");
  ImportFixture f;
  ASSERT_EQ(f.Import(page), ImportStatus::kOk);
  const Strings texts = CarriedOn(f, 0, f.blocks.size());
  ASSERT_GT(texts.size(), 1U);
  EXPECT_TRUE(texts[0].ends_with("<o0:Linked. Text.> Marked.")) << texts[0].substr(texts[0].size() - 80);
  EXPECT_TRUE(texts[1].starts_with("On. More"));
  // The id is where its element begins. The importer had not yet written the
  // space before the element, so the id is before that space.
  const std::string mark = "mark 0 " + std::to_string(f.blocks[0].characters - 8);
  EXPECT_NE(std::ranges::find(f.anchors, mark), f.anchors.end());

  // A link that reaches the limit ends with its block, and begins again in the
  // next block.
  ImportFixture g;
  ASSERT_EQ(g.Import(Page("<p><a href='https://example.org/'>" + std::string(kMost + 100, 'x') + "</a> y</p>")),
            ImportStatus::kOk);
  ASSERT_EQ(g.blocks.size(), 2U);
  const std::size_t most = kMost - ChapterImporter::kCarryLast;
  EXPECT_EQ(g.blocks[0].items, "<o0:" + std::string(most, 'x') + ">");
  EXPECT_EQ(g.blocks[1].items, "<o0:" + std::string(kMost + 100 - most, 'x') + "> y");
  EXPECT_EQ(g.importer.LinksWritten(), 2U);
}

TEST(ChapterImport, CutsALinkLongerThanTheRoomNearTheLimitAtASpaceAndBeginsItAgainInTheNextBlock) {
  ImportFixture f;
  const FakeChapters chapters = BookOfChapters();
  f.chapters = &chapters;
  const std::string words = Repeated("a few words ", std::size_t{2} * kMost);
  ASSERT_EQ(f.Import(Page("<p>Before. <a href='notes.xhtml#n1'>" + words + "</a>After. <a href='#two'>Two</a></p>" +
                          "<p>More.</p>")),
            ImportStatus::kOk);
  const Strings texts = CarriedOn(f, 0, f.blocks.size() - 1);
  ASSERT_EQ(texts.size(), 3U);
  std::string link;
  for (std::size_t i = 0; i < texts.size(); ++i) {
    // Each block has one link to the note, around all of the block's linked text.
    const std::size_t begins = texts[i].find("<i4#n1:");
    const std::size_t ends = texts[i].find('>');
    ASSERT_NE(ends, std::string::npos) << "block " << i;
    EXPECT_EQ(texts[i].substr(0, begins), i == 0 ? "Before. " : "") << "block " << i;
    EXPECT_EQ(texts[i].substr(ends + 1), i == 2 ? " After. <i0#two:Two>" : "") << "block " << i;
    link += (i == 0 ? "" : " ") + texts[i].substr(begins + 7, ends - begins - 7);
    if (i < 2) {
      EXPECT_GE(f.blocks[i].characters + ChapterImporter::kCarryLate, kMost) << "block " << i;
      EXPECT_LT(f.blocks[i].characters + ChapterImporter::kCarryLast, kMost) << "block " << i;
    }
  }
  EXPECT_EQ(link + " ", words);
  EXPECT_EQ(f.blocks.back().items, "More.");

  // In preserved text, the importer cuts after a space or a line end.
  for (const std::string_view line : {"a few words ", "a line\n"}) {
    ImportFixture g;
    g.chapters = &chapters;
    ASSERT_EQ(g.Import(Page("<pre><a href='#x'>" + Repeated(line, std::size_t{2} * kMost) + "</a></pre>")),
              ImportStatus::kOk);
    const Strings written = CarriedOn(g, 0, g.blocks.size());
    ASSERT_GT(written.size(), 2U);
    for (std::size_t i = 0; i < written.size(); ++i) {
      EXPECT_TRUE(written[i].starts_with("<i0#x:{0/0/3/0/1000}a ")) << "block " << i;
      EXPECT_TRUE(written[i].ends_with(line.back() == ' ' ? " >" : "\\n>")) << "block " << i;
    }
  }
}

TEST(ChapterImport, ContinuesALinkAsTheKindThatItsFirstTextMakesItAndOnlyInItsParagraph) {
  const std::string words = Repeated("a few words ", std::size_t{2} * kMost);
  ImportFixture f;
  const FakeChapters chapters = BookOfChapters();
  f.chapters = &chapters;
  // The first link begins with raised text, so it is a note reference in each of
  // its blocks. The second link does not, so it is an ordinary link even in the
  // blocks that begin with raised text.
  ASSERT_EQ(f.Import(Page("<p><a href='#n'><sup>1</sup> " + words + "</a></p><p><a href='#n'>1 <sup>" + words +
                          "</sup></a></p>")),
            ImportStatus::kOk);
  ASSERT_EQ(f.blocks.size(), 6U);
  for (std::size_t i = 0; i < 6; ++i) {
    EXPECT_TRUE(f.blocks[i].items.starts_with(i < 3 ? "<r0#n:" : "<i0#n:")) << "block " << i;
  }

  // The importer cuts the paragraph between two line ends, so the second block has
  // no text of the link. The link still ends with its paragraph, although its
  // element also holds the next one.
  const std::string full = std::string(kMost - 33, 'x') + Repeated("\xCC\xA3", 32) + "<br/><br/>";
  ImportFixture g;
  g.chapters = &chapters;
  ASSERT_EQ(g.Import(Page("<div><a href='#x'><p>" + full + "</p><p>Next.</p></a></div>")), ImportStatus::kOk);
  ASSERT_EQ(g.blocks.size(), 3U);
  EXPECT_TRUE(g.blocks[0].items.ends_with("\\n>"));
  EXPECT_EQ(g.blocks[1].items, "\\n");
  EXPECT_EQ(g.blocks[2].items, "Next.");
}

TEST(ChapterImport, ContinuesAParagraphWithItsRecordExceptWhatOnlyItsFirstBlockHas) {
  const std::string text = Repeated("The words go on and on. ", 20000);
  ImportFixture f;
  ASSERT_EQ(f.Import(Page("<div><p>Before.</p><ol><li class='f'>" + text + "</li></ol></div><p>After.</p>"),
                     "div { page-break-inside: avoid } li { text-indent: 2em; margin-top: 3em; margin-left: 2em; "
                     "page-break-before: always;"
                     " page-break-inside: avoid; text-align: justify } .f::first-letter { float: left;"
                     " font-size: 3em }"),
            ImportStatus::kOk);
  const std::size_t parts = f.blocks.size() - 2;
  ASSERT_GT(parts, 2U);
  static_cast<void>(CarriedOn(f, 1, parts));
  const BlockStyle& first = f.blocks[1].style;
  EXPECT_TRUE(Has(first.has, bn::epub::kBlockMarker));
  EXPECT_TRUE(Has(first.has, bn::epub::kBlockSpaceBefore));
  EXPECT_FALSE(first.indent.IsZero());
  EXPECT_TRUE(Has(first.breaking, bn::epub::kBreakPageBefore));
  EXPECT_TRUE(Has(first.breaking, bn::epub::kBreakKeepWithPrevious));
  EXPECT_EQ(f.Dropped(1), 1U);
  for (std::size_t i = 2; i <= parts; ++i) {
    const BlockStyle& carrying = f.blocks[i].style;
    EXPECT_FALSE(Has(carrying.breaking, bn::epub::kBreakKeepWithPrevious));
    EXPECT_EQ(f.blocks[i].kind, f.blocks[1].kind);
    EXPECT_EQ(f.Dropped(i), 0U);
    EXPECT_TRUE(Has(carrying.breaking, bn::epub::kBreakKeepTogether));
    EXPECT_EQ(carrying.align, first.align);
    EXPECT_EQ(carrying.marginLeft, first.marginLeft);
    EXPECT_EQ(carrying.listDepth, first.listDepth);
  }
}

TEST(ChapterImport, ContinuesAParagraphInACellInTheSameCellAndRow) {
  const std::string text = Repeated("The words go on and on. ", 20000);
  ImportFixture f;
  ASSERT_EQ(f.Import(Page("<table><tr><td>" + text + "</td><td>Beside.</td></tr><tr><td>Below.</td></tr></table>")),
            ImportStatus::kOk);
  const std::size_t parts = f.blocks.size() - 2;
  ASSERT_GT(parts, 2U);
  static_cast<void>(CarriedOn(f, 0, parts));
  for (std::size_t i = 0; i < parts + 2; ++i) {
    const BlockStyle& style = f.blocks[i].style;
    ASSERT_TRUE(Has(style.has, bn::epub::kBlockTable) && Has(style.has, bn::epub::kBlockTableStart)) << i;
    EXPECT_EQ(f.blocks[i].kind, SegmentBlockKind::kTableCell) << i;
    EXPECT_EQ(style.row, i <= parts ? 0U : 1U) << i;
    EXPECT_EQ(style.column, i < parts ? 0U : i == parts ? 1U : 0U) << i;
    EXPECT_EQ(style.rowStart, i <= parts ? i : 0U) << i;
    EXPECT_EQ(style.tableStart, i) << i;
  }
}

TEST(ChapterImport, CutsAParagraphBeforeAPictureNearTheLimit) {
  ImportFixture f;
  ASSERT_EQ(
      f.Import(Page("<p>" + std::string(kMost - ChapterImporter::kCarryLast, 'x') + "<img src='a.png' alt='a'/>y</p>")),
      ImportStatus::kOk);
  ASSERT_EQ(f.blocks.size(), 2U);
  EXPECT_EQ(f.blocks[0].characters, kMost - ChapterImporter::kCarryLast);
  EXPECT_TRUE(f.blocks[0].carriedOn);
  EXPECT_EQ(f.blocks[1].items, "[a]y");
}

TEST(ChapterImport, CutsAParagraphAtTheFirstSpaceNearTheLimitOnlyAfterASentence) {
  // The paragraph's text has exactly the length from which the importer cuts
  // after a sentence, and a space follows. Each case states how the text ends,
  // how many of its bytes are text, and whether it ends a sentence.
  struct Case {
    std::string_view ending;
    std::size_t bytes;
    bool sentence;
  };
  constexpr std::array<Case, 14> kCases = {{
      {"end.", 4, true},
      {"end?", 4, true},
      {"end\xE2\x80\xA6", 6, true},                        // An ellipsis
      {"end.\")", 6, true},                                // Closing marks after the stop
      {"end!\xE2\x80\x99\xE2\x80\x9D", 10, true},          // of three bytes each
      {"\xE5\xA5\xBD\xE3\x80\x82", 6, true},               // A Chinese full stop,
      {"\xE5\xA5\xBD\xE3\x80\x82\xE3\x80\x8D", 9, true},   // and a closing mark after it
      {"end.<i>\xE2\x80\x9D</i>", 7, true},                // A closing mark in another element
      {"end", 3, false},                                   // A word,
      {"end\xE2\x80\x9D", 6, false},                       // and a closing mark after it,
      {"end<i>\xE2\x80\x9D</i>", 6, false},                // or in another element
      {"end. \xE2\x80\x9D", 8, false},                     // A closing mark that a space separates from the stop
      {"3.5", 3, false},                                   // A stop inside a word
      {"\xE5\xA5\xBD\xE3\x80\x82\xE5\xA5\xBD", 9, false},  // A Chinese full stop with a character after it
  }};
  const std::size_t near = kMost - ChapterImporter::kCarryNear;
  for (const Case& each : kCases) {
    const std::size_t filled = near - each.bytes;
    std::string text = filled % 2 == 0 ? "x " : "xx ";
    while (text.size() < filled) {
      text += "x ";
    }
    ImportFixture f;
    ASSERT_EQ(f.Import(Page("<p>" + text + std::string(each.ending) + " " + Repeated("more words ", 2000) + "</p>")),
              ImportStatus::kOk);
    ASSERT_EQ(f.blocks.size(), 2U) << each.ending;
    static_cast<void>(CarriedOn(f, 0, 2));
    if (each.sentence) {
      EXPECT_EQ(f.blocks[0].characters, near) << each.ending;
    } else {
      EXPECT_GE(f.blocks[0].characters, kMost - ChapterImporter::kCarrySoon) << each.ending;
    }
  }

  // After a Chinese full stop, the importer cuts before the next character,
  // even if that character is the last of its word.
  ImportFixture f;
  ASSERT_EQ(f.Import(Page("<p>" + Repeated("x ", near - 6) + "\xE5\xA5\xBD\xE3\x80\x82x " +
                          Repeated("more words ", 2000) + "</p>")),
            ImportStatus::kOk);
  ASSERT_EQ(f.blocks.size(), 2U);
  EXPECT_EQ(f.blocks[0].characters, near);
  EXPECT_TRUE(f.blocks[1].items.starts_with("x more words"));
}

TEST(ChapterImport, ImportsLongParagraphsTheSameFromPiecesOfAnySize) {
  // If the importer reads the document a byte at a time, it receives each word
  // in parts, and never writes two words together. The test draws the parts of
  // each paragraph at random, so the paragraphs reach the limit in many ways.
  constexpr std::array<std::string_view, 26> kParts = {
      " word",
      " word",
      " longer words that follow one another",
      " a sentence. And another",
      " \xE2\x80\x9CQuoted.\xE2\x80\x9D",
      " (enclosed!)",
      " wait\xE2\x80\xA6",
      "  two  spaces ",
      "\n",
      "\t",
      " \xE2\x80\x94 ",
      " caf\xC3\xA9",
      "\xE5\xAF\xB6\xE7\x8E\x89\xE9\x81\x93\xE3\x80\x82\xE3\x80\x8D",
      " * * *",
      "<i> slanted. </i>",
      "<b>bold</b>",
      "<i>\xE2\x80\x9D</i>",
      "<br/>",
      "<a href='https://example.org/'> a link. With words </a>",
      "<span id='here'> marked</span>",
      "<code> as  written.\n here </code>",
      "<img src='a.png' alt='a'/>",
      "&nbsp;",
      ".",
      "\xE0\xB8\x99\xE0\xB8\xB5\xE0\xB9\x89",
      "q\xCC\xA3\xCC\x87",
  };
  std::mt19937 random(20261228);  // NOLINT(bugprone-random-generator-seed): the same run every time.
  const auto draw = [&random](std::size_t count) { return static_cast<std::size_t>(random()) % count; };
  std::uint32_t carried = 0;
  for (int document = 0; document < 12; ++document) {
    std::string body;
    for (int paragraph = 0; paragraph < 3; ++paragraph) {
      const std::size_t bytes = 7000 + draw(12000);
      // Most paragraphs are mostly words, as prose is.
      const std::size_t others = 1 + draw(8);
      std::string text;
      while (text.size() < bytes) {
        const std::size_t kind = draw(8);
        const std::size_t part = draw(kParts.size());
        text += kParts.at(kind < others ? part : part % 4);
      }
      body += (draw(2) == 0 ? "<p>" : "<p class='f'>") + text + "</p>";
    }
    const std::string page = Page(body);
    const std::string_view sheet =
        "p { letter-spacing: 0.1em } code { white-space: pre } .f::first-letter { float: left; font-size: 3em }";
    ImportFixture whole;
    ASSERT_EQ(whole.Import(page, sheet), ImportStatus::kOk) << document;
    carried += whole.importer.CarriedOn();
    ImportFixture f;
    f.book.pieceBytes = 1;
    ASSERT_EQ(f.Import(page, sheet), ImportStatus::kOk) << document;
    EXPECT_EQ(f.Texts(), whole.Texts()) << document;
    EXPECT_TRUE(f.storage.Contents(kBundle) == whole.storage.Contents(kBundle)) << document;
  }
  EXPECT_GT(carried, 24U);
}

TEST(ChapterImport, CutsAPieceOfTextLongerThanTheWriterAcceptsWhereACharacterEnds) {
  // The parser passes text in pieces of at most a kilobyte, except for text
  // that it held behind something long, such as this comment. The word after
  // the comment comes in one piece, which is more than the writer accepts at
  // once. The word's one character of two bytes crosses that limit.
  const std::string word = std::string(bn::epub::kSegmentMostText - 1, 'x') + "\xCE\xA9" + std::string(3000, 'x');
  ImportFixture f(131072);
  ASSERT_EQ(f.Import(Page("<!--" + std::string(9000, 'c') + "--><p>" + word + "</p>")), ImportStatus::kOk);
  EXPECT_EQ(f.chapter.state, ChapterState::kWhole);
  EXPECT_EQ(f.Texts(), Strings({word}));
  EXPECT_EQ(f.chapter.characters, word.size());
  // The writer records a character only when it receives the whole character.
  // The omega is the only character in the fourth row.
  EXPECT_EQ(f.chapter.characterRows.at(0), 0x09);
}

TEST(ChapterImport, BeginsAfreshAfterAnImportThatFailedWithABlockOpen) {
  // The paragraph is longer than a page, so storage fails while its block is
  // open.
  std::string text;
  while (text.size() < 20000) {
    text += "<b>bold</b> and <i>italic </i>";
  }
  ImportFixture f;
  f.book.Put(kChapter, Page("<p class='f'>" + text + "</p>"));
  f.book.Put("text/book.css", kCapitals);
  FakeDocument document(f.book, kChapter);
  const std::size_t before = f.storage.written.size();
  ASSERT_EQ(f.importer.Begin(document, f.sheets, f.xml, f.file, f.bundle.DataEnd(), "en", nullptr, nullptr, nullptr),
            ImportStatus::kOk);
  for (bool more = true; more;) {
    if (f.storage.written.size() - before == 2) {
      f.storage.failWrites = StorageStatus::kFailed;
    }
    more = f.importer.Step();
  }
  ASSERT_EQ(f.importer.Status(), ImportStatus::kStoreFailed);

  // The test makes storage work again, and uses the same importer. The document
  // has no blocks, so anything left from the failed import would show.
  f.storage.failWrites = StorageStatus::kOk;
  ASSERT_EQ(f.file.Reopen(f.storage, kBundle), StorageStatus::kOk);
  ASSERT_EQ(f.Import(Page(" <div id='x'> </div> ")), ImportStatus::kOk);
  EXPECT_EQ(f.chapter.state, ChapterState::kWhole);
  EXPECT_EQ(f.chapter.blocks, 0U);
  EXPECT_EQ(f.importer.Dropped(), 0U);
  // This document would show a line or a block that the failed import had
  // begun.
  ASSERT_EQ(f.Import(Page("<pre>\n  as written</pre><p> text</p>")), ImportStatus::kOk);
  EXPECT_EQ(f.Texts(), Strings({"{0/0/3/0/1000}  as written", "text"}));
}

TEST(ChapterImport, NamesItsStatuses) {
  EXPECT_STREQ(bn::epub::ImportStatusName(ImportStatus::kOk), "ok");
  EXPECT_STREQ(bn::epub::ImportStatusName(ImportStatus::kStoreFailed), "store failed");
  EXPECT_STREQ(bn::epub::ImportStatusName(ImportStatus::kTooBig), "too big");
  EXPECT_STREQ(bn::epub::ImportStatusName(ImportStatus::kMisused), "misused");
}

TEST(ChapterImport, FillsTheRecordOfADocumentThatIsNotImportedAtAll) {
  BundleFile file;
  BundleChapter chapter;
  chapter.blocks = 7;
  file.kind = std::to_underlying(bn::epub::MediaType::kXhtml);
  EXPECT_TRUE(bn::epub::ChapterWithoutDocument(file, chapter));
  EXPECT_EQ(chapter.state, ChapterState::kRefused);
  EXPECT_EQ(chapter.reason, std::to_underlying(ImportReason::kNoFile));
  EXPECT_EQ(chapter.blocks, 0U);
  file.flags = bn::epub::kBundleFilePresent;
  file.kind = std::to_underlying(bn::epub::MediaType::kPng);
  EXPECT_TRUE(bn::epub::ChapterWithoutDocument(file, chapter));
  EXPECT_EQ(chapter.state, ChapterState::kNotDocument);
  EXPECT_EQ(chapter.reason, 0);
  file.kind = std::to_underlying(bn::epub::MediaType::kXhtml);
  EXPECT_FALSE(bn::epub::ChapterWithoutDocument(file, chapter));
}

// ---- HTML's names for characters.

TEST(HtmlEntities, KnowsTheCharacterNamesHtmlDefines) {
  EXPECT_EQ(HtmlEntity("nbsp"), 0xA0U);
  EXPECT_EQ(HtmlEntity("eacute"), 0xE9U);
  EXPECT_EQ(HtmlEntity("Eacute"), 0xC9U);
  EXPECT_EQ(HtmlEntity("mdash"), 0x2014U);
  EXPECT_EQ(HtmlEntity("hellip"), 0x2026U);
  EXPECT_EQ(HtmlEntity("euro"), 0x20ACU);
  EXPECT_EQ(HtmlEntity("AElig"), 0xC6U);   // The first in the order of bytes,
  EXPECT_EQ(HtmlEntity("zwnj"), 0x200CU);  // and the last.
  EXPECT_EQ(HtmlEntity("alefsym"), 0x2135U);
  EXPECT_EQ(HtmlEntity("diams"), 0x2666U);
  EXPECT_EQ(HtmlEntity("there4"), 0x2234U);
  EXPECT_EQ(HtmlEntity("sup2"), 0xB2U);
  EXPECT_EQ(HtmlEntity("Omega"), 0x3A9U);
  EXPECT_EQ(HtmlEntity("omega"), 0x3C9U);
  EXPECT_EQ(HtmlEntity("amp"), 0x26U);
  EXPECT_EQ(HtmlEntity("lt"), 0x3CU);
  EXPECT_EQ(HtmlEntity("apos"), 0x27U);
  EXPECT_EQ(bn::epub::kHtmlEntities, 253U);
}

TEST(HtmlEntities, KnowsNoOtherName) {
  EXPECT_EQ(HtmlEntity(""), 0U);
  EXPECT_EQ(HtmlEntity("NBSP"), 0U);  // Names are case-sensitive.
  EXPECT_EQ(HtmlEntity("Nbsp"), 0U);
  EXPECT_EQ(HtmlEntity("nbsp;"), 0U);
  EXPECT_EQ(HtmlEntity("&nbsp"), 0U);
  EXPECT_EQ(HtmlEntity("nbs"), 0U);
  EXPECT_EQ(HtmlEntity("nbspx"), 0U);
  EXPECT_EQ(HtmlEntity("A"), 0U);
  EXPECT_EQ(HtmlEntity("zzzz"), 0U);
  EXPECT_EQ(HtmlEntity(std::string(300, 'a')), 0U);
  EXPECT_EQ(HtmlEntity(std::string_view("nbsp\0", 5)), 0U);
}

}  // namespace

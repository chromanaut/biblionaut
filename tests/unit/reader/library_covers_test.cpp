#include "library/library_covers.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "books/card_paths.h"
#include "books/library_index.h"
#include "books/listed_book.h"
#include "books/page_pictures.h"
#include "books/title_reader.h"
#include "bundle_builder.h"
#include "core/block_file.h"
#include "core/storage.h"
#include "draw/font.h"
#include "draw/picture_cache.h"
#include "epub/bundle.h"
#include "epub/package.h"
#include "picture_books.h"
#include "png_builder.h"
#include "reader/page_memory.h"
#include "storage_fakes.h"
#include "ui/row_picture.h"
#include "viewer_fixture.h"

namespace {

using bn::reader::BookRow;
using bn::reader::LibraryCovers;
using bn::reader::ListedBook;
using bn::test::PictureFile;
using bn::ui::RowPicture;
using bn::ui::RowPictureSize;

// The space for a cover in the open book's row and in each other row, on an X4.
constexpr RowPictureSize kOpenRoom{.width = 67, .height = 101};
constexpr RowPictureSize kRoom{.width = 40, .height = 60};
constexpr std::optional<RowPicture> kFrame = RowPicture{};
constexpr std::optional<RowPicture> kBlank = RowPicture{.blank = true};

// Returns a PNG of 200 by 300 pixels in which every pixel is `gray`.
std::vector<std::uint8_t> PlainPng(std::uint8_t gray) {
  bn::test::PngPicture picture;
  picture.width = 200;
  picture.height = 300;
  picture.rows.assign(std::size_t{picture.width} * picture.height, gray);
  return bn::test::PngFor(picture, std::vector<std::uint8_t>(picture.height, 0));
}

std::vector<PictureFile> CoverOf(std::vector<std::uint8_t> bytes) {
  return {{.name = "OEBPS/cover.png", .bytes = std::move(bytes), .cover = true}};
}

// A card of books, a page of the library that lists them, and their covers.
struct Fixture {
  Fixture() {
    EXPECT_EQ(device.storage.Start(), bn::core::StorageStatus::kOk);
    device.storage.onRead = [this](const auto&) { device.clock.now += 1000; };
  }

  static std::string PathOf(const std::string& name) { return bn::reader::BookPath(name); }
  static std::string BundleOf(const std::string& name) { return bn::reader::BundlePathOf(PathOf(name)); }

  // Adds a book to the page. It has a bundle only if `opened`.
  void Add(const std::string& name, const std::vector<PictureFile>& files, bool opened = true) {
    auto& storage = device.storage;
    const std::vector<bn::test::BookChapter> chapters = {
        {.imported = true, .blocks = {bn::test::BookParagraph("text")}}};
    ASSERT_TRUE(bn::test::PutPictureBook(storage, PathOf(name), BundleOf(name), files, chapters));
    if (!opened) {
      storage.entries.erase(BundleOf(name));
    }
    const auto& entry = storage.entries.at(PathOf(name));
    books.push_back(
        {.name = name, .epub = {.bytes = static_cast<std::uint32_t>(entry.data.size()), .modified = entry.modified}});
    rows.push_back({.known = true, .isNew = !opened});
  }
  // Adds a book that has never been opened, whose title the library has yet to
  // read.
  void AddUnread(const std::string& name, const std::vector<PictureFile>& files) {
    device.storage.Put(PathOf(name), bn::test::PackagedEpub("Title", "Author", files));
    const auto& entry = device.storage.entries.at(PathOf(name));
    books.push_back(
        {.name = name, .epub = {.bytes = static_cast<std::uint32_t>(entry.data.size()), .modified = entry.modified}});
    rows.push_back({.known = false, .isNew = true});
  }
  void ReadIndex() {
    index.BeginRead(books);
    while (index.ReadStep()) {
    }
  }
  // Reads the title and the cover of the book in a row, and adds them to the
  // index, as the library does.
  void ReadTitle(std::size_t row) {
    bn::reader::TitleReader reader(device.storage);
    ASSERT_TRUE(reader.Take());
    reader.Begin(books[row].name);
    while (reader.Step()) {
    }
    ASSERT_EQ(reader.Ended(), bn::reader::TitleReader::Result::kRead);
    ASSERT_EQ(index.Add({.name = books[row].name,
                         .epub = books[row].epub,
                         .row = {.title = reader.Title(), .author = reader.Author()},
                         .cover = reader.Cover()}),
              bn::core::StorageStatus::kOk);
    rows[row] = index.Rows()[row];
  }
  // Adds `count` books. Their covers are black, dark gray, and light gray, in
  // turn.
  void AddMany(std::size_t count, bool opened = true) {
    for (std::size_t at = 0; at < count; ++at) {
      constexpr std::array<std::uint8_t, 3> kGrays = {0, 85, 170};
      const std::string name = "Book " + std::to_string(at) + ".epub";
      const std::vector<PictureFile> files = CoverOf(PlainPng(kGrays.at(at % 3)));
      if (opened) {
        ASSERT_NO_FATAL_FAILURE(Add(name, files));
      } else {
        ASSERT_NO_FATAL_FAILURE(AddUnread(name, files));
      }
    }
    if (!opened) {
      ReadIndex();
      for (std::size_t at = 0; at < count; ++at) {
        ASSERT_NO_FATAL_FAILURE(ReadTitle(at));
      }
    }
  }
  // Opens the bundle of the first book, as the viewer does.
  void OpenFirst() {
    open = true;
    ASSERT_EQ(file.Open(device.storage, BundleOf(books[0].name), bn::core::OpenMode::kRead),
              bn::core::StorageStatus::kOk);
    ASSERT_EQ(bundle.Open(file), bn::epub::BundleStatus::kOk);
  }

  void Begin(std::size_t room = bn::reader::PageMemory::kBitmapBytes) {
    device.storage.reads.clear();
    covers.Use(pictures, std::span(bytes).first(room));
    if (open) {
      covers.UseOpen(bundle, PathOf(books[0].name));
    }
    covers.Begin({.books = books,
                  .rows = rows,
                  .index = &index,
                  .openFirst = open || last,
                  .openRoom = open || last ? kOpenRoom : RowPictureSize{},
                  .room = kRoom});
  }
  void Finish() {
    for (int step = 0; covers.Step(); ++step) {
      ASSERT_TRUE(covers.Working());
      ASSERT_LT(step, 100'000);
    }
    EXPECT_FALSE(covers.Working() || covers.Searching());
    ExpectNothingHeld();
  }
  void Run(std::size_t room = bn::reader::PageMemory::kBitmapBytes) {
    Begin(room);
    ASSERT_NO_FATAL_FAILURE(Finish());
  }
  void ExpectNothingHeld() const {
    EXPECT_FALSE(pictures.Any() || covers.HoldsMemory());
    EXPECT_EQ(device.storage.OpenCount(), open ? 1 : 0) << "the open book's bundle alone";
  }

  // Returns the size of the cover in a row, or an empty size if it is not
  // ready.
  RowPictureSize SizeAt(std::size_t row) const { return covers.Picture(row).value_or(RowPicture{}).size; }
  // Returns the ink of the first and the last pixel of the cover in a row, or 4
  // if they differ. Every pixel of an intact cover here has the same ink.
  unsigned InkOf(std::size_t row) const {
    const RowPicture picture = covers.Picture(row).value_or(RowPicture{});
    const auto at = [this, &picture](std::size_t pixel) {
      return (std::uint32_t{bytes.at(picture.at + (pixel / 4))} >> (6 - ((pixel % 4) * 2))) & 3U;
    };
    const std::size_t pixels = std::size_t{picture.size.width} * picture.size.height;
    return at(0) == at(pixels - 1) ? at(0) : 4;
  }
  bool ReadAnEpub() const {
    return std::ranges::any_of(device.storage.reads, [](const auto& read) { return read.path.starts_with("/books/"); });
  }

  bn::test::viewer::Fixture device;
  std::vector<ListedBook> books;
  std::vector<BookRow> rows;
  bn::reader::LibraryIndex index{device.storage};
  bool open = false;
  bool last = false;  // The first book is shown as the open one, but nothing has its bundle open.
  std::array<std::uint8_t, 4096> buffer{};
  bn::core::BlockFile file{buffer};
  alignas(4) std::array<std::uint8_t, bn::epub::kBundlePageBytes> bundlePage{};
  bn::epub::Bundle bundle{bundlePage};
  bn::reader::PagePictures pictures{device.storage, device.clock, "/cache", 4, 480};
  std::array<std::uint8_t, bn::reader::PageMemory::kBitmapBytes> bytes{};
  LibraryCovers covers{device.storage, device.clock, device.stream};
};

TEST(LibraryCovers, MakesTheCoverOfEachBookOfThePageAndFindsThemTheNextTime) {
  for (const bool open : {false, true}) {
    SCOPED_TRACE(open);
    Fixture fixture;
    ASSERT_NO_FATAL_FAILURE(fixture.AddMany(5));
    if (open) {
      ASSERT_NO_FATAL_FAILURE(fixture.OpenFirst());
    }
    for (int visit = 0; visit < 2; ++visit) {
      SCOPED_TRACE(visit);
      fixture.bytes.fill(std::uint8_t{0});
      ASSERT_NO_FATAL_FAILURE(fixture.Run());
      std::uint32_t at = 0;
      for (std::size_t row = 0; row < 5; ++row) {
        SCOPED_TRACE(row);
        const RowPictureSize size = fixture.SizeAt(row);
        EXPECT_EQ(size, (open && row == 0 ? RowPictureSize{.width = 67, .height = 100} : kRoom));
        EXPECT_EQ(fixture.covers.Picture(row), (RowPicture{.at = at, .size = size})) << "each after the one before";
        EXPECT_EQ(fixture.InkOf(row), 3 - (row % 3));
        at += static_cast<std::uint32_t>(bn::draw::PictureBytes(size.width, size.height));
      }
      EXPECT_EQ(fixture.covers.Picture(5), std::nullopt);
      EXPECT_EQ(fixture.ReadAnEpub(), visit == 0);
      EXPECT_TRUE(fixture.device.Said(visit == 0 ? "library: made 5 covers and found 0 in "
                                                 : "library: made 0 covers and found 5 in "));
      EXPECT_TRUE(fixture.device.Said(" ms; 0 books have none"));
    }
  }
}

TEST(LibraryCovers, MakesTheCoverOfABookNeverOpenedAndTheOpenedBookFindsIt) {
  Fixture fixture;
  auto& storage = fixture.device.storage;
  ASSERT_NO_FATAL_FAILURE(fixture.AddMany(3, /*opened=*/false));
  // LibraryCovers makes the covers at the first visit, and finds them in the
  // cache at the second. Before the third visit, the reader has opened each
  // book, so LibraryCovers finds the covers through the bundles.
  for (int visit = 0; visit < 3; ++visit) {
    SCOPED_TRACE(visit);
    if (visit == 2) {
      const std::vector<bn::test::BookChapter> chapters = {
          {.imported = true, .blocks = {bn::test::BookParagraph("text")}}};
      for (std::size_t row = 0; row < 3; ++row) {
        const std::string& name = fixture.books[row].name;
        ASSERT_TRUE(bn::test::PutBundleFor(storage, Fixture::PathOf(name), Fixture::BundleOf(name),
                                           CoverOf(PlainPng(0)), chapters));
        fixture.rows[row].isNew = false;
      }
    }
    fixture.bytes.fill(std::uint8_t{0});
    ASSERT_NO_FATAL_FAILURE(fixture.Run());
    for (std::size_t row = 0; row < 3; ++row) {
      EXPECT_EQ(fixture.SizeAt(row), kRoom);
      EXPECT_EQ(fixture.InkOf(row), 3 - row);
      EXPECT_EQ(storage.Has(Fixture::BundleOf(fixture.books[row].name)), visit == 2) << "it makes no bundle";
    }
    EXPECT_EQ(fixture.ReadAnEpub(), visit == 0);
    EXPECT_TRUE(fixture.device.Said(visit == 0 ? "library: made 3 covers and found 0 in "
                                               : "library: made 0 covers and found 3 in "));
  }
}

TEST(LibraryCovers, MakesEachBooksOwnCoverWhereverItIsAmongTheBooksPictures) {
  // The new book's cover is its second picture, and the book has more pictures
  // than the smallest cache file has lists (PictureCache::kLeastLists). The
  // opened book's cover is the first of its two pictures.
  const PictureFile black{.name = "OEBPS/black.png", .bytes = PlainPng(0)};
  const PictureFile gray{.name = "OEBPS/gray.png", .bytes = PlainPng(85), .cover = true};
  const PictureFile light{.name = "OEBPS/light.png", .bytes = PlainPng(170), .cover = true};
  std::vector<PictureFile> ofNew = {black, gray};
  for (std::uint32_t at = 0; at < bn::draw::PictureCache::kLeastLists; ++at) {
    ofNew.push_back({.name = "OEBPS/" + std::to_string(at) + ".png", .bytes = {1}});
  }
  Fixture fixture;
  ASSERT_NO_FATAL_FAILURE(fixture.AddUnread("A.epub", ofNew));
  ASSERT_NO_FATAL_FAILURE(fixture.Add("B.epub", {light, black}));
  fixture.ReadIndex();
  ASSERT_NO_FATAL_FAILURE(fixture.ReadTitle(0));
  ASSERT_NO_FATAL_FAILURE(fixture.Run());
  EXPECT_EQ(fixture.InkOf(0), 2U);
  EXPECT_EQ(fixture.InkOf(1), 1U);

  const std::vector<bn::test::BookChapter> chapters = {{.imported = true, .blocks = {bn::test::BookParagraph("text")}}};
  ASSERT_TRUE(bn::test::PutBundleFor(fixture.device.storage, Fixture::PathOf("A.epub"), Fixture::BundleOf("A.epub"),
                                     ofNew, chapters));
  fixture.rows[0].isNew = false;
  ASSERT_NO_FATAL_FAILURE(fixture.Run());
  EXPECT_TRUE(fixture.device.Said("library: made 0 covers and found 2 in ")) << fixture.device.AllLines();
}

TEST(LibraryCovers, WaitsForTheCoverOfAnEpubThatWasCopiedAgain) {
  Fixture fixture;
  ASSERT_NO_FATAL_FAILURE(fixture.AddMany(1, /*opened=*/false));
  // The EPUB's time differs from the record's, so the record's cover is for the
  // previous copy of the EPUB.
  ++fixture.books[0].epub.modified;
  fixture.ReadIndex();
  fixture.rows[0] = fixture.index.Rows()[0];
  ASSERT_TRUE(fixture.rows[0].NeedsTitle());
  fixture.Begin();
  EXPECT_FALSE(fixture.covers.Working());
  EXPECT_EQ(fixture.covers.Picture(0), std::nullopt);
  ASSERT_NO_FATAL_FAILURE(fixture.ReadTitle(0));
  fixture.covers.AddRow(0, fixture.rows[0]);
  EXPECT_EQ(fixture.covers.Picture(0), kFrame);
  ASSERT_NO_FATAL_FAILURE(fixture.Finish());
  EXPECT_EQ(fixture.InkOf(0), 3U);
}

TEST(LibraryCovers, MakesTheCoverThatTheIndexHasOfAnOpenedBookWhoseBundleHasNone) {
  // If `late` is true, the library reads the title only after LibraryCovers has
  // ended the page without a cover.
  for (const bool late : {false, true}) {
    for (const std::string bundle : {"without a cover", "unusable", "missing"}) {
      SCOPED_TRACE(late);
      SCOPED_TRACE(bundle);
      Fixture fixture;
      // With `cover` false, Package still finds the cover by its file name,
      // cover.png, but the bundle records no cover.
      auto files = CoverOf(PlainPng(0));
      files[0].cover = false;
      ASSERT_NO_FATAL_FAILURE(fixture.AddUnread("A.epub", files));
      ASSERT_TRUE(bn::test::PutBundleFor(fixture.device.storage, Fixture::PathOf("A.epub"), Fixture::BundleOf("A.epub"),
                                         files, {{.imported = true, .blocks = {bn::test::BookParagraph("text")}}}));
      if (bundle == "unusable") {
        fixture.device.storage.entries.at(Fixture::BundleOf("A.epub")).data.assign(5000, 7);
      } else if (bundle == "missing") {
        fixture.device.storage.entries.erase(Fixture::BundleOf("A.epub"));
      }
      fixture.index.SetOpen({.name = "A.epub", .epub = fixture.books[0].epub, .row = {.known = true, .title = "A"}});
      fixture.ReadIndex();
      ASSERT_EQ(fixture.index.Save(), bn::core::StorageStatus::kOk);
      fixture.index.ForgetOpen();
      // The EPUB is newer than its index record, so the library must read its
      // title again.
      ++fixture.books[0].epub.modified;
      fixture.ReadIndex();
      fixture.rows[0] = fixture.index.Rows()[0];
      ASSERT_TRUE(fixture.rows[0].NeedsTitle() && !fixture.rows[0].isNew);
      fixture.Begin();
      if (late) {
        ASSERT_NO_FATAL_FAILURE(fixture.Finish());
        EXPECT_EQ(fixture.covers.Picture(0), kBlank);
      }
      ASSERT_NO_FATAL_FAILURE(fixture.ReadTitle(0));
      ASSERT_TRUE(fixture.rows[0].cover && !fixture.rows[0].isNew);
      fixture.covers.AddRow(0, fixture.rows[0]);
      EXPECT_EQ(fixture.covers.Picture(0), kFrame);
      ASSERT_NO_FATAL_FAILURE(fixture.Finish());
      ASSERT_NE(fixture.covers.Picture(0), kBlank);
      EXPECT_EQ(fixture.InkOf(0), 3U);
      EXPECT_TRUE(fixture.device.Said("library: made 1 cover and found 0 in "));
      // On the next visit, LibraryCovers finds the cover in the cache.
      ASSERT_NO_FATAL_FAILURE(fixture.Run());
      EXPECT_EQ(fixture.InkOf(0), 3U);
      EXPECT_FALSE(fixture.ReadAnEpub());
      // The open book's row has space for a larger cover.
      fixture.last = true;
      ASSERT_NO_FATAL_FAILURE(fixture.Run());
      EXPECT_EQ(fixture.SizeAt(0), (RowPictureSize{.width = 67, .height = 100}));
      EXPECT_EQ(fixture.InkOf(0), 3U);
      fixture.last = false;
      // LibraryCovers also finishes a page whose rows have no space for covers.
      fixture.covers.Begin({.books = fixture.books, .rows = fixture.rows, .index = &fixture.index});
      ASSERT_NO_FATAL_FAILURE(fixture.Finish());
      EXPECT_EQ(fixture.covers.Picture(0), kBlank);
    }
  }
}

TEST(LibraryCovers, MakesTheCoversThatTheIndexLearnsOfAfterThePageHasBegun) {
  // The library can read titles before LibraryCovers has a cover to make, while
  // it has some, or after it has ended the page.
  for (const bool opened : {false, true}) {
    SCOPED_TRACE(opened);
    Fixture fixture;
    const auto cover = CoverOf(PlainPng(0));
    ASSERT_NO_FATAL_FAILURE(fixture.AddUnread("A.epub", cover));
    if (opened) {
      ASSERT_NO_FATAL_FAILURE(fixture.Add("B.epub", CoverOf(PlainPng(85))));
    } else {
      ASSERT_NO_FATAL_FAILURE(fixture.AddUnread("B.epub", CoverOf(PlainPng(85))));
    }
    auto none = cover;
    none[0].name = "OEBPS/plate.png";
    none[0].cover = false;
    ASSERT_NO_FATAL_FAILURE(fixture.AddUnread("C.epub", none));
    ASSERT_NO_FATAL_FAILURE(fixture.AddUnread("D.epub", CoverOf(PlainPng(170))));
    fixture.ReadIndex();
    fixture.Begin();
    EXPECT_EQ(fixture.covers.Working(), opened);
    for (std::size_t row = 0; row < 4; ++row) {
      EXPECT_EQ(fixture.covers.Picture(row), (!opened ? std::nullopt : row == 1 ? kFrame : kBlank)) << row;
    }
    const auto learn = [&fixture](std::size_t row) {
      ASSERT_NO_FATAL_FAILURE(fixture.ReadTitle(row));
      fixture.covers.AddRow(row, fixture.rows[row]);
    };
    ASSERT_NO_FATAL_FAILURE(learn(2));
    EXPECT_EQ(fixture.covers.Working(), opened) << "a book without a cover changes nothing";
    EXPECT_EQ(fixture.covers.Picture(2), (opened ? kBlank : std::nullopt));
    ASSERT_NO_FATAL_FAILURE(learn(0));
    EXPECT_TRUE(fixture.covers.Working());
    EXPECT_EQ(fixture.covers.Picture(0), kFrame) << "above the row whose cover is next";
    EXPECT_EQ(fixture.covers.Picture(2), kBlank);
    if (!opened) {
      EXPECT_EQ(fixture.covers.Picture(1), kBlank);
      ASSERT_NO_FATAL_FAILURE(learn(1));
    }
    ASSERT_NO_FATAL_FAILURE(fixture.Finish());
    EXPECT_EQ(fixture.InkOf(0), 3U);
    EXPECT_EQ(fixture.InkOf(1), 2U);
    EXPECT_EQ(fixture.covers.Picture(3), kBlank);
    const std::optional<RowPicture> first = fixture.covers.Picture(0);

    ASSERT_NO_FATAL_FAILURE(learn(3));
    EXPECT_EQ(fixture.covers.Picture(3), kFrame);
    ASSERT_NO_FATAL_FAILURE(fixture.Finish());
    EXPECT_EQ(fixture.InkOf(3), 1U);
    EXPECT_EQ(fixture.InkOf(0), 3U);
    EXPECT_EQ(fixture.covers.Picture(0), first);
    EXPECT_TRUE(fixture.device.Said("library: made 1 cover and found 0 in ")) << "each run counts its own";

    // AddRow() ignores a row that has its cover, and a row past the page's
    // last.
    fixture.covers.AddRow(0, fixture.rows[0]);
    fixture.covers.AddRow(4, fixture.rows[0]);
    EXPECT_FALSE(fixture.covers.Working());
    EXPECT_EQ(fixture.covers.Picture(0), first);
  }
}

TEST(LibraryCovers, LeavesAFrameWhereTheRecordOrTheEpubOfABookNeverOpenedHasGone) {
  for (const bool record : {true, false}) {
    SCOPED_TRACE(record);
    Fixture fixture;
    auto& storage = fixture.device.storage;
    ASSERT_NO_FATAL_FAILURE(fixture.AddMany(2, /*opened=*/false));
    if (record) {
      // The first record on the card is the first book's.
      storage.entries.at(std::string(bn::reader::LibraryIndex::kPath)).data[100] ^= 1U;
    } else {
      // Change the checksum of the ZIP directory, as in another EPUB of this
      // size.
      auto& data = storage.entries.at(Fixture::PathOf(fixture.books[0].name)).data;
      data[data.size() - 30] ^= 1U;
    }
    ASSERT_NO_FATAL_FAILURE(fixture.Run());
    EXPECT_EQ(fixture.covers.Picture(0), kFrame);
    EXPECT_EQ(fixture.InkOf(1), 2U);
    EXPECT_TRUE(fixture.device.Said(
        record ? "library: could not make the cover in row 1 of the page (the card failed)"
               : "library: could not make the cover in row 1 of the page (the viewer did not find its EPUB)"));
  }
}

TEST(LibraryCovers, HasAFrameForEachCoverToComeAndTheCoverOnceItIsMade) {
  Fixture fixture;
  ASSERT_NO_FATAL_FAILURE(fixture.AddMany(3));
  fixture.Begin();
  std::size_t ready = 0;
  EXPECT_FALSE(fixture.covers.Searching()) << "no book is open";
  do {
    for (std::size_t row = 0; row < 3; ++row) {
      if (row < ready) {
        EXPECT_FALSE(fixture.SizeAt(row).Empty());
      } else if (row == ready && !fixture.SizeAt(row).Empty()) {
        ++ready;
      } else {
        EXPECT_EQ(fixture.covers.Picture(row), kFrame);
      }
    }
  } while (fixture.covers.Step());
  EXPECT_FALSE(fixture.SizeAt(2).Empty());
}

TEST(LibraryCovers, LooksForTheOpenBooksCoverBeforeItOpensAnotherBook) {
  Fixture fixture;
  ASSERT_NO_FATAL_FAILURE(fixture.AddMany(2));
  ASSERT_NO_FATAL_FAILURE(fixture.OpenFirst());
  fixture.Begin();
  EXPECT_TRUE(fixture.covers.Searching());
  EXPECT_EQ(fixture.covers.Picture(0), std::nullopt) << "the book may have none";
  EXPECT_EQ(fixture.covers.Picture(1), kFrame);
  while (fixture.covers.Searching()) {
    ASSERT_TRUE(fixture.covers.Step());
  }
  EXPECT_EQ(fixture.covers.Picture(0), kFrame);
  EXPECT_FALSE(fixture.ReadAnEpub());
}

TEST(LibraryCovers, OpensTheBundleOfTheOpenBookWhereNothingElseHasItOpen) {
  // After a start in the library, nothing has the last book's bundle open. The
  // library made that book's cover at an earlier visit, while the viewer had
  // the book open.
  Fixture fixture;
  ASSERT_NO_FATAL_FAILURE(fixture.AddMany(3));
  ASSERT_NO_FATAL_FAILURE(fixture.OpenFirst());
  ASSERT_NO_FATAL_FAILURE(fixture.Run());
  const auto before = fixture.covers.Picture(0);
  fixture.covers.Forget();
  fixture.bundle.Close();
  fixture.file.Close();
  fixture.open = false;
  fixture.last = true;

  fixture.bytes.fill(std::uint8_t{0});
  fixture.Begin();
  EXPECT_TRUE(fixture.covers.Searching());
  while (fixture.covers.Searching()) {
    EXPECT_EQ(fixture.covers.Picture(0), std::nullopt) << "the book may have none";
    ASSERT_TRUE(fixture.covers.Step());
  }
  EXPECT_EQ(fixture.covers.Picture(0), kFrame);
  ASSERT_NO_FATAL_FAILURE(fixture.Finish());
  EXPECT_EQ(fixture.covers.Picture(0), before);
  EXPECT_EQ(fixture.SizeAt(0), (RowPictureSize{.width = 67, .height = 100}));
  EXPECT_EQ(fixture.InkOf(0), 3U);
  EXPECT_EQ(fixture.SizeAt(1), kRoom);
  EXPECT_FALSE(fixture.ReadAnEpub());
  EXPECT_TRUE(fixture.device.Said("library: made 0 covers and found 3 in "));
}

TEST(LibraryCovers, HasNoRoomForABookReadLastWhoseCoverItCannotFind) {
  for (const std::string why : {"no cover", "no bundle", "another EPUB"}) {
    SCOPED_TRACE(why);
    Fixture fixture;
    fixture.last = true;
    auto files = CoverOf(PlainPng(0));
    files[0].cover = why != "no cover";
    ASSERT_NO_FATAL_FAILURE(fixture.Add("Last.epub", files));
    ASSERT_NO_FATAL_FAILURE(fixture.Add("Other.epub", CoverOf(PlainPng(0))));
    if (why == "no bundle") {
      fixture.device.storage.entries.erase(Fixture::BundleOf("Last.epub"));
    } else if (why == "another EPUB") {
      ++fixture.books[0].epub.bytes;
    }
    ASSERT_NO_FATAL_FAILURE(fixture.Run());
    EXPECT_EQ(fixture.covers.Picture(0), std::nullopt);
    EXPECT_EQ(fixture.SizeAt(1), kRoom);
  }
}

TEST(LibraryCovers, KeepsOnlyTheRoomForABookWithoutACover) {
  Fixture fixture;
  auto& storage = fixture.device.storage;
  const auto cover = CoverOf(PlainPng(0));
  ASSERT_NO_FATAL_FAILURE(fixture.Add("New.epub", cover, /*opened=*/false));
  auto none = cover;
  none[0].cover = false;
  ASSERT_NO_FATAL_FAILURE(fixture.Add("No cover.epub", none));
  auto drawing = cover;
  drawing[0].kind = bn::epub::MediaType::kSvg;
  ASSERT_NO_FATAL_FAILURE(fixture.Add("Drawing.epub", drawing));
  ASSERT_NO_FATAL_FAILURE(fixture.Add("No bundle.epub", cover));
  storage.entries.erase(Fixture::BundleOf("No bundle.epub"));
  ASSERT_NO_FATAL_FAILURE(fixture.Add("Damaged bundle.epub", cover));
  storage.entries.at(Fixture::BundleOf("Damaged bundle.epub")).data.assign(5000, 7);
  ASSERT_NO_FATAL_FAILURE(fixture.Add("Empty bundle.epub", cover));
  storage.entries.at(Fixture::BundleOf("Empty bundle.epub")).data.clear();
  // The bundle was made from an EPUB of another size.
  ASSERT_NO_FATAL_FAILURE(fixture.Add("Replaced.epub", cover));
  ++fixture.books.back().epub.bytes;
  // The index has no record of this book.
  ASSERT_NO_FATAL_FAILURE(fixture.Add("Unknown.epub", cover));
  fixture.rows.back() = {};
  ASSERT_NO_FATAL_FAILURE(fixture.Add("Cover.epub", cover));
  ASSERT_NO_FATAL_FAILURE(fixture.Run());
  for (std::size_t row = 0; row + 1 < fixture.books.size(); ++row) {
    EXPECT_EQ(fixture.covers.Picture(row), kBlank) << fixture.books[row].name;
  }
  EXPECT_EQ(fixture.covers.Picture(fixture.books.size() - 1), (RowPicture{.at = 0, .size = kRoom}));
  EXPECT_FALSE(fixture.device.Said("could not make"));
}

TEST(LibraryCovers, KeepsNoRoomOnAPageWhereNoOtherBookHasBeenOpened) {
  for (const bool open : {false, true}) {
    SCOPED_TRACE(open);
    Fixture fixture;
    if (open) {
      ASSERT_NO_FATAL_FAILURE(fixture.Add("Open.epub", CoverOf(PlainPng(0))));
      ASSERT_NO_FATAL_FAILURE(fixture.OpenFirst());
    }
    ASSERT_NO_FATAL_FAILURE(fixture.Add("New.epub", CoverOf(PlainPng(0)), /*opened=*/false));
    ASSERT_NO_FATAL_FAILURE(fixture.Add("Newer.epub", CoverOf(PlainPng(0)), /*opened=*/false));
    ASSERT_NO_FATAL_FAILURE(fixture.Run());
    EXPECT_EQ(fixture.SizeAt(0).Empty(), !open);
    for (std::size_t row = open ? 1 : 0; row < fixture.books.size(); ++row) {
      EXPECT_EQ(fixture.covers.Picture(row), std::nullopt);
    }
  }
}

TEST(LibraryCovers, HasNoRoomForAnOpenBookWithoutACover) {
  Fixture fixture;
  auto files = CoverOf(PlainPng(0));
  files[0].cover = false;
  ASSERT_NO_FATAL_FAILURE(fixture.Add("Open.epub", files));
  ASSERT_NO_FATAL_FAILURE(fixture.Add("Other.epub", CoverOf(PlainPng(0))));
  ASSERT_NO_FATAL_FAILURE(fixture.OpenFirst());
  ASSERT_NO_FATAL_FAILURE(fixture.Run());
  EXPECT_EQ(fixture.covers.Picture(0), std::nullopt);
  EXPECT_EQ(fixture.SizeAt(1), kRoom);
}

TEST(LibraryCovers, LeavesTheFrameOfACoverThatItCannotMakeAndGoesOn) {
  Fixture fixture;
  ASSERT_NO_FATAL_FAILURE(fixture.Add("Bad.epub", CoverOf({'n', 'o', 't', ' ', 'a', ' ', 'P', 'N', 'G'})));
  ASSERT_NO_FATAL_FAILURE(fixture.Add("Good.epub", CoverOf(PlainPng(0))));
  ASSERT_NO_FATAL_FAILURE(fixture.Run());
  EXPECT_EQ(fixture.covers.Picture(0), kFrame);
  EXPECT_EQ(fixture.SizeAt(1), kRoom);
  EXPECT_TRUE(fixture.device.Said("library: could not make the cover in row 1 of the page ("));
  EXPECT_TRUE(fixture.device.Said("library: made 1 cover and found 0 in "));
}

TEST(LibraryCovers, LeavesTheFramesOfCoversThatTheBytesHaveNoRoomFor) {
  Fixture fixture;
  ASSERT_NO_FATAL_FAILURE(fixture.AddMany(5));
  // While PagePictures makes a cover, it needs a little more memory than the
  // bitmap, for one record.
  const std::size_t each = bn::draw::PictureBytes(kRoom.width, kRoom.height);
  fixture.bytes.fill(std::uint8_t{0xA5});
  const std::size_t room = (3 * each) + 100 + LibraryCovers::kBundleBytes;
  ASSERT_NO_FATAL_FAILURE(fixture.Run(room));
  for (std::size_t row = 0; row < 5; ++row) {
    EXPECT_EQ(fixture.SizeAt(row), (row < 3 ? kRoom : RowPictureSize{})) << row;
    EXPECT_TRUE(fixture.covers.Picture(row).has_value());
  }
  for (std::size_t row = 0; row < 3; ++row) {
    EXPECT_EQ(fixture.InkOf(row), 3 - (row % 3)) << "a later book left it as it was";
  }
  EXPECT_TRUE(std::ranges::all_of(std::span(fixture.bytes).subspan(room), [](auto byte) { return byte == 0xA5; }));
}

TEST(LibraryCovers, MakesTheOpenBooksCoverAloneWithoutRoomForAnotherBundle) {
  Fixture fixture;
  ASSERT_NO_FATAL_FAILURE(fixture.AddMany(3));
  ASSERT_NO_FATAL_FAILURE(fixture.OpenFirst());
  ASSERT_NO_FATAL_FAILURE(fixture.Run(LibraryCovers::kBundleBytes));
  EXPECT_FALSE(fixture.SizeAt(0).Empty());
  EXPECT_EQ(fixture.covers.Picture(1), kBlank);
  EXPECT_EQ(fixture.covers.Picture(2), kBlank);
  EXPECT_TRUE(fixture.device.Said("in row 2 of the page (no memory to open its bundle)"));
}

TEST(LibraryCovers, OpensBundlesInBytesThatBeginAnywhere) {
  // The address of the bundle's page must be a multiple of four, wherever the
  // bytes end.
  Fixture fixture;
  ASSERT_NO_FATAL_FAILURE(fixture.AddMany(3));
  for (std::size_t less = 0; less < 5; ++less) {
    SCOPED_TRACE(less);
    ASSERT_NO_FATAL_FAILURE(fixture.Run(fixture.bytes.size() - less));
    for (std::size_t row = 0; row < 3; ++row) {
      EXPECT_EQ(fixture.SizeAt(row), kRoom);
      EXPECT_EQ(fixture.InkOf(row), 3 - (row % 3));
    }
  }
}

TEST(LibraryCovers, GivesEverythingBackWhereverItStops) {
  // Stop after each possible number of steps, and then make the whole page. The
  // page has the open book, another book with a bundle, and a book that has
  // never been opened.
  Fixture fixture;
  ASSERT_NO_FATAL_FAILURE(fixture.AddMany(2));
  ASSERT_NO_FATAL_FAILURE(fixture.AddUnread("New.epub", CoverOf(PlainPng(0))));
  fixture.ReadIndex();
  ASSERT_NO_FATAL_FAILURE(fixture.ReadTitle(2));
  ASSERT_NO_FATAL_FAILURE(fixture.OpenFirst());
  std::size_t steps = 0;
  for (bool ended = false; !ended; ++steps) {
    ASSERT_LT(steps, 10'000U);
    std::erase_if(fixture.device.storage.entries, [](const auto& entry) { return entry.first.starts_with("/cache/"); });
    fixture.Begin();
    for (std::size_t step = 0; step < steps && !ended; ++step) {
      ended = !fixture.covers.Step();
    }
    std::array<RowPictureSize, 3> ready{};
    for (std::size_t row = 0; row < ready.size(); ++row) {
      ready.at(row) = fixture.SizeAt(row);
    }
    fixture.covers.Stop();
    EXPECT_FALSE(fixture.covers.Working());
    EXPECT_FALSE(fixture.covers.Step());
    fixture.ExpectNothingHeld();
    for (std::size_t row = 0; row < ready.size(); ++row) {
      EXPECT_EQ(fixture.SizeAt(row), ready.at(row)) << "those that are ready stay";
    }
    if (::testing::Test::HasFailure()) {
      FAIL() << "after " << steps << " steps";
    }
  }
  EXPECT_GT(steps, 10U);
  ASSERT_NO_FATAL_FAILURE(fixture.Run());
  EXPECT_EQ(fixture.SizeAt(2), kRoom);
}

class LibraryCoversOnAFailingCard : public ::testing::TestWithParam<bool> {};

TEST_P(LibraryCoversOnAFailingCard, EndsWhereverItFailsAndMakesThePageOnceTheCardWorks) {
  const bool opened = GetParam();
  std::size_t reads = 0;
  {
    Fixture fixture;
    ASSERT_NO_FATAL_FAILURE(fixture.AddMany(3, opened));
    ASSERT_NO_FATAL_FAILURE(fixture.Run());
    reads = fixture.device.storage.reads.size();
  }
  ASSERT_GT(reads, 10U);
  Fixture fixture;
  ASSERT_NO_FATAL_FAILURE(fixture.AddMany(3, opened));
  std::size_t left = 0;
  fixture.device.storage.onRead = [&fixture, &left](const auto&) {
    fixture.device.storage.failReads = left == 0;
    left -= left == 0 ? 0 : 1;
  };
  for (std::size_t good = 0; good < reads; ++good) {
    SCOPED_TRACE(good);
    std::erase_if(fixture.device.storage.entries, [](const auto& entry) { return entry.first.starts_with("/cache/"); });
    left = good;
    ASSERT_NO_FATAL_FAILURE(fixture.Run());
  }
  left = 1'000'000;
  ASSERT_NO_FATAL_FAILURE(fixture.Run());
  for (std::size_t row = 0; row < 3; ++row) {
    EXPECT_EQ(fixture.SizeAt(row), kRoom);
  }
}

INSTANTIATE_TEST_SUITE_P(BooksOpenedAndNew, LibraryCoversOnAFailingCard, ::testing::Bool());

TEST(LibraryCovers, TakesTheFirstRowsOfAPageWithMoreThanItKeeps) {
  Fixture fixture;
  ASSERT_NO_FATAL_FAILURE(fixture.AddMany(LibraryCovers::kMostRows + 2));
  ASSERT_NO_FATAL_FAILURE(fixture.OpenFirst());
  ASSERT_NO_FATAL_FAILURE(fixture.Run());
  for (std::size_t row = 0; row < fixture.books.size(); ++row) {
    EXPECT_EQ(fixture.SizeAt(row).Empty(), row >= LibraryCovers::kMostRows) << row;
  }
}

TEST(LibraryCovers, HasNothingWithoutPicturesOrOnceItHasForgotten) {
  Fixture fixture;
  ASSERT_NO_FATAL_FAILURE(fixture.AddMany(2));
  fixture.covers.Begin({.books = fixture.books, .rows = fixture.rows, .room = kRoom});
  EXPECT_FALSE(fixture.covers.Working());
  EXPECT_EQ(fixture.covers.Picture(0), std::nullopt);
  ASSERT_NO_FATAL_FAILURE(fixture.Run());
  EXPECT_NE(fixture.covers.Picture(0), std::nullopt);
  fixture.covers.Forget();
  EXPECT_EQ(fixture.covers.Picture(0), std::nullopt);
  EXPECT_TRUE(fixture.covers.Bytes().empty());
}

}  // namespace

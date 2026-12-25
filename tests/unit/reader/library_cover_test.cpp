#include "reader/library_cover.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "bundle_builder.h"
#include "core/block_file.h"
#include "core/clock.h"
#include "core/storage.h"
#include "epub/bundle.h"
#include "epub/package.h"
#include "picture_books.h"
#include "picture_files.h"
#include "png_builder.h"
#include "reader/cover_search.h"
#include "reader/page_memory.h"
#include "reader/page_pictures.h"
#include "reader/row_picture.h"
#include "storage_fakes.h"

namespace {

using bn::reader::CoverSearch;
using bn::reader::LibraryCover;
using bn::reader::RowPicture;
using bn::reader::RowPictureSize;
using bn::test::PictureFile;

constexpr std::string_view kEpub = "/books/book.epub";
// The room for a cover on an X4.
constexpr RowPictureSize kRoom{.width = 67, .height = 101};

// A clock that advances a little each time it is read.
class SteppingClock final : public bn::core::Clock {
 public:
  std::uint64_t NowUs() noexcept override {
    now += 10;
    return now;
  }
  std::uint64_t now = 0;
};

// A PNG `width` by `height`, every pixel of it at `gray`.
std::vector<std::uint8_t> PlainPng(std::uint32_t width, std::uint32_t height, std::uint8_t gray = 0) {
  bn::test::PngPicture picture;
  picture.width = width;
  picture.height = height;
  picture.rows.assign(std::size_t{width} * height, gray);
  return bn::test::PngFor(picture, std::vector<std::uint8_t>(height, 0));
}

// A book's pictures: `others` that are not its cover, and then the cover.
std::vector<PictureFile> CoverAfter(std::size_t others, std::vector<std::uint8_t> cover) {
  std::vector<PictureFile> files;
  files.reserve(others + 1);
  for (std::size_t i = 0; i < others; ++i) {
    files.push_back({.name = "OEBPS/" + std::to_string(i) + ".png", .bytes = PlainPng(2, 2)});
  }
  files.push_back({.name = "OEBPS/cover.png", .bytes = std::move(cover), .cover = true});
  return files;
}

// A card with one book, whose bundle Open() opens; and its cover.
struct Fixture {
  Fixture() { EXPECT_EQ(storage.Start(), bn::core::StorageStatus::kOk); }

  void Open(const std::vector<PictureFile>& files) {
    const std::vector<bn::test::BookChapter> chapters = {
        {.imported = true, .blocks = {bn::test::BookParagraph("text")}}};
    ASSERT_TRUE(bn::test::PutPictureBook(storage, std::string(kEpub), "/book.bundle", files, chapters));
    ASSERT_EQ(file.Open(storage, "/book.bundle", bn::core::OpenMode::kRead), bn::core::StorageStatus::kOk);
    ASSERT_EQ(bundle.Open(file), bn::epub::BundleStatus::kOk);
    pictures.Book(bundle, kEpub);
    cover.Use(bundle, pictures, bytes);
  }

  // Runs the cover from its beginning to its end.
  void Run(RowPictureSize room = kRoom) {
    storage.reads.clear();
    ASSERT_TRUE(cover.Due());
    cover.Begin(room);
    for (int step = 0; cover.Step(); ++step) {
      ASSERT_TRUE(cover.Working());
      ASSERT_LT(step, 100'000);
    }
    EXPECT_FALSE(cover.Working() || cover.Searching() || cover.Due());
  }
  // The next visit to the library.
  void Again() { cover.Use(bundle, pictures, bytes); }

  bool ReadTheEpub() const {
    return std::ranges::any_of(storage.reads, [](const auto& read) { return read.path == kEpub; });
  }
  // The ink of the cover's pixel at `x` and `y`, as a glyph's picture holds it.
  unsigned InkAt(std::size_t x, std::size_t y) const {
    const std::size_t pixel = (y * cover.Size().width) + x;
    return (std::uint32_t{bytes.at(pixel / 4)} >> (6 - ((pixel % 4) * 2))) & 3U;
  }

  SteppingClock clock;
  bn::test::FakeStorage storage;
  std::array<std::uint8_t, 4096> buffer{};
  bn::core::BlockFile file{buffer};
  alignas(4) std::array<std::uint8_t, bn::epub::kBundlePageBytes> bundlePage{};
  bn::epub::Bundle bundle{bundlePage};
  bn::reader::PagePictures pictures{storage, clock, "/cache", 4, 480};
  std::array<std::uint8_t, bn::reader::PageMemory::kLetterBytes> bytes{};
  LibraryCover cover;
};

TEST(CoverSearch, ReadsAStatedNumberOfRecordsAStepUntilItFindsTheCover) {
  constexpr std::size_t kStep = CoverSearch::kRecordsPerStep;
  for (const std::size_t before : {std::size_t{0}, kStep - 1, kStep, (2 * kStep) + 3}) {
    SCOPED_TRACE(before);
    Fixture fixture;
    std::vector<PictureFile> files = CoverAfter(before, PlainPng(20, 30));
    files.push_back({.name = "OEBPS/last.png", .bytes = PlainPng(2, 2)});
    ASSERT_NO_FATAL_FAILURE(fixture.Open(files));
    CoverSearch search;
    // Again from the first picture each time that it begins.
    for (int time = 0; time < 2; ++time) {
      search.Begin();
      EXPECT_FALSE(search.Found());
      std::size_t steps = 1;
      while (search.Step(fixture.bundle)) {
        EXPECT_FALSE(search.Found());
        ++steps;
      }
      EXPECT_EQ(steps, (before / kStep) + 1);
      if (!search.Found()) {
        FAIL() << "the book has a cover";
      }
      EXPECT_EQ(search.Found()->number, before);
      EXPECT_NE(search.Found()->file.flags & bn::epub::kBundleFileCover, 0);
    }
  }
}

TEST(CoverSearch, FindsNothingInABookWithoutACover) {
  for (const std::size_t pictures : {std::size_t{0}, std::size_t{3}, 2 * CoverSearch::kRecordsPerStep}) {
    Fixture fixture;
    std::vector<PictureFile> files = CoverAfter(pictures, PlainPng(2, 2));
    files.pop_back();
    ASSERT_NO_FATAL_FAILURE(fixture.Open(files));
    CoverSearch search;
    search.Begin();
    std::size_t steps = 1;
    while (search.Step(fixture.bundle)) {
      ++steps;
    }
    EXPECT_EQ(steps, std::max<std::size_t>(1, pictures / CoverSearch::kRecordsPerStep));
    EXPECT_FALSE(search.Found());
  }
}

TEST(LibraryCover, MakesTheCoverAsLargeAsFitsInItsRoom) {
  struct Shape {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    RowPictureSize made = {};
  };
  for (const Shape& shape : {Shape{.width = 200, .height = 300, .made = {.width = 67, .height = 100}},
                             Shape{.width = 100, .height = 400, .made = {.width = 25, .height = 101}},
                             Shape{.width = 134, .height = 100, .made = {.width = 67, .height = 50}}}) {
    SCOPED_TRACE(shape.width);
    Fixture fixture;
    ASSERT_NO_FATAL_FAILURE(fixture.Open(CoverAfter(2, PlainPng(shape.width, shape.height))));
    EXPECT_EQ(fixture.cover.Picture(), std::nullopt);
    ASSERT_NO_FATAL_FAILURE(fixture.Run());
    EXPECT_EQ(fixture.cover.Size(), shape.made)
        << int{fixture.cover.Size().width} << " by " << int{fixture.cover.Size().height};
    EXPECT_TRUE(fixture.cover.Made());
    EXPECT_EQ(fixture.cover.Why(), nullptr);
    if (const std::optional<RowPicture> picture = fixture.cover.Picture()) {
      EXPECT_EQ(picture->at, 0U);
      EXPECT_EQ(picture->size, shape.made);
    } else {
      ADD_FAILURE() << "the cover is ready";
    }
    // Black from its first pixel to its last.
    EXPECT_EQ(fixture.InkAt(0, 0), 3U);
    EXPECT_EQ(fixture.InkAt(shape.made.width - 1U, shape.made.height - 1U), 3U);
    // The library gets the memory back that the pictures were made in.
    EXPECT_FALSE(fixture.pictures.Any());
    EXPECT_EQ(fixture.storage.OpenCount(), 1) << "the bundle alone";
  }
}

TEST(LibraryCover, FindsACoverThatTheCacheHasAndLeavesTheEpubClosed) {
  Fixture fixture;
  ASSERT_NO_FATAL_FAILURE(fixture.Open(CoverAfter(0, PlainPng(200, 300))));
  ASSERT_NO_FATAL_FAILURE(fixture.Run());
  EXPECT_TRUE(fixture.ReadTheEpub());
  const RowPictureSize size = fixture.cover.Size();

  fixture.bytes.fill(std::uint8_t{0});
  fixture.Again();
  ASSERT_NO_FATAL_FAILURE(fixture.Run());
  EXPECT_EQ(fixture.cover.Size(), size);
  EXPECT_FALSE(fixture.cover.Made());
  EXPECT_FALSE(fixture.ReadTheEpub());
  EXPECT_EQ(fixture.InkAt(0, 0), 3U);

  // Another room has another size of it, and the cache then has both.
  constexpr RowPictureSize kLarger{.width = 78, .height = 117};
  fixture.Again();
  ASSERT_NO_FATAL_FAILURE(fixture.Run(kLarger));
  EXPECT_EQ(fixture.cover.Size(), kLarger);
  EXPECT_TRUE(fixture.cover.Made());
  for (const RowPictureSize room : {kRoom, kLarger}) {
    fixture.Again();
    ASSERT_NO_FATAL_FAILURE(fixture.Run(room));
    EXPECT_EQ(fixture.cover.Size(), room == kRoom ? size : kLarger);
    EXPECT_FALSE(fixture.cover.Made());
    EXPECT_FALSE(fixture.ReadTheEpub());
  }
}

TEST(LibraryCover, MakesACoverAgainWhereTheCacheHasLostIt) {
  Fixture fixture;
  ASSERT_NO_FATAL_FAILURE(fixture.Open(CoverAfter(0, PlainPng(200, 300))));
  ASSERT_NO_FATAL_FAILURE(fixture.Run());
  const RowPictureSize size = fixture.cover.Size();
  std::erase_if(fixture.storage.entries, [](const auto& entry) { return entry.first.starts_with("/cache/"); });
  // The cache knows what it holds until a device starts again.
  Fixture next;
  next.storage.entries = fixture.storage.entries;
  ASSERT_NO_FATAL_FAILURE(next.Open(CoverAfter(0, PlainPng(200, 300))));
  ASSERT_NO_FATAL_FAILURE(next.Run());
  EXPECT_EQ(next.cover.Size(), size);
  EXPECT_TRUE(next.cover.Made());
  EXPECT_TRUE(next.ReadTheEpub());
  EXPECT_EQ(next.InkAt(0, 0), 3U);
}

TEST(LibraryCover, ShowsEachBooksOwnCoverOneAfterAnother) {
  Fixture first;
  ASSERT_NO_FATAL_FAILURE(first.Open(CoverAfter(0, PlainPng(200, 300))));
  ASSERT_NO_FATAL_FAILURE(first.Run());
  EXPECT_EQ(first.cover.Size(), (RowPictureSize{.width = 67, .height = 100}));
  // The second book's cover has another number, and another shape than its other
  // pictures, which are square.
  Fixture second;
  ASSERT_NO_FATAL_FAILURE(second.Open(CoverAfter(3, PlainPng(300, 150))));
  first.cover.Use(second.bundle, second.pictures, first.bytes);
  ASSERT_NO_FATAL_FAILURE(first.Run());
  EXPECT_EQ(first.cover.Size().width, 67U);
  EXPECT_LT(first.cover.Size().height, 40U);
}

TEST(LibraryCover, TakesThePlaceOfThePicturesOfTheViewersPage) {
  Fixture fixture;
  std::vector<PictureFile> files = CoverAfter(1, PlainPng(200, 300));
  files[0].bytes = {'n', 'o', ' ', 'p', 'i', 'c', 't', 'u', 'r', 'e'};
  ASSERT_NO_FATAL_FAILURE(fixture.Open(files));
  ASSERT_NO_FATAL_FAILURE(fixture.Run());
  const RowPictureSize size = fixture.cover.Size();
  // The page that the viewer showed had a small picture that cannot be made.
  fixture.pictures.Clear();
  std::span<std::uint8_t> room = fixture.bytes;
  std::uint32_t used = 0;
  fixture.bytes.fill(std::uint8_t{0});
  ASSERT_NE(fixture.pictures.AddOwn(0, 2, 2, room, used), bn::reader::PagePictures::kNone);
  fixture.Again();
  ASSERT_NO_FATAL_FAILURE(fixture.Run());
  EXPECT_FALSE(fixture.ReadTheEpub()) << "the cover is in the cache";
  EXPECT_EQ(fixture.cover.Size(), size);
  EXPECT_EQ(fixture.InkAt(0, 0), 3U);
  EXPECT_EQ(fixture.InkAt(size.width - 1U, size.height - 1U), 3U);
}

TEST(LibraryCover, GivesUpWhereTheCardDamagesEveryCopyInTheCache) {
  Fixture fixture;
  ASSERT_NO_FATAL_FAILURE(fixture.Open(CoverAfter(0, PlainPng(200, 300))));
  ASSERT_NO_FATAL_FAILURE(fixture.Run());
  // Each read of a file of the cache changes the last byte of the rows of each
  // picture in it.
  fixture.storage.onRead = [&fixture](const auto& read) {
    if (read.path.starts_with("/cache/")) {
      auto& data = fixture.storage.entries[read.path].data;
      for (const bn::test::StoredPicture& picture : bn::test::StoredPictures(data)) {
        ++data[picture.RowsEnd() - 1];
      }
    }
  };
  fixture.Again();
  // Run() fails if the cover is made again and again.
  ASSERT_NO_FATAL_FAILURE(fixture.Run());
  EXPECT_NE(fixture.cover.Why(), nullptr);
  EXPECT_EQ(fixture.cover.Picture(), RowPicture{}) << "the frame stays empty";
}

TEST(LibraryCover, HasAnEmptyFrameWhileItIsMadeAndWhereItCannotBe) {
  Fixture fixture;
  ASSERT_NO_FATAL_FAILURE(fixture.Open(CoverAfter(0, PlainPng(200, 300))));
  fixture.cover.Begin(kRoom);
  EXPECT_TRUE(fixture.cover.Searching());
  EXPECT_FALSE(fixture.cover.Picture()) << "the book may have none";
  ASSERT_TRUE(fixture.cover.Step());
  EXPECT_TRUE(fixture.cover.Working());
  EXPECT_FALSE(fixture.cover.Searching());
  if (const std::optional<RowPicture> picture = fixture.cover.Picture()) {
    EXPECT_TRUE(picture->size.Empty());
  } else {
    ADD_FAILURE() << "the cover is being made";
  }
  EXPECT_TRUE(fixture.cover.Size().Empty());

  Fixture damaged;
  ASSERT_NO_FATAL_FAILURE(damaged.Open(CoverAfter(0, {'n', 'o', 't', ' ', 'a', ' ', 'P', 'N', 'G'})));
  ASSERT_NO_FATAL_FAILURE(damaged.Run());
  EXPECT_NE(damaged.cover.Why(), nullptr);
  EXPECT_TRUE(damaged.cover.Size().Empty());
  if (const std::optional<RowPicture> picture = damaged.cover.Picture()) {
    EXPECT_TRUE(picture->size.Empty());
  } else {
    ADD_FAILURE() << "the book has a cover, whatever its file holds";
  }
}

TEST(LibraryCover, HasNothingForABookWithoutACoverOrWithADrawingForOne) {
  std::vector<PictureFile> none = CoverAfter(2, PlainPng(2, 2));
  none.pop_back();
  std::vector<PictureFile> drawing = CoverAfter(2, {'<', 's', 'v', 'g', '/', '>'});
  drawing.back().kind = bn::epub::MediaType::kSvg;
  for (const std::vector<PictureFile>& files : {none, drawing}) {
    Fixture fixture;
    ASSERT_NO_FATAL_FAILURE(fixture.Open(files));
    ASSERT_NO_FATAL_FAILURE(fixture.Run());
    EXPECT_FALSE(fixture.cover.Picture());
    EXPECT_EQ(fixture.cover.Why(), nullptr);
    EXPECT_TRUE(fixture.cover.Size().Empty());
    EXPECT_FALSE(fixture.ReadTheEpub());
  }
}

TEST(LibraryCover, IsDueAgainAfterItIsStoppedAtAnyStep) {
  // Each number of steps from none to more than it takes.
  bool ended = false;
  for (int most = 0; !ended; ++most) {
    ASSERT_LT(most, 10'000);
    Fixture fixture;
    ASSERT_NO_FATAL_FAILURE(fixture.Open(CoverAfter(0, PlainPng(20, 30))));
    fixture.cover.Begin(kRoom);
    int steps = 0;
    while (steps < most && fixture.cover.Step()) {
      ++steps;
    }
    ended = !fixture.cover.Working();
    fixture.cover.Stop();
    EXPECT_FALSE(fixture.pictures.Any()) << most;
    EXPECT_EQ(fixture.storage.OpenCount(), 1) << most;
    EXPECT_EQ(fixture.cover.Due(), !ended) << most;
    if (ended) {
      EXPECT_FALSE(fixture.cover.Size().Empty()) << "a cover that is ready stays";
      continue;
    }
    ASSERT_NO_FATAL_FAILURE(fixture.Run());
    EXPECT_EQ(fixture.cover.Size(), (RowPictureSize{.width = 67, .height = 100})) << most;
  }
}

TEST(LibraryCover, IsNotDueWithoutABook) {
  Fixture fixture;
  EXPECT_FALSE(fixture.cover.Due());
  EXPECT_TRUE(fixture.cover.Bytes().empty());
  ASSERT_NO_FATAL_FAILURE(fixture.Open(CoverAfter(0, PlainPng(200, 300))));
  EXPECT_TRUE(fixture.cover.Due());
  EXPECT_EQ(fixture.cover.Bytes().data(), fixture.bytes.data());
  ASSERT_NO_FATAL_FAILURE(fixture.Run());
  fixture.cover.Forget();
  EXPECT_FALSE(fixture.cover.Due());
  EXPECT_FALSE(fixture.cover.Picture());
  EXPECT_TRUE(fixture.cover.Bytes().empty());
}

}  // namespace

#include "reader/page_pictures.h"

#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include "core/block_file.h"
#include "epub/bundle.h"
#include "epub/package.h"
#include "gif_builder.h"
#include "picture_books.h"
#include "png_builder.h"
#include "storage_fakes.h"
#include "trace_fakes.h"

namespace {

using bn::epub::MediaType;
using bn::reader::PagePictures;
using bn::test::PictureFile;
using State = PagePictures::State;
using Bytes = std::vector<std::uint8_t>;

constexpr std::array<std::uint8_t, 4> kLevels = {0, 85, 170, 255};

// The level of a test picture's pixel. It is one of the four levels, so that a
// picture made at its own size in four levels comes out unchanged.
unsigned LevelAt(std::uint32_t x, std::uint32_t y) { return (x + (2 * y)) % 4; }

// An 8-bit gray PNG of those levels.
Bytes LevelsPng(std::uint32_t width, std::uint32_t height) {
  bn::test::PngPicture picture;
  picture.width = width;
  picture.height = height;
  for (std::uint32_t y = 0; y < height; ++y) {
    for (std::uint32_t x = 0; x < width; ++x) {
      picture.rows.push_back(kLevels[LevelAt(x, y)]);
    }
  }
  const std::vector<std::uint8_t> filters(height, 0);
  return bn::test::PngFor(picture, filters);
}

// A GIF of those levels, whose color table holds the four levels, with its rows
// interlaced if `interlaced` is true.
Bytes LevelsGif(std::uint32_t width, std::uint32_t height, bool interlaced = false) {
  bn::test::GifImage image;
  image.width = static_cast<std::uint16_t>(width);
  image.height = static_cast<std::uint16_t>(height);
  image.interlaced = interlaced;
  for (std::uint32_t y = 0; y < height; ++y) {
    for (std::uint32_t x = 0; x < width; ++x) {
      image.indices.push_back(static_cast<std::uint8_t>(LevelAt(x, y)));
    }
  }
  std::vector<bn::test::GifColour> table;
  table.reserve(kLevels.size());
  for (const std::uint8_t level : kLevels) {
    table.push_back({level, level, level});
  }
  bn::test::GifFile gif;
  gif.Screen(image.width, image.height, table).Image(image).End();
  return gif.Bytes();
}

// Whether picture `index`, `width` pixels wide, returns its first row.
bool HasRow(PagePictures& pictures, std::uint32_t index, std::size_t width) {
  std::vector<std::uint8_t> ink(width);
  return pictures.Row(index, 0, ink);
}

struct Fixture {
  Fixture() {
    EXPECT_EQ(storage.Start(), bn::core::StorageStatus::kOk);
    EXPECT_EQ(storage.MakeDirectory("/pages"), bn::core::StorageStatus::kOk);
  }

  // Opens the bundle at `path` and passes it to `pictures`.
  void Open(const std::string& path) {
    file.Close();
    ASSERT_EQ(file.Open(storage, path, bn::core::OpenMode::kRead), bn::core::StorageStatus::kOk);
    ASSERT_EQ(bundle.Open(file), bn::epub::BundleStatus::kOk);
    pictures.Book(bundle, path);
  }
  // Makes the page's pictures, and returns how many steps that took.
  int Make() {
    pictures.BeginMaking();
    int steps = 0;
    while (pictures.Step()) {
      ++steps;
    }
    return steps;
  }
  // Each row of picture `index`, as ink.
  std::vector<Bytes> Rows(std::uint32_t index, std::uint16_t width, std::uint16_t height) {
    std::vector<Bytes> rows;
    for (std::uint32_t y = 0; y < height; ++y) {
      Bytes ink(width);
      if (!pictures.Row(index, y, ink)) {
        break;
      }
      rows.push_back(ink);
    }
    return rows;
  }

  bn::test::FakeStorage storage;
  bn::test::FakeClock clock;
  std::array<std::uint8_t, 4096> buffer{};
  bn::core::BlockFile file{buffer};
  alignas(4) std::array<std::uint8_t, bn::epub::kBundlePageBytes> page{};
  bn::epub::Bundle bundle{page};
  PagePictures pictures{storage, clock, "/.picture-cache", 4, 100};
};

TEST(PagePictures, MakesAPictureFromTheEpubBesideItsBundleAndSuppliesItsRowsAsInk) {
  for (const bool deflate : {true, false}) {
    Fixture fixture;
    const std::vector<PictureFile> files = {{.name = "OEBPS/a.png", .bytes = LevelsPng(12, 6)}};
    ASSERT_TRUE(
        bn::test::PutPictureBook(fixture.storage, "/pages/book.epub", "/pages/book.bundle", files, {}, deflate));
    fixture.Open("/pages/book.bundle");
    EXPECT_EQ(fixture.pictures.Add(0, 12, 6), 0U);
    EXPECT_EQ(fixture.pictures.StateOf(0), State::kWaiting);
    EXPECT_GT(fixture.Make(), 0);
    ASSERT_EQ(fixture.pictures.StateOf(0), State::kKept) << fixture.pictures.Note(0);
    EXPECT_TRUE(fixture.pictures.Made(0));
    EXPECT_TRUE(fixture.pictures.EpubFound());
    EXPECT_EQ(fixture.pictures.EpubPath(), "/pages/book.epub");
    EXPECT_STREQ(fixture.pictures.KindName(0), "gray");
    EXPECT_EQ(fixture.pictures.ReadWidth(0), 12U);
    EXPECT_EQ(fixture.pictures.ReadHeight(0), 6U);
    // Black, level 0, is the most ink.
    const std::vector<Bytes> rows = fixture.Rows(0, 12, 6);
    ASSERT_EQ(rows.size(), 6U);
    for (std::uint32_t y = 0; y < 6; ++y) {
      for (std::uint32_t x = 0; x < 12; ++x) {
        EXPECT_EQ(rows[y][x], 3 - LevelAt(x, y)) << x << "," << y;
      }
    }
    // Reading the rows again from the first row, as the panel does when it
    // requests them for its grays, returns the same rows.
    EXPECT_EQ(fixture.Rows(0, 12, 6), rows);
  }
}

TEST(PagePictures, MakesAGifAsItMakesAPng) {
  Fixture fixture;
  const std::vector<PictureFile> files = {{.name = "OEBPS/a.gif", .bytes = LevelsGif(12, 6), .kind = MediaType::kGif}};
  ASSERT_TRUE(bn::test::PutPictureBook(fixture.storage, "/pages/book.epub", "/pages/book.bundle", files, {}));
  fixture.Open("/pages/book.bundle");
  EXPECT_EQ(fixture.pictures.Add(0, 12, 6), 0U);
  fixture.Make();
  ASSERT_EQ(fixture.pictures.StateOf(0), State::kKept) << fixture.pictures.Note(0);
  EXPECT_TRUE(fixture.pictures.Made(0));
  EXPECT_STREQ(fixture.pictures.FileName(0), "GIF");
  EXPECT_STREQ(fixture.pictures.KindName(0), "89a");
  EXPECT_EQ(fixture.pictures.ReadWidth(0), 12U);
  EXPECT_EQ(fixture.pictures.ReadHeight(0), 6U);
  const std::vector<Bytes> rows = fixture.Rows(0, 12, 6);
  ASSERT_EQ(rows.size(), 6U);
  for (std::uint32_t y = 0; y < 6; ++y) {
    for (std::uint32_t x = 0; x < 12; ++x) {
      EXPECT_EQ(rows[y][x], 3 - LevelAt(x, y)) << x << "," << y;
    }
  }
}

TEST(PagePictures, FindsTheEpubAtThePathThatTheImportCheckNamedTheBundleAfter) {
  const std::vector<std::pair<std::string, std::string>> cases = {
      {"/pages/alice.bundle", "/books/alice.epub"},
      {"/pages/fiction-alice.bundle", "/books/fiction/alice.epub"},
      {"/pages/a-b-c.bundle", "/books/a-b/c.epub"},
      {"/pages/a-b-c.bundle", "/books/a/b-c.epub"},
      {"/pages/top.bundle", "/top.epub"},
      {"/pages/x-y.bundle", "/x/y.epub"},
      {"/pages/fiction-alice.bundle", "/pages/fiction-alice.epub"},
  };
  for (const auto& [bundle, epub] : cases) {
    Fixture fixture;
    const std::vector<PictureFile> files = {{.name = "a.png", .bytes = LevelsPng(4, 4)}};
    ASSERT_TRUE(bn::test::PutPictureBook(fixture.storage, epub, bundle, files, {}));
    fixture.Open(bundle);
    ASSERT_EQ(fixture.pictures.Add(0, 4, 4), 0U);
    fixture.Make();
    EXPECT_EQ(fixture.pictures.StateOf(0), State::kKept) << bundle << " of " << epub;
    EXPECT_EQ(fixture.pictures.EpubPath(), epub);
  }
}

TEST(PagePictures, SkipsAFileWithTheEpubsNameThatIsNotTheBundlesEpubAndReportsAMissingEpub) {
  Fixture fixture;
  const std::vector<PictureFile> files = {{.name = "OEBPS/a.png", .bytes = LevelsPng(8, 8)}};
  ASSERT_TRUE(bn::test::PutPictureBook(fixture.storage, "/books/alice.epub", "/pages/alice.bundle", files, {}));
  // Beside it, as long as its EPUB and with another file in it; and in a
  // folder, of another length.
  const std::vector<PictureFile> others = {{.name = "OEBPS/b.png", .bytes = LevelsPng(8, 8)}};
  fixture.storage.Put("/pages/alice.epub", bn::test::PictureEpub(others));
  ASSERT_EQ(fixture.storage.Contents("/pages/alice.epub").size(), fixture.storage.Contents("/books/alice.epub").size());
  fixture.Open("/pages/alice.bundle");
  ASSERT_EQ(fixture.pictures.Add(0, 8, 8), 0U);
  fixture.Make();
  EXPECT_EQ(fixture.pictures.StateOf(0), State::kKept) << fixture.pictures.Note(0);
  EXPECT_EQ(fixture.pictures.EpubPath(), "/books/alice.epub");

  // With its EPUB removed, and the picture made at another size so that the
  // cache does not have it.
  fixture.pictures.NoBook();  // It holds the EPUB open while its book is open.
  ASSERT_EQ(fixture.storage.Remove("/books/alice.epub"), bn::core::StorageStatus::kOk);
  fixture.Open("/pages/alice.bundle");
  ASSERT_EQ(fixture.pictures.Add(0, 4, 4), 0U);
  fixture.Make();
  EXPECT_EQ(fixture.pictures.StateOf(0), State::kNotShown);
  EXPECT_STREQ(fixture.pictures.Note(0), "the viewer did not find its EPUB");
  EXPECT_FALSE(fixture.pictures.EpubFound());
  EXPECT_FALSE(HasRow(fixture.pictures, 0, 4));
}

TEST(PagePictures, FindsTheBundlesEpubEvenIfTheFileWasWrittenAtAnotherTime) {
  Fixture fixture;
  const std::vector<PictureFile> files = {{.name = "a.png", .bytes = LevelsPng(4, 4)}};
  ASSERT_TRUE(bn::test::PutPictureBook(fixture.storage, "/books/book.epub", "/pages/book.bundle", files, {}));
  // The EPUB is copied again, as from a computer to a card: the same bytes,
  // written later.
  const Bytes epub = fixture.storage.Contents("/books/book.epub");
  fixture.storage.Put("/books/book.epub", epub);
  fixture.Open("/pages/book.bundle");
  ASSERT_EQ(fixture.pictures.Add(0, 4, 4), 0U);
  fixture.Make();
  EXPECT_EQ(fixture.pictures.StateOf(0), State::kKept) << fixture.pictures.Note(0);
  EXPECT_EQ(fixture.pictures.EpubPath(), "/books/book.epub");
}

TEST(PagePictures, ShowsAPictureTheCacheHasWithoutLookingForTheEpub) {
  Fixture fixture;
  const std::vector<PictureFile> files = {{.name = "a.png", .bytes = LevelsPng(10, 5)}};
  ASSERT_TRUE(bn::test::PutPictureBook(fixture.storage, "/pages/book.epub", "/pages/book.bundle", files, {}));
  fixture.Open("/pages/book.bundle");
  ASSERT_EQ(fixture.pictures.Add(0, 10, 5), 0U);
  fixture.Make();
  const std::vector<Bytes> rows = fixture.Rows(0, 10, 5);
  ASSERT_EQ(rows.size(), 5U);

  fixture.pictures.NoBook();
  ASSERT_EQ(fixture.storage.Remove("/pages/book.epub"), bn::core::StorageStatus::kOk);
  fixture.Open("/pages/book.bundle");
  ASSERT_EQ(fixture.pictures.Add(0, 10, 5), 0U);
  fixture.Make();
  EXPECT_EQ(fixture.pictures.StateOf(0), State::kKept);
  EXPECT_FALSE(fixture.pictures.Made(0));
  EXPECT_FALSE(fixture.pictures.EpubFound());
  EXPECT_EQ(fixture.Rows(0, 10, 5), rows);
}

TEST(PagePictures, ReportsWhyAPictureIsNotShown) {
  Fixture fixture;
  const std::vector<PictureFile> files = {
      {.name = "a.gif", .bytes = Bytes(20, 1), .kind = MediaType::kGif},
      {.name = "b.svg", .bytes = Bytes(20, 2), .kind = MediaType::kSvg},
      {.name = "c.png", .bytes = Bytes(20, 3), .kind = MediaType::kPng},
      {.name = "d.css", .bytes = Bytes(20, 4), .kind = MediaType::kCss},
      {.name = "e.png", .bytes = LevelsPng(4, 4), .kind = MediaType::kPng},
      {.name = "f.gif", .bytes = LevelsGif(4, 4, true), .kind = MediaType::kGif},
  };
  fixture.storage.Put("/pages/book.epub", bn::test::PictureEpub(files));
  bn::epub::BundleBook book;
  std::vector<bn::epub::BundleFile> records;
  ASSERT_TRUE(bn::test::DescribeEpub(fixture.storage, "/pages/book.epub", files, book, records));
  records[4].flags = 0;  // The package names it, and the EPUB does not have it.
  ASSERT_TRUE(bn::test::WriteBundle(fixture.storage, "/pages/book.bundle", {}, 700, book, records));
  fixture.Open("/pages/book.bundle");
  for (std::uint16_t number = 0; number < 7; ++number) {
    ASSERT_EQ(fixture.pictures.Add(number, 4, 4), number);
  }
  fixture.Make();
  const std::vector<std::string> said = {"not gif",
                                         "a drawing, which the viewer does not draw in a page yet",
                                         "not png",
                                         "not a kind of picture that the viewer reads",
                                         "its file is not in the book",
                                         "interlaced",
                                         "its file is not in the book"};
  for (std::uint32_t i = 0; i < 7; ++i) {
    EXPECT_EQ(fixture.pictures.StateOf(i), State::kNotShown) << i;
    ASSERT_NE(fixture.pictures.Note(i), nullptr) << i;
    EXPECT_EQ(std::string(fixture.pictures.Note(i)), said[i]) << i;
  }
}

TEST(PagePictures, DoesNotShowAPictureWithMorePixelsThanThePictureMakerAccepts) {
  // A screen of 4097 by 4097 with an image of one pixel: a file of a few bytes
  // that would produce many rows.
  bn::test::GifImage image;
  image.indices = {0};
  bn::test::GifFile gif;
  gif.Screen(4097, 4097, {{0, 0, 0}, {255, 255, 255}}).Image(image).End();
  Fixture fixture;
  const std::vector<PictureFile> files = {{.name = "a.gif", .bytes = gif.Bytes(), .kind = MediaType::kGif}};
  ASSERT_TRUE(bn::test::PutPictureBook(fixture.storage, "/pages/book.epub", "/pages/book.bundle", files, {}));
  fixture.Open("/pages/book.bundle");
  ASSERT_EQ(fixture.pictures.Add(0, 40, 40), 0U);
  fixture.Make();
  EXPECT_EQ(fixture.pictures.StateOf(0), State::kNotShown);
  ASSERT_NE(fixture.pictures.Note(0), nullptr);
  EXPECT_EQ(std::string(fixture.pictures.Note(0)), "too large");
}

TEST(PagePictures, RemakesAPictureWhoseMakingWasAbandoned) {
  Fixture fixture;
  const std::vector<PictureFile> files = {{.name = "a.png", .bytes = LevelsPng(40, 40)}};
  ASSERT_TRUE(bn::test::PutPictureBook(fixture.storage, "/pages/book.epub", "/pages/book.bundle", files, {}));
  fixture.Open("/pages/book.bundle");
  ASSERT_EQ(fixture.pictures.Add(0, 40, 40), 0U);
  fixture.pictures.BeginMaking();
  for (int step = 0; step < 40; ++step) {
    ASSERT_TRUE(fixture.pictures.Step());
  }
  // Part of the way through, the viewer requests another page.
  fixture.pictures.Clear();
  EXPECT_EQ(fixture.pictures.Count(), 0U);
  ASSERT_EQ(fixture.pictures.Add(0, 40, 40), 0U);
  fixture.Make();
  EXPECT_EQ(fixture.pictures.StateOf(0), State::kKept);
  EXPECT_TRUE(fixture.pictures.Made(0));
  const std::vector<Bytes> rows = fixture.Rows(0, 40, 40);
  ASSERT_EQ(rows.size(), 40U);
  EXPECT_EQ(rows[39][1], 3 - LevelAt(1, 39));
}

TEST(PagePictures, StoresNothingOfAPictureThatCannotBeReadInFull) {
  Fixture fixture;
  Bytes cut = LevelsPng(30, 30);
  cut.resize(cut.size() - 40);
  const std::vector<PictureFile> files = {{.name = "a.png", .bytes = cut}};
  ASSERT_TRUE(bn::test::PutPictureBook(fixture.storage, "/pages/book.epub", "/pages/book.bundle", files, {}));
  for (int time = 0; time < 2; ++time) {
    fixture.Open("/pages/book.bundle");
    ASSERT_EQ(fixture.pictures.Add(0, 30, 30), 0U);
    fixture.Make();
    EXPECT_EQ(fixture.pictures.StateOf(0), State::kNotShown) << time;
    ASSERT_NE(fixture.pictures.Note(0), nullptr);
    EXPECT_STREQ(fixture.pictures.Note(0), "truncated");
    // PagePictures looks for the picture again and does not find it cached.
    EXPECT_TRUE(fixture.pictures.Made(0));
    EXPECT_FALSE(HasRow(fixture.pictures, 0, 30));
  }
}

TEST(PagePictures, AddsNoMorePicturesThanAPageMayHaveAndNoneOfZeroSizeOrWiderThanThePage) {
  Fixture fixture;
  for (std::size_t i = 0; i < PagePictures::kMostPictures; ++i) {
    EXPECT_EQ(fixture.pictures.Add(0, 4, 4), i);
  }
  EXPECT_EQ(fixture.pictures.Add(0, 4, 4), PagePictures::kNone);
  fixture.pictures.Clear();
  EXPECT_EQ(fixture.pictures.Add(0, 0, 4), PagePictures::kNone);
  EXPECT_EQ(fixture.pictures.Add(0, 4, 0), PagePictures::kNone);
  EXPECT_EQ(fixture.pictures.Add(0, 101, 4), PagePictures::kNone);
  EXPECT_EQ(fixture.pictures.Add(0, 100, 4), 0U);
  // A picture that has not been made returns no rows.
  EXPECT_FALSE(HasRow(fixture.pictures, 0, 100));
  EXPECT_FALSE(HasRow(fixture.pictures, 1, 100));
}

}  // namespace

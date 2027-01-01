#include "books/page_pictures.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "app/screen_switcher.h"
#include "app/viewers.h"
#include "app_fixture.h"
#include "books/book_epub.h"
#include "books/card_paths.h"
#include "books/epub_cover.h"
#include "books/workspace.h"
#include "core/block_file.h"
#include "core/input.h"
#include "draw/dither.h"
#include "draw/fill.h"
#include "draw/fixed.h"
#include "draw/font.h"
#include "draw/picture_cache.h"
#include "draw/svg_render.h"
#include "epub/bundle.h"
#include "epub/package.h"
#include "font_image.h"
#include "gif_builder.h"
#include "input_fakes.h"
#include "job_fakes.h"
#include "jpeg_builder.h"
#include "picture_books.h"
#include "picture_files.h"
#include "png_builder.h"
#include "reader/book_viewer.h"
#include "reader/workspace_sizes.h"
#include "storage_fakes.h"
#include "trace_fakes.h"

namespace {

using bn::epub::MediaType;
using bn::reader::PagePictures;
using bn::test::PictureFile;
using State = PagePictures::State;
using Bytes = std::vector<std::uint8_t>;

constexpr std::array<std::uint8_t, 4> kLevels = {0, 85, 170, 255};

// Returns the gray level of a test picture's pixel: one of the panel's four
// levels, so that dithering does not change a picture that is shown at its own
// size.
unsigned LevelAt(std::uint32_t x, std::uint32_t y) { return (x + (2 * y)) % 4; }

// An 8-bit gray PNG of the levels of LevelAt().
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

// A GIF of the same levels, with the four levels in its color table.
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

// Returns whether Row() returns the first row of picture `index`, which is
// `width` pixels wide.
bool HasRow(PagePictures& pictures, std::uint32_t index, std::size_t width) {
  std::vector<std::uint8_t> ink(width);
  return pictures.Row(index, 0, ink);
}

struct Fixture {
  explicit Fixture(std::uint16_t pageWidth = 100) : pictures(storage, clock, "/.picture-cache", 4, pageWidth) {
    EXPECT_EQ(storage.Start(), bn::core::StorageStatus::kOk);
    EXPECT_EQ(storage.MakeDirectory("/pages"), bn::core::StorageStatus::kOk);
  }

  // Opens the bundle at `path`, and passes it to `pictures` with the path of
  // its EPUB.
  void Open(const std::string& path, const std::string& epub = "/pages/book.epub") {
    file.Close();
    ASSERT_EQ(file.Open(storage, path, bn::core::OpenMode::kRead), bn::core::StorageStatus::kOk);
    ASSERT_EQ(bundle.Open(file), bn::epub::BundleStatus::kOk);
    pictures.Book(bundle, epub);
  }
  // Makes the page's pictures. Returns the number of steps.
  int Make() {
    pictures.BeginMaking();
    int steps = 0;
    while (pictures.Step()) {
      ++steps;
    }
    return steps;
  }
  // Returns the rows of picture `index` as ink, up to the first row that Row()
  // does not return.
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
  PagePictures pictures;
};

TEST(PagePictures, UsesTheAppExecutorAndReturnsItWhenTheReaderCloses) {
  bn::test::ControlledJobs executor;
  const auto image = bn::test::FontImageBytes({bn::test::EmptyFace(0, 0, 20)});
  bn::reader::EpubCover cover;
  {
    bn::test::AppFixture fixture(executor);
    fixture.fonts = bn::core::MemoryByteMap(image);
    fixture.display.present = true;
    fixture.display.Resize({.width = 240, .height = 400});
    auto* switcher = bn::reader::ViewBookSwitcher(fixture.app, false, {}, {}, true, {});
    ASSERT_NE(switcher, nullptr);
    fixture.app.Start();
    ASSERT_EQ(switcher->Book().CurrentState(), bn::reader::BookViewer::State::kReady);
    auto& pictures = switcher->Book().Pictures();
    const std::vector<PictureFile> files = {{.name = "cover.png", .bytes = LevelsPng(100, 100), .cover = true}};
    fixture.storage.Put("/book.epub", bn::test::PictureEpub(files));
    bn::epub::BundleBook book;
    std::vector<bn::epub::BundleFile> records;
    ASSERT_TRUE(bn::test::DescribeEpub(fixture.storage, "/book.epub", files, book, records));
    cover = {.file = records.front(),
             .pictures = 1,
             .epubBytes = book.epubBytes,
             .directoryChecksum = book.epubDirectoryChecksum};
    pictures.Book(cover, "/book.epub");
    ASSERT_EQ(pictures.AddFitted(0, 100, 100), 0U);
    pictures.BeginMaking();
    while (executor.submitted == 0) {
      ASSERT_TRUE(pictures.Step()) << pictures.Note(0);
    }
  }
  EXPECT_EQ(executor.canceled, 1U);
  EXPECT_FALSE(executor.Advance());
}

TEST(PagePictures, PausesForInputAndResumesTheSamePicture) {
  Fixture fixture;
  auto& pictures = fixture.pictures;
  const std::vector<PictureFile> files = {{.name = "OEBPS/a.png", .bytes = LevelsPng(97, 101)}};
  ASSERT_TRUE(bn::test::PutPictureBook(fixture.storage, "/pages/book.epub", "/pages/book.bundle", files, {}));
  fixture.Open("/pages/book.bundle");
  ASSERT_EQ(pictures.Add(0, 97, 101), 0U);
  pictures.BeginMaking();
  bn::test::FakeInput input;
  input.Press(bn::core::Button::kUp, 0);
  ASSERT_TRUE(pictures.MakeUntil({fixture.clock, UINT64_MAX, &input}));
  bn::core::InputEvent event{};
  ASSERT_TRUE(input.Next(event));
  EXPECT_FALSE(pictures.MakeUntil({fixture.clock, UINT64_MAX, &input}));
  EXPECT_EQ(pictures.StateOf(0), State::kKept);
}

TEST(PagePictures, StopsTheSliceWhenBothBuffersAreInUseAndResumesAfterTheWake) {
  bn::test::ControlledJobs executor;
  executor.held = true;
  executor.wakes = true;
  Fixture fixture;
  auto& pictures = fixture.pictures;
  pictures.UseJobs(executor);
  const std::vector<PictureFile> files = {{.name = "OEBPS/a.png", .bytes = LevelsPng(97, 101)}};
  ASSERT_TRUE(bn::test::PutPictureBook(fixture.storage, "/pages/book.epub", "/pages/book.bundle", files, {}));
  fixture.Open("/pages/book.bundle");
  ASSERT_EQ(pictures.Add(0, 97, 101), 0U);
  pictures.BeginMaking();
  ASSERT_TRUE(pictures.MakeUntil({fixture.clock, 10000}));
  EXPECT_EQ(executor.submitted, 1U);
  EXPECT_GT(executor.polls, 1U);  // The loop filled the second buffer.
  EXPECT_TRUE(pictures.JobWillWake());
  executor.polls = 0;
  ASSERT_TRUE(pictures.MakeUntil({fixture.clock, 10000}));
  EXPECT_EQ(executor.polls, 1U);
  executor.wakes = false;
  EXPECT_FALSE(pictures.JobWillWake());
  executor.held = false;
  for (unsigned i = 0; i < 256 && pictures.MakeUntil({fixture.clock, 10000}); ++i) {
    EXPECT_FALSE(pictures.JobWillWake());
  }
  EXPECT_EQ(pictures.StateOf(0), State::kKept);
  EXPECT_FALSE(pictures.JobWillWake());
  EXPECT_EQ(executor.canceled, 0U);
}

TEST(PagePictures, CancelsPendingRowsOnClearThenMakesAndReusesTheWholePicture) {
  bn::test::ControlledJobs executor;
  Fixture fixture;
  auto& pictures = fixture.pictures;
  pictures.UseJobs(executor);
  const std::vector<PictureFile> files = {{.name = "OEBPS/a.png", .bytes = LevelsPng(97, 101)}};
  ASSERT_TRUE(bn::test::PutPictureBook(fixture.storage, "/pages/book.epub", "/pages/book.bundle", files, {}));
  fixture.Open("/pages/book.bundle");
  ASSERT_EQ(pictures.Add(0, 97, 101), 0U);
  pictures.BeginMaking();
  while (executor.submitted == 0) {
    ASSERT_TRUE(pictures.Step());
  }
  pictures.Clear();
  EXPECT_EQ(executor.canceled, 1U);
  for (const bool cold : {true, false}) {
    ASSERT_EQ(pictures.Add(0, 97, 101), 0U);
    fixture.Make();
    ASSERT_EQ(pictures.StateOf(0), State::kKept) << pictures.Note(0);
    EXPECT_EQ(pictures.Made(0), cold);
    const auto rows = fixture.Rows(0, 97, 101);
    ASSERT_EQ(rows.size(), 101U);
    for (std::uint32_t y = 0; y < rows.size(); ++y) {
      for (std::uint32_t x = 0; x < 97; ++x) {
        ASSERT_EQ(rows[y][x], 3 - LevelAt(x, y));
      }
    }
    pictures.Clear();
  }
  EXPECT_GT(executor.submitted, 2U);
  EXPECT_EQ(executor.canceled, 1U);
}

TEST(PagePictures, MakesAPictureFromItsBooksEpubAndSuppliesItsRowsAsInk) {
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
    // The panel requests the rows a second time for the grays.
    EXPECT_EQ(fixture.Rows(0, 12, 6), rows);
  }
}

// An import needs all the blocks of the workspace.
TEST(PagePictures, BorrowsTheWorkspacesSmallestBlockForTheEpubUntilItFreesItsMemory) {
  Fixture fixture;
  const std::vector<PictureFile> files = {{.name = "OEBPS/a.png", .bytes = LevelsPng(12, 6)}};
  ASSERT_TRUE(bn::test::PutPictureBook(fixture.storage, "/pages/book.epub", "/pages/book.bundle", files, {}, true));
  fixture.Open("/pages/book.bundle");
  bn::reader::ReaderWorkspace workspace;
  ASSERT_TRUE(workspace.Reserve(bn::reader::WorkspaceSizesFor(480)));
  const std::size_t room = workspace.Auxiliary().Available();
  PagePictures pictures(fixture.storage, fixture.clock, "/.picture-cache", 4, 480, &workspace);
  pictures.Book(fixture.bundle, "/pages/book.epub");
  EXPECT_EQ(pictures.Add(0, 12, 6), 0U);
  EXPECT_TRUE(workspace.Auxiliary().Empty());
  pictures.BeginMaking();
  while (pictures.Step()) {
  }
  ASSERT_EQ(pictures.StateOf(0), State::kKept) << pictures.Note(0);
  EXPECT_LE(workspace.Auxiliary().Available(), room - bn::reader::BookEpub::kBlockBytes);
  pictures.GiveBackMemory();
  EXPECT_TRUE(workspace.Auxiliary().Empty());
  EXPECT_TRUE(workspace.SwitchTo(bn::reader::ReaderWorkspace::Use::kImport));
}

TEST(PagePictures, ServesCachedRowsWhileAnotherWorkerUsesTheWholeDecoderBlock) {
  Fixture fixture;
  const std::vector<PictureFile> files = {{.name = "OEBPS/a.png", .bytes = LevelsPng(12, 6)},
                                          {.name = "OEBPS/b.png", .bytes = LevelsPng(12, 7)}};
  ASSERT_TRUE(bn::test::PutPictureBook(fixture.storage, "/pages/book.epub", "/pages/book.bundle", files, {}, true));
  fixture.Open("/pages/book.bundle");
  bn::reader::ReaderWorkspace workspace;
  ASSERT_TRUE(workspace.Reserve(bn::reader::WorkspaceSizesFor(480)));
  const auto bytes = workspace.Primary().Available();
  PagePictures pictures(fixture.storage, fixture.clock, "/.picture-cache", 4, 480, &workspace);
  pictures.Book(fixture.bundle, "/pages/book.epub");
  for (std::uint16_t i = 0; i < 2; ++i) {
    pictures.Clear();
    const auto height = static_cast<std::uint16_t>(6 + i);
    ASSERT_EQ(pictures.Add(i, 12, height), 0U);
    pictures.BeginMaking();
    EXPECT_FALSE(pictures.ReleaseDecoderMemory());
    while (pictures.Step()) {
    }
    ASSERT_EQ(pictures.StateOf(0), State::kKept) << pictures.Note(0);
    ASSERT_TRUE(pictures.Made(0));
    ASSERT_TRUE(pictures.ReleaseDecoderMemory());
    EXPECT_TRUE(workspace.Auxiliary().Empty());
    const auto worker = bn::reader::ArrayIn<std::uint8_t>(&workspace.Primary(), bytes);
    ASSERT_NE(worker, nullptr);
    std::fill_n(worker.get(), bytes, 0xAA);
    std::array<std::uint8_t, 12> row{};
    for (std::uint32_t y = 0; y < height; ++y) {
      ASSERT_TRUE(pictures.Row(0, y, row));
      for (std::uint32_t x = 0; x < row.size(); ++x) {
        EXPECT_EQ(row[x], 3 - LevelAt(x, y));
      }
    }
  }
  pictures.GiveBackMemory();
  EXPECT_TRUE(workspace.SwitchTo(bn::reader::ReaderWorkspace::Use::kImport));
}

// Returns one of four levels, in a pattern without a short period, so that a
// row from a wrong place in the picture does not match by chance. Each `seed`
// gives another picture.
unsigned MixedLevelAt(std::uint32_t x, std::uint32_t y, std::uint32_t seed) {
  const std::uint32_t mixed = ((x + 1U) * 2654435761U) ^ ((y + 7U + (seed * 1000U)) * 40503U);
  return (mixed >> 7U) % 4U;
}

// An 8-bit gray PNG of the levels of MixedLevelAt().
Bytes MixedPng(std::uint32_t width, std::uint32_t height, std::uint32_t seed) {
  bn::test::PngPicture picture;
  picture.width = width;
  picture.height = height;
  for (std::uint32_t y = 0; y < height; ++y) {
    for (std::uint32_t x = 0; x < width; ++x) {
      picture.rows.push_back(kLevels[MixedLevelAt(x, y, seed)]);
    }
  }
  const std::vector<std::uint8_t> filters(height, 0);
  return bn::test::PngFor(picture, filters);
}

TEST(PagePictures, ReadsEachRowOfPicturesSideBySideOncePerPass) {
  // The glyph panel reads two pictures side by side in bands: 16 rows of the
  // first, then 16 rows of the second, and so on. The test makes one pass that
  // ends halfway, as an abandoned refresh does, and then two whole passes, as
  // for a page with grays. Each picture needs more than one read through the
  // cache's buffer.
  constexpr std::uint16_t kWidth = 100;
  constexpr std::uint16_t kHeight = 300;
  constexpr std::uint32_t kBand = 16;
  Fixture fixture;
  const std::vector<PictureFile> files = {{.name = "OEBPS/a.png", .bytes = MixedPng(kWidth, kHeight, 0)},
                                          {.name = "OEBPS/b.png", .bytes = MixedPng(kWidth, kHeight, 1)}};
  ASSERT_TRUE(bn::test::PutPictureBook(fixture.storage, "/pages/book.epub", "/pages/book.bundle", files, {}));
  fixture.Open("/pages/book.bundle");
  ASSERT_EQ(fixture.pictures.Add(0, kWidth, kHeight), 0U);
  ASSERT_EQ(fixture.pictures.Add(1, kWidth, kHeight), 1U);
  fixture.Make();
  ASSERT_EQ(fixture.pictures.StateOf(0), State::kKept) << fixture.pictures.Note(0);
  ASSERT_EQ(fixture.pictures.StateOf(1), State::kKept) << fixture.pictures.Note(1);
  // The ink of a pixel is 3 minus its level.
  std::vector<Bytes> expected[2];
  for (std::uint32_t index = 0; index < 2; ++index) {
    for (std::uint32_t y = 0; y < kHeight; ++y) {
      Bytes ink(kWidth);
      for (std::uint32_t x = 0; x < kWidth; ++x) {
        ink[x] = static_cast<std::uint8_t>(3U - MixedLevelAt(x, y, index));
      }
      expected[index].push_back(ink);
    }
  }
  ASSERT_NE(expected[0][0], expected[0][16]);

  const std::size_t rowBytes = 25;
  constexpr std::size_t kGather = 4096;
  for (int pass = 0; pass < 3; ++pass) {
    fixture.storage.reads.clear();
    std::vector<Bytes> banded[2];
    std::size_t visits = 0;
    const std::uint32_t end = pass == 0 ? kHeight / 2 : kHeight;
    for (std::uint32_t top = 0; top < end; top += kBand) {
      for (std::uint32_t index = 0; index < 2; ++index) {
        ++visits;
        for (std::uint32_t y = top; y < std::min<std::uint32_t>(top + kBand, kHeight); ++y) {
          Bytes ink(kWidth);
          ASSERT_TRUE(fixture.pictures.Row(index, y, ink)) << pass << ": " << index << ", row " << y;
          banded[index].push_back(ink);
        }
      }
    }
    if (pass == 0) {
      continue;
    }
    EXPECT_EQ(banded[0], expected[0]) << pass;
    EXPECT_EQ(banded[1], expected[1]) << pass;
    // The first visit to a picture can fill the cache's buffer. Each later
    // visit reads the sectors with its own rows, at most two sectors more than
    // the rows. No visit reads the picture from its first row again.
    std::size_t bytes = 0;
    for (const auto& call : fixture.storage.reads) {
      bytes += call.size;
    }
    const std::size_t sector = bn::draw::PictureCache::kSectorBytes;
    const std::size_t bound = (std::size_t{2} * kHeight * rowBytes) + (2 * kGather) + (visits * 2 * sector);
    EXPECT_LE(bytes, bound) << pass << ": " << visits << " visits";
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

TEST(PagePictures, ReportsAMissingEpubWhereTheFileAtItsPathIsAnotherOrIsGone) {
  Fixture fixture;
  const std::vector<PictureFile> files = {{.name = "OEBPS/a.png", .bytes = LevelsPng(8, 8)}};
  ASSERT_TRUE(bn::test::PutPictureBook(fixture.storage, "/books/alice.epub", "/pages/alice.bundle", files, {}));
  fixture.Open("/pages/alice.bundle", "/books/alice.epub");
  ASSERT_EQ(fixture.pictures.Add(0, 8, 8), 0U);
  fixture.Make();
  EXPECT_EQ(fixture.pictures.StateOf(0), State::kKept) << fixture.pictures.Note(0);
  EXPECT_EQ(fixture.pictures.EpubPath(), "/books/alice.epub");

  // First replace the EPUB with another of the same length, and then remove it.
  // Show the picture at a new size each time, because the cache does not have
  // that size.
  const std::vector<PictureFile> others = {{.name = "OEBPS/b.png", .bytes = LevelsPng(8, 8)}};
  const Bytes other = bn::test::PictureEpub(others);
  ASSERT_EQ(other.size(), fixture.storage.Contents("/books/alice.epub").size());
  std::uint16_t size = 4;
  for (const bool gone : {false, true}) {
    fixture.pictures.NoBook();  // This closes the EPUB, so that the test can change it.
    if (gone) {
      ASSERT_EQ(fixture.storage.Remove("/books/alice.epub"), bn::core::StorageStatus::kOk);
    } else {
      fixture.storage.Put("/books/alice.epub", other);
    }
    fixture.Open("/pages/alice.bundle", "/books/alice.epub");
    ASSERT_EQ(fixture.pictures.Add(0, size, size), 0U);
    fixture.Make();
    EXPECT_EQ(fixture.pictures.StateOf(0), State::kNotShown) << gone;
    EXPECT_STREQ(fixture.pictures.Note(0), "the viewer did not find its EPUB");
    EXPECT_FALSE(fixture.pictures.EpubFound());
    EXPECT_EQ(fixture.pictures.EpubPath(), "");
    EXPECT_FALSE(HasRow(fixture.pictures, 0, size));
    ++size;
  }
}

// A JPEG of one gray, `width` by 32 pixels, with `across` by `down` luminance
// samples for each chroma sample.
Bytes WideJpeg(std::uint32_t width, std::uint8_t across, std::uint8_t down) {
  bn::test::JpegPicture picture;
  picture.width = width;
  picture.height = 32;
  picture.components = {bn::test::JpegComponent{1, across, down, 0}, bn::test::JpegComponent{2, 1, 1, 0},
                        bn::test::JpegComponent{3, 1, 1, 0}};
  picture.Make();
  return bn::test::JpegFile(picture);
}

TEST(PagePictures, ReadsAJpegNoSmallerThanThePageShowsIt) {
  // The text is 16 pixels narrower than the page. The decoder reads a JPEG at
  // half its size if that is at least as wide as the text.
  struct Page {
    std::uint16_t width;
    std::size_t room;
  };
  for (const Page& page : {Page{480, 16384}, Page{528, 16896}, Page{540, 17408}, Page{684, 27136}}) {
    EXPECT_EQ(PagePictures::RowBytesFor(page.width), page.room);
    const auto text = static_cast<std::uint16_t>(page.width - 16);
    const std::uint32_t whole = (2U * text) - 2U;
    for (const std::uint32_t width : {whole, whole + 1}) {
      Fixture fixture(page.width);
      const std::vector<PictureFile> files = {
          {.name = "a.jpg", .bytes = WideJpeg(width, 2, 2), .kind = MediaType::kJpeg}};
      ASSERT_TRUE(bn::test::PutPictureBook(fixture.storage, "/pages/book.epub", "/pages/book.bundle", files, {}));
      fixture.Open("/pages/book.bundle");
      ASSERT_EQ(fixture.pictures.Add(0, text, 16), 0U);
      fixture.Make();
      EXPECT_EQ(fixture.pictures.StateOf(0), State::kKept) << width << ": " << fixture.pictures.Note(0);
      EXPECT_EQ(fixture.pictures.ReadWidth(0), width == whole ? whole : text) << page.width;
    }
  }
}

TEST(PagePictures, ShowsAJpegWhoseRowsDoNotFitByReadingItSmaller) {
  // The decoder's units are 32 pixels high here, twice the height for which
  // RowBytesFor() reserves room.
  Fixture fixture(540);
  const std::vector<PictureFile> files = {{.name = "a.jpg", .bytes = WideJpeg(600, 2, 4), .kind = MediaType::kJpeg}};
  ASSERT_TRUE(bn::test::PutPictureBook(fixture.storage, "/pages/book.epub", "/pages/book.bundle", files, {}));
  fixture.Open("/pages/book.bundle");
  ASSERT_EQ(fixture.pictures.Add(0, 524, 28), 0U);
  fixture.Make();
  EXPECT_EQ(fixture.pictures.StateOf(0), State::kKept) << fixture.pictures.Note(0);
  EXPECT_EQ(fixture.pictures.ReadWidth(0), 300U);
  EXPECT_EQ(fixture.Rows(0, 524, 28).size(), 28U);
}

// A gray picture of 64 by 48 pixels with different blocks, as a baseline or a
// progressive JPEG with the same coefficients. The file has the segments
// `before` ahead of its frame header.
Bytes TwinJpeg(bool progressive, std::vector<Bytes> before = {}) {
  bn::test::JpegPicture picture;
  picture.width = 64;
  picture.height = 48;
  picture.Make(4);
  for (std::uint32_t y = 0; y < 6; ++y) {
    for (std::uint32_t x = 0; x < 8; ++x) {
      auto& block = picture.Block(0, x, y);
      block[0] = static_cast<std::int16_t>((((x * 37) + (y * 91)) % 200) - 100);
      block[1] = static_cast<std::int16_t>(((x * 5) % 23) - 11);
      block[8] = static_cast<std::int16_t>(((y * 7) % 19) - 9);
    }
  }
  bn::test::JpegOptions options;
  options.before = std::move(before);
  if (progressive) {
    options.frame = 0xC2;
    options.scans = bn::test::JpegUsualScans(picture);
  }
  return bn::test::JpegFile(picture, options);
}

bool OnTheCard(bn::test::FakeStorage& storage, const std::string& path) { return storage.Stat(path).has_value(); }

// Returns the path of the cache's file for the book at `epub`.
std::string PicturesOf(const std::string& epub = "/pages/book.epub") {
  return bn::reader::PicturesPath("/.picture-cache", epub);
}

// Returns the pictures in that file.
std::vector<bn::test::StoredPicture> CachedPictures(const bn::test::FakeStorage& storage,
                                                    const std::string& epub = "/pages/book.epub") {
  return bn::test::StoredPictures(storage.Contents(PicturesOf(epub)));
}

// Changes one byte in the middle of the rows of every cached picture, but no
// byte of a header.
void DamageCachedRows(bn::test::FakeStorage& storage) {
  const std::vector<bn::test::StoredPicture> pictures = CachedPictures(storage);
  ASSERT_FALSE(pictures.empty());
  for (const bn::test::StoredPicture& picture : pictures) {
    storage.entries.at(PicturesOf()).data[(picture.rowsAt + picture.RowsEnd()) / 2] ^= 0xFFU;
  }
}

// Returns how many of the recorded reads began at a picture's header.
std::size_t HeadersRead(const bn::test::FakeStorage& storage) {
  const std::vector<bn::test::StoredPicture> pictures = CachedPictures(storage);
  return static_cast<std::size_t>(std::count_if(storage.reads.begin(), storage.reads.end(), [&](const auto& read) {
    return read.path == PicturesOf() && std::any_of(pictures.begin(), pictures.end(),
                                                    [&](const auto& picture) { return picture.at == read.offset; });
  }));
}

TEST(PagePictures, MakesAProgressiveJpegFromACopyOfItThatItRemovesAfterward) {
  for (const bool deflate : {true, false}) {
    Fixture fixture;
    const std::vector<PictureFile> files = {{.name = "a.jpg", .bytes = TwinJpeg(true), .kind = MediaType::kJpeg},
                                            {.name = "b.jpg", .bytes = TwinJpeg(false), .kind = MediaType::kJpeg}};
    ASSERT_TRUE(
        bn::test::PutPictureBook(fixture.storage, "/pages/book.epub", "/pages/book.bundle", files, {}, deflate));
    fixture.Open("/pages/book.bundle");
    ASSERT_EQ(fixture.pictures.Add(0, 64, 48), 0U);
    ASSERT_EQ(fixture.pictures.Add(1, 64, 48), 1U);
    const int open = fixture.storage.OpenCount();
    fixture.Make();
    ASSERT_EQ(fixture.pictures.StateOf(0), State::kKept) << fixture.pictures.Note(0);
    ASSERT_EQ(fixture.pictures.StateOf(1), State::kKept) << fixture.pictures.Note(1);
    EXPECT_STREQ(fixture.pictures.KindName(0), "progressive gray");
    // The decoder used all the scans at full size, so the picture is the same
    // as the baseline JPEG's.
    EXPECT_TRUE(fixture.pictures.Copied(0));
    EXPECT_EQ(fixture.pictures.Scans(0), 6U);
    EXPECT_EQ(fixture.pictures.ScansLeftOut(0), 0U);
    EXPECT_EQ(fixture.pictures.ReadWidth(0), 64U);
    EXPECT_EQ(fixture.pictures.ReadHeight(0), 48U);
    EXPECT_FALSE(fixture.pictures.Copied(1));
    EXPECT_EQ(fixture.pictures.Scans(1), 0U);
    const std::vector<Bytes> rows = fixture.Rows(0, 64, 48);
    ASSERT_EQ(rows.size(), 48U);
    EXPECT_EQ(rows, fixture.Rows(1, 64, 48));
    // PagePictures has closed and removed the copy. The EPUB and the cache's
    // file stay open.
    EXPECT_FALSE(OnTheCard(fixture.storage, "/.picture-cache/scans.tmp"));
    EXPECT_EQ(fixture.storage.OpenCount(), open + 2);
  }
}

TEST(PagePictures, MakesAProgressiveJpegFromItsFirstScanWhereItCannotWriteTheCopy) {
  Fixture fixture;
  const std::vector<PictureFile> files = {{.name = "a.jpg", .bytes = TwinJpeg(true), .kind = MediaType::kJpeg}};
  ASSERT_TRUE(bn::test::PutPictureBook(fixture.storage, "/pages/book.epub", "/pages/book.bundle", files, {}));
  // A folder at the copy's path makes creating the copy fail.
  ASSERT_EQ(fixture.storage.MakeDirectory("/.picture-cache"), bn::core::StorageStatus::kOk);
  ASSERT_EQ(fixture.storage.MakeDirectory("/.picture-cache/scans.tmp"), bn::core::StorageStatus::kOk);
  fixture.Open("/pages/book.bundle");
  ASSERT_EQ(fixture.pictures.Add(0, 64, 48), 0U);
  fixture.Make();
  ASSERT_EQ(fixture.pictures.StateOf(0), State::kKept) << fixture.pictures.Note(0);
  EXPECT_FALSE(fixture.pictures.Copied(0));
  EXPECT_EQ(fixture.pictures.ReadWidth(0), 8U);
  EXPECT_EQ(fixture.pictures.ReadHeight(0), 6U);
  EXPECT_EQ(fixture.Rows(0, 64, 48).size(), 48U);
}

TEST(PagePictures, MakesAProgressiveJpegLargerThanItCopiesFromItsFirstScan) {
  // Segments that decoders ignore make the file larger than the limit.
  std::vector<Bytes> before;
  for (std::size_t bytes = 0; bytes <= PagePictures::kMostCopyBytes; bytes += 65535) {
    before.push_back(bn::test::JpegSegment(0xE5, Bytes(65533, 0x20)));
  }
  Fixture fixture;
  const std::vector<PictureFile> files = {
      {.name = "a.jpg", .bytes = TwinJpeg(true, std::move(before)), .kind = MediaType::kJpeg}};
  ASSERT_GT(files[0].bytes.size(), PagePictures::kMostCopyBytes);
  ASSERT_TRUE(bn::test::PutPictureBook(fixture.storage, "/pages/book.epub", "/pages/book.bundle", files, {}));
  fixture.Open("/pages/book.bundle");
  ASSERT_EQ(fixture.pictures.Add(0, 64, 48), 0U);
  fixture.Make();
  ASSERT_EQ(fixture.pictures.StateOf(0), State::kKept) << fixture.pictures.Note(0);
  EXPECT_FALSE(fixture.pictures.Copied(0));
  EXPECT_EQ(fixture.pictures.ReadWidth(0), 8U);
  EXPECT_FALSE(OnTheCard(fixture.storage, "/.picture-cache/scans.tmp"));
  // The JPEG is always too large to copy, so the cache lists the picture made
  // from its first scan.
  fixture.pictures.Clear();
  ASSERT_EQ(fixture.pictures.Add(0, 64, 48), 0U);
  fixture.Make();
  ASSERT_EQ(fixture.pictures.StateOf(0), State::kKept) << fixture.pictures.Note(0);
  EXPECT_FALSE(fixture.pictures.Made(0));
}

// TwinJpeg() with a long comment after its scans, which a decoder does not
// read. It is longer than two of the blocks in which PagePictures reads the
// EPUB.
Bytes TwinJpegWithACommentAtItsEnd(bool progressive) {
  Bytes jpeg = TwinJpeg(progressive);
  const Bytes comment = bn::test::JpegSegment(0xFE, Bytes(9000, 0x39));
  jpeg.insert(jpeg.end() - 2, comment.begin(), comment.end());
  return jpeg;
}

// Returns where the comment's bytes begin in the file at `path`, which must
// store them uncompressed.
std::uint32_t CommentIn(const bn::test::FakeStorage& storage, const std::string& path) {
  const Bytes& file = storage.Contents(path);
  const auto comment = std::search_n(file.begin(), file.end(), 9000, 0x39);
  EXPECT_NE(comment, file.end());
  return static_cast<std::uint32_t>(comment - file.begin());
}

// Runs PagePictures until it has created the copy, before its first read for
// the copy. The comment makes the JPEG so long that the copy needs more than
// the block that holds the header.
void StartCopy(Fixture& fixture, PagePictures& pictures, const std::string& path = "/.picture-cache/scans.tmp") {
  const Bytes jpeg = TwinJpegWithACommentAtItsEnd(true);
  const std::vector<PictureFile> files = {{.name = "a.jpg", .bytes = jpeg, .kind = MediaType::kJpeg}};
  ASSERT_TRUE(bn::test::PutPictureBook(fixture.storage, "/pages/book.epub", "/pages/book.bundle", files, {}, false));
  fixture.Open("/pages/book.bundle");
  pictures.Book(fixture.bundle, "/pages/book.epub");
  ASSERT_EQ(pictures.Add(0, 64, 48), 0U);
  pictures.BeginMaking();
  for (int step = 0; step < 1000; ++step) {
    ASSERT_TRUE(pictures.Step());
    if (OnTheCard(fixture.storage, path)) {
      return;
    }
  }
  FAIL() << "the copy never began";
}

TEST(PagePictures, DiscardsThePictureWhenReadingItsEntryFailsDuringTheCopy) {
  for (const bool badChecksum : {false, true}) {
    Fixture fixture;
    ASSERT_NO_FATAL_FAILURE(StartCopy(fixture, fixture.pictures));
    if (badChecksum) {
      // Change only the comment, so that all the scans stay readable.
      fixture.storage.spoiledByte = CommentIn(fixture.storage, "/pages/book.epub") + 7000;
    } else {
      fixture.storage.failReadAfter = 0;
    }
    while (fixture.pictures.Step()) {
    }
    EXPECT_EQ(fixture.pictures.StateOf(0), State::kNotShown);
    EXPECT_STREQ(fixture.pictures.Note(0), badChecksum ? "bad checksum" : "storage failed");
    EXPECT_FALSE(OnTheCard(fixture.storage, "/.picture-cache/scans.tmp"));
    // When the card returns the right bytes, PagePictures makes the whole
    // picture.
    fixture.storage.spoiledByte.reset();
    fixture.Open("/pages/book.bundle");
    ASSERT_EQ(fixture.pictures.Add(0, 64, 48), 0U);
    fixture.Make();
    ASSERT_EQ(fixture.pictures.StateOf(0), State::kKept) << fixture.pictures.Note(0);
    EXPECT_TRUE(fixture.pictures.Made(0));
    EXPECT_TRUE(fixture.pictures.Copied(0));
    EXPECT_EQ(fixture.pictures.ReadWidth(0), 64U);
  }
}

TEST(PagePictures, StoresAPictureOnlyIfTheRestOfItsEntryHasTheRightChecksum) {
  // In each of these files, the decoder stops before the end of the ZIP entry:
  // a JPEG after its last row, a progressive JPEG without a copy after its
  // first scan, and a PNG after its last chunk.
  Bytes png = LevelsPng(30, 30);
  png.insert(png.end(), 9000, 0x39);
  const struct {
    const char* name = nullptr;
    PictureFile file;
    std::uint16_t width = 0;
    std::uint16_t height = 0;
    bool copyBarred = false;
  } kinds[] = {
      {"a JPEG",
       {.name = "a.jpg", .bytes = TwinJpegWithACommentAtItsEnd(false), .kind = MediaType::kJpeg},
       64,
       48,
       false},
      {"a first scan",
       {.name = "a.jpg", .bytes = TwinJpegWithACommentAtItsEnd(true), .kind = MediaType::kJpeg},
       64,
       48,
       true},
      {"a PNG", {.name = "a.png", .bytes = png}, 30, 30, false},
  };
  for (const auto& kind : kinds) {
    Fixture fixture;
    ASSERT_TRUE(
        bn::test::PutPictureBook(fixture.storage, "/pages/book.epub", "/pages/book.bundle", {kind.file}, {}, false));
    if (kind.copyBarred) {
      // A folder at the copy's path makes creating the copy fail.
      ASSERT_EQ(fixture.storage.MakeDirectory("/.picture-cache"), bn::core::StorageStatus::kOk);
      ASSERT_EQ(fixture.storage.MakeDirectory("/.picture-cache/scans.tmp"), bn::core::StorageStatus::kOk);
    }
    // The card returns a wrong byte after the picture's own data, so the
    // decoder does not notice it.
    fixture.storage.spoiledByte = CommentIn(fixture.storage, "/pages/book.epub") + 7000;
    fixture.Open("/pages/book.bundle");
    ASSERT_EQ(fixture.pictures.Add(0, kind.width, kind.height), 0U);
    fixture.Make();
    EXPECT_GT(fixture.storage.readsSpoiled, 0) << kind.name;
    EXPECT_EQ(fixture.pictures.StateOf(0), State::kNotShown) << kind.name;
    EXPECT_STREQ(fixture.pictures.Note(0), "bad checksum") << kind.name;
    EXPECT_FALSE(HasRow(fixture.pictures, 0, kind.width)) << kind.name;

    // The cache did not store the picture, so the next visit makes it, and the
    // visit after that finds it in the cache. The cache does not list the
    // picture whose copy failed, so each visit makes that picture again.
    fixture.storage.spoiledByte.reset();
    for (const bool made : {true, false}) {
      fixture.Open("/pages/book.bundle");
      ASSERT_EQ(fixture.pictures.Add(0, kind.width, kind.height), 0U);
      fixture.Make();
      ASSERT_EQ(fixture.pictures.StateOf(0), State::kKept) << kind.name << ": " << fixture.pictures.Note(0);
      EXPECT_EQ(fixture.pictures.Made(0), made || kind.copyBarred) << kind.name;
      EXPECT_EQ(fixture.Rows(0, kind.width, kind.height).size(), kind.height) << kind.name;
    }
  }
}

TEST(PagePictures, DiscardsAPictureWhenReadingTheRestOfItsEntryFails) {
  Fixture fixture;
  Bytes png = LevelsPng(30, 30);
  png.insert(png.end(), 40000, 0x39);
  const std::vector<PictureFile> files = {{.name = "a.png", .bytes = png}};
  ASSERT_TRUE(bn::test::PutPictureBook(fixture.storage, "/pages/book.epub", "/pages/book.bundle", files, {}, false));
  // A range that the decoder does not reach: after the block with the picture's
  // last chunk, and before the EPUB's directory.
  const std::uint32_t from = CommentIn(fixture.storage, "/pages/book.epub") + 8192;
  const std::uint32_t to = from + 16384;
  fixture.Open("/pages/book.bundle");
  ASSERT_EQ(fixture.pictures.Add(0, 30, 30), 0U);
  fixture.pictures.BeginMaking();
  // The card fails while PagePictures reads the rest of the entry.
  int steps = 0;
  bool more = true;
  for (; more && steps < 1000; ++steps) {
    more = fixture.pictures.Step();
    const auto& last = fixture.storage.reads.back();
    if (last.path == "/pages/book.epub" && last.offset < to && last.offset + last.size > from) {
      fixture.storage.failReads = true;
    }
  }
  ASSERT_LT(steps, 1000);
  ASSERT_TRUE(fixture.storage.failReads);
  EXPECT_EQ(fixture.pictures.StateOf(0), State::kNotShown);
  EXPECT_STREQ(fixture.pictures.Note(0), "storage failed");
  // The cache did not store the picture.
  fixture.storage.failReads = false;
  fixture.Open("/pages/book.bundle");
  ASSERT_EQ(fixture.pictures.Add(0, 30, 30), 0U);
  fixture.Make();
  ASSERT_EQ(fixture.pictures.StateOf(0), State::kKept) << fixture.pictures.Note(0);
  EXPECT_TRUE(fixture.pictures.Made(0));
}

TEST(PagePictures, MakesAPictureAfterTheCardFailedAReadOfTheEpubForAnother) {
  Fixture fixture;
  Bytes first = LevelsPng(30, 30);
  first.insert(first.end(), 40000, 0x39);
  const std::vector<PictureFile> files = {{.name = "a.png", .bytes = first},
                                          {.name = "b.png", .bytes = LevelsPng(20, 20)}};
  ASSERT_TRUE(bn::test::PutPictureBook(fixture.storage, "/pages/book.epub", "/pages/book.bundle", files, {}, false));
  fixture.Open("/pages/book.bundle");
  ASSERT_EQ(fixture.pictures.Add(0, 30, 30), 0U);
  ASSERT_EQ(fixture.pictures.Add(1, 20, 20), 1U);
  // After PagePictures has found the EPUB, the card fails one read of the first
  // picture's entry.
  const std::uint32_t from = CommentIn(fixture.storage, "/pages/book.epub") + 8192;
  fixture.pictures.BeginMaking();
  bool failing = false;
  while (fixture.pictures.Step()) {
    const auto& last = fixture.storage.reads.back();
    if (!failing && last.path == "/pages/book.epub" && last.offset < from + 16384 && last.offset + last.size > from) {
      failing = true;
      fixture.storage.failReadAfter = 0;
    }
  }
  ASSERT_EQ(fixture.storage.readsFailed, 1);
  EXPECT_EQ(fixture.pictures.StateOf(0), State::kNotShown);
  EXPECT_EQ(fixture.pictures.StateOf(1), State::kKept) << fixture.pictures.Note(1);
  // The next visit makes the first picture.
  fixture.pictures.Clear();
  ASSERT_EQ(fixture.pictures.Add(0, 30, 30), 0U);
  fixture.Make();
  EXPECT_EQ(fixture.pictures.StateOf(0), State::kKept) << fixture.pictures.Note(0);
}

TEST(PagePictures, MakesAPictureAfterTheCardRejectedAWriteToAnotherFile) {
  Fixture fixture;
  const std::vector<PictureFile> files = {{.name = "a.png", .bytes = LevelsPng(30, 30)},
                                          {.name = "b.png", .bytes = LevelsPng(40, 40)}};
  ASSERT_TRUE(bn::test::PutPictureBook(fixture.storage, "/pages/book.epub", "/pages/book.bundle", files, {}));
  fixture.Open("/pages/book.bundle");
  ASSERT_EQ(fixture.pictures.Add(0, 30, 30), 0U);
  fixture.Make();
  ASSERT_EQ(fixture.pictures.StateOf(0), State::kKept) << fixture.pictures.Note(0);
  // Clear() leaves the EPUB open, so it is open when the card rejects a write
  // to another file.
  fixture.pictures.Clear();
  ASSERT_EQ(fixture.pictures.Add(1, 40, 40), 0U);
  const bn::core::FileHandle other =
      fixture.storage.Open("/pages/other", bn::core::OpenMode::kCreate).value_or(bn::core::kNoFile);
  ASSERT_NE(other, bn::core::kNoFile);
  fixture.storage.failWriteAfter = 0;
  EXPECT_EQ(fixture.storage.WriteAt(other, 0, Bytes(10)), bn::core::StorageStatus::kFailed);
  fixture.storage.Close(other);
  fixture.Make();
  EXPECT_EQ(fixture.pictures.StateOf(0), State::kKept) << fixture.pictures.Note(0);
}

TEST(PagePictures, ReadsTheRestOfAnEntryAFewKilobytesAStep) {
  Fixture fixture;
  const std::vector<PictureFile> files = {
      {.name = "a.jpg", .bytes = TwinJpegWithACommentAtItsEnd(false), .kind = MediaType::kJpeg}};
  ASSERT_TRUE(bn::test::PutPictureBook(fixture.storage, "/pages/book.epub", "/pages/book.bundle", files, {}, false));
  // Only the check of the rest of the entry reads this far.
  const std::uint32_t rest = CommentIn(fixture.storage, "/pages/book.epub") + 4096;
  fixture.Open("/pages/book.bundle");
  ASSERT_EQ(fixture.pictures.Add(0, 64, 48), 0U);
  fixture.pictures.BeginMaking();
  int stepsOnTheRest = 0;
  std::size_t mostInAStep = 0;
  bool more = true;
  while (more) {
    const std::size_t before = fixture.storage.reads.size();
    more = fixture.pictures.Step();
    std::size_t ofTheRest = 0;
    for (std::size_t i = before; i < fixture.storage.reads.size(); ++i) {
      const auto& read = fixture.storage.reads[i];
      ofTheRest += read.path == "/pages/book.epub" && read.offset + read.size > rest ? read.size : 0;
    }
    stepsOnTheRest += ofTheRest != 0 ? 1 : 0;
    mostInAStep = std::max(mostInAStep, ofTheRest);
  }
  ASSERT_EQ(fixture.pictures.StateOf(0), State::kKept) << fixture.pictures.Note(0);
  // A step reads at most 4 KB of the entry, which is in at most two blocks of
  // the EPUB.
  EXPECT_GE(stepsOnTheRest, 2);
  EXPECT_LE(mostInAStep, 8192U);

  // For a deflated entry, count the steps instead, because its rest is only a
  // few bytes in the EPUB. Another 80 KB of uncompressed data needs 20 more
  // steps.
  std::array<int, 2> steps{};
  for (std::size_t i = 0; i < steps.size(); ++i) {
    Fixture deflated;
    Bytes png = LevelsPng(30, 30);
    png.insert(png.end(), 40000 + (i * 20 * 4096), 0x39);
    const std::vector<PictureFile> one = {{.name = "a.png", .bytes = png}};
    ASSERT_TRUE(bn::test::PutPictureBook(deflated.storage, "/pages/book.epub", "/pages/book.bundle", one, {}));
    deflated.Open("/pages/book.bundle");
    ASSERT_EQ(deflated.pictures.Add(0, 30, 30), 0U);
    steps[i] = deflated.Make();
    ASSERT_EQ(deflated.pictures.StateOf(0), State::kKept) << deflated.pictures.Note(0);
  }
  EXPECT_EQ(steps[1] - steps[0], 20);
}

TEST(PagePictures, DoesNotReadTheRestOfAnEntryForAPictureThatTheCacheFailedToStore) {
  // The picture's rows need more than one write of the cache's buffer, and the
  // entry has bytes after the last chunk.
  Fixture fixture;
  Bytes png = LevelsPng(100, 200);
  png.insert(png.end(), 40000, 0x39);
  const std::vector<PictureFile> files = {{.name = "a.png", .bytes = png}};
  ASSERT_TRUE(bn::test::PutPictureBook(fixture.storage, "/pages/book.epub", "/pages/book.bundle", files, {}, false));
  // A range that the decoder does not reach: after the block with the picture's
  // last chunk, and before the EPUB's directory.
  const std::uint32_t from = CommentIn(fixture.storage, "/pages/book.epub") + 8192;
  const std::uint32_t to = from + 16384;
  fixture.Open("/pages/book.bundle");
  ASSERT_EQ(fixture.pictures.Add(0, 100, 200), 0U);
  // The cache writes the header of its file, and then fails to write the rows.
  fixture.storage.failWriteAfter = 1;
  fixture.Make();
  EXPECT_EQ(fixture.storage.writesFailed, 1);
  EXPECT_EQ(fixture.pictures.StateOf(0), State::kNotShown);
  EXPECT_STREQ(fixture.pictures.Note(0), "the cache failed to store it");
  for (const auto& read : fixture.storage.reads) {
    EXPECT_FALSE(read.path == "/pages/book.epub" && read.offset < to && read.offset + read.size > from) << read.offset;
  }
}

TEST(PagePictures, ReadsTheFirstScanWhenWritingTheCopyFailsPartwayThrough) {
  Fixture fixture;
  ASSERT_NO_FATAL_FAILURE(StartCopy(fixture, fixture.pictures));
  fixture.storage.failWriteAfter = 1;
  while (fixture.pictures.Step()) {
  }
  EXPECT_EQ(fixture.storage.writesFailed, 1);
  EXPECT_FALSE(OnTheCard(fixture.storage, "/.picture-cache/scans.tmp"));
  ASSERT_EQ(fixture.pictures.StateOf(0), State::kKept) << fixture.pictures.Note(0);
  EXPECT_FALSE(fixture.pictures.Copied(0));
  EXPECT_EQ(fixture.pictures.ReadWidth(0), 8U);
  EXPECT_EQ(fixture.Rows(0, 64, 48).size(), 48U);
}

TEST(PagePictures, MakesAPictureAgainOnTheNextVisitWhereItsCopyFailed) {
  // Creating the copy fails, or a later write to it does.
  for (const bool partway : {false, true}) {
    Fixture fixture;
    if (!partway) {
      ASSERT_EQ(fixture.storage.MakeDirectory("/.picture-cache"), bn::core::StorageStatus::kOk);
      ASSERT_EQ(fixture.storage.MakeDirectory("/.picture-cache/scans.tmp"), bn::core::StorageStatus::kOk);
    }
    ASSERT_NO_FATAL_FAILURE(StartCopy(fixture, fixture.pictures));
    if (partway) {
      fixture.storage.failWriteAfter = 1;
    }
    while (fixture.pictures.Step()) {
    }
    // This visit shows the picture from its first scan, in every pass.
    ASSERT_EQ(fixture.pictures.StateOf(0), State::kKept) << fixture.pictures.Note(0);
    EXPECT_FALSE(fixture.pictures.Copied(0));
    EXPECT_EQ(fixture.pictures.ReadWidth(0), 8U);
    const std::vector<Bytes> small = fixture.Rows(0, 64, 48);
    ASSERT_EQ(small.size(), 48U);
    EXPECT_EQ(fixture.Rows(0, 64, 48), small);

    // When the card can store the copy, the next visit makes the picture from
    // all its scans, and the visit after that finds it in the cache.
    if (!partway) {
      ASSERT_EQ(fixture.storage.Remove("/.picture-cache/scans.tmp"), bn::core::StorageStatus::kOk);
    }
    std::vector<Bytes> whole;
    for (const bool made : {true, false}) {
      fixture.pictures.Clear();
      ASSERT_EQ(fixture.pictures.Add(0, 64, 48), 0U);
      fixture.Make();
      ASSERT_EQ(fixture.pictures.StateOf(0), State::kKept) << fixture.pictures.Note(0);
      EXPECT_EQ(fixture.pictures.Made(0), made) << partway;
      if (made) {
        EXPECT_TRUE(fixture.pictures.Copied(0));
        EXPECT_EQ(fixture.pictures.ReadWidth(0), 64U);
        whole = fixture.Rows(0, 64, 48);
        ASSERT_EQ(whole.size(), 48U);
        EXPECT_NE(whole, small);
      } else {
        EXPECT_EQ(fixture.Rows(0, 64, 48), whole);
      }
    }
  }
}

TEST(PagePictures, MakesABitmapAgainOnTheNextVisitWhereItsCopyFailed) {
  Fixture fixture;
  const std::vector<PictureFile> files = {{.name = "a.jpg", .bytes = TwinJpeg(true), .kind = MediaType::kJpeg}};
  ASSERT_TRUE(bn::test::PutPictureBook(fixture.storage, "/pages/book.epub", "/pages/book.bundle", files, {}));
  ASSERT_EQ(fixture.storage.MakeDirectory("/.picture-cache"), bn::core::StorageStatus::kOk);
  ASSERT_EQ(fixture.storage.MakeDirectory("/.picture-cache/scans.tmp"), bn::core::StorageStatus::kOk);
  fixture.Open("/pages/book.bundle");
  Bytes bitmaps(2048);
  std::vector<Bytes> shown;
  for (const bool made : {true, true, false}) {
    std::ranges::fill(bitmaps, std::uint8_t{0});
    std::span<std::uint8_t> room(bitmaps);
    std::uint32_t used = 0;
    fixture.pictures.Clear();
    ASSERT_EQ(fixture.pictures.AddBitmap(0, 64, 48, room, used), 0U);
    fixture.Make();
    ASSERT_EQ(fixture.pictures.Bitmap(0).state, State::kKept) << fixture.pictures.Bitmap(0).note;
    EXPECT_EQ(fixture.pictures.Bitmap(0).made, made);
    shown.emplace_back(bitmaps.begin(), bitmaps.begin() + used);
    if (shown.size() == 1) {
      ASSERT_EQ(fixture.storage.Remove("/.picture-cache/scans.tmp"), bn::core::StorageStatus::kOk);
    }
  }
  EXPECT_NE(shown[0], shown[1]);
  EXPECT_EQ(shown[1], shown[2]);
}

TEST(PagePictures, LeavesTheLastFileHandleForTheCache) {
  Fixture fixture;
  const std::vector<PictureFile> files = {{.name = "a.jpg", .bytes = TwinJpeg(true), .kind = MediaType::kJpeg}};
  ASSERT_TRUE(bn::test::PutPictureBook(fixture.storage, "/pages/book.epub", "/pages/book.bundle", files, {}));
  fixture.Open("/pages/book.bundle");
  // Leave handles only for the bundle, the EPUB, and the cache's file.
  std::array<bn::core::FileHandle, bn::core::Storage::kMaxOpen - 3> handles{};
  for (auto& handle : handles) {
    handle = fixture.storage.Open("/pages/book.epub", bn::core::OpenMode::kRead).value_or(bn::core::kNoFile);
    ASSERT_NE(handle, bn::core::kNoFile);
  }
  ASSERT_EQ(fixture.pictures.Add(0, 64, 48), 0U);
  fixture.Make();
  ASSERT_EQ(fixture.pictures.StateOf(0), State::kKept) << fixture.pictures.Note(0);
  EXPECT_FALSE(fixture.pictures.Copied(0));
  EXPECT_EQ(fixture.pictures.ReadWidth(0), 8U);
  EXPECT_EQ(fixture.Rows(0, 64, 48).size(), 48U);
  for (const auto handle : handles) {
    fixture.storage.Close(handle);
  }
}

TEST(PagePictures, DestructionClosesAndRemovesAnUnfinishedCopy) {
  Fixture fixture;
  const std::string folder = "/" + std::string(PagePictures::kLongestFolder - 1, 'a');
  const std::string path = folder + "/scans.tmp";
  {
    PagePictures pictures(fixture.storage, fixture.clock, folder, 4, 100);
    ASSERT_NO_FATAL_FAILURE(StartCopy(fixture, pictures, path));
  }
  EXPECT_FALSE(OnTheCard(fixture.storage, path));
  EXPECT_EQ(fixture.storage.OpenCount(), 1);  // Only the fixture's bundle.
}

TEST(PagePictures, RemovesTheCopyOfAProgressiveJpegWhoseMakingIsAbandoned) {
  Fixture fixture;
  ASSERT_NO_FATAL_FAILURE(StartCopy(fixture, fixture.pictures));
  fixture.pictures.Clear();
  EXPECT_FALSE(OnTheCard(fixture.storage, "/.picture-cache/scans.tmp"));
  EXPECT_EQ(fixture.storage.OpenCount(), 2);  // The bundle and the EPUB.
  // PagePictures can then make the whole picture.
  ASSERT_EQ(fixture.pictures.Add(0, 64, 48), 0U);
  fixture.Make();
  ASSERT_EQ(fixture.pictures.StateOf(0), State::kKept) << fixture.pictures.Note(0);
  EXPECT_TRUE(fixture.pictures.Copied(0));
  EXPECT_EQ(fixture.Rows(0, 64, 48).size(), 48U);
}

TEST(PagePictures, ShowsAPngWhoseRowFitsInItsRoomWithAKilobyteMore) {
  // A pixel needs four bytes, so the first picture's row needs 15 KB, and the
  // second's is too long.
  for (const std::uint32_t width : {3840U, 3841U}) {
    bn::test::PngPicture picture;
    picture.width = width;
    picture.height = 2;
    picture.colour = 6;
    picture.rows.assign(picture.Stride() * picture.height, 255);
    const std::array<std::uint8_t, 2> filters = {1, 4};
    Fixture fixture;
    const std::vector<PictureFile> files = {{.name = "a.png", .bytes = bn::test::PngFor(picture, filters)}};
    ASSERT_TRUE(bn::test::PutPictureBook(fixture.storage, "/pages/book.epub", "/pages/book.bundle", files, {}));
    fixture.Open("/pages/book.bundle");
    ASSERT_EQ(fixture.pictures.Add(0, 100, 2), 0U);
    fixture.Make();
    if (width == 3840) {
      EXPECT_EQ(fixture.pictures.StateOf(0), State::kKept);
      EXPECT_EQ(fixture.Rows(0, 100, 2), std::vector<Bytes>(2, Bytes(100, 0)));  // White has no ink.
    } else {
      EXPECT_EQ(fixture.pictures.StateOf(0), State::kNotShown);
      EXPECT_STREQ(fixture.pictures.Note(0), "no room");
    }
  }
}

TEST(PagePictures, FindsTheBundlesEpubEvenIfTheFileWasWrittenAtAnotherTime) {
  Fixture fixture;
  const std::vector<PictureFile> files = {{.name = "a.png", .bytes = LevelsPng(4, 4)}};
  ASSERT_TRUE(bn::test::PutPictureBook(fixture.storage, "/books/book.epub", "/pages/book.bundle", files, {}));
  // Write the same EPUB again at a later time, as when someone copies it to the
  // card again.
  const Bytes epub = fixture.storage.Contents("/books/book.epub");
  fixture.storage.Put("/books/book.epub", epub);
  fixture.Open("/pages/book.bundle", "/books/book.epub");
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
  records[4].flags = 0;  // The package names this file, but the EPUB does not contain it.
  ASSERT_TRUE(bn::test::WriteBundle(fixture.storage, "/pages/book.bundle", {}, 700, book, records));
  fixture.Open("/pages/book.bundle");
  for (std::uint16_t number = 0; number < 7; ++number) {
    ASSERT_EQ(fixture.pictures.Add(number, 4, 4), number);
  }
  fixture.Make();
  const std::vector<std::string> said = {"not gif",
                                         "not svg",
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
  // A GIF of a few bytes: a screen of 4097 by 4097 pixels with an image of one
  // pixel.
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
  // The viewer needs another page before the picture is complete.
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

TEST(PagePictures, MakesABoxAgainOnTheVisitAfterItsCachedRowsTurnOutDamaged) {
  Fixture fixture;
  const std::vector<PictureFile> files = {{.name = "a.png", .bytes = LevelsPng(60, 40)}};
  ASSERT_TRUE(bn::test::PutPictureBook(fixture.storage, "/pages/book.epub", "/pages/book.bundle", files, {}));
  fixture.Open("/pages/book.bundle");
  ASSERT_EQ(fixture.pictures.Add(0, 60, 40), 0U);
  fixture.Make();
  const std::vector<Bytes> sound = fixture.Rows(0, 60, 40);
  ASSERT_EQ(sound.size(), 40U);

  // Damage the rows but not the header, as a power loss can. The cache detects
  // this only at the last row, when the panel already has the other rows. Every
  // pass of the panel must get the same rows.
  ASSERT_NO_FATAL_FAILURE(DamageCachedRows(fixture.storage));
  fixture.pictures.Clear();
  ASSERT_EQ(fixture.pictures.Add(0, 60, 40), 0U);
  fixture.Make();
  EXPECT_FALSE(fixture.pictures.Made(0));
  const std::vector<Bytes> damaged = fixture.Rows(0, 60, 40);
  EXPECT_EQ(damaged.size(), 39U);
  EXPECT_STREQ(fixture.pictures.Note(0), "the cache's copy of it is damaged");
  for (int pass = 1; pass < 3; ++pass) {
    EXPECT_EQ(fixture.Rows(0, 60, 40), damaged) << pass;
  }
  EXPECT_EQ(fixture.storage.OpenCount(), 3);  // The bundle, the EPUB, and the cache's file.

  // The next visit makes the picture again, and the visit after that finds it
  // in the cache.
  for (const bool made : {true, false}) {
    fixture.pictures.Clear();
    ASSERT_EQ(fixture.pictures.Add(0, 60, 40), 0U);
    fixture.Make();
    ASSERT_EQ(fixture.pictures.StateOf(0), State::kKept) << fixture.pictures.Note(0);
    EXPECT_EQ(fixture.pictures.Made(0), made);
    EXPECT_EQ(fixture.Rows(0, 60, 40), sound);
  }
}

TEST(PagePictures, LooksForAPictureInTheCacheOnceHoweverOftenThePanelReadsIt) {
  Fixture fixture;
  const std::vector<PictureFile> files = {{.name = "a.png", .bytes = LevelsPng(80, 80)}};
  ASSERT_TRUE(bn::test::PutPictureBook(fixture.storage, "/pages/book.epub", "/pages/book.bundle", files, {}));
  fixture.Open("/pages/book.bundle");
  // The cache stores seven other sizes after this one, and a search begins with
  // the newest.
  ASSERT_EQ(fixture.pictures.Add(0, 80, 80), 0U);
  for (std::uint16_t height = 8; height < 15; ++height) {
    ASSERT_NE(fixture.pictures.Add(0, 63, height), PagePictures::kNone);
  }
  fixture.Make();
  ASSERT_EQ(CachedPictures(fixture.storage).size(), bn::draw::PictureCache::kLooks);
  // First show the page that made the picture, and then a page that finds it in
  // the cache.
  for (const bool made : {true, false}) {
    if (!made) {
      fixture.pictures.Clear();
      ASSERT_EQ(fixture.pictures.Add(0, 80, 80), 0U);
      fixture.storage.reads.clear();
      fixture.Make();
      EXPECT_FALSE(fixture.pictures.Made(0));
      EXPECT_EQ(HeadersRead(fixture.storage), bn::draw::PictureCache::kLooks);
    }
    for (int pass = 0; pass < 3; ++pass) {
      fixture.storage.reads.clear();
      EXPECT_EQ(fixture.Rows(0, 80, 80).size(), 80U);
      EXPECT_EQ(HeadersRead(fixture.storage), 0U) << made << ", pass " << pass;
    }
  }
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
  // Row() returns false until the picture is made.
  EXPECT_FALSE(HasRow(fixture.pictures, 0, 100));
  EXPECT_FALSE(HasRow(fixture.pictures, 1, 100));
}

// Returns the ink of pixel (x, y) of a bitmap, `width` by `height`, that begins
// at byte `at` of `bitmaps`, as the glyph panel reads it.
unsigned BitmapInk(const Bytes& bitmaps, std::uint32_t at, std::uint8_t width, std::uint8_t height, std::uint32_t x,
                   std::uint32_t y) {
  bn::draw::Glyph glyph;
  glyph.width = width;
  glyph.height = height;
  glyph.picture = std::span<const std::uint8_t>(bitmaps).subspan(at, bn::draw::PictureBytes(width, height));
  return glyph.Ink(x, y);
}

TEST(PagePictures, FillsThePagesBitmapsAsTheGlyphPanelReadsThem) {
  Fixture fixture;
  const std::vector<PictureFile> files = {{.name = "a.png", .bytes = LevelsPng(12, 6)},
                                          {.name = "b.png", .bytes = LevelsPng(5, 7)}};
  ASSERT_TRUE(bn::test::PutPictureBook(fixture.storage, "/pages/book.epub", "/pages/book.bundle", files, {}));
  constexpr std::size_t kRecord = sizeof(PagePictures::BitmapRecord);
  for (const bool cached : {false, true}) {
    fixture.Open("/pages/book.bundle");
    Bytes bitmaps(100, 0xAB);
    std::span<std::uint8_t> room(bitmaps);
    std::uint32_t used = 2;  // A drop cap already uses two bytes.
    EXPECT_EQ(fixture.pictures.AddBitmap(0, 12, 6, room, used), 2U);
    EXPECT_EQ(used, 20U);
    EXPECT_EQ(fixture.pictures.AddBitmap(1, 5, 7, room, used), 20U);
    EXPECT_EQ(used, 29U);
    // AddBitmap() has shortened `room` by the two records.
    EXPECT_EQ(room.size(), 100 - (2 * kRecord));
    // The same picture at the same size needs no more room.
    EXPECT_EQ(fixture.pictures.AddBitmap(0, 12, 6, room, used), 2U);
    EXPECT_EQ(used, 29U);
    EXPECT_EQ(room.size(), 100 - (2 * kRecord));
    EXPECT_EQ(fixture.pictures.Count(), 0U);
    ASSERT_EQ(fixture.pictures.BitmapCount(), 2U);
    EXPECT_TRUE(fixture.pictures.Any());
    EXPECT_EQ(fixture.pictures.Bitmap(0).state, State::kWaiting);
    // The bitmaps are blank until PagePictures makes the pictures.
    EXPECT_TRUE(std::all_of(bitmaps.begin() + 2, bitmaps.begin() + 29, [](std::uint8_t byte) { return byte == 0; }));
    const int steps = fixture.Make();
    for (std::size_t i = 0; i < 2; ++i) {
      const PagePictures::BitmapRecord picture = fixture.pictures.Bitmap(i);
      ASSERT_EQ(picture.state, State::kKept) << i << ": " << picture.note;
      EXPECT_EQ(picture.made, !cached) << i;
      EXPECT_EQ(picture.fileKind, bn::core::PictureKind::kPng) << i;
      // Black, level 0, is the most ink, as in a box.
      for (std::uint32_t y = 0; y < picture.height; ++y) {
        for (std::uint32_t x = 0; x < picture.width; ++x) {
          EXPECT_EQ(BitmapInk(bitmaps, picture.at, picture.width, picture.height, x, y), 3 - LevelAt(x, y))
              << i << ": " << x << "," << y;
        }
      }
    }
    // The bytes around the bitmaps have not changed.
    EXPECT_EQ(bitmaps[1], 0xAB);
    EXPECT_TRUE(std::all_of(bitmaps.begin() + 29, bitmaps.end() - (2 * kRecord),
                            [](std::uint8_t byte) { return byte == 0xAB; }));
    if (cached) {
      // For each picture, one step to search the cache, and one for each row.
      EXPECT_EQ(steps, 1 + 6 + 1 + 7);
    }
    fixture.pictures.Clear();
    EXPECT_FALSE(fixture.pictures.Any());
  }
}

TEST(PagePictures, AddsNoBitmapThatItsMemoryHasNoRoomForOrThatIsTooLarge) {
  Fixture fixture;
  // Room for two bitmaps of 4 bytes, one of 2 bytes, and three records.
  constexpr std::size_t kRecord = sizeof(PagePictures::BitmapRecord);
  Bytes bitmaps(10 + (3 * kRecord));
  std::span<std::uint8_t> room(bitmaps);
  std::uint32_t used = 0;
  EXPECT_EQ(fixture.pictures.AddBitmap(0, 0, 4, room, used), PagePictures::kNone);
  EXPECT_EQ(fixture.pictures.AddBitmap(0, 4, 0, room, used), PagePictures::kNone);
  EXPECT_EQ(fixture.pictures.AddBitmap(0, 256, 1, room, used), PagePictures::kNone);
  EXPECT_EQ(fixture.pictures.AddBitmap(0, 1, 256, room, used), PagePictures::kNone);
  EXPECT_EQ(used, 0U);
  EXPECT_EQ(room.size(), bitmaps.size());
  // A bitmap of 4 by 4 pixels needs 4 bytes.
  EXPECT_EQ(fixture.pictures.AddBitmap(0, 4, 4, room, used), 0U);
  EXPECT_EQ(fixture.pictures.AddBitmap(1, 4, 4, room, used), 4U);
  EXPECT_EQ(fixture.pictures.AddBitmap(2, 4, 4, room, used), PagePictures::kNone);
  EXPECT_EQ(used, 8U);
  // A bitmap that the page already has needs no room. Another size of the same
  // picture is another bitmap.
  EXPECT_EQ(fixture.pictures.AddBitmap(1, 4, 4, room, used), 4U);
  EXPECT_EQ(fixture.pictures.AddBitmap(1, 4, 3, room, used), PagePictures::kNone);
  EXPECT_EQ(fixture.pictures.AddBitmap(1, 2, 4, room, used), 8U);
  EXPECT_EQ(used, 10U);
  EXPECT_EQ(room.size(), 10U);
  EXPECT_EQ(fixture.pictures.BitmapCount(), 3U);

  // The number of different bitmaps is limited even if there is more room.
  fixture.pictures.Clear();
  Bytes large(70000);
  room = large;
  used = 0;
  for (std::uint16_t number = 0; number < PagePictures::kMostBitmaps; ++number) {
    EXPECT_EQ(fixture.pictures.AddBitmap(number, 1, 1, room, used), number);
  }
  EXPECT_EQ(fixture.pictures.AddBitmap(PagePictures::kMostBitmaps, 1, 1, room, used), PagePictures::kNone);
  EXPECT_EQ(fixture.pictures.AddBitmap(3, 1, 1, room, used), 3U);
  // A bitmap cannot begin after byte 65,535.
  fixture.pictures.Clear();
  room = large;
  used = 65536;
  EXPECT_EQ(fixture.pictures.AddBitmap(0, 1, 1, room, used), PagePictures::kNone);
  used = 65535;
  EXPECT_EQ(fixture.pictures.AddBitmap(0, 1, 1, room, used), 65535U);
  EXPECT_EQ(fixture.pictures.AddBitmap(0, 255, 255, room, used), PagePictures::kNone);
}

TEST(PagePictures, LeavesABitmapThatItCannotFillAsPaperAndSaysWhy) {
  Fixture fixture;
  const std::vector<PictureFile> files = {{.name = "a.png", .bytes = Bytes(20, 3)},
                                          {.name = "b.png", .bytes = LevelsPng(8, 8)}};
  ASSERT_TRUE(bn::test::PutPictureBook(fixture.storage, "/pages/book.epub", "/pages/book.bundle", files, {}));
  fixture.Open("/pages/book.bundle");
  Bytes bitmaps(100, 0xAB);
  std::span<std::uint8_t> room(bitmaps);
  std::uint32_t used = 0;
  ASSERT_EQ(fixture.pictures.AddBitmap(0, 8, 8, room, used), 0U);
  ASSERT_EQ(fixture.pictures.AddBitmap(1, 8, 8, room, used), 16U);
  fixture.Make();
  EXPECT_EQ(fixture.pictures.Bitmap(0).state, State::kNotShown);
  EXPECT_STREQ(fixture.pictures.Bitmap(0).note, "not png");
  EXPECT_EQ(fixture.pictures.Bitmap(1).state, State::kKept);
  EXPECT_TRUE(std::all_of(bitmaps.begin(), bitmaps.begin() + 16, [](std::uint8_t byte) { return byte == 0; }));
}

TEST(PagePictures, MakesABitmapAgainAtOnceWhereTheCachesCopyIsDamaged) {
  Fixture fixture;
  const std::vector<PictureFile> files = {{.name = "a.png", .bytes = LevelsPng(8, 8)}};
  ASSERT_TRUE(bn::test::PutPictureBook(fixture.storage, "/pages/book.epub", "/pages/book.bundle", files, {}));
  fixture.Open("/pages/book.bundle");
  Bytes bitmaps(100);
  // The first visit makes the picture. The second finds the damage, and makes
  // it again at once. The third finds the new picture in the cache.
  for (int visit = 0; visit < 3; ++visit) {
    if (visit == 1) {
      ASSERT_NO_FATAL_FAILURE(DamageCachedRows(fixture.storage));
    }
    std::ranges::fill(bitmaps, std::uint8_t{0xAB});
    std::span<std::uint8_t> room(bitmaps);
    std::uint32_t used = 0;
    fixture.pictures.Clear();
    ASSERT_EQ(fixture.pictures.AddBitmap(0, 8, 8, room, used), 0U);
    fixture.Make();
    ASSERT_EQ(fixture.pictures.Bitmap(0).state, State::kKept) << visit << ": " << fixture.pictures.Bitmap(0).note;
    EXPECT_EQ(fixture.pictures.Bitmap(0).made, visit < 2) << visit;
    for (std::uint32_t y = 0; y < 8; ++y) {
      for (std::uint32_t x = 0; x < 8; ++x) {
        EXPECT_EQ(BitmapInk(bitmaps, 0, 8, 8, x, y), 3 - LevelAt(x, y)) << visit << ": " << x << "," << y;
      }
    }
    EXPECT_EQ(bitmaps[16], 0xAB);
  }
}

TEST(PagePictures, LeavesADamagedBitmapAsPaperWhereItCannotMakeItAgain) {
  Fixture fixture;
  const std::vector<PictureFile> files = {{.name = "a.png", .bytes = LevelsPng(8, 8)}};
  ASSERT_TRUE(bn::test::PutPictureBook(fixture.storage, "/pages/book.epub", "/pages/book.bundle", files, {}));
  fixture.Open("/pages/book.bundle");
  Bytes bitmaps(100, 0xAB);
  std::span<std::uint8_t> room(bitmaps);
  std::uint32_t used = 0;
  ASSERT_EQ(fixture.pictures.AddBitmap(0, 8, 8, room, used), 0U);
  fixture.Make();
  ASSERT_EQ(fixture.pictures.Bitmap(0).state, State::kKept) << fixture.pictures.Bitmap(0).note;
  ASSERT_NO_FATAL_FAILURE(DamageCachedRows(fixture.storage));
  fixture.pictures.NoBook();  // This closes the EPUB, so that the test can change it.
  ASSERT_EQ(fixture.storage.Remove("/pages/book.epub"), bn::core::StorageStatus::kOk);
  fixture.Open("/pages/book.bundle");
  std::ranges::fill(bitmaps, std::uint8_t{0xAB});
  room = bitmaps;
  used = 0;
  ASSERT_EQ(fixture.pictures.AddBitmap(0, 8, 8, room, used), 0U);
  fixture.Make();
  EXPECT_EQ(fixture.pictures.Bitmap(0).state, State::kNotShown);
  EXPECT_STREQ(fixture.pictures.Bitmap(0).note, "the viewer did not find its EPUB");
  EXPECT_TRUE(std::all_of(bitmaps.begin(), bitmaps.begin() + 16, [](std::uint8_t byte) { return byte == 0; }));
  EXPECT_EQ(bitmaps[16], 0xAB);
}

TEST(PagePictures, MakesADamagedBitmapAgainOnlyOnceAVisit) {
  // The card always returns one wrong byte at this offset of any file. In the
  // cache's file it is in the rows of the first picture, after the file's
  // header, a sector of lists, and the picture's header. In the EPUB, it is in
  // a file that PagePictures does not read.
  Fixture fixture;
  const std::vector<PictureFile> files = {{.name = "filler.bin", .bytes = Bytes(9000, 0x39)},
                                          {.name = "a.png", .bytes = LevelsPng(8, 8)}};
  ASSERT_TRUE(bn::test::PutPictureBook(fixture.storage, "/pages/book.epub", "/pages/book.bundle", files, {}, false));
  fixture.Open("/pages/book.bundle");
  fixture.storage.spoiledByte = static_cast<std::uint32_t>((3 * bn::draw::PictureCache::kSectorBytes) + 5);
  Bytes bitmaps(100);
  for (int visit = 0; visit < 2; ++visit) {
    std::ranges::fill(bitmaps, std::uint8_t{0xAB});
    std::span<std::uint8_t> room(bitmaps);
    std::uint32_t used = 0;
    fixture.pictures.Clear();
    ASSERT_EQ(fixture.pictures.AddBitmap(1, 8, 8, room, used), 0U);
    fixture.storage.readsSpoiled = 0;
    fixture.pictures.BeginMaking();
    int steps = 0;
    while (steps < 1000 && fixture.pictures.Step()) {
      ++steps;
    }
    ASSERT_LT(steps, 1000) << visit;
    EXPECT_EQ(fixture.storage.readsSpoiled, 1) << visit;
    EXPECT_EQ(fixture.pictures.Bitmap(0).state, State::kNotShown) << visit;
    EXPECT_TRUE(fixture.pictures.Bitmap(0).made) << visit;
    EXPECT_STREQ(fixture.pictures.Bitmap(0).note, "the cache's copy of it is damaged") << visit;
    EXPECT_TRUE(std::all_of(bitmaps.begin(), bitmaps.begin() + 16, [](std::uint8_t byte) { return byte == 0; }))
        << visit;
  }
  // When the card returns the right bytes, the next visit makes the picture.
  fixture.storage.spoiledByte.reset();
  std::span<std::uint8_t> room(bitmaps);
  std::uint32_t used = 0;
  fixture.pictures.Clear();
  ASSERT_EQ(fixture.pictures.AddBitmap(1, 8, 8, room, used), 0U);
  fixture.Make();
  ASSERT_EQ(fixture.pictures.Bitmap(0).state, State::kKept) << fixture.pictures.Bitmap(0).note;
  EXPECT_TRUE(fixture.pictures.Bitmap(0).made);
}

TEST(PagePictures, FitsAPictureInABoxWithItsProportionsEnlargingOrReducingIt) {
  struct Case {
    std::uint32_t width, height;        // The picture's own size,
    std::uint16_t boxWidth, boxHeight;  // the box,
    std::uint16_t fitWidth, fitHeight;  // and the size at which the page shows it.
  };
  for (const Case& c :
       {Case{40, 20, 100, 100, 100, 50}, Case{20, 40, 100, 100, 50, 100}, Case{200, 100, 100, 100, 100, 50},
        Case{100, 400, 100, 100, 25, 100}, Case{90, 90, 60, 30, 30, 30}}) {
    Fixture fixture;
    const std::vector<PictureFile> files = {{.name = "OEBPS/a.png", .bytes = LevelsPng(c.width, c.height)}};
    ASSERT_TRUE(bn::test::PutPictureBook(fixture.storage, "/pages/book.epub", "/pages/book.bundle", files, {}));
    fixture.Open("/pages/book.bundle");
    ASSERT_EQ(fixture.pictures.AddFitted(0, c.boxWidth, c.boxHeight), 0U);
    fixture.Make();
    ASSERT_EQ(fixture.pictures.StateOf(0), State::kKept) << fixture.pictures.Note(0);
    EXPECT_EQ(fixture.pictures.Width(0), c.fitWidth) << c.width << "x" << c.height;
    EXPECT_EQ(fixture.pictures.Height(0), c.fitHeight) << c.width << "x" << c.height;
    EXPECT_TRUE(fixture.pictures.Made(0));
    EXPECT_EQ(fixture.Rows(0, c.fitWidth, c.fitHeight).size(), c.fitHeight);

    // After GiveBackMemory(), PagePictures finds the picture in the cache, and
    // does not open the EPUB.
    const std::vector<Bytes> rows = fixture.Rows(0, c.fitWidth, c.fitHeight);
    fixture.pictures.GiveBackMemory();
    fixture.storage.reads.clear();
    ASSERT_EQ(fixture.pictures.AddFitted(0, c.boxWidth, c.boxHeight), 0U);
    fixture.Make();
    ASSERT_EQ(fixture.pictures.StateOf(0), State::kKept) << fixture.pictures.Note(0);
    EXPECT_FALSE(fixture.pictures.Made(0));
    EXPECT_EQ(fixture.pictures.Width(0), c.fitWidth);
    EXPECT_EQ(fixture.pictures.Height(0), c.fitHeight);
    EXPECT_EQ(fixture.Rows(0, c.fitWidth, c.fitHeight), rows);
    EXPECT_FALSE(fixture.pictures.EpubFound());
    EXPECT_TRUE(
        std::ranges::none_of(fixture.storage.reads, [](const auto& read) { return read.path == "/pages/book.epub"; }));
  }
}

TEST(PagePictures, MakesAFittedPictureOnceForEachBoxAndKeepsEachSize) {
  Fixture fixture(480);
  const std::vector<PictureFile> files = {{.name = "OEBPS/a.png", .bytes = LevelsPng(200, 300)}};
  ASSERT_TRUE(bn::test::PutPictureBook(fixture.storage, "/pages/book.epub", "/pages/book.bundle", files, {}));
  fixture.Open("/pages/book.bundle");
  // The picture is as wide as the first two boxes, and as high as the third.
  // The second round finds all three in the cache.
  constexpr std::array<std::array<std::uint16_t, 4>, 3> kBoxes = {
      {{67, 101, 67, 100}, {460, 700, 460, 690}, {460, 301, 200, 301}}};
  for (const bool again : {false, true}) {
    for (const auto& [boxWidth, boxHeight, width, height] : kBoxes) {
      fixture.pictures.Clear();
      ASSERT_EQ(fixture.pictures.AddFitted(0, boxWidth, boxHeight), 0U);
      fixture.Make();
      ASSERT_EQ(fixture.pictures.StateOf(0), State::kKept) << fixture.pictures.Note(0);
      EXPECT_EQ(fixture.pictures.Made(0), !again) << boxWidth << "x" << boxHeight;
      EXPECT_EQ(fixture.pictures.Width(0), width);
      EXPECT_EQ(fixture.pictures.Height(0), height);
    }
  }
  EXPECT_EQ(CachedPictures(fixture.storage).size(), kBoxes.size());
  // Add() finds the same picture by its size on the page.
  fixture.pictures.Clear();
  ASSERT_EQ(fixture.pictures.Add(0, 200, 301), 0U);
  fixture.Make();
  EXPECT_FALSE(fixture.pictures.Made(0));
}

TEST(PagePictures, MakesOnlyTheCoverOfABookWithoutABundle) {
  Fixture fixture;
  const std::vector<PictureFile> files = {{.name = "OEBPS/a.png", .bytes = LevelsPng(8, 8)},
                                          {.name = "OEBPS/cover.png", .bytes = LevelsPng(40, 20), .cover = true}};
  fixture.storage.Put("/pages/book.epub", bn::test::PictureEpub(files));
  bn::epub::BundleBook book;
  std::vector<bn::epub::BundleFile> records;
  ASSERT_TRUE(bn::test::DescribeEpub(fixture.storage, "/pages/book.epub", files, book, records));
  const bn::reader::EpubCover cover{.file = records[1],
                                    .number = 1,
                                    .pictures = 2,
                                    .epubBytes = book.epubBytes,
                                    .directoryChecksum = book.epubDirectoryChecksum};
  fixture.pictures.Book(cover, "/pages/book.epub");
  ASSERT_EQ(fixture.pictures.AddFitted(1, 100, 100), 0U);
  ASSERT_EQ(fixture.pictures.AddFitted(0, 100, 100), 1U);
  fixture.Make();
  EXPECT_EQ(fixture.pictures.StateOf(0), State::kKept) << fixture.pictures.Note(0);
  EXPECT_TRUE(fixture.pictures.Made(0));
  EXPECT_EQ(fixture.pictures.StateOf(1), State::kNotShown);
  EXPECT_STREQ(fixture.pictures.Note(1), "its file is not in the book");

  fixture.pictures.NoBook();
  ASSERT_EQ(fixture.pictures.AddFitted(1, 100, 100), 0U);
  fixture.Make();
  EXPECT_EQ(fixture.pictures.StateOf(0), State::kNotShown);
  EXPECT_STREQ(fixture.pictures.Note(0), "no book");
}

TEST(PagePictures, ShowsAFittedPictureThatTheCacheHasAfterItsEpubIsGone) {
  Fixture fixture;
  const std::vector<PictureFile> files = {{.name = "OEBPS/a.png", .bytes = LevelsPng(40, 20)}};
  ASSERT_TRUE(bn::test::PutPictureBook(fixture.storage, "/pages/book.epub", "/pages/book.bundle", files, {}));
  fixture.Open("/pages/book.bundle");
  ASSERT_EQ(fixture.pictures.AddFitted(0, 100, 100), 0U);
  fixture.Make();
  ASSERT_TRUE(fixture.pictures.Made(0));
  fixture.pictures.GiveBackMemory();
  ASSERT_EQ(fixture.storage.Remove("/pages/book.epub"), bn::core::StorageStatus::kOk);
  ASSERT_EQ(fixture.pictures.AddFitted(0, 100, 100), 0U);
  fixture.Make();
  EXPECT_EQ(fixture.pictures.StateOf(0), State::kKept) << fixture.pictures.Note(0);
  EXPECT_FALSE(fixture.pictures.Made(0));
  // The cache does not have a picture for this box.
  fixture.pictures.Clear();
  ASSERT_EQ(fixture.pictures.AddFitted(0, 90, 90), 0U);
  fixture.Make();
  EXPECT_EQ(fixture.pictures.StateOf(0), State::kNotShown);
}

TEST(PagePictures, KeepsTheBitmapsRecordsWhenItFreesItsMemoryAndReopensTheEpubForANewPicture) {
  Fixture fixture;
  const std::vector<PictureFile> files = {{.name = "a.png", .bytes = LevelsPng(8, 8)}};
  ASSERT_TRUE(bn::test::PutPictureBook(fixture.storage, "/pages/book.epub", "/pages/book.bundle", files, {}));
  fixture.Open("/pages/book.bundle");
  Bytes bitmaps(128);
  std::span<std::uint8_t> room(bitmaps);
  std::uint32_t used = 0;
  ASSERT_EQ(fixture.pictures.AddBitmap(0, 8, 8, room, used), 0U);
  fixture.Make();
  fixture.pictures.GiveBackMemory(/*keepBitmaps=*/true);
  ASSERT_EQ(fixture.pictures.BitmapCount(), 1U);
  EXPECT_EQ(fixture.pictures.Bitmap(0).state, State::kKept);
  EXPECT_TRUE(fixture.pictures.EpubFound());
  EXPECT_EQ(fixture.storage.OpenCount(), 1);  // Only the bundle.
  fixture.pictures.Clear();
  EXPECT_FALSE(fixture.pictures.Any());
  EXPECT_FALSE(fixture.pictures.EpubFound());
  ASSERT_EQ(fixture.pictures.Add(0, 4, 4), 0U);
  fixture.Make();
  EXPECT_TRUE(fixture.pictures.EpubFound());
  EXPECT_EQ(fixture.Rows(0, 4, 4).size(), 4U);
  fixture.pictures.GiveBackMemory(/*keepBitmaps=*/true);
  EXPECT_FALSE(fixture.pictures.Any());
}

TEST(PagePictures, KeepsABoxReadableAfterFillingBitmapsOfItAtManySizes) {
  Fixture fixture;
  const std::vector<PictureFile> files = {{.name = "a.png", .bytes = LevelsPng(80, 80)}};
  ASSERT_TRUE(bn::test::PutPictureBook(fixture.storage, "/pages/book.epub", "/pages/book.bundle", files, {}));
  fixture.Open("/pages/book.bundle");
  Bytes bitmaps(16384);
  std::span<std::uint8_t> room(bitmaps);
  std::uint32_t used = 0;
  for (std::uint16_t height = 8; height <= 15; ++height) {
    ASSERT_NE(fixture.pictures.AddBitmap(0, 63, height, room, used), PagePictures::kNone);
  }
  ASSERT_EQ(fixture.pictures.Add(0, 80, 80), 0U);
  fixture.Make();
  // The cache now has more sizes of the picture than it compares in one search.
  ASSERT_EQ(CachedPictures(fixture.storage).size(), bn::draw::PictureCache::kLooks + 1);
  for (std::size_t i = 0; i < 8; ++i) {
    ASSERT_EQ(fixture.pictures.Bitmap(i).state, State::kKept);
  }
  ASSERT_EQ(fixture.pictures.StateOf(0), State::kKept);
  EXPECT_TRUE(HasRow(fixture.pictures, 0, 80)) << fixture.pictures.Note(0);
}

TEST(PagePictures, ReadsACachedBoxAfterStoringAnotherBoxOfThePage) {
  Fixture fixture;
  const std::vector<PictureFile> files = {{.name = "a.png", .bytes = LevelsPng(80, 80)}};
  ASSERT_TRUE(bn::test::PutPictureBook(fixture.storage, "/pages/book.epub", "/pages/book.bundle", files, {}));
  fixture.Open("/pages/book.bundle");
  // The box that both pages show is the oldest picture that a search still
  // compares. After one more picture, a search no longer finds it.
  ASSERT_EQ(fixture.pictures.Add(0, 80, 80), 0U);
  for (std::uint16_t height = 8; height < 15; ++height) {
    ASSERT_NE(fixture.pictures.Add(0, 63, height), PagePictures::kNone);
  }
  fixture.Make();
  fixture.pictures.Clear();
  ASSERT_EQ(fixture.pictures.Add(0, 80, 80), 0U);
  ASSERT_EQ(fixture.pictures.Add(0, 63, 15), 1U);
  fixture.Make();
  ASSERT_EQ(CachedPictures(fixture.storage).size(), bn::draw::PictureCache::kLooks + 1);
  EXPECT_FALSE(fixture.pictures.Made(0));
  EXPECT_TRUE(fixture.pictures.Made(1));
  EXPECT_EQ(fixture.Rows(0, 80, 80).size(), 80U);
  EXPECT_EQ(fixture.Rows(1, 63, 15).size(), 15U);
}

TEST(PagePictures, KeepsEveryPictureOfABook) {
  // Show many pages, each with its own picture, and then all of them again. The
  // second round finds every picture in the cache.
  Fixture fixture;
  std::vector<PictureFile> files;
  constexpr std::uint16_t kPictures = 150;
  files.reserve(kPictures);
  for (std::uint16_t number = 0; number < kPictures; ++number) {
    files.push_back({.name = "p" + std::to_string(number) + ".png", .bytes = LevelsPng(20, 20)});
  }
  ASSERT_TRUE(bn::test::PutPictureBook(fixture.storage, "/pages/book.epub", "/pages/book.bundle", files, {}));
  fixture.Open("/pages/book.bundle");
  for (const bool made : {true, false}) {
    for (std::uint16_t number = 0; number < kPictures; ++number) {
      fixture.pictures.Clear();
      ASSERT_EQ(fixture.pictures.Add(number, 10, 10), 0U);
      fixture.Make();
      ASSERT_EQ(fixture.pictures.StateOf(0), State::kKept) << number << ": " << fixture.pictures.Note(0);
      ASSERT_EQ(fixture.pictures.Made(0), made) << number;
    }
  }
  EXPECT_EQ(CachedPictures(fixture.storage).size(), kPictures);
}

TEST(PagePictures, KeepsEachBooksPicturesInAFileOfItsOwn) {
  Fixture fixture;
  const std::vector<PictureFile> files = {{.name = "a.png", .bytes = LevelsPng(20, 20)}};
  for (const std::string name : {"one", "two"}) {
    ASSERT_TRUE(
        bn::test::PutPictureBook(fixture.storage, "/pages/" + name + ".epub", "/pages/" + name + ".bundle", files, {}));
  }
  const auto show = [&fixture](const std::string& name) {
    fixture.Open("/pages/" + name + ".bundle", "/pages/" + name + ".epub");
    EXPECT_EQ(fixture.pictures.Add(0, 10, 10), 0U);
    fixture.Make();
    EXPECT_EQ(fixture.pictures.StateOf(0), State::kKept) << fixture.pictures.Note(0);
    EXPECT_EQ(fixture.Rows(0, 10, 10).size(), 10U);
    return fixture.pictures.Made(0);
  };
  EXPECT_TRUE(show("one"));
  EXPECT_TRUE(show("two"));
  EXPECT_FALSE(show("one"));
  EXPECT_FALSE(show("two"));
  EXPECT_NE(PicturesOf("/pages/one.epub"), PicturesOf("/pages/two.epub"));
  EXPECT_EQ(CachedPictures(fixture.storage, "/pages/one.epub").size(), 1U);
  EXPECT_EQ(CachedPictures(fixture.storage, "/pages/two.epub").size(), 1U);
  // If someone removes the file of one book, the other book keeps its pictures.
  fixture.pictures.NoBook();
  ASSERT_EQ(fixture.storage.Remove(PicturesOf("/pages/one.epub")), bn::core::StorageStatus::kOk);
  EXPECT_FALSE(show("two"));
  EXPECT_TRUE(show("one"));
}

TEST(PagePictures, StartsABooksFileOverForAnotherEpubAtItsPath) {
  Fixture fixture;
  std::vector<PictureFile> files = {{.name = "a.png", .bytes = LevelsPng(20, 20)},
                                    {.name = "b.png", .bytes = LevelsPng(30, 20)}};
  ASSERT_TRUE(bn::test::PutPictureBook(fixture.storage, "/pages/book.epub", "/pages/book.bundle", files, {}));
  const auto show = [&fixture] {
    fixture.Open("/pages/book.bundle");
    EXPECT_EQ(fixture.pictures.Add(0, 10, 10), 0U);
    EXPECT_EQ(fixture.pictures.Add(1, 10, 10), 1U);
    fixture.Make();
    EXPECT_EQ(fixture.pictures.StateOf(0), State::kKept) << fixture.pictures.Note(0);
    EXPECT_EQ(fixture.pictures.StateOf(1), State::kKept) << fixture.pictures.Note(1);
    return fixture.pictures.Made(0) && fixture.pictures.Made(1);
  };
  EXPECT_TRUE(show());
  EXPECT_FALSE(show());
  // Replace the EPUB and its bundle.
  files[1].bytes = LevelsPng(40, 20);
  fixture.file.Close();
  fixture.pictures.NoBook();
  ASSERT_TRUE(bn::test::PutPictureBook(fixture.storage, "/pages/book.epub", "/pages/book.bundle", files, {}));
  EXPECT_TRUE(show());
  EXPECT_FALSE(show());
  EXPECT_EQ(CachedPictures(fixture.storage).size(), 2U);
}

TEST(PagePictures, KeepsTheBooksFileOpenFromPageToPageUntilItGivesItsMemoryBack) {
  Fixture fixture;
  const std::vector<PictureFile> files = {{.name = "a.png", .bytes = LevelsPng(20, 20)}};
  ASSERT_TRUE(bn::test::PutPictureBook(fixture.storage, "/pages/book.epub", "/pages/book.bundle", files, {}));
  fixture.Open("/pages/book.bundle");
  const auto show = [&fixture] {
    fixture.pictures.Clear();
    EXPECT_EQ(fixture.pictures.Add(0, 10, 10), 0U);
    fixture.Make();
    EXPECT_EQ(fixture.pictures.StateOf(0), State::kKept) << fixture.pictures.Note(0);
    EXPECT_EQ(fixture.Rows(0, 10, 10).size(), 10U);
  };
  show();
  // The cache's file is open for writing, so Clear() closes it. The EPUB stays
  // open.
  fixture.pictures.Clear();
  EXPECT_EQ(fixture.storage.OpenCount(), 2);
  show();
  fixture.pictures.Clear();
  EXPECT_EQ(fixture.storage.OpenCount(), 3);
  fixture.storage.reads.clear();
  show();
  // One read each for the entry in the cache's list, the picture's header, and
  // its rows.
  std::size_t reads = 0;
  for (const auto& read : fixture.storage.reads) {
    reads += read.path == PicturesOf() ? 1 : 0;
  }
  EXPECT_EQ(reads, 3U);
  fixture.pictures.GiveBackMemory();
  EXPECT_EQ(fixture.storage.OpenCount(), 1);  // Only the bundle.
  show();
  fixture.pictures.NoBook();
  EXPECT_EQ(fixture.storage.OpenCount(), 1);
}

TEST(PagePictures, ShowsTwoUnlistedCopiesOfAPictureOnAPageAndStoresNoMoreAtTheNextVisit) {
  // The page shows a progressive JPEG twice, from its first scan because the
  // copy fails. The cache does not list either picture, so each visit makes
  // both again.
  Fixture fixture;
  const std::vector<PictureFile> files = {{.name = "a.jpg", .bytes = TwinJpeg(true), .kind = MediaType::kJpeg}};
  ASSERT_TRUE(bn::test::PutPictureBook(fixture.storage, "/pages/book.epub", "/pages/book.bundle", files, {}));
  // A folder at the copy's path makes creating the copy fail.
  ASSERT_EQ(fixture.storage.MakeDirectory("/.picture-cache"), bn::core::StorageStatus::kOk);
  ASSERT_EQ(fixture.storage.MakeDirectory("/.picture-cache/scans.tmp"), bn::core::StorageStatus::kOk);
  fixture.Open("/pages/book.bundle");
  for (int visit = 0; visit < 4; ++visit) {
    fixture.pictures.Clear();
    ASSERT_EQ(fixture.pictures.Add(0, 64, 48), 0U);
    ASSERT_EQ(fixture.pictures.Add(0, 64, 48), 1U);
    fixture.Make();
    for (const std::uint32_t index : {0U, 1U}) {
      EXPECT_TRUE(fixture.pictures.Made(index)) << visit;
      EXPECT_EQ(fixture.Rows(index, 64, 48).size(), 48U) << visit << ": " << fixture.pictures.Note(index);
    }
    EXPECT_EQ(CachedPictures(fixture.storage).size(), 2U) << visit;
  }
}

TEST(PagePictures, RejectsABitmapWiderThanThePageBeforeReservingItsBytes) {
  Fixture fixture(10);
  Bytes bitmaps(16384);
  std::span<std::uint8_t> room(bitmaps);
  std::uint32_t used = 0;
  // In the cache, a row of 80 pixels at four levels needs 20 bytes. The buffer
  // for a row on this page has 10.
  EXPECT_EQ(fixture.pictures.AddBitmap(0, 80, 10, room, used), PagePictures::kNone);
  EXPECT_EQ(used, 0U);
  EXPECT_EQ(room.size(), bitmaps.size());
  EXPECT_EQ(fixture.pictures.BitmapCount(), 0U);
  EXPECT_EQ(fixture.pictures.AddBitmap(0, 10, 10, room, used), 0U);
}

// A drawing that covers every row, with a gray that needs dithering.
constexpr std::string_view kDrawing =
    "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 60 40'><rect width='30' height='40' fill='#777'/>"
    "<path d='M30 0L60 20L30 40z'/><path d='M0 40L60 0' stroke='#fff' stroke-width='2'/></svg>";

Bytes AsBytes(std::string_view text) { return {text.begin(), text.end()}; }

// Returns the ink of each row of the drawing, drawn in one piece and dithered
// to four levels.
std::vector<Bytes> InkOfDrawing(std::uint16_t width, std::uint16_t height) {
  Bytes gray(std::size_t{width} * height, 255);
  std::vector<std::int16_t> cells(bn::draw::Filler::CellsFor(width, height));
  std::vector<std::int16_t> errors(bn::draw::Ditherer::ErrorsFor(width));
  bn::draw::Filler filler;
  EXPECT_TRUE(filler.Begin(gray, width, 0, cells));
  bn::draw::SvgRenderer renderer;
  renderer.Begin(&filler, width * bn::draw::kFixedOne, height * bn::draw::kFixedOne);
  std::string_view rest = kDrawing;
  while (!rest.empty()) {
    rest.remove_prefix(renderer.Step(rest));
  }
  EXPECT_EQ(renderer.Finish(), bn::draw::SvgStatus::kOk);
  bn::draw::Ditherer ditherer;
  EXPECT_TRUE(ditherer.Begin(width, 4, errors));
  std::vector<Bytes> rows;
  for (std::size_t y = 0; y < height; ++y) {
    const auto row = std::span(gray).subspan(y * width, width);
    EXPECT_TRUE(ditherer.Row(row));
    Bytes& ink = rows.emplace_back();
    for (const std::uint8_t level : row) {
      ink.push_back(static_cast<std::uint8_t>(3 - (level / 85)));
    }
  }
  return rows;
}

TEST(PagePictures, MakesADrawingFromItsBooksEpubAndStoresIt) {
  for (const bool deflate : {true, false}) {
    Fixture fixture(480);
    const std::vector<PictureFile> files = {{.name = "a.png", .bytes = LevelsPng(12, 6)},
                                            {.name = "b.svg", .bytes = AsBytes(kDrawing), .kind = MediaType::kSvg}};
    ASSERT_TRUE(
        bn::test::PutPictureBook(fixture.storage, "/pages/book.epub", "/pages/book.bundle", files, {}, deflate));
    fixture.Open("/pages/book.bundle");
    // DrawingMaker draws the first in memory, and the last from a recording.
    // Another picture is between them.
    ASSERT_EQ(fixture.pictures.Add(1, 60, 40), 0U);
    ASSERT_EQ(fixture.pictures.Add(0, 12, 6), 1U);
    ASSERT_EQ(fixture.pictures.Add(1, 480, 320), 2U);
    fixture.Make();
    for (std::uint32_t i = 0; i < 3; ++i) {
      ASSERT_EQ(fixture.pictures.StateOf(i), State::kKept) << fixture.pictures.Note(i);
      EXPECT_TRUE(fixture.pictures.Made(i));
      EXPECT_EQ(fixture.pictures.IsDrawing(i), i != 1);
    }
    EXPECT_STREQ(fixture.pictures.FileName(0), "SVG");
    EXPECT_EQ(fixture.pictures.Drawing(2).shapes, 3U);
    EXPECT_EQ(fixture.pictures.Drawing(2).strokes, 1U);
    EXPECT_EQ(fixture.Rows(0, 60, 40), InkOfDrawing(60, 40));
    EXPECT_EQ(fixture.Rows(1, 12, 6).size(), 6U);
    EXPECT_EQ(fixture.Rows(2, 480, 320), InkOfDrawing(480, 320));
    EXPECT_FALSE(OnTheCard(fixture.storage, "/.picture-cache/scans.tmp"));

    // Later the cache has the drawing, and PagePictures does not need the EPUB.
    fixture.pictures.GiveBackMemory();
    ASSERT_EQ(fixture.storage.Remove("/pages/book.epub"), bn::core::StorageStatus::kOk);
    ASSERT_EQ(fixture.pictures.Add(1, 480, 320), 0U);
    fixture.Make();
    EXPECT_FALSE(fixture.pictures.Made(0));
    EXPECT_EQ(fixture.Rows(0, 480, 320), InkOfDrawing(480, 320));
  }
}

TEST(PagePictures, WritesAtMostOneBlockOfARecordingPerStepAndCanAbandonIt) {
  Fixture fixture(480);
  const std::string_view file =
      "<svg xmlns='http://www.w3.org/2000/svg' width='480' height='800'>"
      "<path d='M0 0L480 800' stroke='black' stroke-linecap='round' stroke-dasharray='.1 .1'/></svg>";
  const std::vector<PictureFile> files = {{.name = "a.svg", .bytes = AsBytes(file), .kind = MediaType::kSvg}};
  ASSERT_TRUE(bn::test::PutPictureBook(fixture.storage, "/pages/book.epub", "/pages/book.bundle", files, {}));
  fixture.Open("/pages/book.bundle");
  constexpr auto kRecording = "/.picture-cache/scans.tmp";
  for (const bool abandon : {true, false}) {
    ASSERT_EQ(fixture.pictures.Add(0, 480, 800), 0U);
    fixture.pictures.BeginMaking();
    std::size_t blocks = 0;
    while (true) {
      const auto before = fixture.storage.written.size();
      const bool more = fixture.pictures.Step();
      std::size_t writes = 0;
      for (auto i = before; i < fixture.storage.written.size(); ++i) {
        const auto& write = fixture.storage.written[i];
        if (write.path == kRecording) {
          EXPECT_LE(write.size, PagePictures::kGatherBytes);
          ++writes;
        }
      }
      ASSERT_LE(writes, 1U);
      blocks += writes;
      if (abandon && blocks == 2) {
        ASSERT_TRUE(more);
        fixture.pictures.Clear();
        break;
      }
      if (!more) {
        ASSERT_FALSE(abandon);
        EXPECT_GT(blocks, 100U);
        EXPECT_EQ(fixture.pictures.StateOf(0), State::kKept) << fixture.pictures.Note(0);
        EXPECT_TRUE(fixture.pictures.Made(0));
        break;
      }
    }
    EXPECT_FALSE(OnTheCard(fixture.storage, kRecording));
  }
}

TEST(PagePictures, FillsABitmapWithASmallDrawing) {
  Fixture fixture;
  const std::vector<PictureFile> files = {{.name = "a.svg", .bytes = AsBytes(kDrawing), .kind = MediaType::kSvg}};
  ASSERT_TRUE(bn::test::PutPictureBook(fixture.storage, "/pages/book.epub", "/pages/book.bundle", files, {}));
  fixture.Open("/pages/book.bundle");
  Bytes bitmaps(1024);
  std::span<std::uint8_t> room(bitmaps);
  std::uint32_t used = 0;
  ASSERT_EQ(fixture.pictures.AddBitmap(0, 30, 20, room, used), 0U);
  fixture.Make();
  EXPECT_EQ(fixture.pictures.Bitmap(0).state, State::kKept);
  EXPECT_EQ(fixture.pictures.Bitmap(0).fileKind, bn::core::PictureKind::kSvg);
  const std::vector<Bytes> expected = InkOfDrawing(30, 20);
  for (std::size_t i = 0; i < 600; ++i) {
    EXPECT_EQ((std::uint32_t{bitmaps[i / 4]} >> (6 - (2 * (i % 4)))) & 3U, expected[i / 30][i % 30]) << i;
  }
}

TEST(PagePictures, MakesADrawingAgainWhereTheCachesCopyOfItIsDamaged) {
  // Both sizes are so large that PagePictures records the drawing on the card.
  Fixture fixture(480);
  const std::vector<PictureFile> files = {{.name = "a.svg", .bytes = AsBytes(kDrawing), .kind = MediaType::kSvg}};
  ASSERT_TRUE(bn::test::PutPictureBook(fixture.storage, "/pages/book.epub", "/pages/book.bundle", files, {}));
  fixture.Open("/pages/book.bundle");

  // For a box, the visit that finds the damage shows it, and the next visit
  // makes the drawing again.
  const std::vector<Bytes> box = InkOfDrawing(480, 320);
  for (int visit = 0; visit < 4; ++visit) {
    if (visit == 1) {
      ASSERT_NO_FATAL_FAILURE(DamageCachedRows(fixture.storage));
    }
    fixture.pictures.Clear();
    ASSERT_EQ(fixture.pictures.Add(0, 480, 320), 0U);
    fixture.Make();
    ASSERT_EQ(fixture.pictures.StateOf(0), State::kKept) << visit << ": " << fixture.pictures.Note(0);
    EXPECT_EQ(fixture.pictures.Made(0), visit % 2 == 0) << visit;
    EXPECT_EQ(fixture.Rows(0, 480, 320) == box, visit != 1) << visit;
  }

  // For a bitmap, the visit that finds the damage makes the drawing again at
  // once.
  const std::vector<Bytes> inText = InkOfDrawing(240, 160);
  Bytes bitmaps(16384);
  for (int visit = 0; visit < 3; ++visit) {
    if (visit == 1) {
      ASSERT_NO_FATAL_FAILURE(DamageCachedRows(fixture.storage));
    }
    std::span<std::uint8_t> room(bitmaps);
    std::uint32_t used = 0;
    fixture.pictures.Clear();
    ASSERT_EQ(fixture.pictures.AddBitmap(0, 240, 160, room, used), 0U);
    fixture.Make();
    ASSERT_EQ(fixture.pictures.Bitmap(0).state, State::kKept) << visit << ": " << fixture.pictures.Bitmap(0).note;
    EXPECT_EQ(fixture.pictures.Bitmap(0).made, visit < 2) << visit;
    std::vector<Bytes> shown;
    for (std::uint32_t y = 0; y < 160; ++y) {
      Bytes& row = shown.emplace_back();
      for (std::uint32_t x = 0; x < 240; ++x) {
        row.push_back(static_cast<std::uint8_t>(BitmapInk(bitmaps, 0, 240, 160, x, y)));
      }
    }
    EXPECT_EQ(shown, inText) << visit;
    EXPECT_FALSE(OnTheCard(fixture.storage, "/.picture-cache/scans.tmp")) << visit;
  }
}

TEST(PagePictures, StoresNoDrawingWhoseBytesHaveTheWrongChecksum) {
  for (const std::uint16_t width : {std::uint16_t{60}, std::uint16_t{480}}) {
    Fixture fixture(480);
    // The changed byte is after the drawing's last tag.
    const std::string file = std::string(kDrawing) + "<!-- here -->";
    const std::vector<PictureFile> files = {{.name = "a.svg", .bytes = AsBytes(file), .kind = MediaType::kSvg}};
    ASSERT_TRUE(bn::test::PutPictureBook(fixture.storage, "/pages/book.epub", "/pages/book.bundle", files, {}, false));
    Bytes epub = fixture.storage.Contents("/pages/book.epub");
    const std::string_view mark = "here";
    const auto at = std::ranges::search(epub, mark).begin();
    ASSERT_NE(at, epub.end());
    *at = 'H';
    fixture.storage.Put("/pages/book.epub", epub);
    fixture.Open("/pages/book.bundle");
    ASSERT_EQ(fixture.pictures.Add(0, width, 40), 0U);
    fixture.Make();
    EXPECT_EQ(fixture.pictures.StateOf(0), State::kNotShown);
    EXPECT_STREQ(fixture.pictures.Note(0), "bad checksum");
    EXPECT_FALSE(OnTheCard(fixture.storage, "/.picture-cache/scans.tmp"));

    *at = 'h';
    fixture.storage.Put("/pages/book.epub", epub);
    fixture.Open("/pages/book.bundle");
    ASSERT_EQ(fixture.pictures.Add(0, width, 40), 0U);
    fixture.Make();
    EXPECT_EQ(fixture.pictures.StateOf(0), State::kKept) << fixture.pictures.Note(0);
    EXPECT_TRUE(fixture.pictures.Made(0));
  }
}

TEST(PagePictures, RemovesTheRecordingOfADrawingWhoseMakingIsAbandoned) {
  Fixture fixture(480);
  const std::vector<PictureFile> files = {{.name = "a.svg", .bytes = AsBytes(kDrawing), .kind = MediaType::kSvg}};
  ASSERT_TRUE(bn::test::PutPictureBook(fixture.storage, "/pages/book.epub", "/pages/book.bundle", files, {}));
  fixture.Open("/pages/book.bundle");
  ASSERT_EQ(fixture.pictures.Add(0, 480, 320), 0U);
  fixture.pictures.BeginMaking();
  while (!OnTheCard(fixture.storage, "/.picture-cache/scans.tmp")) {
    ASSERT_TRUE(fixture.pictures.Step());
  }
  fixture.pictures.Clear();
  EXPECT_FALSE(OnTheCard(fixture.storage, "/.picture-cache/scans.tmp"));
  ASSERT_EQ(fixture.pictures.Add(0, 480, 320), 0U);
  fixture.Make();
  EXPECT_EQ(fixture.Rows(0, 480, 320), InkOfDrawing(480, 320));
}

TEST(PagePictures, ShowsOnlyASmallDrawingWhenItCannotWriteARecording) {
  Fixture fixture(480);
  const std::vector<PictureFile> files = {{.name = "a.svg", .bytes = AsBytes(kDrawing), .kind = MediaType::kSvg}};
  ASSERT_TRUE(bn::test::PutPictureBook(fixture.storage, "/pages/book.epub", "/pages/book.bundle", files, {}));
  // A folder at the recording's path makes creating it fail.
  ASSERT_EQ(fixture.storage.MakeDirectory("/.picture-cache"), bn::core::StorageStatus::kOk);
  ASSERT_EQ(fixture.storage.MakeDirectory("/.picture-cache/scans.tmp"), bn::core::StorageStatus::kOk);
  fixture.Open("/pages/book.bundle");
  ASSERT_EQ(fixture.pictures.Add(0, 480, 320), 0U);
  ASSERT_EQ(fixture.pictures.Add(0, 60, 40), 1U);
  fixture.Make();
  EXPECT_EQ(fixture.pictures.StateOf(0), State::kNotShown);
  EXPECT_FALSE(HasRow(fixture.pictures, 0, 480));
  EXPECT_EQ(fixture.pictures.StateOf(1), State::kKept) << fixture.pictures.Note(1);
  EXPECT_EQ(fixture.Rows(1, 60, 40), InkOfDrawing(60, 40));
}

TEST(PagePictures, DoesNotFitADrawingToABox) {
  Fixture fixture;
  const std::vector<PictureFile> files = {{.name = "a.svg", .bytes = AsBytes(kDrawing), .kind = MediaType::kSvg}};
  ASSERT_TRUE(bn::test::PutPictureBook(fixture.storage, "/pages/book.epub", "/pages/book.bundle", files, {}));
  fixture.Open("/pages/book.bundle");
  ASSERT_EQ(fixture.pictures.AddFitted(0, 60, 40), 0U);
  fixture.Make();
  EXPECT_EQ(fixture.pictures.StateOf(0), State::kNotShown);
  EXPECT_STREQ(fixture.pictures.Note(0), "a drawing, which the viewer does not fit to a box");
}

}  // namespace

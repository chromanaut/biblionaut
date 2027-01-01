#include "books/workspace.h"

#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>

#include "books/book_epub.h"
#include "books/book_importer.h"
#include "books/book_shelf.h"
#include "books/card_paths.h"
#include "books/shelf_importer.h"
#include "draw/picture_size.h"
#include "epub/character_set.h"
#include "epub/memory_budget.h"
#include "epub/package.h"
#include "reader/page_memory.h"
#include "reader/workspace_sizes.h"
#include "storage_fakes.h"
#include "test_books.h"
#include "ui/desk.h"
#include "viewer_fixture.h"

namespace {

using bn::reader::ArrayIn;
using bn::reader::MakeIn;
using bn::reader::ReaderWorkspace;
using bn::reader::WorkspaceSizes;
using bn::reader::WorkspaceSizesFor;
using bn::test::viewer::Fixture;
using Use = ReaderWorkspace::Use;

struct alignas(16) Borrower {
  explicit Borrower(unsigned& count) : destroyed(count) {}
  Borrower(const Borrower&) = delete;
  Borrower& operator=(const Borrower&) = delete;
  ~Borrower() { ++destroyed; }
  unsigned& destroyed;
};

TEST(ReaderWorkspace, WaitsForEveryOwnerAndRewindsAfterDestruction) {
  ReaderWorkspace workspace;
  EXPECT_FALSE(workspace.Reserve(WorkspaceSizesFor(0)));
  EXPECT_FALSE(workspace.Reserved());
  EXPECT_FALSE(workspace.SwitchTo(Use::kPages));
  ASSERT_TRUE(workspace.Reserve(WorkspaceSizesFor(480)));
  const auto bytes = workspace.Primary().Available();
  unsigned destroyed = 0;
  auto prefix = ArrayIn<std::uint8_t>(&workspace.Primary(), 3);
  auto object = MakeIn<Borrower>(&workspace.Primary(), destroyed);
  ASSERT_NE(object, nullptr);
  EXPECT_EQ(reinterpret_cast<std::uintptr_t>(object.get()) % alignof(Borrower), 0U);
  EXPECT_FALSE(workspace.Reserve(WorkspaceSizesFor(528)));
  EXPECT_FALSE(workspace.Unreserve());
  EXPECT_FALSE(workspace.SwitchTo(Use::kImport));
  prefix.reset();
  EXPECT_LT(workspace.Primary().Available(), bytes);
  EXPECT_EQ(destroyed, 0U);
  object.reset();
  EXPECT_EQ(destroyed, 1U);
  EXPECT_EQ(workspace.Primary().Available(), bytes);
  auto check = ArrayIn<std::byte>(&workspace.Check(), bn::reader::BookShelf::CheckBytes());
  ASSERT_NE(check, nullptr);
  EXPECT_FALSE(workspace.SwitchTo(Use::kImport));
  check.reset();
  ASSERT_TRUE(workspace.SwitchTo(Use::kImport));
  EXPECT_EQ(workspace.Check().Available(), 0U);
  EXPECT_FALSE(ArrayIn<std::byte>(&workspace.Check(), 1));
  EXPECT_FALSE(ArrayIn<std::uint64_t>(&workspace.Paths(), std::numeric_limits<std::size_t>::max()));
  EXPECT_FALSE(ArrayIn<std::byte>(&workspace.Paths(), workspace.Paths().Available() + 1));
  auto paths = ArrayIn<std::byte>(&workspace.Paths(), workspace.Paths().Available());
  ASSERT_NE(paths, nullptr);
  EXPECT_FALSE(workspace.SwitchTo(Use::kPages));
  paths.reset();
  EXPECT_TRUE(workspace.SwitchTo(Use::kPages));
  EXPECT_EQ(workspace.Paths().Available(), 0U);
  ASSERT_TRUE(workspace.Unreserve());
  EXPECT_FALSE(workspace.Reserved());
  EXPECT_EQ(workspace.Bytes(), 0U);
  EXPECT_EQ(workspace.Primary().Available(), 0U);
  EXPECT_EQ(workspace.Secondary().Available(), 0U);
  EXPECT_EQ(workspace.Check().Available(), 0U);
  EXPECT_TRUE(workspace.Reserve(WorkspaceSizesFor(528)));
}

TEST(ReaderWorkspace, BorrowsOnlyDecoderSurplusAndReturnsItForImport) {
  ReaderWorkspace workspace;
  const auto sizes = WorkspaceSizesFor(480);
  ASSERT_TRUE(workspace.Reserve(sizes));
  const auto spare = sizes.first - sizes.decoder;
  ASSERT_GT(spare, 0U);
  EXPECT_TRUE(workspace.PageCache(spare + 1, 0).empty());
  EXPECT_TRUE(workspace.PageCache(spare, sizes.decoder + 1).empty());
  auto borrower = ArrayIn<std::byte>(&workspace.Primary(), 4);
  EXPECT_TRUE(workspace.PageCache(spare, 0).empty());
  borrower.reset();
  auto cache = workspace.PageCache(spare, sizes.decoder);
  ASSERT_EQ(cache.size(), spare);
  EXPECT_EQ(workspace.Primary().Available(), sizes.decoder);
  cache.front() = 17;
  cache.back() = 21;
  ASSERT_TRUE(workspace.PrepareDecoder());
  EXPECT_EQ(workspace.Primary().Available() + workspace.Scratch().Available(), sizes.decoder);
  EXPECT_EQ(workspace.PageCache(spare, 0).data(), cache.data());
  EXPECT_TRUE(workspace.PageCache(spare - 1, 0).empty());
  ASSERT_TRUE(workspace.RejoinPrimary());
  EXPECT_EQ(workspace.Primary().Available(), sizes.decoder);
  EXPECT_EQ(cache.front(), 17);
  EXPECT_EQ(cache.back(), 21);
  ASSERT_TRUE(workspace.SwitchTo(Use::kImport));
  EXPECT_TRUE(workspace.PageCache(spare, 0).empty());
  EXPECT_EQ(workspace.Primary().Available() + workspace.Paths().Available(), sizes.first);
  ASSERT_TRUE(workspace.SwitchTo(Use::kPages));
  EXPECT_EQ(workspace.Primary().Available(), sizes.first);
  cache = workspace.PageCache(spare, 0);
  ASSERT_EQ(cache.size(), spare);
  EXPECT_EQ(cache.front(), 0);
  EXPECT_EQ(cache.back(), 0);
  ASSERT_TRUE(workspace.Unreserve());
  EXPECT_TRUE(workspace.PageCache(spare, 0).empty());
}

TEST(ReaderWorkspace, KeepsTheWholeImportBlockEvenWhenPathsNeedNoSpace) {
  auto sizes = WorkspaceSizesFor(480);
  sizes.importer = sizes.first;
  ReaderWorkspace workspace;
  ASSERT_TRUE(workspace.Reserve(sizes));
  ASSERT_TRUE(workspace.SwitchTo(Use::kImport));
  EXPECT_TRUE(workspace.PageCache(1, 0).empty());
  EXPECT_FALSE(workspace.RejoinPrimary());
  EXPECT_FALSE(workspace.PrepareDecoder());
  EXPECT_EQ(workspace.Primary().Available(), sizes.first);
}

TEST(ReaderWorkspace, DividesItsBlocksAsTheSizesItIsGivenSay) {
  constexpr WorkspaceSizes kSizes = {
      .first = 1000, .second = 500, .small = 40, .scratch = 300, .importer = 700, .layout = 200, .check = 60};
  ReaderWorkspace workspace;
  ASSERT_TRUE(workspace.Reserve(kSizes));
  EXPECT_EQ(workspace.Bytes(), 1540U);
  EXPECT_EQ(workspace.Primary().Available(), 1000U);
  EXPECT_EQ(workspace.Paths().Available(), 0U);
  EXPECT_EQ(workspace.Secondary().Available(), 200U);
  EXPECT_EQ(workspace.PictureBuffers().Available(), 240U);
  EXPECT_EQ(workspace.Check().Available(), 60U);
  EXPECT_EQ(workspace.Auxiliary().Available(), 40U);
  ASSERT_TRUE(workspace.PrepareDecoder());
  EXPECT_EQ(workspace.Scratch().Available(), 300U);
  EXPECT_EQ(workspace.Primary().Available(), 700U);
  ASSERT_TRUE(workspace.SwitchTo(Use::kImport));
  EXPECT_EQ(workspace.Primary().Available(), 700U);
  EXPECT_EQ(workspace.Paths().Available(), 300U);
  EXPECT_EQ(workspace.Secondary().Available(), 500U);
  EXPECT_EQ(workspace.PictureBuffers().Available(), 0U);
  EXPECT_EQ(workspace.Check().Available(), 0U);
  EXPECT_EQ(workspace.Auxiliary().Available(), 40U);
}

TEST(ReaderWorkspace, ReservesNothingForSizesThatDoNotFitInTheirBlocks) {
  constexpr WorkspaceSizes kFits = {
      .first = 100, .second = 100, .small = 1, .scratch = 100, .importer = 100, .layout = 60, .check = 40};
  ASSERT_TRUE(ReaderWorkspace().Reserve(kFits));
  const auto refuses = [&](std::size_t WorkspaceSizes::* part, std::size_t bytes) {
    WorkspaceSizes sizes = kFits;
    sizes.*part = bytes;
    ReaderWorkspace workspace;
    return !workspace.Reserve(sizes) && !workspace.Reserved() && workspace.Bytes() == 0;
  };
  EXPECT_TRUE(refuses(&WorkspaceSizes::first, 0));
  EXPECT_TRUE(refuses(&WorkspaceSizes::second, 0));
  EXPECT_TRUE(refuses(&WorkspaceSizes::small, 0));
  EXPECT_TRUE(refuses(&WorkspaceSizes::decoder, 101));
  EXPECT_TRUE(refuses(&WorkspaceSizes::scratch, 101));
  EXPECT_TRUE(refuses(&WorkspaceSizes::importer, 101));
  EXPECT_TRUE(refuses(&WorkspaceSizes::layout, 61));
  EXPECT_TRUE(refuses(&WorkspaceSizes::layout, 101));
  EXPECT_TRUE(refuses(&WorkspaceSizes::check, 41));
}

TEST(ReaderWorkspace, CountsAndPicturesTakeTurnsWithoutGrowingTheReservation) {
  ReaderWorkspace workspace;
  ASSERT_TRUE(workspace.Reserve(WorkspaceSizesFor(480)));
  const auto bytes = workspace.Bytes();
  const auto primary = workspace.Primary().Available();
  EXPECT_GE(primary, 100U * 1024);
  auto lookup = ArrayIn<std::byte>(&workspace.Scratch(), 18000);
  ASSERT_NE(lookup, nullptr);
  EXPECT_FALSE(workspace.PrepareDecoder());
  EXPECT_FALSE(workspace.SwitchTo(Use::kImport));
  lookup.reset();
  ASSERT_TRUE(workspace.PrepareDecoder());
  auto decoder = ArrayIn<std::byte>(&workspace.Primary(), workspace.Primary().Available());
  auto window = ArrayIn<std::byte>(&workspace.Scratch(), workspace.Scratch().Available());
  ASSERT_NE(decoder, nullptr);
  ASSERT_NE(window, nullptr);
  EXPECT_FALSE(ArrayIn<std::byte>(&workspace.Scratch(), 1));
  window.reset();
  lookup = ArrayIn<std::byte>(&workspace.Scratch(), 18000);
  ASSERT_NE(lookup, nullptr);
  EXPECT_FALSE(workspace.PrepareDecoder());
  lookup.reset();
  EXPECT_TRUE(workspace.PrepareDecoder());
  decoder.reset();
  ASSERT_TRUE(workspace.SwitchTo(Use::kImport));
  EXPECT_FALSE(workspace.PrepareDecoder());
  ASSERT_TRUE(workspace.SwitchTo(Use::kPages));
  EXPECT_EQ(workspace.Primary().Available(), primary);
  EXPECT_EQ(workspace.Bytes(), bytes);
}

TEST(ReaderWorkspace, RejoinsOnlyWhenBothDecoderRegionsAreFree) {
  ReaderWorkspace workspace;
  EXPECT_FALSE(workspace.RejoinPrimary());
  ASSERT_TRUE(workspace.Reserve(WorkspaceSizesFor(480)));
  const auto primary = workspace.Primary().Available();
  ASSERT_TRUE(workspace.PrepareDecoder());
  auto scratch = ArrayIn<std::byte>(&workspace.Scratch(), 1);
  ASSERT_NE(scratch, nullptr);
  EXPECT_FALSE(workspace.RejoinPrimary());
  scratch.reset();
  auto decoder = ArrayIn<std::byte>(&workspace.Primary(), 1);
  ASSERT_NE(decoder, nullptr);
  EXPECT_FALSE(workspace.RejoinPrimary());
  decoder.reset();
  ASSERT_TRUE(workspace.RejoinPrimary());
  EXPECT_EQ(workspace.Primary().Available(), primary);
  EXPECT_EQ(&workspace.Primary(), &workspace.Scratch());
  ASSERT_TRUE(workspace.SwitchTo(Use::kImport));
  EXPECT_FALSE(workspace.RejoinPrimary());
}

TEST(ReaderWorkspace, ReusesThePicturesBuffersWhileTheLayoutStays) {
  ReaderWorkspace workspace;
  ASSERT_TRUE(workspace.Reserve(WorkspaceSizesFor(480)));
  const auto layout = ArrayIn<std::byte>(&workspace.Secondary(), workspace.Secondary().Available());
  ASSERT_NE(layout, nullptr);
  for (int visit = 0; visit < 3; ++visit) {
    const auto buffers = ArrayIn<std::byte>(&workspace.PictureBuffers(), workspace.PictureBuffers().Available());
    ASSERT_NE(buffers, nullptr);
    EXPECT_FALSE(ArrayIn<std::byte>(&workspace.PictureBuffers(), 1));
    EXPECT_FALSE(workspace.SwitchTo(Use::kImport));
  }
}

TEST(ReaderWorkspace, DividesTheSecondBlockIntoRegionsThatDoNotOverlap) {
  for (const std::uint16_t width : {std::uint16_t{480}, std::uint16_t{528}, std::uint16_t{540}}) {
    ReaderWorkspace workspace;
    ASSERT_TRUE(workspace.Reserve(WorkspaceSizesFor(width)));
    const std::size_t layoutBytes = workspace.Secondary().Available();
    const std::size_t pictureBytes = workspace.PictureBuffers().Available();
    const auto layout = ArrayIn<std::byte>(&workspace.Secondary(), layoutBytes);
    const auto pictures = ArrayIn<std::byte>(&workspace.PictureBuffers(), pictureBytes);
    const auto check = ArrayIn<std::byte>(&workspace.Check(), workspace.Check().Available());
    ASSERT_TRUE(layout && pictures && check);
    EXPECT_EQ(layout.get() + layoutBytes, pictures.get()) << width;
    EXPECT_EQ(pictures.get() + pictureBytes, check.get()) << width;
  }
}

TEST(ReaderWorkspace, ReusesThePictureFileBlockForTheImportersCharacterSet) {
  ReaderWorkspace workspace;
  ASSERT_TRUE(workspace.Reserve(WorkspaceSizesFor(480)));
  const auto total = workspace.Bytes();
  auto& small = workspace.Auxiliary();
  EXPECT_EQ(total, workspace.Primary().Available() + workspace.Secondary().Available() +
                       workspace.PictureBuffers().Available() + workspace.Check().Available() + small.Available());
  auto file = ArrayIn<std::uint8_t, alignof(std::uint32_t)>(&small, bn::reader::BookEpub::kBlockBytes);
  ASSERT_NE(file, nullptr);
  const auto* address = file.get();
  EXPECT_FALSE(workspace.SwitchTo(Use::kImport));
  EXPECT_FALSE(workspace.Unreserve());
  file.reset();
  ASSERT_TRUE(workspace.SwitchTo(Use::kImport));
  auto characters = ArrayIn<std::uint8_t, 8>(&small, bn::epub::kCharacterSetBytes);
  ASSERT_NE(characters, nullptr);
  EXPECT_EQ(characters.get(), address);
  EXPECT_FALSE(workspace.SwitchTo(Use::kPages));
  EXPECT_FALSE(workspace.Unreserve());
  characters.reset();
  ASSERT_TRUE(workspace.SwitchTo(Use::kPages));
  EXPECT_EQ(workspace.Bytes(), total);
  ASSERT_TRUE(workspace.Unreserve());
  EXPECT_EQ(small.Available(), 0U);
  EXPECT_EQ(workspace.Bytes(), 0U);
}

TEST(ReaderWorkspace, ReusesTheSameBlocksForSuccessiveImporters) {
  bn::test::FakeStorage storage;
  for (const auto width : std::array<std::uint16_t, 4>{480, 528, 792, 800}) {
    ReaderWorkspace workspace;
    ASSERT_TRUE(workspace.Reserve(WorkspaceSizesFor(width)));
    const auto bytes = workspace.Bytes();
    for (int turn = 0; turn < 3; ++turn) {
      ASSERT_TRUE(workspace.SwitchTo(Use::kImport));
      auto importer =
          MakeIn<bn::reader::BookImporter>(&workspace.Primary(), storage, bn::epub::kBudgetWithoutPsram, &workspace);
      ASSERT_NE(importer, nullptr);
      EXPECT_TRUE(importer->HasMemory());
      EXPECT_FALSE(workspace.Auxiliary().Empty());
      EXPECT_FALSE(workspace.SwitchTo(Use::kPages));
      importer.reset();
      EXPECT_TRUE(workspace.Auxiliary().Empty());
      ASSERT_TRUE(workspace.SwitchTo(Use::kPages));
      EXPECT_EQ(workspace.Bytes(), bytes);
    }
  }
}

void CheckHeapRetry(bn::reader::PageMemory::StartupFailure failure) {
  bn::test::viewer::Fixture fixture;
  bn::core::MemoryByteMap map(fixture.image);
  bn::ui::Desk desk(fixture.planes, fixture.clock, map);
  ASSERT_TRUE(desk.Start(fixture.stream, "book"));
  ReaderWorkspace workspace;
  const bn::layout::ReadingChoices choices{};
  bn::reader::PageFinder finder(fixture.clock, fixture.stream, desk.fonts, desk.measure, desk.setting, choices, "en");
  bn::reader::PageDrawer drawer(fixture.clock, fixture.stream, desk.setting, desk.measure);
  bn::reader::PageMemory memory;
  memory.GiveUpToImport();
  memory.FailWithWorkspace(failure);
  ASSERT_TRUE(memory.Allocate(desk.panel, finder, drawer, {}, fixture.storage, fixture.clock,
                              bn::reader::kPicturesFolder, 4, &workspace));
  EXPECT_FALSE(workspace.Reserved());
  EXPECT_EQ(memory.BitmapBytes().size(), bn::reader::PageMemory::kBitmapBytes);

  // The shelf and the importer must use the heap too, and the next restore must
  // still succeed.
  bn::reader::BookShelf shelf(fixture.storage, fixture.clock, fixture.stream, &workspace);
  bn::reader::ShelfImporter importer(fixture.storage, fixture.clock, fixture.stream, shelf,
                                     bn::epub::kBudgetWithoutPsram);
  memory.GivePagesUp(finder, drawer);
  ASSERT_TRUE(importer.Allocate());
  EXPECT_FALSE(importer.End());
  EXPECT_TRUE(memory.TakeBack(desk.panel, finder, drawer));
  EXPECT_FALSE(workspace.Reserved());
}

TEST(ReaderWorkspace, RetriesOnTheHeapWhenTheBitmapsDoNotFitBeforeReservation) {
  CheckHeapRetry(bn::reader::PageMemory::StartupFailure::kBitmaps);
}

TEST(ReaderWorkspace, RetriesOnTheHeapWhenTheBitmapsFitButThePicturesDoNot) {
  CheckHeapRetry(bn::reader::PageMemory::StartupFailure::kPictures);
}

// A book whose chapters show different PNGs, so that the viewer cannot use a
// cached picture and has to allocate the decoder again after each import.
auto IllustratedBook(std::size_t chapters, std::size_t pictures) {
  auto files = bn::test::BookOfManyFiles(chapters, pictures);
  const std::string last = "p" + std::to_string(pictures - 1) + ".png";
  for (std::size_t chapter = 0; chapter < chapters; ++chapter) {
    auto& text = files.at(2 + chapter).contents;
    text.replace(text.find(last), last.size(), "p" + std::to_string(chapter) + ".png");
  }
  const auto png = bn::test::viewer::LevelsPng(40, 30);
  for (std::size_t i = 0; i < pictures; ++i) {
    files.push_back({.name = "p" + std::to_string(i) + ".png", .contents = std::string(png.begin(), png.end())});
  }
  return bn::test::Epub(files);
}

// Returns the most pictures that a book of one chapter can have while its table
// of paths leaves room in the workspace for the picture-size reader.
std::size_t MostPicturesBesideTheSizer() {
  ReaderWorkspace workspace;
  EXPECT_TRUE(workspace.Reserve(WorkspaceSizesFor(480)) && workspace.SwitchTo(Use::kImport));
  const std::size_t room = workspace.Paths().Available() - sizeof(bn::draw::PictureSizes) - 16;
  return (room / bn::epub::Package::kPathHashBytes) - 1;
}

TEST(ReaderWorkspace, KeepsPictureSizesAcrossThePathTableBoundaryAndOnReopen) {
  // One table that leaves room for the picture-size reader, and two that do
  // not.
  const std::size_t most = MostPicturesBesideTheSizer();
  for (const auto pictures : {most, most + 10, most + 200}) {
    SCOPED_TRACE(pictures);
    bn::test::viewer::Fixture fixture;
    fixture.giveUpMemory = true;
    fixture.storage.Put(Fixture::EpubOf("book"), IllustratedBook(1, pictures));
    fixture.Start();
    fixture.Settle();
    ASSERT_EQ(fixture.StateOf("book", 0), bn::epub::ChapterState::kWhole);
    EXPECT_GE(bn::test::viewer::PictureTop(fixture, bn::test::viewer::kMargin, 40, 30), 0) << fixture.AllLines();
    fixture.giveUpMemory = false;
    fixture.StartAgain();
    EXPECT_EQ(fixture.viewer->ChaptersImported(), 0U);
    EXPECT_GE(bn::test::viewer::PictureTop(fixture, bn::test::viewer::kMargin, 40, 30), 0) << fixture.AllLines();
  }
}

TEST(ReaderWorkspace, ReusesTheParserForAnotherChapterAfterReadingPictureSizes) {
  using Importer = bn::reader::BookImporter;
  Fixture fixture;
  const auto path = Fixture::EpubOf("book");
  fixture.storage.Put(path, IllustratedBook(2, MostPicturesBesideTheSizer() + 200));
  fixture.EpubBook("book", path, 2, 1);
  ReaderWorkspace workspace;
  ASSERT_TRUE(workspace.Reserve(WorkspaceSizesFor(480)));
  ASSERT_TRUE(workspace.SwitchTo(Use::kImport));
  auto importer = MakeIn<Importer>(&workspace.Primary(), fixture.storage, bn::epub::kBudgetWithoutPsram, &workspace);
  ASSERT_TRUE(importer && importer->HasMemory());
  ASSERT_TRUE(importer->OpenBook(path));
  while (importer->Step()) {
  }
  ASSERT_TRUE(importer->BeginAdding(Fixture::BundleOf("book")));
  while (importer->Step()) {
  }
  ASSERT_LT(workspace.Paths().Available(), sizeof(bn::draw::PictureSizes));
  for (std::size_t chapter = 0; chapter < 2; ++chapter) {
    ASSERT_TRUE(importer->BeginChapter(chapter));
    while (importer->Step()) {
    }
    ASSERT_EQ(importer->CurrentState(), Importer::State::kAdding);
    EXPECT_EQ(importer->Importer().PicturesSized(), 1U);
    EXPECT_TRUE(importer->Parser().Memory().IsConsistent());
    EXPECT_EQ(importer->Parser().Memory().MisuseCount(), 0U);
  }
  importer.reset();
  EXPECT_TRUE(workspace.SwitchTo(Use::kPages));
}

TEST(ReaderWorkspace, LeavesTheChapterUncommittedIfEvenTheParserCannotFitTheSizer) {
  Fixture fixture;
  fixture.giveUpMemory = true;
  fixture.budget = bn::epub::kBudgetWithoutPsram;
  fixture.budget->xmlBytes = sizeof(bn::draw::PictureSizes);
  fixture.storage.Put(Fixture::EpubOf("book"), IllustratedBook(1, MostPicturesBesideTheSizer() + 200));
  fixture.Start();
  fixture.Settle();
  EXPECT_EQ(fixture.StateOf("book", 0), bn::epub::ChapterState::kNotImported) << fixture.AllLines();
  EXPECT_NE(fixture.AllLines().find("no memory to read picture sizes"), std::string::npos) << fixture.AllLines();
  EXPECT_EQ(fixture.viewer->ChaptersImported(), 0U);
  fixture.budget.reset();
  fixture.StartAgain();
  EXPECT_EQ(fixture.StateOf("book", 0), bn::epub::ChapterState::kWhole);
  EXPECT_GE(bn::test::viewer::PictureTop(fixture, bn::test::viewer::kMargin, 40, 30), 0) << fixture.AllLines();
}

TEST(ReaderWorkspace, DecodesPicturesAgainAfterEachImportAndRestore) {
  bn::test::viewer::Fixture fixture;
  fixture.giveUpMemory = true;
  fixture.storage.Put(Fixture::EpubOf("book"), IllustratedBook(3, 200));
  fixture.Start();
  fixture.Settle();
  ASSERT_GT(fixture.switcher->WorkspaceBytes(), 0U);
  for (std::size_t chapter = 0; chapter < 3; ++chapter) {
    if (chapter != 0) {
      fixture.Go(bn::core::Button::kRight);
    }
    EXPECT_EQ(fixture.viewer->ChaptersImported(), chapter + 1);
    EXPECT_TRUE(fixture.Said("book: picture " + std::to_string(chapter + 1) + " of 200, 40x30: made from a PNG"))
        << fixture.AllLines();
    EXPECT_EQ(fixture.StateOf("book", chapter), bn::epub::ChapterState::kWhole);
    EXPECT_GE(bn::test::viewer::PictureTop(fixture, bn::test::viewer::kMargin, 40, 30), 0) << fixture.AllLines();
  }
}

TEST(ReaderWorkspace, ShowsPicturesAgainAfterEachVisitToTheLibrary) {
  Fixture fixture;
  fixture.giveUpMemory = true;
  fixture.storage.Put(Fixture::EpubOf("book"), IllustratedBook(3, 200));
  fixture.Start();
  fixture.Settle();
  // An import frees all the memory of the pages, so import every chapter before
  // the first visit.
  fixture.Go(bn::core::Button::kRight);
  fixture.Go(bn::core::Button::kRight);
  ASSERT_EQ(fixture.viewer->ChaptersImported(), 3U);
  for (int visit = 0; visit < 4; ++visit) {
    SCOPED_TRACE(visit);
    ASSERT_TRUE(fixture.Choose({"Library"}, true));
    ASSERT_NE(fixture.switcher->Library(), nullptr);
    fixture.Go(bn::core::Button::kBack);
    ASSERT_EQ(fixture.switcher->Library(), nullptr);
    fixture.Go(visit % 2 == 0 ? bn::core::Button::kLeft : bn::core::Button::kRight);
    EXPECT_EQ(fixture.viewer->ChaptersImported(), 3U);
    EXPECT_GE(bn::test::viewer::PictureTop(fixture, bn::test::viewer::kMargin, 40, 30), 0) << fixture.AllLines();
  }
}

}  // namespace

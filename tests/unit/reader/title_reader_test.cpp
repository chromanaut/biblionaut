#include "books/title_reader.h"

#include <gtest/gtest.h>

#include <cstddef>
#include <string>
#include <vector>

#include "books/epub_cover.h"
#include "books/workspace.h"
#include "core/storage.h"
#include "epub/bundle.h"
#include "epub/package.h"
#include "picture_books.h"
#include "reader/workspace_sizes.h"
#include "storage_fakes.h"
#include "test_books.h"

namespace {

using bn::reader::ReaderWorkspace;
using bn::reader::TitleReader;
using bn::test::EpubNamed;
using bn::test::FakeStorage;
using Result = TitleReader::Result;

// Reads one book, and checks the limit on each step's reads.
Result ReadBook(TitleReader& reader, FakeStorage& storage, const std::string& name) {
  reader.Begin(name);
  EXPECT_TRUE(reader.Reading());
  bool more = true;
  for (int steps = 0; more; ++steps) {
    if (steps > 1000) {
      ADD_FAILURE() << "the reading does not end";
      break;
    }
    const std::size_t before = storage.reads.size();
    more = reader.Step();
    std::size_t read = 0;
    for (std::size_t i = before; i < storage.reads.size(); ++i) {
      read += storage.reads[i].size;
    }
    EXPECT_LE(read, 5U * 4096);
  }
  EXPECT_FALSE(reader.Reading());
  return reader.Ended();
}

struct Card {
  Card() {
    EXPECT_EQ(storage.Start(), bn::core::StorageStatus::kOk);
    storage.Put("/books/one.epub", EpubNamed("One", "A. Writer"));
    storage.Put("/books/two.epub", EpubNamed("Two", ""));
    storage.Put("/books/bad.epub", {1, 2, 3});
    storage.Put("/books/odd.epub", bn::test::EpubOfPackage("this is no package"));
  }
  FakeStorage storage;
};

TEST(TitleReader, ReadsOneBookAfterAnother) {
  Card card;
  TitleReader reader(card.storage);
  ASSERT_TRUE(reader.Take());
  EXPECT_EQ(ReadBook(reader, card.storage, "one.epub"), Result::kRead);
  EXPECT_EQ(reader.Title(), "One");
  EXPECT_EQ(reader.Author(), "A. Writer");
  EXPECT_EQ(ReadBook(reader, card.storage, "two.epub"), Result::kRead);
  EXPECT_EQ(reader.Title(), "Two");
  EXPECT_EQ(reader.Author(), "") << "nothing is left of the book before";
}

TEST(TitleReader, CanInterruptALongZipSearchAndBeginAnotherBook) {
  Card card;
  auto book = EpubNamed("Long", "");
  book.insert(book.end(), 65535, 'x');
  card.storage.Put("/books/long.epub", book);
  TitleReader reader(card.storage);
  ASSERT_TRUE(reader.Take());
  reader.Begin("long.epub");
  ASSERT_TRUE(reader.Step());  // Open the file.
  ASSERT_TRUE(reader.Step());  // Start the directory search.
  EXPECT_LE(card.storage.reads.size(), 2U);
  EXPECT_EQ(ReadBook(reader, card.storage, "two.epub"), Result::kRead);
  EXPECT_EQ(reader.Title(), "Two");
  EXPECT_EQ(ReadBook(reader, card.storage, "long.epub"), Result::kRead);
  EXPECT_EQ(reader.Title(), "Long");
}

// Returns three pictures. The second is the cover, and its type is `kind`.
std::vector<bn::test::PictureFile> Pictures(bn::epub::MediaType kind = bn::epub::MediaType::kPng) {
  return {{.name = "a.gif", .bytes = {1}, .kind = bn::epub::MediaType::kGif},
          {.name = "cover", .bytes = {2, 2, 2}, .kind = kind, .cover = true},
          {.name = "b.png", .bytes = {3}}};
}

TEST(TitleReader, FindsTheCoverAsTheBooksBundleWouldRecordIt) {
  Card card;
  TitleReader reader(card.storage);
  ASSERT_TRUE(reader.Take());
  const std::string path = "/books/cover.epub";
  for (const auto kind : {bn::epub::MediaType::kPng, bn::epub::MediaType::kJpeg, bn::epub::MediaType::kGif}) {
    card.storage.Put(path, bn::test::PackagedEpub("Covered", "A. Writer", Pictures(kind)));
    bn::epub::BundleBook book;
    std::vector<bn::epub::BundleFile> records;
    ASSERT_TRUE(bn::test::DescribeEpub(card.storage, path, Pictures(kind), book, records));
    ASSERT_EQ(ReadBook(reader, card.storage, "cover.epub"), Result::kRead);
    EXPECT_EQ(reader.Title(), "Covered");
    const bn::reader::EpubCover& cover = reader.Cover();
    EXPECT_TRUE(cover.Shown());
    EXPECT_EQ(cover.number, 1U);
    EXPECT_EQ(cover.pictures, 3U);
    EXPECT_EQ(cover.epubBytes, book.epubBytes);
    EXPECT_EQ(cover.directoryChecksum, book.epubDirectoryChecksum);
    EXPECT_EQ(cover.file.kind, records[1].kind);
    EXPECT_EQ(cover.file.flags, records[1].flags);
    EXPECT_EQ(cover.file.entry.headerOffset, records[1].entry.headerOffset);
    EXPECT_EQ(cover.file.entry.compressedSize, records[1].entry.compressedSize);
    EXPECT_EQ(cover.file.entry.size, 3U);
    EXPECT_EQ(cover.file.entry.crc32, records[1].entry.crc32);
    EXPECT_EQ(cover.file.entry.method, records[1].entry.method);
    EXPECT_EQ(cover.file.entry.flags, records[1].entry.flags);
    EXPECT_EQ(cover.file.entry.nameLength, records[1].entry.nameLength);
  }
  // TitleReader has discarded the previous book's cover.
  EXPECT_EQ(ReadBook(reader, card.storage, "one.epub"), Result::kRead);
  EXPECT_FALSE(reader.Cover().Shown());
  EXPECT_EQ(reader.Cover().epubBytes, 0U);
}

// Returns Pictures() and 200 more files. The ZIP directory is then larger than
// one block of the file, so the checksum needs more reads.
std::vector<bn::test::PictureFile> ManyPictures(bn::epub::MediaType kind = bn::epub::MediaType::kPng) {
  std::vector<bn::test::PictureFile> files = Pictures(kind);
  for (int at = 0; at < 200; ++at) {
    files.push_back({.name = "more" + std::to_string(at) + ".png", .bytes = {4}});
  }
  return files;
}

TEST(TitleReader, HasNoCoverThatARowCannotShow) {
  Card card;
  TitleReader reader(card.storage);
  ASSERT_TRUE(reader.Take());
  // TitleReader computes the directory's checksum only for a cover that the
  // library can show.
  const auto readsOf = [&card, &reader](bn::epub::MediaType kind) {
    card.storage.Put("/books/many.epub", bn::test::PackagedEpub("Many", "", ManyPictures(kind)));
    const std::size_t before = card.storage.reads.size();
    EXPECT_EQ(ReadBook(reader, card.storage, "many.epub"), Result::kRead);
    EXPECT_EQ(reader.Cover().Shown(), kind != bn::epub::MediaType::kSvg);
    return card.storage.reads.size() - before;
  };
  EXPECT_LT(readsOf(bn::epub::MediaType::kSvg), readsOf(bn::epub::MediaType::kPng));
  card.storage.Put("/books/svg.epub", bn::test::PackagedEpub("Drawn", "", Pictures(bn::epub::MediaType::kSvg)));
  auto none = Pictures();
  none[1].name = "plate";
  none[1].cover = false;
  card.storage.Put("/books/none.epub", bn::test::PackagedEpub("None", "", none));
  card.storage.Put("/books/lost.epub",
                   bn::test::EpubOfPackage("<package><metadata><title>Lost</title></metadata><manifest><item "
                                           "href=\"c.png\" properties=\"cover-image\"/></manifest></package>"));
  for (const std::string name : {"svg", "none", "lost"}) {
    EXPECT_EQ(ReadBook(reader, card.storage, name + ".epub"), Result::kRead) << name;
    EXPECT_NE(reader.Title(), "") << name;
    EXPECT_FALSE(reader.Cover().Shown()) << name;
    EXPECT_EQ(reader.Cover().epubBytes, 0U) << name;
  }
}

TEST(TitleReader, TellsABookItCannotReadFromACardThatFails) {
  Card card;
  card.storage.Put("/books/one.epub", bn::test::PackagedEpub("One", "A. Writer", ManyPictures()));
  TitleReader reader(card.storage);
  ASSERT_TRUE(reader.Take());
  EXPECT_EQ(ReadBook(reader, card.storage, "bad.epub"), Result::kUnreadable);
  EXPECT_EQ(ReadBook(reader, card.storage, "odd.epub"), Result::kUnreadable);
  EXPECT_EQ(reader.Title(), "");
  EXPECT_EQ(ReadBook(reader, card.storage, "gone.epub"), Result::kCardFailed);

  // Fail each read in turn, until the book needs no more reads.
  int reads = 0;
  for (; reads < 100; ++reads) {
    card.storage.failReadAfter = reads;
    const Result result = ReadBook(reader, card.storage, "one.epub");
    if (card.storage.failReadAfter >= 0) {
      EXPECT_EQ(result, Result::kRead);
      break;
    }
    EXPECT_EQ(result, Result::kCardFailed) << "after " << reads << " reads";
    EXPECT_FALSE(reader.Cover().Shown());
  }
  card.storage.failReadAfter = -1;
  EXPECT_GE(reads, 5);
  EXPECT_EQ(ReadBook(reader, card.storage, "one.epub"), Result::kRead);
  EXPECT_EQ(reader.Title(), "One");
  EXPECT_TRUE(reader.Cover().Shown());
}

TEST(TitleReader, BorrowsFromTheWorkspaceAndReturnsAllOfIt) {
  Card card;
  ReaderWorkspace workspace;
  ASSERT_TRUE(workspace.Reserve(bn::reader::WorkspaceSizesFor(480)));
  const std::size_t primary = workspace.Primary().Available();
  TitleReader reader(card.storage, &workspace);
  // PrepareDecoder() splits the first block into two regions, one for each of
  // TitleReader's allocations. Before that, one region serves both.
  for (const bool split : {false, true}) {
    if (split) {
      ASSERT_TRUE(workspace.PrepareDecoder());
    }
    ASSERT_TRUE(reader.Take());
    EXPECT_TRUE(reader.Take()) << "it has it already";
    EXPECT_FALSE(workspace.SwitchTo(ReaderWorkspace::Use::kImport));
    EXPECT_EQ(ReadBook(reader, card.storage, "one.epub"), Result::kRead);
    EXPECT_EQ(reader.Title(), "One");
    // Release() abandons an unfinished book.
    reader.Begin("two.epub");
    EXPECT_TRUE(reader.Step());
    reader.Release();
    EXPECT_FALSE(reader.Reading());
    EXPECT_EQ(reader.Title(), "");
    EXPECT_EQ(card.storage.OpenCount(), 0);
  }
  ASSERT_TRUE(workspace.SwitchTo(ReaderWorkspace::Use::kImport));
  ASSERT_TRUE(workspace.SwitchTo(ReaderWorkspace::Use::kPages));
  EXPECT_EQ(workspace.Primary().Available(), primary);
}

TEST(TitleReader, TakesNothingWhereTheWorkspaceIsInUse) {
  Card card;
  ReaderWorkspace workspace;
  ASSERT_TRUE(workspace.Reserve(bn::reader::WorkspaceSizesFor(480)));
  TitleReader reader(card.storage, &workspace);
  auto other = bn::reader::ArrayIn<std::byte>(&workspace.Primary(), workspace.Primary().Available() - 40'000);
  ASSERT_NE(other, nullptr);
  EXPECT_FALSE(reader.Take());
  other.reset();
  EXPECT_TRUE(workspace.Primary().Empty()) << "it returned the part that it had borrowed";
  EXPECT_TRUE(reader.Take());
}

}  // namespace

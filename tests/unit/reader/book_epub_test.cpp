#include "books/book_epub.h"

#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include "books/workspace.h"
#include "core/inflate.h"
#include "core/storage.h"
#include "epub/bundle.h"
#include "epub/zip.h"
#include "picture_books.h"
#include "storage_fakes.h"

namespace {

using bn::reader::BookEpub;
using bn::test::PictureFile;
using Bytes = std::vector<std::uint8_t>;
using Search = BookEpub::Search;

constexpr const char* kPath = "/books/a.epub";

// An EPUB with one file named `name`, and its bundle's record of it.
struct Fixture {
  explicit Fixture(const std::string& name = "a.png") : contents(20000) {
    for (std::size_t i = 0; i < contents.size(); ++i) {
      contents[i] = static_cast<std::uint8_t>(i * 7);
    }
    EXPECT_EQ(storage.Start(), bn::core::StorageStatus::kOk);
    const std::vector<PictureFile> files = {{.name = name, .bytes = contents}};
    storage.Put(kPath, bn::test::PictureEpub(files, false));
    bn::epub::BundleBook book;
    std::vector<bn::epub::BundleFile> records;
    EXPECT_TRUE(bn::test::DescribeEpub(storage, kPath, files, book, records));
    identity = {.bytes = book.epubBytes, .directoryChecksum = book.epubDirectoryChecksum};
    entry = records.front().entry;
    storage.reads.clear();
    storage.opens = 0;
  }

  Search Find() {
    Search search = Search::kMore;
    for (int steps = 0; search == Search::kMore && steps < 100; ++steps) {
      search = epub.Step(identity, page);
    }
    return search;
  }
  // Returns the contents of the file in the EPUB, up to the first failed read.
  Bytes Read() {
    Bytes read;
    if (!epub.OpenEntry(entry, reader)) {
      return read;
    }
    std::array<std::uint8_t, 512> part{};
    for (std::ptrdiff_t got = reader.Read(part); got > 0; got = reader.Read(part)) {
      read.insert(read.end(), part.begin(), part.begin() + got);
    }
    return read;
  }

  bn::test::FakeStorage storage;
  Bytes contents;
  BookEpub::Identity identity;
  bn::epub::ZipEntry entry;
  alignas(4) std::array<std::uint8_t, 4096> page{};
  std::array<std::uint8_t, bn::core::Inflater::kWindowBytes> window{};
  bn::epub::ZipEntryReader reader{window};
  BookEpub epub{storage};
};

TEST(BookEpub, YieldsAfterOpeningTheFileBeforeReadingTheDirectory) {
  Fixture f;
  f.epub.Book(kPath);
  ASSERT_TRUE(f.epub.Allocate(nullptr, nullptr));
  ASSERT_EQ(f.epub.Step(f.identity, f.page), Search::kMore);
  EXPECT_EQ(f.storage.opens, 1);
  EXPECT_TRUE(f.storage.reads.empty());
  ASSERT_EQ(f.epub.Step(f.identity, f.page), Search::kMore);
  EXPECT_FALSE(f.storage.reads.empty());
  EXPECT_EQ(f.Find(), Search::kOpen);
}

TEST(BookEpub, ChecksTheEpubOnceAndThenOpensItsEntries) {
  Fixture f;
  f.epub.Book(kPath);
  ASSERT_TRUE(f.epub.Allocate(nullptr, nullptr));
  EXPECT_FALSE(f.epub.Found());
  EXPECT_EQ(f.epub.Path(), "");
  ASSERT_EQ(f.Find(), Search::kOpen);
  EXPECT_TRUE(f.epub.Found());
  EXPECT_EQ(f.epub.Path(), kPath);
  EXPECT_EQ(f.Read(), f.contents);

  const std::size_t reads = f.storage.reads.size();
  EXPECT_EQ(f.epub.Step(f.identity, f.page), Search::kOpen);
  EXPECT_EQ(f.storage.reads.size(), reads);
  EXPECT_EQ(f.storage.opens, 1);
}

TEST(BookEpub, LeavesNoFileOpenWhereTheFileAtThePathIsNotTheEpub) {
  const Bytes other = Fixture("b.png").storage.Contents(kPath);
  const Bytes same = Fixture().storage.Contents(kPath);
  ASSERT_EQ(other.size(), same.size());
  Bytes longer = same;
  longer.push_back(0);
  struct Case {
    const char* what;
    Bytes file;
  };
  for (const Case& test :
       {Case{.what = "another EPUB of the same length", .file = other}, Case{.what = "another length", .file = longer},
        Case{.what = "no ZIP file", .file = Bytes(same.size(), 1)}}) {
    Fixture f;
    f.storage.Put(kPath, test.file);
    f.epub.Book(kPath);
    ASSERT_TRUE(f.epub.Allocate(nullptr, nullptr));
    EXPECT_EQ(f.Find(), Search::kAbsent) << test.what;
    EXPECT_FALSE(f.epub.Found()) << test.what;
    EXPECT_EQ(f.epub.Path(), "") << test.what;
    EXPECT_EQ(f.storage.OpenCount(), 0) << test.what;
    // Another step does not read the card again.
    const std::size_t reads = f.storage.reads.size();
    EXPECT_EQ(f.epub.Step(f.identity, f.page), Search::kAbsent) << test.what;
    EXPECT_EQ(f.storage.reads.size(), reads) << test.what;
  }
}

TEST(BookEpub, IsAbsentWithoutAFileOrAPath) {
  for (const char* const path : {"", "/books", "/books/gone.epub"}) {
    Fixture f;
    f.epub.Book(path);
    ASSERT_TRUE(f.epub.Allocate(nullptr, nullptr));
    EXPECT_EQ(f.Find(), Search::kAbsent) << path;
    EXPECT_EQ(f.storage.opens, 0) << path;
  }
}

TEST(BookEpub, StillReportsTheEpubAfterItReleasesTheFileAndChecksItAgain) {
  Fixture f;
  f.epub.Book(kPath);
  ASSERT_TRUE(f.epub.Allocate(nullptr, nullptr));
  ASSERT_EQ(f.Find(), Search::kOpen);
  f.epub.Forget();  // Has no effect while the file is open.
  EXPECT_TRUE(f.epub.Found());

  f.epub.Release();
  EXPECT_FALSE(f.epub.Allocated());
  EXPECT_EQ(f.storage.OpenCount(), 0);
  EXPECT_TRUE(f.epub.Found());
  EXPECT_EQ(f.epub.Path(), kPath);

  // Another EPUB replaces the file while it is closed.
  const Bytes same = f.storage.Contents(kPath);
  f.storage.Put(kPath, Fixture("b.png").storage.Contents(kPath));
  ASSERT_TRUE(f.epub.Allocate(nullptr, nullptr));
  EXPECT_EQ(f.Find(), Search::kAbsent);
  EXPECT_FALSE(f.epub.Found());

  // After another Release() and Allocate(), Step() looks for the file again.
  f.epub.Release();
  f.storage.Put(kPath, same);
  ASSERT_TRUE(f.epub.Allocate(nullptr, nullptr));
  EXPECT_EQ(f.Find(), Search::kOpen);
  f.epub.Release();
  f.epub.Forget();
  EXPECT_FALSE(f.epub.Found());
  EXPECT_EQ(f.epub.Path(), "");
}

TEST(BookEpub, ChecksTheEpubOfEachBook) {
  Fixture f;
  f.epub.Book(kPath);
  ASSERT_TRUE(f.epub.Allocate(nullptr, nullptr));
  ASSERT_EQ(f.Find(), Search::kOpen);
  f.epub.Book("/books/gone.epub");
  EXPECT_EQ(f.storage.OpenCount(), 0);
  EXPECT_FALSE(f.epub.Found());
  EXPECT_EQ(f.Find(), Search::kAbsent);
  f.epub.Book(kPath);
  EXPECT_EQ(f.Find(), Search::kOpen);
  EXPECT_EQ(f.Read(), f.contents);
}

TEST(BookEpub, OpensTheFileAgainAfterTheCardFailedARead) {
  Fixture f;
  f.epub.Book(kPath);
  ASSERT_TRUE(f.epub.Allocate(nullptr, nullptr));
  ASSERT_EQ(f.Find(), Search::kOpen);
  f.storage.failReads = true;
  EXPECT_NE(f.Read(), f.contents);
  f.storage.failReads = false;
  const int opens = f.storage.opens;
  EXPECT_EQ(f.Read(), f.contents);
  EXPECT_EQ(f.storage.opens, opens + 1);
  EXPECT_EQ(f.Read(), f.contents);
  EXPECT_EQ(f.storage.opens, opens + 1);
}

TEST(BookEpub, KeepsNoMemoryWhereARegionLacksTheRoom) {
  bn::test::FakeStorage storage;
  alignas(8) std::array<std::byte, BookEpub::kBlockBytes + 8> block{};
  alignas(8) std::array<std::byte, 1024> rest{};
  std::size_t failed = 0;
  for (std::size_t bytes = 0; bytes <= rest.size(); bytes += 8) {
    bn::reader::WorkspaceRegion first{block};
    bn::reader::WorkspaceRegion second{std::span(rest).first(bytes)};
    BookEpub epub(storage);
    if (epub.Allocate(&first, &second)) {
      EXPECT_TRUE(epub.Allocated());
      EXPECT_FALSE(first.Empty());
      epub.Release();
    } else {
      ++failed;
    }
    EXPECT_FALSE(epub.Allocated()) << bytes;
    EXPECT_TRUE(first.Empty()) << bytes;
    EXPECT_TRUE(second.Empty()) << bytes;
  }
  EXPECT_GT(failed, 0U);
  EXPECT_LT(failed, rest.size() / 8);

  bn::reader::WorkspaceRegion small{std::span(block).first(BookEpub::kBlockBytes - 1)};
  bn::reader::WorkspaceRegion second{rest};
  BookEpub epub(storage);
  EXPECT_FALSE(epub.Allocate(&small, &second));
  EXPECT_TRUE(small.Empty());
  EXPECT_TRUE(second.Empty());
}

}  // namespace

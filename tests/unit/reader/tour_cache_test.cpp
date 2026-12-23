#include "reader/tour_cache.h"

#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include "core/storage.h"
#include "draw/picture_cache.h"
#include "epub/bundle.h"
#include "picture_books.h"
#include "reader/card_paths.h"
#include "storage_fakes.h"
#include "test_books.h"

namespace {

using bn::core::StorageStatus;
using bn::reader::ClearTourCache;

std::string Bundle(const std::string& path) {
  return std::string(bn::reader::kBundleFolder) + "/" + bn::reader::BundleName(path);
}

TEST(TourCache, ClearsOnlyTheRequestedBookAndAllItsLayouts) {
  bn::test::FakeStorage storage;
  ASSERT_EQ(storage.Start(), StorageStatus::kOk);
  const std::string first = "/books/Book One.EPUB";
  const std::string second = "/books/Book Two.epub";
  const std::string place = std::string(bn::reader::kPlaceFolder) + "/" + bn::reader::BundleName(first);
  const std::string index = bn::reader::PageIndexPath(first, 2, 17);
  const std::string otherLayout = bn::reader::PageIndexPath(first, 3, 42);
  const std::string otherBook = bn::reader::PageIndexPath(second, 2, 17);
  const auto epub = bn::test::Epub(bn::test::BookOfChapters(2, 3));
  storage.Put(first, epub);
  storage.Put(second, epub);
  storage.Put(Bundle(first), {1});
  storage.Put(Bundle(second), {2});
  storage.Put(Bundle(first) + ".toc", {4});
  storage.Put(Bundle(second) + ".toc", {4});
  storage.Put(index, {3});
  storage.Put(otherLayout, {4});
  storage.Put(otherBook, {5});
  storage.Put(index + ".notes", {6});
  storage.Put(place, {7});
  storage.Put(std::string(bn::reader::kSettingsPath), {8});

  ASSERT_EQ(ClearTourCache(storage, "BOOK Book One.EPUB"), StorageStatus::kOk);
  EXPECT_FALSE(storage.Has(Bundle(first)));
  EXPECT_FALSE(storage.Has(Bundle(first) + ".toc"));
  EXPECT_TRUE(storage.Has(Bundle(second) + ".toc"));
  EXPECT_FALSE(storage.Has(index));
  EXPECT_FALSE(storage.Has(otherLayout));
  EXPECT_TRUE(storage.Has(Bundle(second)));
  EXPECT_TRUE(storage.Has(otherBook));
  EXPECT_EQ(ClearTourCache(storage, "BOOK Book One.EPUB"), StorageStatus::kOk);
  ASSERT_EQ(ClearTourCache(storage, "ALL"), StorageStatus::kOk);
  EXPECT_FALSE(storage.Has(Bundle(second)));
  EXPECT_FALSE(storage.Has(Bundle(second) + ".toc"));
  EXPECT_FALSE(storage.Has(otherBook));
  EXPECT_TRUE(storage.Has(index + ".notes"));
  EXPECT_EQ(storage.Contents(first), epub);
  EXPECT_EQ(storage.Contents(second), epub);
  EXPECT_EQ(storage.Contents(place), std::vector<std::uint8_t>{7});
  EXPECT_EQ(storage.Contents(std::string(bn::reader::kSettingsPath)), std::vector<std::uint8_t>{8});
  EXPECT_EQ(storage.OpenCount(), 0);
  EXPECT_EQ(storage.ListedCount(), 0);
}

TEST(TourCache, FindsSharedPicturesEvenWithoutABundle) {
  bn::test::FakeStorage storage;
  ASSERT_EQ(storage.Start(), StorageStatus::kOk);
  storage.Put("/books/a.epub", bn::test::Epub(bn::test::BookOfChapters(2, 3)));
  bn::epub::BundleBook book;
  std::vector<bn::epub::BundleFile> files;
  ASSERT_TRUE(bn::test::DescribeEpub(storage, "/books/a.epub", {}, book, files));
  bn::draw::PictureCache cache(storage, bn::reader::kPictureCacheFolder);
  std::array<std::uint8_t, 512> buffer{};
  cache.GatherIn(buffer);
  const std::uint64_t source = std::uint64_t{book.epubDirectoryChecksum} << 32U;
  const bn::draw::PictureKey key{.source = source | 123U, .width = 1, .height = 1, .levels = 2};
  auto other = key;
  other.source ^= (std::uint64_t{1} << 32U);
  for (const auto& picture : {key, other}) {
    ASSERT_EQ(cache.BeginWrite(picture), bn::draw::PictureCacheStatus::kOk);
    ASSERT_EQ(cache.WriteRows(std::array<std::uint8_t, 1>{0}), bn::draw::PictureCacheStatus::kOk);
    ASSERT_EQ(cache.FinishWrite(), bn::draw::PictureCacheStatus::kOk);
  }
  ASSERT_EQ(ClearTourCache(storage, "ALL"), StorageStatus::kOk);
  EXPECT_NE(cache.BeginRead(key), bn::draw::PictureCacheStatus::kOk);
  EXPECT_EQ(cache.BeginRead(other), bn::draw::PictureCacheStatus::kOk);
  cache.Close();
}

TEST(TourCache, RejectsBadTargetsAndReportsErrorsWithoutClaimingAColdRun) {
  bn::test::FakeStorage storage;
  ASSERT_EQ(storage.Start(), StorageStatus::kOk);
  const std::string path = "/books/a.epub";
  storage.Put(path, {1});
  storage.Put(Bundle(path), {2});
  storage.Put("/books/.hidden.epub", {3});
  storage.Put("/books/folder.epub/nested.epub", {4});
  for (const auto* target : {"", "ALL ", "BOOK ", "BOOK ../a.epub", "BOOK a.epub\nALL", "BOOK .hidden.epub",
                             "BOOK folder.epub/nested.epub", "BOOK a.txt", "BOOK *"}) {
    EXPECT_EQ(ClearTourCache(storage, target), StorageStatus::kBadPath) << target;
  }
  EXPECT_EQ(ClearTourCache(storage, "BOOK missing.epub"), StorageStatus::kNotFound);
  EXPECT_EQ(ClearTourCache(storage, "BOOK folder.epub"), StorageStatus::kNotFound);
  EXPECT_EQ(ClearTourCache(storage, "BOOK a.epub"), StorageStatus::kFailed);
  EXPECT_TRUE(storage.Has(Bundle(path)));
  storage.Put(path, bn::test::Epub(bn::test::BookOfChapters(2, 3)));
  bn::core::FileHandle held = bn::core::kNoFile;
  ASSERT_EQ(storage.Open(Bundle(path), bn::core::OpenMode::kRead, held), StorageStatus::kOk);
  EXPECT_EQ(ClearTourCache(storage, "ALL"), StorageStatus::kFailed);
  storage.Close(held);
  EXPECT_EQ(ClearTourCache(storage, "ALL"), StorageStatus::kOk);
  EXPECT_EQ(storage.OpenCount(), 0);
  EXPECT_EQ(storage.ListedCount(), 0);
}

}  // namespace

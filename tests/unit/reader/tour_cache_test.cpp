#include "books/tour_cache.h"

#include <gtest/gtest.h>

#include <cstdint>
#include <string>
#include <vector>

#include "books/card_paths.h"
#include "core/storage.h"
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
  const std::string pictures = bn::reader::PicturesPath(bn::reader::kPicturesFolder, first);
  const std::string otherPictures = bn::reader::PicturesPath(bn::reader::kPicturesFolder, second);
  const auto epub = bn::test::Epub(bn::test::BookOfChapters(2, 3));
  storage.Put(first, epub);
  storage.Put(second, epub);
  storage.Put(Bundle(first), {1});
  storage.Put(Bundle(second), {2});
  storage.Put(Bundle(first) + ".toc", {4});
  storage.Put(Bundle(second) + ".toc", {4});
  storage.Put(pictures, {9});
  storage.Put(otherPictures, {9});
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
  EXPECT_FALSE(storage.Has(pictures));
  EXPECT_TRUE(storage.Has(otherPictures));
  EXPECT_FALSE(storage.Has(index));
  EXPECT_FALSE(storage.Has(otherLayout));
  EXPECT_TRUE(storage.Has(Bundle(second)));
  EXPECT_TRUE(storage.Has(otherBook));
  EXPECT_EQ(ClearTourCache(storage, "BOOK Book One.EPUB"), StorageStatus::kOk);
  ASSERT_EQ(ClearTourCache(storage, "ALL"), StorageStatus::kOk);
  EXPECT_FALSE(storage.Has(Bundle(second)));
  EXPECT_FALSE(storage.Has(Bundle(second) + ".toc"));
  EXPECT_FALSE(storage.Has(otherPictures));
  EXPECT_FALSE(storage.Has(otherBook));
  EXPECT_TRUE(storage.Has(index + ".notes"));
  EXPECT_EQ(storage.Contents(first), epub);
  EXPECT_EQ(storage.Contents(second), epub);
  EXPECT_EQ(storage.Contents(place), std::vector<std::uint8_t>{7});
  EXPECT_EQ(storage.Contents(std::string(bn::reader::kSettingsPath)), std::vector<std::uint8_t>{8});
  EXPECT_EQ(storage.OpenCount(), 0);
  EXPECT_EQ(storage.ListedCount(), 0);
}

TEST(TourCache, RemovesABooksPicturesEvenWithoutItsBundle) {
  bn::test::FakeStorage storage;
  ASSERT_EQ(storage.Start(), StorageStatus::kOk);
  storage.Put("/books/a.epub", bn::test::Epub(bn::test::BookOfChapters(2, 3)));
  const std::string pictures = bn::reader::PicturesPath(bn::reader::kPicturesFolder, "/books/a.epub");
  storage.Put(pictures, {1});
  ASSERT_EQ(ClearTourCache(storage, "BOOK a.epub"), StorageStatus::kOk);
  EXPECT_FALSE(storage.Has(pictures));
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
  const bn::core::FileHandle held = storage.Open(Bundle(path), bn::core::OpenMode::kRead).value_or(bn::core::kNoFile);
  ASSERT_NE(held, bn::core::kNoFile);
  EXPECT_EQ(ClearTourCache(storage, "ALL"), StorageStatus::kFailed);
  storage.Close(held);
  // ClearTourCache() does not read the EPUB, which is not a ZIP file here.
  EXPECT_EQ(ClearTourCache(storage, "ALL"), StorageStatus::kOk);
  EXPECT_FALSE(storage.Has(Bundle(path)));
  EXPECT_EQ(storage.OpenCount(), 0);
  EXPECT_EQ(storage.ListedCount(), 0);
}

}  // namespace

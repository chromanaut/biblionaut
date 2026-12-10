#include "core/storage.h"

#include <gtest/gtest.h>

#include <string>
#include <string_view>

#include "storage_fakes.h"

namespace {

using bn::core::IsStoragePath;
using bn::core::Storage;
using bn::core::StorageStatus;

TEST(StoragePath, IsAbsoluteAndMadeOfNames) {
  EXPECT_TRUE(IsStoragePath("/"));
  EXPECT_TRUE(IsStoragePath("/a"));
  EXPECT_TRUE(IsStoragePath("/biblionaut/books/0123abcd.bundle"));
  EXPECT_TRUE(IsStoragePath("/My Books/War and Peace (vol. 1).epub"));
  EXPECT_TRUE(IsStoragePath("/.hidden"));
  EXPECT_TRUE(IsStoragePath("/caf\xC3\xA9.epub")) << "bytes above ASCII are left to the file system";

  EXPECT_FALSE(IsStoragePath(""));
  EXPECT_FALSE(IsStoragePath("a"));
  EXPECT_FALSE(IsStoragePath("a/b"));
  EXPECT_FALSE(IsStoragePath("/a/"));
  EXPECT_FALSE(IsStoragePath("//a"));
  EXPECT_FALSE(IsStoragePath("/a//b"));
}

TEST(StoragePath, RejectsDotAndDotDotNames) {
  EXPECT_FALSE(IsStoragePath("/.."));
  EXPECT_FALSE(IsStoragePath("/a/../b"));
  EXPECT_FALSE(IsStoragePath("/a/.."));
  EXPECT_FALSE(IsStoragePath("/."));
  EXPECT_FALSE(IsStoragePath("/a/./b"));
}

TEST(StoragePath, ContainsOnlyWhatAnSdCardAllows) {
  for (const char* path : {"/a:b", "/a*b", "/a?b", "/a\"b", "/a<b", "/a>b", "/a|b", "/a\\b", "/dir/a:b"}) {
    EXPECT_FALSE(IsStoragePath(path)) << path;
  }
  EXPECT_FALSE(IsStoragePath("/name."));
  EXPECT_FALSE(IsStoragePath("/name "));
  EXPECT_FALSE(IsStoragePath("/dir./a"));
  EXPECT_FALSE(IsStoragePath("/dir /a"));
  EXPECT_FALSE(IsStoragePath(std::string_view("/a\0b", 4)));
  EXPECT_FALSE(IsStoragePath("/a\tb"));
  EXPECT_FALSE(IsStoragePath("/a\nb"));
  EXPECT_FALSE(IsStoragePath("/a\x7F"));
  EXPECT_TRUE(IsStoragePath("/a.b.c"));
  EXPECT_TRUE(IsStoragePath("/a b"));
}

TEST(StoragePath, HasALongestLength) {
  const std::string longest = "/" + std::string(Storage::kMaxPath - 1, 'a');
  ASSERT_EQ(longest.size(), Storage::kMaxPath);
  EXPECT_TRUE(IsStoragePath(longest));
  EXPECT_FALSE(IsStoragePath(longest + "a"));
}

TEST(StorageName, IsOnePartOfAPath) {
  using bn::core::IsStorageName;
  EXPECT_TRUE(IsStorageName("a"));
  EXPECT_TRUE(IsStorageName("War and Peace (vol. 1).epub"));
  EXPECT_TRUE(IsStorageName(".hidden"));
  EXPECT_TRUE(IsStorageName("caf\xC3\xA9.epub"));

  EXPECT_FALSE(IsStorageName(""));
  EXPECT_FALSE(IsStorageName("."));
  EXPECT_FALSE(IsStorageName(".."));
  EXPECT_FALSE(IsStorageName("a/b"));
  EXPECT_FALSE(IsStorageName("/a"));
  EXPECT_FALSE(IsStorageName("name."));
  EXPECT_FALSE(IsStorageName("name "));
  for (const char* name : {"a:b", "a*b", "a?b", "a\"b", "a<b", "a>b", "a|b", "a\\b", "a\tb", "a\x7F"}) {
    EXPECT_FALSE(IsStorageName(name)) << name;
  }
  EXPECT_FALSE(IsStorageName(std::string_view("a\0b", 3)));

  // A string that contains no '/' is a name exactly when the same string with a
  // '/' in front of it is a path.
  const std::string longest(Storage::kMaxPath - 1, 'a');
  EXPECT_TRUE(IsStorageName(longest));
  EXPECT_TRUE(IsStoragePath("/" + longest));
  EXPECT_FALSE(IsStorageName(longest + "a"));
  for (const char* name : {"a", ".hidden", ".", "..", "name.", "name ", "a:b", "a b", " a", "a\tb"}) {
    EXPECT_EQ(IsStorageName(name), IsStoragePath("/" + std::string(name))) << name;
  }
}

TEST(StorageStatus, EveryStatusHasAName) {
  EXPECT_STREQ(bn::core::StorageStatusName(StorageStatus::kOk), "ok");
  EXPECT_STREQ(bn::core::StorageStatusName(StorageStatus::kAbsent), "absent");
  EXPECT_STREQ(bn::core::StorageStatusName(StorageStatus::kNotFound), "not found");
  EXPECT_STREQ(bn::core::StorageStatusName(StorageStatus::kExists), "exists");
  EXPECT_STREQ(bn::core::StorageStatusName(StorageStatus::kBadPath), "bad path");
  EXPECT_STREQ(bn::core::StorageStatusName(StorageStatus::kTooManyOpen), "too many open");
  EXPECT_STREQ(bn::core::StorageStatusName(StorageStatus::kTooBig), "too big");
  EXPECT_STREQ(bn::core::StorageStatusName(StorageStatus::kNoSpace), "no space");
  EXPECT_STREQ(bn::core::StorageStatusName(StorageStatus::kFailed), "failed");
}

TEST(MakeDirectories, CreatesADirectoryAndEachMissingFolderAboveIt) {
  bn::test::FakeStorage storage;
  ASSERT_EQ(storage.Start(), StorageStatus::kOk);
  ASSERT_EQ(storage.MakeDirectory("/a"), StorageStatus::kOk);
  EXPECT_EQ(bn::core::MakeDirectories(storage, "/a/b/c/d"), StorageStatus::kOk);
  for (const char* path : {"/a", "/a/b", "/a/b/c", "/a/b/c/d"}) {
    ASSERT_TRUE(storage.entries.contains(path)) << path;
    EXPECT_TRUE(storage.entries.at(path).isDirectory) << path;
  }
  EXPECT_EQ(bn::core::MakeDirectories(storage, "/a/b/c/d"), StorageStatus::kExists);
  EXPECT_EQ(bn::core::MakeDirectories(storage, "/a/b/e"), StorageStatus::kOk);
  EXPECT_EQ(bn::core::MakeDirectories(storage, "/f"), StorageStatus::kOk);
}

TEST(MakeDirectories, FailsWhereAFolderAboveCannotBeMade) {
  bn::test::FakeStorage storage;
  ASSERT_EQ(storage.Start(), StorageStatus::kOk);
  storage.Put("/file", {1, 2, 3});
  EXPECT_EQ(bn::core::MakeDirectories(storage, "/file/a/b"), StorageStatus::kNotFound);
  EXPECT_FALSE(storage.entries.contains("/file/a"));
  EXPECT_EQ(bn::core::MakeDirectories(storage, "a/b"), StorageStatus::kBadPath);
  EXPECT_EQ(bn::core::MakeDirectories(storage, "/a//b"), StorageStatus::kBadPath);
  EXPECT_EQ(storage.entries.size(), 2U);  // The top directory and the file.
}

}  // namespace

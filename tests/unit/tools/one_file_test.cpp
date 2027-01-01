#include "support/one_file.h"

#include <gtest/gtest.h>

#include <cstdint>
#include <expected>
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>

#include "temp_folder.h"

namespace {

using bn::core::StorageStatus;
using bn::tools::OneFile;

// A separate folder for each test, removed afterward.
struct FolderFixture {
  FolderFixture() : folder(bn::test::MakeTempFolder("bn-one-file-")) { EXPECT_FALSE(folder.empty()); }
  ~FolderFixture() {
    std::error_code ignored;
    std::filesystem::remove_all(folder, ignored);
  }
  FolderFixture(const FolderFixture&) = delete;
  FolderFixture& operator=(const FolderFixture&) = delete;

  // Appends to a file in the folder without using OneFile.
  void Append(const std::string& name, const std::string& contents) const {
    std::ofstream(folder / name, std::ios::binary | std::ios::app) << contents;
  }

  std::filesystem::path folder;
};

std::uint32_t SizeOf(OneFile& storage) {
  const std::expected<std::uint32_t, StorageStatus> size = storage.Size(0);
  EXPECT_TRUE(size.has_value());
  return size.value_or(0);
}

TEST(OneFile, ChangesNothingWhenStartedAgain) {
  const FolderFixture fixture;
  fixture.Append("book", "abc");
  OneFile storage((fixture.folder / "book").string());
  ASSERT_EQ(storage.Start(), StorageStatus::kOk);
  EXPECT_EQ(SizeOf(storage), 3U);

  // If the second Start() opened the file again, Size() would return 6.
  fixture.Append("book", "def");
  EXPECT_EQ(storage.Start(), StorageStatus::kOk);
  EXPECT_EQ(SizeOf(storage), 3U);
}

TEST(OneFile, OpensNothingUntilAStartSucceeds) {
  const FolderFixture fixture;
  const std::filesystem::path path = fixture.folder / "book";
  OneFile storage(path.string());
  bn::core::FileHandle file = bn::core::kNoFile;

  EXPECT_EQ(storage.Start(), StorageStatus::kNotFound);
  EXPECT_EQ(storage.Open("/book", bn::core::OpenMode::kRead), std::unexpected(StorageStatus::kFailed));

  // If Start() kept the folder open, the second call would return kOk.
  ASSERT_TRUE(std::filesystem::create_directory(path));
  EXPECT_EQ(storage.Start(), StorageStatus::kNotFound);
  EXPECT_EQ(storage.Start(), StorageStatus::kNotFound);
  EXPECT_EQ(storage.Open("/book", bn::core::OpenMode::kRead), std::unexpected(StorageStatus::kFailed));

  ASSERT_TRUE(std::filesystem::remove(path));
  fixture.Append("book", "abc");
  EXPECT_EQ(storage.Start(), StorageStatus::kOk);
  file = storage.Open("/book", bn::core::OpenMode::kRead).value_or(bn::core::kNoFile);
  EXPECT_NE(file, bn::core::kNoFile);
  EXPECT_EQ(SizeOf(storage), 3U);
}

}  // namespace

#include "desktop/folder_storage.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <system_error>
#include <vector>

#include "core/block_file.h"
#include "core/file_replacement.h"
#include "hw/read_file.h"
#include "temp_folder.h"

namespace {

using bn::core::DirectoryHandle;
using bn::core::FileHandle;
using bn::core::FileInfo;
using bn::core::kNoDirectory;
using bn::core::kNoFile;
using bn::core::OpenMode;
using bn::core::StorageStatus;
using bn::hw::FolderStorage;
using Bytes = std::vector<std::uint8_t>;

Bytes BytesOf(const std::string& text) { return {text.begin(), text.end()}; }

// A separate folder for each test, removed afterward, with a started storage
// over it.
struct FolderFixture {
  FolderFixture() {
    folder = bn::test::MakeTempFolder("bn-storage-");
    EXPECT_FALSE(folder.empty());
    storage = std::make_unique<FolderStorage>(folder.string());
    EXPECT_EQ(storage->Start(), StorageStatus::kOk);
  }
  ~FolderFixture() {
    storage.reset();
    std::error_code ignored;
    std::filesystem::remove_all(folder, ignored);
  }
  FolderFixture(const FolderFixture&) = delete;
  FolderFixture& operator=(const FolderFixture&) = delete;

  // Writes a file straight into the folder, bypassing the storage.
  void Put(const std::string& name, const std::string& contents) const {
    std::ofstream(folder / name, std::ios::binary) << contents;
  }
  // What a file in the folder really holds.
  std::string OnDisk(const std::string& name) const {
    std::ifstream file(folder / name, std::ios::binary);
    return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
  }
  FileHandle MustOpen(const std::string& path, OpenMode mode) const {
    FileHandle file = kNoFile;
    EXPECT_EQ(storage->Open(path, mode, file), StorageStatus::kOk) << path;
    return file;
  }

  std::filesystem::path folder;
  std::unique_ptr<FolderStorage> storage;
};

TEST(ReadWholeFile, ReadsBinaryContentsIntoStringsAndByteVectors) {
  const FolderFixture fixture;
  std::string data(32769, '\0');
  data.front() = '\xff';
  data[16384] = '\n';
  data.back() = 'z';
  fixture.Put("binary", data);
  const auto path = (fixture.folder / "binary").string();
  std::string text = "previous";
  Bytes bytes{42};
  ASSERT_TRUE(bn::hw::host::ReadWholeFile(path, text));
  EXPECT_EQ(text, data);
  ASSERT_TRUE(bn::hw::host::ReadWholeFile(path, bytes));
  EXPECT_EQ(bytes, BytesOf(data));
}

TEST(ReadWholeFile, DistinguishesEmptyFromMissingAndClearsPreviousContents) {
  const FolderFixture fixture;
  const auto path = (fixture.folder / "empty").string();
  std::string text = "previous";
  Bytes bytes{42};
  EXPECT_FALSE(bn::hw::host::ReadWholeFile(path, text));
  EXPECT_FALSE(bn::hw::host::ReadWholeFile(path, bytes));
  EXPECT_TRUE(text.empty());
  EXPECT_TRUE(bytes.empty());

  fixture.Put("empty", "");
  text = "previous";
  bytes = {42};
  EXPECT_TRUE(bn::hw::host::ReadWholeFile(path, text));
  EXPECT_TRUE(bn::hw::host::ReadWholeFile(path, bytes));
  EXPECT_TRUE(text.empty());
  EXPECT_TRUE(bytes.empty());
}

TEST(FolderStorage, ReportsAbsentUntilItsFolderExists) {
  const FolderFixture fixture;
  const std::filesystem::path later = fixture.folder / "card";
  FolderStorage storage(later.string());
  EXPECT_EQ(storage.Start(), StorageStatus::kAbsent);
  FileHandle file = kNoFile;
  FileInfo info;
  EXPECT_EQ(storage.Open("/a", OpenMode::kCreate, file), StorageStatus::kAbsent);
  EXPECT_EQ(file, kNoFile);
  EXPECT_EQ(storage.Stat("/", info), StorageStatus::kAbsent);
  EXPECT_EQ(storage.Remove("/a"), StorageStatus::kAbsent);
  EXPECT_EQ(storage.Rename("/a", "/b"), StorageStatus::kAbsent);
  EXPECT_EQ(storage.MakeDirectory("/d"), StorageStatus::kAbsent);

  // The card goes in.
  std::filesystem::create_directory(later);
  EXPECT_EQ(storage.Start(), StorageStatus::kOk);
  EXPECT_EQ(storage.Stat("/", info), StorageStatus::kOk);
  EXPECT_TRUE(info.isDirectory);

  // A file is not a card, and neither is an empty path.
  fixture.Put("plain", "x");
  FolderStorage overAFile((fixture.folder / "plain").string());
  EXPECT_EQ(overAFile.Start(), StorageStatus::kAbsent);
  FolderStorage overNothing("");
  EXPECT_EQ(overNothing.Start(), StorageStatus::kAbsent);
}

TEST(FolderStorage, CreatesWritesReadsAndSizesAFile) {
  FolderFixture fixture;
  const FileHandle file = fixture.MustOpen("/a.bin", OpenMode::kCreate);
  std::uint32_t size = 99;
  ASSERT_EQ(fixture.storage->Size(file, size), StorageStatus::kOk);
  EXPECT_EQ(size, 0u);

  ASSERT_EQ(fixture.storage->WriteAt(file, 0, BytesOf("hello")), StorageStatus::kOk);
  ASSERT_EQ(fixture.storage->WriteAt(file, 5, BytesOf(" world")), StorageStatus::kOk);
  ASSERT_EQ(fixture.storage->WriteAt(file, 0, BytesOf("J")), StorageStatus::kOk);
  ASSERT_EQ(fixture.storage->Size(file, size), StorageStatus::kOk);
  EXPECT_EQ(size, 11u);
  EXPECT_EQ(fixture.storage->Sync(file), StorageStatus::kOk);
  EXPECT_EQ(fixture.OnDisk("a.bin"), "Jello world");

  // A file being written can be read back.
  Bytes got(5);
  std::size_t read = 0;
  ASSERT_EQ(fixture.storage->ReadAt(file, 6, got, read), StorageStatus::kOk);
  EXPECT_EQ(read, 5u);
  EXPECT_EQ(got, BytesOf("world"));
  fixture.storage->Close(file);

  // And again once it is closed: a read that reaches the end comes back short,
  // and one past the end returns nothing.
  const FileHandle again = fixture.MustOpen("/a.bin", OpenMode::kRead);
  Bytes more(20);
  ASSERT_EQ(fixture.storage->ReadAt(again, 6, more, read), StorageStatus::kOk);
  EXPECT_EQ(read, 5u);
  ASSERT_EQ(fixture.storage->ReadAt(again, 11, more, read), StorageStatus::kOk);
  EXPECT_EQ(read, 0u);
  ASSERT_EQ(fixture.storage->ReadAt(again, 5'000, more, read), StorageStatus::kOk);
  EXPECT_EQ(read, 0u);
  EXPECT_EQ(fixture.storage->WriteAt(again, 0, BytesOf("no")), StorageStatus::kFailed) << "opened for reading";
  EXPECT_EQ(fixture.OnDisk("a.bin"), "Jello world");
  fixture.storage->Close(again);

  // Creating it again empties it.
  const FileHandle emptied = fixture.MustOpen("/a.bin", OpenMode::kCreate);
  ASSERT_EQ(fixture.storage->Size(emptied, size), StorageStatus::kOk);
  EXPECT_EQ(size, 0u);
  fixture.storage->Close(emptied);
}

TEST(FolderStorage, OpensAnExistingFileForUpdateAndKeepsItsContents) {
  FolderFixture fixture;
  fixture.Put("a.bin", "Jello world");
  const FileHandle file = fixture.MustOpen("/a.bin", OpenMode::kUpdate);
  std::uint32_t size = 0;
  ASSERT_EQ(fixture.storage->Size(file, size), StorageStatus::kOk);
  EXPECT_EQ(size, 11u);

  // Writes over existing bytes and past the end, and reads them back through
  // the same handle.
  ASSERT_EQ(fixture.storage->WriteAt(file, 0, BytesOf("H")), StorageStatus::kOk);
  ASSERT_EQ(fixture.storage->WriteAt(file, 11, BytesOf(", again")), StorageStatus::kOk);
  EXPECT_EQ(fixture.storage->WriteAt(file, 19, BytesOf("x")), StorageStatus::kFailed) << "no gaps";
  ASSERT_EQ(fixture.storage->Sync(file), StorageStatus::kOk);
  ASSERT_EQ(fixture.storage->Size(file, size), StorageStatus::kOk);
  EXPECT_EQ(size, 18u);
  Bytes got(18);
  std::size_t read = 0;
  ASSERT_EQ(fixture.storage->ReadAt(file, 0, got, read), StorageStatus::kOk);
  EXPECT_EQ(got, BytesOf("Hello world, again"));
  fixture.storage->Close(file);
  EXPECT_EQ(fixture.OnDisk("a.bin"), "Hello world, again");

  // Opening for update does not create a file, and a directory is not a file.
  FileHandle none = kNoFile;
  EXPECT_EQ(fixture.storage->Open("/b.bin", OpenMode::kUpdate, none), StorageStatus::kNotFound);
  EXPECT_EQ(none, kNoFile);
  EXPECT_FALSE(std::filesystem::exists(fixture.folder / "b.bin"));
  ASSERT_EQ(fixture.storage->MakeDirectory("/d"), StorageStatus::kOk);
  EXPECT_EQ(fixture.storage->Open("/d", OpenMode::kUpdate, none), StorageStatus::kNotFound);
}

TEST(FolderStorage, AllowsOneWriterOrAnyNumberOfReadersOfAFile) {
  FolderFixture fixture;
  fixture.Put("a", "x");
  FileHandle other = kNoFile;

  // While the file is open for reading, another handle can open it for reading,
  // but not for writing.
  const FileHandle reader = fixture.MustOpen("/a", OpenMode::kRead);
  const FileHandle second = fixture.MustOpen("/a", OpenMode::kRead);
  fixture.storage->Close(second);
  EXPECT_EQ(fixture.storage->Open("/a", OpenMode::kUpdate, other), StorageStatus::kFailed);
  EXPECT_EQ(fixture.storage->Open("/a", OpenMode::kCreate, other), StorageStatus::kFailed);
  EXPECT_EQ(fixture.OnDisk("a"), "x") << "and it was not emptied";
  fixture.storage->Close(reader);

  // While the file is open for writing, in either mode, no other handle can
  // open it at all.
  for (const OpenMode writing : {OpenMode::kUpdate, OpenMode::kCreate}) {
    const FileHandle writer = fixture.MustOpen("/a", writing);
    for (const OpenMode mode : {OpenMode::kRead, OpenMode::kUpdate, OpenMode::kCreate}) {
      EXPECT_EQ(fixture.storage->Open("/a", mode, other), StorageStatus::kFailed);
      EXPECT_EQ(other, kNoFile);
    }
    fixture.storage->Close(writer);
  }
  fixture.storage->Close(fixture.MustOpen("/a", OpenMode::kRead));
}

TEST(FolderStorage, RejectsWritesThatLeaveGapsAndHandlesThatAreNotOpen) {
  FolderFixture fixture;
  const FileHandle file = fixture.MustOpen("/a", OpenMode::kCreate);
  ASSERT_EQ(fixture.storage->WriteAt(file, 0, BytesOf("abc")), StorageStatus::kOk);
  EXPECT_EQ(fixture.storage->WriteAt(file, 4, BytesOf("x")), StorageStatus::kFailed);
  EXPECT_EQ(fixture.storage->WriteAt(file, 3, BytesOf("d")), StorageStatus::kOk);
  fixture.storage->Close(file);
  EXPECT_EQ(fixture.OnDisk("a"), "abcd");

  Bytes some(4);
  std::size_t read = 7;
  std::uint32_t size = 0;
  for (const FileHandle bad : {file, kNoFile, FileHandle{100}}) {
    EXPECT_EQ(fixture.storage->ReadAt(bad, 0, some, read), StorageStatus::kFailed);
    EXPECT_EQ(read, 0u);
    EXPECT_EQ(fixture.storage->WriteAt(bad, 0, some), StorageStatus::kFailed);
    EXPECT_EQ(fixture.storage->Size(bad, size), StorageStatus::kFailed);
    EXPECT_EQ(fixture.storage->Sync(bad), StorageStatus::kFailed);
    fixture.storage->Close(bad);  // Harmless.
  }
}

TEST(FolderStorage, OpensOnlyFilesThatExist) {
  FolderFixture fixture;
  FileHandle file = 5;
  EXPECT_EQ(fixture.storage->Open("/nothing", OpenMode::kRead, file), StorageStatus::kNotFound);
  EXPECT_EQ(file, kNoFile);
  EXPECT_EQ(fixture.storage->Open("/no/such/dir/a", OpenMode::kRead, file), StorageStatus::kNotFound);
  EXPECT_EQ(fixture.storage->Open("/no-such-dir/a", OpenMode::kCreate, file), StorageStatus::kNotFound);

  ASSERT_EQ(fixture.storage->MakeDirectory("/dir"), StorageStatus::kOk);
  EXPECT_EQ(fixture.storage->Open("/dir", OpenMode::kRead, file), StorageStatus::kNotFound) << "not a file";
  EXPECT_EQ(fixture.storage->Open("/", OpenMode::kRead, file), StorageStatus::kNotFound);

  fixture.Put("a", "x");
  EXPECT_EQ(fixture.storage->Open("/a/b", OpenMode::kRead, file), StorageStatus::kNotFound)
      << "a file is not a directory";
}

TEST(FolderStorage, AllowsOnlyAFewFilesOpenAtOnce) {
  FolderFixture fixture;
  fixture.Put("a", "x");
  std::array<FileHandle, FolderStorage::kMaxOpenFiles> files{};
  for (FileHandle& file : files) {
    file = fixture.MustOpen("/a", OpenMode::kRead);
  }
  FileHandle extra = kNoFile;
  EXPECT_EQ(fixture.storage->Open("/a", OpenMode::kRead, extra), StorageStatus::kTooManyOpen);
  fixture.storage->Close(files[1]);
  EXPECT_EQ(fixture.storage->Open("/a", OpenMode::kRead, extra), StorageStatus::kOk);
  EXPECT_EQ(extra, files[1]) << "the storage reuses the freed slot";

  // A file in use is not emptied under its reader.
  EXPECT_EQ(fixture.storage->Open("/a", OpenMode::kCreate, extra), StorageStatus::kTooManyOpen);
  fixture.storage->Close(files[2]);
  EXPECT_EQ(fixture.storage->Open("/a", OpenMode::kCreate, extra), StorageStatus::kFailed);
  EXPECT_EQ(fixture.OnDisk("a"), "x");
}

TEST(FolderStorage, ReportsWhatIsAtAPath) {
  FolderFixture fixture;
  fixture.Put("book.epub", std::string(1234, 'x'));
  ASSERT_EQ(fixture.storage->MakeDirectory("/dir"), StorageStatus::kOk);
  FileInfo info;
  ASSERT_EQ(fixture.storage->Stat("/book.epub", info), StorageStatus::kOk);
  EXPECT_FALSE(info.isDirectory);
  EXPECT_EQ(info.size, 1234u);
  ASSERT_EQ(fixture.storage->Stat("/dir", info), StorageStatus::kOk);
  EXPECT_TRUE(info.isDirectory);
  EXPECT_EQ(info.size, 0u);
  EXPECT_EQ(fixture.storage->Stat("/nothing", info), StorageStatus::kNotFound);
  EXPECT_EQ(fixture.storage->Stat("/book.epub/inside", info), StorageStatus::kNotFound);
}

TEST(FolderStorage, ReportsWhenAFileWasLastWritten) {
  // The time is in seconds, as the folder's own times record it, both from
  // Stat() and from a listing, and it is later once the file is written again.
  FolderFixture fixture;
  fixture.Put("a.svg", "<svg/>");
  const auto at = std::filesystem::file_time_type::clock::now() - std::chrono::hours(48);
  std::filesystem::last_write_time(fixture.folder / "a.svg", at);
  FileInfo before;
  ASSERT_EQ(fixture.storage->Stat("/a.svg", before), StorageStatus::kOk);
  EXPECT_NE(before.modified, 0u);
  DirectoryHandle directory = kNoDirectory;
  ASSERT_EQ(fixture.storage->OpenDirectory("/", directory), StorageStatus::kOk);
  std::array<char, 255> name{};
  std::size_t length = 0;
  FileInfo listed;
  ASSERT_EQ(fixture.storage->NextInDirectory(directory, name, length, listed), StorageStatus::kOk);
  fixture.storage->CloseDirectory(directory);
  EXPECT_EQ(listed.modified, before.modified);
  fixture.Put("a.svg", "<svg />");
  FileInfo after;
  ASSERT_EQ(fixture.storage->Stat("/a.svg", after), StorageStatus::kOk);
  EXPECT_GE(after.modified, before.modified + (47 * 3600));
}

// Everything a listing of `path` returns, as "name" for a directory and
// "name=size" for a file, in the order of the names.
std::vector<std::string> Listed(FolderStorage& storage, const std::string& path, std::size_t room = 255) {
  std::vector<std::string> found;
  DirectoryHandle directory = kNoDirectory;
  EXPECT_EQ(storage.OpenDirectory(path, directory), StorageStatus::kOk) << path;
  if (directory == kNoDirectory) {
    return found;
  }
  std::vector<char> name(room);
  for (;;) {
    std::size_t length = 99;
    FileInfo info;
    EXPECT_EQ(storage.NextInDirectory(directory, name, length, info), StorageStatus::kOk);
    if (length == 0 || length == 99) {
      break;
    }
    const std::string text(name.data(), length);
    found.push_back(info.isDirectory ? text : text + "=" + std::to_string(info.size));
  }
  storage.CloseDirectory(directory);
  std::sort(found.begin(), found.end());
  return found;
}

TEST(FolderStorage, ListsWhatIsInADirectory) {
  FolderFixture fixture;
  EXPECT_EQ(Listed(*fixture.storage, "/"), std::vector<std::string>{}) << "an empty card";

  fixture.Put("book.epub", std::string(1234, 'x'));
  fixture.Put("empty", "");
  fixture.Put(".hidden", "h");
  ASSERT_EQ(fixture.storage->MakeDirectory("/books"), StorageStatus::kOk);
  ASSERT_EQ(fixture.storage->MakeDirectory("/books/more"), StorageStatus::kOk);
  fixture.Put("books/War and Peace (vol. 1).epub", "peace");
  fixture.Put("books/caf\xC3\xA9.epub", "ab");

  EXPECT_EQ(Listed(*fixture.storage, "/"),
            (std::vector<std::string>{".hidden=1", "book.epub=1234", "books", "empty=0"}));
  EXPECT_EQ(Listed(*fixture.storage, "/books"),
            (std::vector<std::string>{"War and Peace (vol. 1).epub=5", "caf\xC3\xA9.epub=2", "more"}));
  EXPECT_EQ(Listed(*fixture.storage, "/books/more"), std::vector<std::string>{});

  // Every name the listing returns is one that Stat() finds.
  FileInfo info;
  for (const std::string& item : Listed(*fixture.storage, "/books")) {
    const std::string name = item.substr(0, item.find('='));
    EXPECT_EQ(fixture.storage->Stat("/books/" + name, info), StorageStatus::kOk) << name;
  }
}

TEST(FolderStorage, ListsOnlyDirectoriesThatExist) {
  FolderFixture fixture;
  fixture.Put("a", "x");
  DirectoryHandle directory = 7;
  EXPECT_EQ(fixture.storage->OpenDirectory("/nothing", directory), StorageStatus::kNotFound);
  EXPECT_EQ(directory, kNoDirectory);
  EXPECT_EQ(fixture.storage->OpenDirectory("/a", directory), StorageStatus::kNotFound) << "a file is not a directory";
  EXPECT_EQ(fixture.storage->OpenDirectory("/a/b", directory), StorageStatus::kNotFound);
  EXPECT_EQ(fixture.storage->OpenDirectory("books", directory), StorageStatus::kBadPath);
  EXPECT_EQ(fixture.storage->OpenDirectory("/..", directory), StorageStatus::kBadPath);

  // A handle that is not a listing's returns nothing, and closing one does no
  // harm.
  std::array<char, 255> name{};
  std::size_t length = 99;
  FileInfo info;
  EXPECT_EQ(fixture.storage->NextInDirectory(kNoDirectory, name, length, info), StorageStatus::kFailed);
  EXPECT_EQ(length, 0u);
  EXPECT_EQ(fixture.storage->NextInDirectory(0, name, length, info), StorageStatus::kFailed);
  fixture.storage->CloseDirectory(kNoDirectory);
  fixture.storage->CloseDirectory(0);
  fixture.storage->CloseDirectory(99);

  FolderStorage absent("");
  EXPECT_EQ(absent.OpenDirectory("/", directory), StorageStatus::kAbsent);
}

TEST(FolderStorage, ListsOnlyNamesACardCanHoldAndTheCallerHasRoomFor) {
  FolderFixture fixture;
  fixture.Put("good", "x");
#ifndef _WIN32
  // Names that the computer's file system allows and a card's does not. Windows
  // allows none of them either.
  fixture.Put("a:b", "x");
  fixture.Put("ends with a dot.", "x");
  fixture.Put("tab\there", "x");
#endif
  fixture.Put("a name of thirty bytes exactly", "x");
  // The listing follows a link and skips one that points to nothing. Windows
  // lets a program make links only in its developer mode or as an
  // administrator, and without either, the test runs the listing without links.
  std::error_code noLinks;
  std::filesystem::create_symlink(fixture.folder / "no such file", fixture.folder / "dangling", noLinks);
  if (!noLinks) {
    std::filesystem::create_symlink(fixture.folder / "good", fixture.folder / "link", noLinks);
  }
#ifndef _WIN32
  ASSERT_FALSE(noLinks) << noLinks.message();
#endif
  std::vector<std::string> everything = {"a name of thirty bytes exactly=1", "good=1"};
  std::vector<std::string> shortNames = {"good=1"};
  if (!noLinks) {
    everything.emplace_back("link=1");
    shortNames.emplace_back("link=1");
  }

  EXPECT_EQ(Listed(*fixture.storage, "/"), everything);
  // With room for 29 bytes, the listing skips the 30-byte name and still
  // returns the rest.
  EXPECT_EQ(Listed(*fixture.storage, "/", 29), shortNames);
  EXPECT_EQ(Listed(*fixture.storage, "/", 30).size(), everything.size());
}

TEST(FolderStorage, AllowsOnlyAFewListingsAtOnceAndCountsThemAsOpenFiles) {
  FolderFixture fixture;
  fixture.Put("a", "x");
  ASSERT_EQ(fixture.storage->MakeDirectory("/d"), StorageStatus::kOk);

  std::array<DirectoryHandle, FolderStorage::kMaxListed> listings{};
  for (DirectoryHandle& listing : listings) {
    ASSERT_EQ(fixture.storage->OpenDirectory("/d", listing), StorageStatus::kOk);
  }
  DirectoryHandle extra = kNoDirectory;
  EXPECT_EQ(fixture.storage->OpenDirectory("/", extra), StorageStatus::kTooManyOpen);
  EXPECT_EQ(extra, kNoDirectory);

  // Two listings leave room for six files, not eight.
  ASSERT_EQ(FolderStorage::kMaxOpen, 8u);
  ASSERT_EQ(FolderStorage::kMaxListed, 2u);
  std::array<FileHandle, 6> files{};
  for (FileHandle& file : files) {
    file = fixture.MustOpen("/a", OpenMode::kRead);
  }
  FileHandle seventh = kNoFile;
  EXPECT_EQ(fixture.storage->Open("/a", OpenMode::kRead, seventh), StorageStatus::kTooManyOpen);
  fixture.storage->CloseDirectory(listings[0]);
  EXPECT_EQ(fixture.storage->Open("/a", OpenMode::kRead, seventh), StorageStatus::kOk);

  // And eight open files and listings leave no room for another listing, though
  // a listing's place is free.
  EXPECT_EQ(fixture.storage->OpenDirectory("/", extra), StorageStatus::kTooManyOpen);
  fixture.storage->Close(files[0]);
  EXPECT_EQ(fixture.storage->OpenDirectory("/", extra), StorageStatus::kOk);
  EXPECT_EQ(extra, listings[0]) << "the storage reuses the freed slot";
  for (std::size_t i = 1; i < files.size(); ++i) {
    fixture.storage->Close(files[i]);
  }
  fixture.storage->Close(seventh);

  // A listing that is under way is not disturbed by another of the same directory.
  fixture.storage->CloseDirectory(extra);
  fixture.storage->CloseDirectory(listings[1]);
  EXPECT_EQ(Listed(*fixture.storage, "/"), (std::vector<std::string>{"a=1", "d"}));
}

TEST(FolderStorage, RemovesFilesAndEmptyDirectories) {
  FolderFixture fixture;
  fixture.Put("a", "x");
  ASSERT_EQ(fixture.storage->MakeDirectory("/dir"), StorageStatus::kOk);
  ASSERT_EQ(fixture.storage->MakeDirectory("/dir/inner"), StorageStatus::kOk);

  EXPECT_EQ(fixture.storage->Remove("/nothing"), StorageStatus::kNotFound);
  EXPECT_EQ(fixture.storage->Remove("/dir"), StorageStatus::kFailed) << "the directory is not empty";
  EXPECT_EQ(fixture.storage->Remove("/"), StorageStatus::kFailed);
  EXPECT_EQ(fixture.storage->Remove("/dir/inner"), StorageStatus::kOk);
  EXPECT_EQ(fixture.storage->Remove("/dir"), StorageStatus::kOk);
  EXPECT_FALSE(std::filesystem::exists(fixture.folder / "dir"));

  // Not a file that is open.
  const FileHandle file = fixture.MustOpen("/a", OpenMode::kRead);
  EXPECT_EQ(fixture.storage->Remove("/a"), StorageStatus::kFailed);
  fixture.storage->Close(file);
  EXPECT_EQ(fixture.storage->Remove("/a"), StorageStatus::kOk);
  EXPECT_FALSE(std::filesystem::exists(fixture.folder / "a"));
  EXPECT_EQ(fixture.storage->Remove("/a"), StorageStatus::kNotFound);
}

TEST(FolderStorage, RenamesButNeverReplaces) {
  FolderFixture fixture;
  fixture.Put("a", "first");
  fixture.Put("b", "second");
  ASSERT_EQ(fixture.storage->MakeDirectory("/dir"), StorageStatus::kOk);

  EXPECT_EQ(fixture.storage->Rename("/a", "/b"), StorageStatus::kExists);
  EXPECT_EQ(fixture.OnDisk("a"), "first");
  EXPECT_EQ(fixture.OnDisk("b"), "second");
  EXPECT_EQ(fixture.storage->Rename("/a", "/dir"), StorageStatus::kExists);
  EXPECT_EQ(fixture.storage->Rename("/nothing", "/c"), StorageStatus::kNotFound);
  EXPECT_EQ(fixture.storage->Rename("/a", "/no-such-dir/a"), StorageStatus::kNotFound);
  EXPECT_EQ(fixture.storage->Rename("/", "/c"), StorageStatus::kFailed);

  EXPECT_EQ(fixture.storage->Rename("/a", "/c"), StorageStatus::kOk);
  EXPECT_EQ(fixture.OnDisk("c"), "first");
  EXPECT_FALSE(std::filesystem::exists(fixture.folder / "a"));
  EXPECT_EQ(fixture.storage->Rename("/c", "/dir/c"), StorageStatus::kOk) << "into another directory";
  EXPECT_EQ(fixture.OnDisk("dir/c"), "first");
  EXPECT_EQ(fixture.storage->Rename("/dir", "/moved"), StorageStatus::kOk) << "a directory too";
  EXPECT_EQ(fixture.OnDisk("moved/c"), "first");

  // Not a file that is open.
  const FileHandle file = fixture.MustOpen("/b", OpenMode::kRead);
  EXPECT_EQ(fixture.storage->Rename("/b", "/d"), StorageStatus::kFailed);
  fixture.storage->Close(file);
  EXPECT_EQ(fixture.storage->Rename("/b", "/d"), StorageStatus::kOk);
}

TEST(FolderStorage, MakesDirectoriesOneLevelAtATime) {
  FolderFixture fixture;
  EXPECT_EQ(fixture.storage->MakeDirectory("/biblionaut/books"), StorageStatus::kNotFound);
  EXPECT_EQ(fixture.storage->MakeDirectory("/biblionaut"), StorageStatus::kOk);
  EXPECT_EQ(fixture.storage->MakeDirectory("/biblionaut/books"), StorageStatus::kOk);
  EXPECT_EQ(fixture.storage->MakeDirectory("/biblionaut"), StorageStatus::kExists);
  EXPECT_EQ(fixture.storage->MakeDirectory("/"), StorageStatus::kExists);
  EXPECT_TRUE(std::filesystem::is_directory(fixture.folder / "biblionaut" / "books"));
  fixture.Put("file", "x");
  EXPECT_EQ(fixture.storage->MakeDirectory("/file"), StorageStatus::kExists);
}

TEST(FolderStorage, RejectsPathsACardCouldNotHoldAndStaysInItsFolder) {
  FolderFixture fixture;
  // Something next to the folder that must never be reached.
  const std::filesystem::path outside =
      fixture.folder.parent_path() / (fixture.folder.filename().string() + "-outside");
  std::ofstream(outside) << "keep";

  FileHandle file = kNoFile;
  FileInfo info;
  const std::string escape = "/../" + outside.filename().string();
  for (const std::string& path : {escape, std::string("/a/../../x"), std::string("a"), std::string("/a/"),
                                  std::string("/a:b"), std::string("/a*"), std::string("//a"), std::string("")}) {
    EXPECT_EQ(fixture.storage->Open(path, OpenMode::kRead, file), StorageStatus::kBadPath) << path;
    EXPECT_EQ(fixture.storage->Open(path, OpenMode::kCreate, file), StorageStatus::kBadPath) << path;
    EXPECT_EQ(fixture.storage->Stat(path, info), StorageStatus::kBadPath) << path;
    EXPECT_EQ(fixture.storage->Remove(path), StorageStatus::kBadPath) << path;
    EXPECT_EQ(fixture.storage->MakeDirectory(path), StorageStatus::kBadPath) << path;
    EXPECT_EQ(fixture.storage->Rename(path, "/ok"), StorageStatus::kBadPath) << path;
  }
  fixture.Put("a", "x");
  EXPECT_EQ(fixture.storage->Rename("/a", escape), StorageStatus::kBadPath);

  {
    // Closed before the file is removed, because Windows does not remove a file
    // that is open.
    std::ifstream kept(outside);
    const std::string contents{std::istreambuf_iterator<char>(kept), std::istreambuf_iterator<char>()};
    EXPECT_EQ(contents, "keep");
  }
  std::filesystem::remove(outside);
}

TEST(FolderStorage, WritesAndReadsABlockFileEndToEnd) {
  FolderFixture fixture;
  Bytes contents(10'000);
  for (std::size_t i = 0; i < contents.size(); ++i) {
    contents[i] = static_cast<std::uint8_t>(i * 7);
  }
  std::array<std::uint8_t, 4096> buffer{};
  bn::core::BlockFile file(buffer);
  ASSERT_EQ(file.Open(*fixture.storage, "/book.bundle", OpenMode::kCreate), StorageStatus::kOk);
  ASSERT_TRUE(file.Write(std::span(contents).first(3'000)));
  ASSERT_TRUE(file.Write(std::span(contents).subspan(3'000)));
  ASSERT_TRUE(file.Sync());
  file.Close();

  ASSERT_EQ(file.Open(*fixture.storage, "/book.bundle", OpenMode::kRead), StorageStatus::kOk);
  EXPECT_EQ(file.Size(), 10'000u);
  Bytes got(10'000);
  std::size_t at = 0;
  for (const std::size_t piece : {7u, 600u, 4096u, 1u, 5296u}) {
    ASSERT_EQ(file.Read(std::span(got).subspan(at, piece)), static_cast<std::ptrdiff_t>(piece));
    at += piece;
  }
  EXPECT_EQ(got, contents);
  Bytes tail(4);
  ASSERT_TRUE(file.ReadAt(9'996, tail));
  EXPECT_EQ(tail, Bytes(contents.end() - 4, contents.end()));
}

TEST(FolderStorage, CommitsAndRecoversAFileReplacementEndToEnd) {
  FolderFixture fixture;
  ASSERT_EQ(fixture.storage->MakeDirectory("/state"), StorageStatus::kOk);
  std::array<std::uint8_t, 512> buffer{};
  bn::core::FileReplacement replacement(*fixture.storage, buffer);

  for (const std::string& contents : {std::string("first settings"), std::string("second, longer settings")}) {
    ASSERT_EQ(replacement.Begin("/state/settings"), StorageStatus::kOk);
    ASSERT_TRUE(replacement.File().Write(BytesOf(contents)));
    ASSERT_EQ(replacement.Commit(), StorageStatus::kOk);
    EXPECT_EQ(fixture.OnDisk("state/settings"), contents);
  }
  // Nothing else is left in the directory.
  std::vector<std::string> names;
  for (const auto& entry : std::filesystem::directory_iterator(fixture.folder / "state")) {
    names.push_back(entry.path().filename().string());
  }
  EXPECT_EQ(names, std::vector<std::string>{"settings"});

  // Recovery finishes a replacement cut short after its contents were complete,
  // and discards one cut short before.
  fixture.Put("state/settings.new", "third");
  fixture.Put("state/settings.tmp", "partial");
  ASSERT_EQ(bn::core::RecoverReplacement(*fixture.storage, "/state/settings"), StorageStatus::kOk);
  EXPECT_EQ(fixture.OnDisk("state/settings"), "third");
  EXPECT_FALSE(std::filesystem::exists(fixture.folder / "state" / "settings.new"));
  EXPECT_FALSE(std::filesystem::exists(fixture.folder / "state" / "settings.tmp"));
}

}  // namespace

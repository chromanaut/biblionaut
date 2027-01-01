#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <expected>
#include <functional>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "core/storage.h"

namespace bn::test {

// Storage that keeps its files in memory and records the calls made to it. A
// test can make it fail or lose its power.
//
// By default, a loss of power discards everything that a caller wrote to a file
// since its last sync, as on a card that had not stored it yet. A file that was
// never synced becomes empty. Creating, removing, and renaming take effect at
// once and survive.
//
// A card may store unsynced data in any order, so a test can choose another
// result (`unsynced`): all unsynced writes survive, or only those over existing
// bytes, or only the last of those. It can also cut short the write during
// which the power fails (`tornBytes`, `tornSpoilsSectors`). The storage then
// writes some of its first bytes, and fills the rest of each 512-byte sector
// that the write touches with garbage, because a card writes whole sectors.
//
// After a write or a sync of an open file fails, every later read, write, and
// sync through its handle fails until the caller closes the file and opens it
// again. Unless the card was full, every open listing also fails, and every
// other open file that was created or written since its last sync. A device
// does the same, and core::Storage allows no more failures than these.
class FakeStorage final : public core::Storage {
 public:
  using Bytes = std::vector<std::uint8_t>;

  struct Entry {
    bool isDirectory = false;
    Bytes data;     // The contents that a read returns.
    Bytes durable;  // The contents after a loss of power.
    // When a caller last wrote the file, as a count of the writes to all files.
    std::uint32_t modified = 0;
    // The last write since the last sync, if any.
    Bytes lastWrite;
    std::uint32_t lastWriteAt = 0;
    bool hasLastWrite = false;
  };

  static Entry Directory() {
    Entry entry;
    entry.isDirectory = true;
    return entry;
  }

  struct ReadCall {
    std::uint32_t offset;
    std::size_t size;
    std::string path;  // The file read or written.
  };

  FakeStorage() { entries["/"] = Directory(); }

  bool blocked = false;
  bool Blocked() const noexcept override { return blocked; }

  // ---- Functions for the tests ----

  // Stores a synced file at `path`, and creates its parent directories.
  void Put(const std::string& path, const Bytes& contents) {
    for (std::size_t slash = path.find('/', 1); slash != std::string::npos; slash = path.find('/', slash + 1)) {
      entries[path.substr(0, slash)] = Directory();
    }
    Entry entry;
    entry.data = contents;
    entry.durable = contents;
    entry.modified = ++writeStamp_;
    entries[path] = std::move(entry);
  }
  bool Has(const std::string& path) const { return entries.contains(path); }
  const Bytes& Contents(const std::string& path) const { return entries.at(path).data; }
  int OpenCount() const {
    return static_cast<int>(std::count_if(open_.begin(), open_.end(), [](const OpenFile& f) { return f.inUse; }));
  }
  int ListedCount() const {
    return static_cast<int>(std::count_if(listed_.begin(), listed_.end(), [](const Listing& l) { return l.inUse; }));
  }

  // The unsynced writes that a file keeps after a loss of power.
  enum class Unsynced : std::uint8_t {
    kLost,      // None: the file returns to its last synced state.
    kKept,      // Every write, and the file's current length.
    kInPlace,   // Only writes over bytes of the last synced state, and the length of that state.
    kLastOnly,  // As kInPlace, but only the last write.
  };

  // The value of each byte of a sector if the power fails during its write.
  static constexpr std::uint8_t kRubbish = 0xDB;
  static constexpr std::size_t kSectorBytes = 512;

  // Cuts the power. The storage forgets every open file, discards or keeps
  // unsynced writes as `unsynced` specifies, and fails every call until
  // PowerOn().
  void PowerOff() {
    powered = false;
    for (OpenFile& file : open_) {
      file = OpenFile{};
    }
    for (Listing& listing : listed_) {
      listing = Listing{};
    }
    for (auto& [path, entry] : entries) {
      if (unsynced == Unsynced::kKept) {
        entry.durable = entry.data;
      } else if (unsynced == Unsynced::kInPlace) {
        const std::size_t both = std::min(entry.durable.size(), entry.data.size());
        std::copy(entry.data.begin(), entry.data.begin() + static_cast<std::ptrdiff_t>(both), entry.durable.begin());
      } else if (unsynced == Unsynced::kLastOnly && entry.hasLastWrite && entry.lastWriteAt < entry.durable.size()) {
        const std::size_t count = std::min(entry.lastWrite.size(), entry.durable.size() - entry.lastWriteAt);
        std::copy(entry.lastWrite.begin(), entry.lastWrite.begin() + static_cast<std::ptrdiff_t>(count),
                  entry.durable.begin() + static_cast<std::ptrdiff_t>(entry.lastWriteAt));
      }
      entry.data = entry.durable;
      entry.hasLastWrite = false;
      entry.lastWrite = Bytes();
    }
  }
  void PowerOn() {
    powered = true;
    changesUntilPowerOff = -1;
  }

  // Removes the card: cuts its power, as PowerOff() does, and then reports that
  // there is no card (kAbsent).
  void TakeOut() {
    PowerOff();
    PowerOn();
    present = false;
    started = false;
  }
  // Inserts the card again. As with a real card, every call fails until Start()
  // finds it.
  void PutBack() { present = true; }

  // ---- The interface ----

  [[nodiscard]] core::StorageStatus Start() noexcept override {
    started = present && powered;
    return started ? core::StorageStatus::kOk : core::StorageStatus::kAbsent;
  }

  [[nodiscard]] std::expected<core::FileHandle, core::StorageStatus> Open(std::string_view path,
                                                                          core::OpenMode mode) noexcept override {
    if (onOpen) {
      onOpen(path, mode);
    }
    const std::string name(path);
    const auto found = entries.find(name);
    const bool create =
        mode == core::OpenMode::kCreate || (mode == core::OpenMode::kUpdateOrCreate && found == entries.end());
    if (const core::StorageStatus status = Check(path, create); status != core::StorageStatus::kOk) {
      return std::unexpected(status);
    }
    if (create && failCreates != core::StorageStatus::kOk) {
      return std::unexpected(failCreates);
    }
    if (found != entries.end() && found->second.isDirectory) {
      return std::unexpected(core::StorageStatus::kNotFound);
    }
    if (!create && found == entries.end()) {
      return std::unexpected(core::StorageStatus::kNotFound);
    }
    if (create && !HasParent(name)) {
      return std::unexpected(core::StorageStatus::kNotFound);
    }
    const bool writing = mode != core::OpenMode::kRead;
    if (!sharesWriters && ((writing && IsOpen(name)) || IsOpenForWriting(name))) {
      return std::unexpected(core::StorageStatus::kFailed);  // One writer or any number of readers.
    }
    const auto place = std::ranges::find_if(open_, [](const OpenFile& f) { return !f.inUse; });
    if (place == open_.end() || OpenCount() + ListedCount() >= static_cast<int>(kMaxOpen) + moreOpen) {
      return std::unexpected(core::StorageStatus::kTooManyOpen);
    }
    if (create) {
      // Until the caller syncs the emptied file, a loss of power restores the
      // old contents.
      entries[name].data.clear();
      entries[name].modified = ++writeStamp_;
    }
    *place =
        OpenFile{.inUse = true, .writable = writing, .unsynced = create, .failed = false, .lost = false, .path = name};
    ++opens;
    return static_cast<core::FileHandle>(place - open_.begin());
  }

  void Close(core::FileHandle file) noexcept override {
    if (OpenFile* found = Find(file); found != nullptr) {
      *found = OpenFile{};
      ++closes;
    }
  }

  [[nodiscard]] std::expected<std::uint32_t, core::StorageStatus> Size(core::FileHandle file) noexcept override {
    const OpenFile* found = Find(file);
    if (found == nullptr || !powered || failSize || found->lost) {
      return std::unexpected(core::StorageStatus::kFailed);
    }
    return static_cast<std::uint32_t>(entries.at(found->path).data.size());
  }

  [[nodiscard]] std::expected<std::size_t, core::StorageStatus> ReadAt(core::FileHandle file, std::uint32_t offset,
                                                                       std::span<std::uint8_t> dst) noexcept override {
    std::size_t read = 0;
    OpenFile* found = Find(file);
    if (found == nullptr || !powered || Refuses(*found)) {
      return std::unexpected(core::StorageStatus::kFailed);
    }
    reads.push_back({.offset = offset, .size = dst.size(), .path = found->path});
    if (onRead) {
      onRead(reads.back());
    }
    if (failReads) {
      return std::unexpected(core::StorageStatus::kFailed);
    }
    if (failReadAfter == 0) {
      ++readsFailed;
      --failReadCount;
      if (failReadCount <= 0) {
        failReadAfter = -1;
        failReadCount = 1;
      }
      return std::unexpected(core::StorageStatus::kFailed);
    }
    if (failReadAfter > 0) {
      --failReadAfter;
    }
    const Bytes& data = entries.at(found->path).data;
    if (offset < data.size()) {
      read = std::min(dst.size(), data.size() - offset);
      std::memcpy(dst.data(), data.data() + offset, read);
    }
    if (spoiledByte && *spoiledByte >= offset && *spoiledByte - offset < read) {
      dst[*spoiledByte - offset] ^= 0xFFU;
      ++readsSpoiled;
    }
    return read;
  }

  [[nodiscard]] core::StorageStatus WriteAt(core::FileHandle file, std::uint32_t offset,
                                            std::span<const std::uint8_t> src) noexcept override {
    OpenFile* found = Find(file);
    if (found != nullptr && Refuses(*found)) {
      return core::StorageStatus::kFailed;
    }
    if (found != nullptr && found->writable && powered && changesUntilPowerOff == 0) {
      Tear(entries.at(found->path).data, offset, src);  // The power fails during this write.
    }
    if (found == nullptr || !found->writable || !Change()) {
      return core::StorageStatus::kFailed;
    }
    ++writes;
    found->unsynced = true;
    written.push_back({.offset = offset, .size = src.size(), .path = found->path});
    if (failWrites != core::StorageStatus::kOk) {
      if (failWrites != core::StorageStatus::kNoSpace) {
        LoseUnsyncedFiles();
      }
      found->failed = true;
      return failWrites;
    }
    if (failWriteAfter == 0) {
      LoseUnsyncedFiles();
      found->failed = true;
      ++writesFailed;
      failWriteAfter = -1;
      return core::StorageStatus::kFailed;
    }
    if (failWriteAfter > 0) {
      --failWriteAfter;
    }
    Bytes& data = entries.at(found->path).data;
    if (offset > data.size()) {
      return core::StorageStatus::kFailed;  // A file has no gaps.
    }
    Grow(data, offset + src.size());
    std::memcpy(data.data() + offset, src.data(), src.size());
    Entry& writtenTo = entries.at(found->path);
    writtenTo.lastWrite = Bytes(src.begin(), src.end());
    writtenTo.lastWriteAt = offset;
    writtenTo.hasLastWrite = true;
    entries.at(found->path).modified = ++writeStamp_;
    return core::StorageStatus::kOk;
  }

  [[nodiscard]] core::StorageStatus Sync(core::FileHandle file) noexcept override {
    OpenFile* found = Find(file);
    if (found == nullptr || Refuses(*found) || !Change()) {
      return core::StorageStatus::kFailed;
    }
    ++syncs;
    if (failSyncs) {
      LoseUnsyncedFiles();
      found->failed = true;
      return core::StorageStatus::kFailed;
    }
    found->unsynced = false;
    Entry& entry = entries.at(found->path);
    entry.durable = entry.data;
    entry.hasLastWrite = false;
    entry.lastWrite = Bytes();
    log.push_back("sync " + found->path);
    return core::StorageStatus::kOk;
  }

  [[nodiscard]] std::expected<core::FileInfo, core::StorageStatus> Stat(std::string_view path) noexcept override {
    if (const core::StorageStatus status = Check(path, false); status != core::StorageStatus::kOk) {
      return std::unexpected(status);
    }
    if (!failStatOf.empty() && path == failStatOf) {
      return std::unexpected(core::StorageStatus::kFailed);
    }
    const auto found = entries.find(std::string(path));
    if (found == entries.end()) {
      return std::unexpected(core::StorageStatus::kNotFound);
    }
    return core::FileInfo{.size = static_cast<std::uint32_t>(found->second.data.size()),
                          .isDirectory = found->second.isDirectory,
                          .modified = found->second.modified};
  }

  [[nodiscard]] core::StorageStatus Remove(std::string_view path) noexcept override {
    if (const core::StorageStatus status = Check(path, true); status != core::StorageStatus::kOk) {
      return status;
    }
    const std::string name(path);
    const auto found = entries.find(name);
    if (found == entries.end()) {
      return core::StorageStatus::kNotFound;
    }
    if (failRemoves || name == "/" || IsOpen(name) || (found->second.isDirectory && HasChildren(name))) {
      return core::StorageStatus::kFailed;
    }
    entries.erase(found);
    log.push_back("remove " + name);
    return core::StorageStatus::kOk;
  }

  [[nodiscard]] core::StorageStatus Rename(std::string_view from, std::string_view to) noexcept override {
    if (const core::StorageStatus status = Check(from, true); status != core::StorageStatus::kOk) {
      return status;
    }
    if (!core::IsStoragePath(to)) {
      return core::StorageStatus::kBadPath;
    }
    const std::string oldName(from);
    const std::string newName(to);
    const auto found = entries.find(oldName);
    if (found == entries.end() || !HasParent(newName)) {
      return core::StorageStatus::kNotFound;
    }
    if (entries.contains(newName)) {
      return core::StorageStatus::kExists;
    }
    if (failRenames || IsOpen(oldName) || found->second.isDirectory) {
      return core::StorageStatus::kFailed;  // This fake cannot rename directories.
    }
    entries[newName] = std::move(found->second);
    entries.erase(oldName);
    log.push_back("rename " + oldName + " " + newName);
    return core::StorageStatus::kOk;
  }

  [[nodiscard]] core::StorageStatus MakeDirectory(std::string_view path) noexcept override {
    if (const core::StorageStatus status = Check(path, true); status != core::StorageStatus::kOk) {
      return status;
    }
    const std::string name(path);
    if (entries.contains(name)) {
      return core::StorageStatus::kExists;
    }
    if (name == refusedDirectory) {
      return refusedDirectoryStatus;
    }
    if (!HasParent(name)) {
      return core::StorageStatus::kNotFound;
    }
    entries[name] = Directory();
    return core::StorageStatus::kOk;
  }

  [[nodiscard]] std::expected<core::DirectoryHandle, core::StorageStatus> OpenDirectory(
      std::string_view path) noexcept override {
    if (const core::StorageStatus status = Check(path, false); status != core::StorageStatus::kOk) {
      return std::unexpected(status);
    }
    const std::string name(path);
    const auto found = entries.find(name);
    if (found == entries.end() || !found->second.isDirectory) {
      return std::unexpected(core::StorageStatus::kNotFound);
    }
    const auto place = std::ranges::find_if(listed_, [](const Listing& l) { return !l.inUse; });
    if (place == listed_.end() || OpenCount() + ListedCount() >= static_cast<int>(kMaxOpen)) {
      return std::unexpected(core::StorageStatus::kTooManyOpen);
    }
    if (failListing) {
      return std::unexpected(core::StorageStatus::kFailed);
    }
    // The directory's current names, in order.
    *place = Listing{.inUse = true, .lost = false, .path = name, .names = {}, .next = 0};
    const std::string prefix = name == "/" ? name : name + "/";
    for (const auto& [itemPath, entry] : entries) {
      if (itemPath.size() > prefix.size() && itemPath.starts_with(prefix) &&
          itemPath.find('/', prefix.size()) == std::string::npos) {
        place->names.push_back(itemPath.substr(prefix.size()));
      }
    }
    if (listBackwards) {
      std::reverse(place->names.begin(), place->names.end());
    }
    ++directoryOpens;
    return static_cast<core::DirectoryHandle>(place - listed_.begin());
  }

  [[nodiscard]] core::StorageStatus NextInDirectory(core::DirectoryHandle directory, std::span<char> name,
                                                    std::size_t& length, core::FileInfo& info) noexcept override {
    length = 0;
    if (directory < 0 || static_cast<std::size_t>(directory) >= listed_.size() ||
        !listed_[static_cast<std::size_t>(directory)].inUse || listed_[static_cast<std::size_t>(directory)].lost ||
        !powered) {
      return core::StorageStatus::kFailed;
    }
    Listing& listing = listed_[static_cast<std::size_t>(directory)];
    if (failListingAfter == 0) {
      return core::StorageStatus::kFailed;
    }
    if (failListingAfter > 0) {
      --failListingAfter;
    }
    while (listing.next < listing.names.size()) {
      const std::string& itemName = listing.names[listing.next++];
      const auto found = entries.find((listing.path == "/" ? "" : listing.path) + "/" + itemName);
      if (found == entries.end() || itemName.size() > name.size()) {
        continue;  // The entry is gone, or its name is too long for the caller.
      }
      std::memcpy(name.data(), itemName.data(), itemName.size());
      length = itemName.size();
      info.isDirectory = found->second.isDirectory;
      info.size = static_cast<std::uint32_t>(found->second.data.size());
      info.modified = found->second.modified;
      return core::StorageStatus::kOk;
    }
    return core::StorageStatus::kOk;
  }

  void CloseDirectory(core::DirectoryHandle directory) noexcept override {
    if (directory >= 0 && static_cast<std::size_t>(directory) < listed_.size() &&
        listed_[static_cast<std::size_t>(directory)].inUse) {
      listed_[static_cast<std::size_t>(directory)] = Listing{};
      ++directoryCloses;
    }
  }

  // ---- State for the tests ----

  bool present = true;  // There is a card.
  bool started = false;
  bool powered = true;
  // The number of changes that succeed before the power fails at the next one.
  // A change is a write, a sync, a new directory, or a file created, removed,
  // or renamed. -1: the power does not fail.
  int changesUntilPowerOff = -1;
  int changes = 0;  // Changes made so far.
  // The unsynced writes that a file keeps after a loss of power. If the power
  // fails during a write, `tornBytes` is the number of that write's first bytes
  // that reach the file, and `tornSpoilsSectors` is whether the rest of each
  // sector that it touches then holds kRubbish.
  Unsynced unsynced = Unsynced::kLost;
  std::size_t tornBytes = 0;
  bool tornSpoilsSectors = false;

  bool failReads = false;
  // The number of reads that succeed before the next `failReadCount` reads
  // fail. -1: none fails. After those failures, both return to their initial
  // values. `readsFailed` counts the failures.
  int failReadAfter = -1;
  int failReadCount = 1;
  int readsFailed = 0;
  // An offset in every file at which a read inverts every bit of the byte that
  // it returns, and still reports success. The file keeps its byte. This
  // represents a card that returns wrong bytes without an error. Empty: reads
  // are correct. `readsSpoiled` counts the reads affected.
  std::optional<std::uint32_t> spoiledByte;
  int readsSpoiled = 0;
  // The number of writes that succeed before the next write fails and writes
  // nothing. -1: none fails. `writesFailed` counts the failures.
  int failWriteAfter = -1;
  int writesFailed = 0;
  core::StorageStatus failWrites = core::StorageStatus::kOk;   // The status of every write, if not kOk.
  core::StorageStatus failCreates = core::StorageStatus::kOk;  // The status of creating any file, if not kOk.
  // A directory that the card fails to create, whether or not its parent
  // exists, and the status that it reports. Empty: none.
  std::string refusedDirectory;
  core::StorageStatus refusedDirectoryStatus = core::StorageStatus::kFailed;
  std::string failStatOf;  // Stat() fails for this path.
  bool failSyncs = false;
  bool failSize = false;
  bool failRemoves = false;
  bool failRenames = false;
  bool failListing = false;  // No directory can be listed.
  // Two faults for the storage check to detect: a file that is open for writing
  // can be opened again, and the card allows this many more open files than the
  // interface does, at most 2.
  bool sharesWriters = false;
  int moreOpen = 0;
  int failListingAfter = -1;  // The entries that a listing returns before it fails. -1: none fails.
  // Whether a listing returns its names in reverse order. A real card returns
  // them in the order of its directory entries, which can be any order.
  bool listBackwards = false;

  int opens = 0;
  int closes = 0;
  int directoryOpens = 0;
  int directoryCloses = 0;
  int refused = 0;  // Reads, writes, and syncs refused because of an earlier failure of the same open file.
  int writes = 0;
  int syncs = 0;
  // Includes attempts to open a missing file.
  std::function<void(std::string_view, core::OpenMode)> onOpen;
  // Called for each read, for example to advance the test's clock.
  std::function<void(const ReadCall&)> onRead;
  std::vector<ReadCall> reads;
  std::vector<ReadCall> written;  // Every write requested.
  std::vector<std::string> log;   // The successful syncs, removes, and renames, in order.
  std::map<std::string, Entry> entries;

 private:
  struct OpenFile {
    bool inUse = false;
    bool writable = false;
    bool unsynced = false;  // A caller created or wrote it since its last sync.
    bool failed = false;    // A write or a sync of it has failed.
    bool lost = false;      // It was unsynced when a write or a sync of any file failed.
    std::string path;
  };

  // A directory being listed: the names that it held when the listing began,
  // and the index of the next one.
  struct Listing {
    bool inUse = false;
    bool lost = false;  // It was open when a write or a sync failed.
    std::string path;
    std::vector<std::string> names;
    std::size_t next = 0;
  };

  // Returns kOk if a call can proceed. `changing` is true if the call changes
  // what the card stores, which is when the power may fail.
  core::StorageStatus Check(std::string_view path, bool changing) {
    if (!started || !powered) {
      return powered ? core::StorageStatus::kAbsent : core::StorageStatus::kFailed;
    }
    if (!core::IsStoragePath(path)) {
      return core::StorageStatus::kBadPath;
    }
    if (changing && !Change()) {
      return core::StorageStatus::kFailed;
    }
    return core::StorageStatus::kOk;
  }

  // Makes a file's bytes at least `size` long, in a new allocation and never in
  // the spare capacity of the old one. libFuzzer has its own copy of this
  // vector's code, built without AddressSanitizer. AddressSanitizer would
  // report the bytes that this copy adds within spare capacity as past the end.
  static void Grow(Bytes& data, std::size_t size) {
    if (data.size() < size) {
      Bytes grown(size);
      std::ranges::copy(data, grown.begin());
      data = std::move(grown);
    }
  }

  // Applies the part of a write that reaches the file before the power fails.
  void Tear(Bytes& data, std::uint32_t offset, std::span<const std::uint8_t> src) const {
    if (offset > data.size() || (tornBytes == 0 && !tornSpoilsSectors)) {
      return;
    }
    const std::size_t arrived = std::min(tornBytes, src.size());
    Grow(data, offset + (tornSpoilsSectors ? src.size() : arrived));
    if (tornSpoilsSectors) {
      const std::size_t from = offset - (offset % kSectorBytes);
      const std::size_t to =
          std::min(data.size(), ((offset + src.size() + kSectorBytes - 1) / kSectorBytes) * kSectorBytes);
      std::fill(data.begin() + static_cast<std::ptrdiff_t>(from), data.begin() + static_cast<std::ptrdiff_t>(to),
                kRubbish);
    }
    std::copy(src.begin(), src.begin() + static_cast<std::ptrdiff_t>(arrived),
              data.begin() + static_cast<std::ptrdiff_t>(offset));
  }

  // Counts a change. Returns false if the power fails or is off.
  bool Change() {
    if (!powered) {
      return false;
    }
    if (changesUntilPowerOff == 0) {
      PowerOff();
      return false;
    }
    if (changesUntilPowerOff > 0) {
      --changesUntilPowerOff;
    }
    ++changes;
    return true;
  }

  // Returns whether an earlier failure makes this open file refuse the call.
  // Counts the refusals, except the first one after another file's failure,
  // which the caller could not know about.
  bool Refuses(OpenFile& file) {
    refused += file.failed ? 1 : 0;
    file.failed = file.failed || file.lost;
    return file.failed;
  }

  // Marks the files and the listings that fail after the card rejects a write
  // or a sync. A device then mounts the card again, which ends every listing
  // and every open file with unsynced writes.
  void LoseUnsyncedFiles() {
    for (OpenFile& file : open_) {
      file.lost = file.lost || (file.inUse && file.unsynced);
    }
    for (Listing& listing : listed_) {
      listing.lost = listing.inUse;
    }
  }

  OpenFile* Find(core::FileHandle file) {
    if (file < 0 || static_cast<std::size_t>(file) >= open_.size() || !open_[static_cast<std::size_t>(file)].inUse) {
      return nullptr;
    }
    return &open_[static_cast<std::size_t>(file)];
  }
  bool IsOpen(const std::string& path) const {
    return std::ranges::any_of(open_, [&](const OpenFile& f) { return f.inUse && f.path == path; });
  }
  bool IsOpenForWriting(const std::string& path) const {
    return std::ranges::any_of(open_, [&](const OpenFile& f) { return f.inUse && f.writable && f.path == path; });
  }
  bool HasParent(const std::string& path) const {
    const std::size_t slash = path.rfind('/');
    const std::string parent = slash == 0 ? "/" : path.substr(0, slash);
    const auto found = entries.find(parent);
    return found != entries.end() && found->second.isDirectory;
  }
  bool HasChildren(const std::string& path) const {
    const std::string prefix = path + "/";
    return std::ranges::any_of(entries, [&](const auto& item) { return item.first.starts_with(prefix); });
  }

  // The files that a device allows, and the two more that `moreOpen` can allow.
  std::vector<OpenFile> open_ = std::vector<OpenFile>(kMaxOpen + 2);
  std::vector<Listing> listed_ = std::vector<Listing>(kMaxListed);
  std::uint32_t writeStamp_ = 0;  // The last write's Entry::modified.
};

}  // namespace bn::test

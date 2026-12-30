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

// Storage that keeps its files in memory, records the calls made to it, can be
// made to fail, and can lose its power.
//
// Losing power is what the storage layer's promises are about, so this class
// models it the hard way: what a caller wrote to a file since the file was last
// synced is gone, as on a card that had not yet stored it. A file that was
// never synced is left empty. Changes to names (creating, removing, renaming)
// take effect at once and survive.
//
// A card may behave differently, because it may store the data it receives in
// any order until the caller syncs, and a test can request that behavior
// (`unsynced`). All of what was written and not synced may survive. Or only
// what was written over bytes that the file already had may survive, with the
// file no longer than it was. Or, of that, only what the last write put there
// may survive.
// And the write during which the power fails may be cut short (`tornBytes`,
// `tornSpoilsSectors`): some of its first bytes are written, and the rest of
// every 512-byte sector that it was writing to is left as garbage. A card
// writes whole sectors, so nothing in a half-written sector can be relied on.
//
// Once a write or a sync of an open file has failed, every later call through
// the same handle fails too, until the file is closed and opened again. If it
// failed for any reason but a full card, so does every other open file that was
// created or written since its last sync, and every listing. That is the most
// that core::Storage allows, and what a device does.
class FakeStorage final : public core::Storage {
 public:
  using Bytes = std::vector<std::uint8_t>;

  struct Entry {
    bool isDirectory = false;
    Bytes data;     // What a read sees.
    Bytes durable;  // What would be left after a loss of power.
    // When it was last written: a count of the writes to every file, so
    // each write is later than the one before.
    std::uint32_t modified = 0;
    // The last write made to it since it was synced, if there has been one.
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
    std::string path;  // Of the file read or written.
  };

  FakeStorage() { entries["/"] = Directory(); }

  bool blocked = false;
  bool Blocked() const noexcept override { return blocked; }

  // ---- For tests to set things up and look at them ----

  // Stores a file at `path`, already synced, and creates the directories above
  // it.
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

  // What a loss of power leaves of what was written to a file since it was
  // last synced.
  enum class Unsynced : std::uint8_t {
    kLost,      // None of it: the file is as it was when last synced.
    kKept,      // All of it, with the file at the length it had reached.
    kInPlace,   // What was written over bytes the file had when last synced; the file keeps its length from then.
    kLastOnly,  // Of that, only what the last write put there.
  };

  // What a sector holds if the power fails while it is being written.
  static constexpr std::uint8_t kRubbish = 0xDB;
  static constexpr std::size_t kSectorBytes = 512;

  // The power fails: the storage forgets every open file, loses or keeps
  // unsynced writes as `unsynced` specifies, and nothing works until PowerOn().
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

  // Someone takes the card out: the card loses its power, as in PowerOff(),
  // and then there is no card (kAbsent).
  void TakeOut() {
    PowerOff();
    PowerOn();
    present = false;
    started = false;
  }
  // Someone puts the card back. As with a real card, nothing works until
  // Start() has found it again.
  void PutBack() { present = true; }

  // ---- The interface ----

  [[nodiscard]] core::StorageStatus Start() noexcept override {
    started = present && powered;
    return started ? core::StorageStatus::kOk : core::StorageStatus::kAbsent;
  }

  [[nodiscard]] std::expected<core::FileHandle, core::StorageStatus> Open(std::string_view path,
                                                                          core::OpenMode mode) noexcept override {
    const bool create = mode == core::OpenMode::kCreate;
    if (const core::StorageStatus status = Check(path, create); status != core::StorageStatus::kOk) {
      return std::unexpected(status);
    }
    if (create && failCreates != core::StorageStatus::kOk) {
      return std::unexpected(failCreates);
    }
    const std::string name(path);
    const auto found = entries.find(name);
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
      return std::unexpected(core::StorageStatus::kFailed);  // One writer or any number of readers, as on a card.
    }
    const auto place = std::find_if(open_.begin(), open_.end(), [](const OpenFile& f) { return !f.inUse; });
    if (place == open_.end() || OpenCount() + ListedCount() >= static_cast<int>(kMaxOpen) + moreOpen) {
      return std::unexpected(core::StorageStatus::kTooManyOpen);
    }
    if (create) {
      // Emptying a file is itself durable only once synced: until then, a loss
      // of power leaves the old contents.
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
      Tear(entries.at(found->path).data, offset, src);  // The power fails in this write: Tear() writes its first bytes.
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
      return core::StorageStatus::kFailed;  // No gaps.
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
      return core::StorageStatus::kFailed;  // (Renaming directories is not modeled.)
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
    const auto place = std::find_if(listed_.begin(), listed_.end(), [](const Listing& l) { return !l.inUse; });
    if (place == listed_.end() || OpenCount() + ListedCount() >= static_cast<int>(kMaxOpen)) {
      return std::unexpected(core::StorageStatus::kTooManyOpen);
    }
    if (failListing) {
      return std::unexpected(core::StorageStatus::kFailed);
    }
    // What it holds now, in name order.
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
        continue;  // Removed since the listing began, or too long for the caller.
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

  // ---- What tests set and read ----

  bool present = true;  // There is a card.
  bool started = false;
  bool powered = true;
  // After this many more changes (a write, a sync, a file created, removed or
  // renamed, a directory made), the power fails before the next change takes
  // effect. -1: never.
  int changesUntilPowerOff = -1;
  int changes = 0;  // Changes made so far.
  // What that loss of power leaves of unsynced writes. If it happens during a
  // write, how many of that write's first bytes reach the file before it, and
  // whether the rest of every sector that the write would have touched is left
  // holding kRubbish.
  Unsynced unsynced = Unsynced::kLost;
  std::size_t tornBytes = 0;
  bool tornSpoilsSectors = false;

  bool failReads = false;
  // This many more reads succeed, and then the next `failReadCount` reads
  // fail. -1: none fails. Once they have failed, both are as they began.
  // `readsFailed` counts the reads that failed this way.
  int failReadAfter = -1;
  int failReadCount = 1;
  int readsFailed = 0;
  // A read that covers this offset of any file returns the byte there with
  // every bit inverted, and reports success, while the file keeps the byte:
  // a card can return wrong bytes without reporting an error. Empty: no read
  // does. `readsSpoiled` counts the reads that did.
  std::optional<std::uint32_t> spoiledByte;
  int readsSpoiled = 0;
  // This many more writes succeed, and then the next write fails, and writes
  // nothing. -1: none fails. `writesFailed` counts the writes that failed
  // this way.
  int failWriteAfter = -1;
  int writesFailed = 0;
  core::StorageStatus failWrites = core::StorageStatus::kOk;   // What writes report, if not kOk.
  core::StorageStatus failCreates = core::StorageStatus::kOk;  // What creating a file reports, if not kOk.
  // A directory that the card fails to create, as a card that reports an
  // error does, whether or not its parent exists, and the status it reports.
  // Empty: none.
  std::string refusedDirectory;
  core::StorageStatus refusedDirectoryStatus = core::StorageStatus::kFailed;
  std::string failStatOf;  // Stat() fails for this path.
  bool failSyncs = false;
  bool failSize = false;
  bool failRemoves = false;
  bool failRenames = false;
  bool failListing = false;  // No directory can be listed.
  // Two things that no storage should do, for whatever code is there to notice
  // them: a file that is open for writing can be opened again, and this many
  // more files can be open than the interface allows (2 at the most).
  bool sharesWriters = false;
  int moreOpen = 0;
  int failListingAfter = -1;  // A listing returns this many more entries, then fails. -1: never.
  // A listing returns its names in reverse order: a card returns them in the
  // order in which they were written to it, which can be any order.
  bool listBackwards = false;

  int opens = 0;
  int closes = 0;
  int directoryOpens = 0;
  int directoryCloses = 0;
  int refused = 0;  // Reads, writes and syncs refused because an earlier one of the same open file had failed.
  int writes = 0;
  int syncs = 0;
  // A test can advance its clock for particular reads.
  std::function<void(const ReadCall&)> onRead;
  std::vector<ReadCall> reads;
  std::vector<ReadCall> written;  // Every write requested: where, and how much.
  std::vector<std::string> log;   // Syncs, removes and renames that were done, in order.
  std::map<std::string, Entry> entries;

 private:
  struct OpenFile {
    bool inUse = false;
    bool writable = false;
    bool unsynced = false;  // It was created or written since its last sync.
    bool failed = false;    // A write or a sync of it has failed.
    bool lost = false;      // It was unsynced when the card rejected a write, to it or to another file.
    std::string path;
  };

  // A directory being listed: the names it held when the listing began, and how
  // far through them the listing has progressed.
  struct Listing {
    bool inUse = false;
    bool lost = false;  // It was open when the card rejected a write.
    std::string path;
    std::vector<std::string> names;
    std::size_t next = 0;
  };

  // Whether a call can proceed at all. `changing` is true if the call changes
  // what is stored, which is when the power may fail.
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

  // Makes a file's bytes at least `size` long. It grows them into a new
  // allocation, never into the spare capacity of the old one. libFuzzer brings
  // its own copy of this vector's code, built without AddressSanitizer, and
  // AddressSanitizer treats bytes that this copy adds within the spare capacity
  // as bytes past the end.
  static void Grow(Bytes& data, std::size_t size) {
    if (data.size() < size) {
      Bytes grown(size);
      std::copy(data.begin(), data.end(), grown.begin());
      data = std::move(grown);
    }
  }

  // What a write that a power failure cuts short does to a file first.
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

  // Counts a change; returns false if the power failed instead.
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

  // Whether an earlier failure has finished this open file. Counts the refusal,
  // but not the first one after the failure of another file, which the caller
  // cannot know about until then.
  bool Refuses(OpenFile& file) {
    refused += file.failed ? 1 : 0;
    file.failed = file.failed || file.lost;
    return file.failed;
  }

  // The card rejected a write: a device mounts it again, and every file that the
  // card may not hold all of fails from then on, as does every listing.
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
    return std::any_of(open_.begin(), open_.end(), [&](const OpenFile& f) { return f.inUse && f.path == path; });
  }
  bool IsOpenForWriting(const std::string& path) const {
    return std::any_of(open_.begin(), open_.end(),
                       [&](const OpenFile& f) { return f.inUse && f.writable && f.path == path; });
  }
  bool HasParent(const std::string& path) const {
    const std::size_t slash = path.rfind('/');
    const std::string parent = slash == 0 ? "/" : path.substr(0, slash);
    const auto found = entries.find(parent);
    return found != entries.end() && found->second.isDirectory;
  }
  bool HasChildren(const std::string& path) const {
    const std::string prefix = path + "/";
    return std::any_of(entries.begin(), entries.end(),
                       [&](const auto& item) { return item.first.starts_with(prefix); });
  }

  // As many as a device allows, plus the two more that `moreOpen` can allow.
  std::vector<OpenFile> open_ = std::vector<OpenFile>(kMaxOpen + 2);
  std::vector<Listing> listed_ = std::vector<Listing>(kMaxListed);
  std::uint32_t writeStamp_ = 0;  // The last write's Entry::modified.
};

}  // namespace bn::test

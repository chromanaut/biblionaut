#include "checks/storage_check.h"

#include <algorithm>
#include <array>
#include <expected>
#include <new>
#include <span>
#include <string_view>
#include <utility>

#include "added.h"
#include "checks/setup.h"
#include "core/metrics.h"
#include "core/trace.h"
#include "reader/app.h"
#include "reader/trace_ids.h"

namespace bn::checks {

namespace {

using core::StorageStatus;

// 1 if the last check of storage passed, 0 if it failed.
core::Gauge storageCheck{"storage_check"};

constexpr std::string_view kDirectory = "/biblionaut-check";
constexpr std::string_view kDataFile = "/biblionaut-check/data.bin";
constexpr std::string_view kReplacedFile = "/biblionaut-check/settings";

constexpr std::size_t kFileBytes = StorageCheck::kBlockBytes * StorageCheck::kBlocks;

// The files that the check holds open together: the data file, and as
// many more as storage has room for, each created for the purpose. Their
// names differ in the last character.
constexpr std::string_view kOneOfMany = "/biblionaut-check/open-0";
constexpr std::size_t kMadeToBeOpen = core::Storage::kMaxOpen - 1;

// What the check removes last, in order: the directory once it is empty.
constexpr std::array<std::string_view, 3> kRemovedLast = {kDataFile, kReplacedFile, kDirectory};

using OneOfManyPath = std::array<char, kOneOfMany.size()>;

std::string_view OneOfMany(std::size_t number, OneOfManyPath& path) noexcept {
  std::copy(kOneOfMany.begin(), kOneOfMany.end(), path.begin());
  path.back() = static_cast<char>('0' + number);
  return {path.data(), path.size()};
}

constexpr std::uint8_t kFirstFill = 0xA1;
constexpr std::size_t kFirstLength = 100;
constexpr std::uint8_t kSecondFill = 0xB2;
constexpr std::size_t kSecondLength = 300;

// The byte the data file holds at `offset`: different from its neighbors
// and from the byte a block further on, so that data that lands in the
// wrong place shows up.
constexpr std::uint8_t ByteAt(std::size_t offset) noexcept {
  return static_cast<std::uint8_t>((static_cast<std::uint32_t>(offset) * 2654435761U) >> 24U);
}

// What the overwritten block holds afterward: every bit of what it held
// before, inverted.
constexpr std::uint8_t kChangedBits = 0xFF;

// What the check combines every byte of a block with: nothing, except for
// the block that it overwrote.
constexpr std::uint8_t BitsOfBlock(std::size_t block) noexcept {
  return block == StorageCheck::kChangedBlock ? kChangedBits : std::uint8_t{0};
}

bool HoldsFileFrom(std::span<const std::uint8_t> bytes, std::size_t offset, std::uint8_t bits = 0) noexcept {
  for (std::size_t i = 0; i < bytes.size(); ++i) {
    if (bytes[i] != static_cast<std::uint8_t>(ByteAt(offset + i) ^ bits)) {
      return false;
    }
  }
  return true;
}

// The blocks the check reads back after it changes the file: the
// overwritten block, the blocks on either side of it, and the block
// appended at the end.
constexpr std::array<std::size_t, 4> kReadBack = {StorageCheck::kChangedBlock - 1, StorageCheck::kChangedBlock,
                                                  StorageCheck::kChangedBlock + 1, StorageCheck::kBlocks};

// Where the n-th scattered read begins: all over the file, off the block
// boundaries, in no particular order.
constexpr std::size_t ScatteredOffset(std::size_t n) noexcept {
  return ((n * 104729U) + 12345U) % (kFileBytes - StorageCheck::kScatteredBytes);
}

}  // namespace

StorageCheck::StorageCheck(core::Storage& storage) noexcept
    : storage_(storage), file_(fileBuffer_), replacement_(storage, replacementBuffer_) {}

void StorageCheck::Begin() noexcept {
  if (state_ == State::kRunning) {
    return;
  }
  state_ = State::kRunning;
  failedStep_ = Step::kNone;
  failedStatus_ = StorageStatus::kOk;
  beganTrace_ = BN_TRACE_NOW();
  MoveTo(Step::kMakeDirectory);
}

void StorageCheck::Tick() noexcept {
  if (state_ != State::kRunning) {
    return;
  }
  switch (step_) {
    case Step::kNone:
      break;
    case Step::kMakeDirectory: {
      // A run that was cut short may have left the directory behind,
      // which is not a failure.
      const StorageStatus status = storage_.MakeDirectory(kDirectory);
      if (status != StorageStatus::kOk && status != StorageStatus::kExists) {
        Fail(status);
        return;
      }
      MoveTo(Step::kCreateFile);
      break;
    }
    case Step::kCreateFile: {
      const StorageStatus status = file_.Open(storage_, kDataFile, core::OpenMode::kCreate);
      if (status != StorageStatus::kOk) {
        Fail(status);
        return;
      }
      MoveTo(Step::kWrite);
      break;
    }
    case Step::kWrite:
      WriteBlock();
      break;
    case Step::kSync:
      if (!file_.Sync()) {
        Fail(file_.LastStatus());
        return;
      }
      file_.Close();
      MoveTo(Step::kReopen);
      break;
    case Step::kReopen: {
      const StorageStatus status = file_.Open(storage_, kDataFile, core::OpenMode::kRead);
      if (status != StorageStatus::kOk || file_.Size() != kFileBytes) {
        Fail(status);
        return;
      }
      MoveTo(Step::kRead);
      break;
    }
    case Step::kRead:
      ReadBlock();
      break;
    case Step::kReadScattered:
      ReadScattered();
      break;
    case Step::kUpdate:
      Update();
      break;
    case Step::kAppend:
      Append();
      break;
    case Step::kReadUpdated:
      ReadUpdated();
      break;
    case Step::kOpenMany:
      OpenMany();
      break;
    case Step::kReplace:
      Replace(kFirstFill, kFirstLength);
      break;
    case Step::kReplaceAgain:
      Replace(kSecondFill, kSecondLength);
      break;
    case Step::kReadReplaced:
      ReadReplaced();
      break;
    case Step::kRecover:
      // The check removes the file next, so the result does not matter.
      (void)core::RecoverReplacement(storage_, kReplacedFile);
      MoveTo(Step::kCleanUp);
      break;
    case Step::kCleanUp:
      CleanUp();
      break;
  }
}

void StorageCheck::WriteBlock() noexcept {
  const std::size_t offset = count_ * kBlockBytes;
  for (std::size_t i = 0; i < data_.size(); ++i) {
    data_[i] = ByteAt(offset + i);
  }
  if (!file_.Write(data_)) {
    Fail(file_.LastStatus());
    return;
  }
  ++count_;
  if (count_ == kBlocks) {
    MoveTo(Step::kSync);
  }
}

void StorageCheck::ReadBlock() noexcept {
  const std::size_t offset = count_ * kBlockBytes;
  data_.fill(0);
  if (!file_.ReadExactly(data_)) {
    Fail(file_.LastStatus());
    return;
  }
  if (!HoldsFileFrom(data_, offset)) {
    Fail(StorageStatus::kOk);
    return;
  }
  ++count_;
  if (count_ == kBlocks) {
    MoveTo(Step::kReadScattered);
  }
}

void StorageCheck::ReadScattered() noexcept {
  const std::size_t offset = ScatteredOffset(count_);
  const std::span<std::uint8_t> piece = std::span(data_).first(kScatteredBytes);
  std::fill(piece.begin(), piece.end(), std::uint8_t{0});
  if (!file_.ReadAt(static_cast<std::uint32_t>(offset), piece)) {
    Fail(file_.LastStatus());
    return;
  }
  if (!HoldsFileFrom(piece, offset)) {
    Fail(StorageStatus::kOk);
    return;
  }
  ++count_;
  if (count_ == kScatteredReads) {
    file_.Close();
    MoveTo(Step::kUpdate);
  }
}

void StorageCheck::Update() noexcept {
  const StorageStatus status = file_.Open(storage_, kDataFile, core::OpenMode::kUpdate);
  if (status != StorageStatus::kOk || file_.Size() != kFileBytes) {
    Fail(status);  // kOk: it opened, but its length is not the length the check wrote.
    return;
  }
  // A file that is open to be written cannot be opened again.
  const std::expected<core::FileHandle, StorageStatus> second = storage_.Open(kDataFile, core::OpenMode::kRead);
  if (second) {
    storage_.Close(*second);
    Fail(StorageStatus::kOk);
    return;
  }
  if (second.error() != StorageStatus::kFailed) {
    Fail(second.error());
    return;
  }
  // Overwrites one block in the middle.
  const std::size_t offset = kChangedBlock * kBlockBytes;
  for (std::size_t i = 0; i < data_.size(); ++i) {
    data_[i] = static_cast<std::uint8_t>(ByteAt(offset + i) ^ kChangedBits);
  }
  if (!file_.Seek(static_cast<std::uint32_t>(offset)) || !file_.Write(data_)) {
    Fail(file_.LastStatus());
    return;
  }
  MoveTo(Step::kAppend);
}

void StorageCheck::Append() noexcept {
  for (std::size_t i = 0; i < data_.size(); ++i) {
    data_[i] = ByteAt(kFileBytes + i);
  }
  if (!file_.Seek(static_cast<std::uint32_t>(kFileBytes)) || !file_.Write(data_) || !file_.Sync()) {
    Fail(file_.LastStatus());
    return;
  }
  file_.Close();
  MoveTo(Step::kReadUpdated);
}

void StorageCheck::ReadUpdated() noexcept {
  if (count_ == 0) {
    const StorageStatus status = file_.Open(storage_, kDataFile, core::OpenMode::kRead);
    if (status != StorageStatus::kOk || file_.Size() != kFileBytes + kBlockBytes) {
      Fail(status);
      return;
    }
  }
  const std::size_t block = kReadBack[count_];
  const std::size_t offset = block * kBlockBytes;
  data_.fill(0);
  if (!file_.ReadAt(static_cast<std::uint32_t>(offset), data_)) {
    Fail(file_.LastStatus());
    return;
  }
  if (!HoldsFileFrom(data_, offset, BitsOfBlock(block))) {
    Fail(StorageStatus::kOk);
    return;
  }
  ++count_;
  if (count_ == kReadBack.size()) {
    file_.Close();
    MoveTo(Step::kOpenMany);
  }
}

void StorageCheck::OpenMany() noexcept {
  if (count_ == 0) {
    many_.fill(core::kNoFile);
  }
  if (count_ < kMadeToBeOpen) {
    // Creates one more file, and keeps it open.
    OneOfManyPath path{};
    const std::expected<core::FileHandle, StorageStatus> made =
        storage_.Open(OneOfMany(count_, path), core::OpenMode::kCreate);
    many_[count_] = made.value_or(core::kNoFile);
    if (!made) {
      Fail(made.error());
      return;
    }
    ++count_;
    return;
  }
  // Fills the last slot, and then opens one more file than there is room
  // for.
  const std::expected<core::FileHandle, StorageStatus> last = storage_.Open(kDataFile, core::OpenMode::kRead);
  many_.back() = last.value_or(core::kNoFile);
  if (!last) {
    Fail(last.error());
    return;
  }
  const std::expected<core::FileHandle, StorageStatus> extra = storage_.Open(kReplacedFile, core::OpenMode::kCreate);
  if (extra) {
    storage_.Close(*extra);
    Fail(StorageStatus::kOk);
    return;
  }
  if (extra.error() != StorageStatus::kTooManyOpen) {
    Fail(extra.error());
    return;
  }
  CloseMany();
  MoveTo(Step::kReplace);
}

void StorageCheck::CloseMany() noexcept {
  for (core::FileHandle& file : many_) {
    if (file != core::kNoFile) {
      storage_.Close(file);
      file = core::kNoFile;
    }
  }
}

void StorageCheck::Replace(std::uint8_t fill, std::size_t length) noexcept {
  const std::span<std::uint8_t> contents = std::span(data_).first(length);
  std::fill(contents.begin(), contents.end(), fill);
  StorageStatus status = replacement_.Begin(kReplacedFile);
  if (status == StorageStatus::kOk && !replacement_.File().Write(contents)) {
    status = replacement_.File().LastStatus();
    replacement_.Abandon();
  }
  if (status == StorageStatus::kOk) {
    status = replacement_.Commit();
  }
  if (status != StorageStatus::kOk) {
    Fail(status);
    return;
  }
  MoveTo(step_ == Step::kReplace ? Step::kReplaceAgain : Step::kReadReplaced);
}

void StorageCheck::ReadReplaced() noexcept {
  // Reads the file the way a file written like that is read: recovery
  // first.
  StorageStatus status = core::RecoverReplacement(storage_, kReplacedFile);
  if (status == StorageStatus::kOk) {
    status = file_.Open(storage_, kReplacedFile, core::OpenMode::kRead);
  }
  if (status != StorageStatus::kOk) {
    Fail(status);
    return;
  }
  const std::span<std::uint8_t> contents = std::span(data_).first(kSecondLength);
  std::fill(contents.begin(), contents.end(), std::uint8_t{0});
  const bool read = file_.Size() == kSecondLength && file_.ReadExactly(contents);
  const StorageStatus readStatus = file_.LastStatus();
  file_.Close();
  if (!read) {
    Fail(readStatus);
    return;
  }
  if (!std::all_of(contents.begin(), contents.end(), [](std::uint8_t byte) { return byte == kSecondFill; })) {
    Fail(StorageStatus::kOk);
    return;
  }
  MoveTo(Step::kCleanUp);
}

void StorageCheck::CleanUp() noexcept {
  OneOfManyPath path{};
  const StorageStatus status =
      storage_.Remove(count_ < kMadeToBeOpen ? OneOfMany(count_, path) : kRemovedLast[count_ - kMadeToBeOpen]);
  if (status != StorageStatus::kOk && !Failed()) {
    Fail(status);
    return;
  }
  if (status == StorageStatus::kAbsent) {
    Finish(false);  // With no card, there is nothing to remove.
    return;
  }
  // After a failure, some of the files may not exist, or the card may reject
  // every request: the check removes what it can.
  ++count_;
  if (count_ == kMadeToBeOpen + kRemovedLast.size()) {
    Finish(!Failed());
  }
}

void StorageCheck::MoveTo(Step step) noexcept {
  step_ = step;
  count_ = 0;
}

void StorageCheck::Finish(bool passed) noexcept {
  state_ = passed ? State::kPassed : State::kFailed;
  step_ = Step::kNone;
  storageCheck.Set(passed ? 1 : 0);
  BN_TRACE_TOP_SPAN_SINCE(reader::kSpanStorageCheck, beganTrace_, passed ? 1 : 0);
}

void StorageCheck::Fail(StorageStatus status) noexcept {
  failedStep_ = step_;
  failedStatus_ = status;
  BN_TRACE_INSTANT(reader::kInstantStorageCheckFailed,
                   (std::uint32_t{std::to_underlying(step_)} * 100U) + std::uint32_t{std::to_underlying(status)});
  file_.Close();
  CloseMany();
  replacement_.Abandon();
  MoveTo(Step::kRecover);
}

const StorageCheck* CheckStorage(reader::App& app) noexcept {
  return Added(app, new (std::nothrow) StorageCheck(app.Device().storage));
}

}  // namespace bn::checks

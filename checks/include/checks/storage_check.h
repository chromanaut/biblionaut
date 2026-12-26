#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include "core/block_file.h"
#include "core/file_replacement.h"
#include "core/storage.h"
#include "reader/device_check.h"

namespace bn::checks {

// Exercises storage, to find out on a device whether the card is reliable
// and how fast it is:
//
//   1. creates its own directory, /biblionaut-check;
//   2. writes a file of 256 KB there, a 4 KB block at a time, and syncs it;
//   3. reads it back from end to end, checking every byte;
//   4. reads sixteen short pieces from places all over it, checking those;
//   5. opens the file again, keeping its contents, to change it: checks
//      that the file cannot then be opened a second time, overwrites one
//      block in the middle and appends one at the end, syncs, and reads
//      back those two blocks and the blocks on either side;
//   6. holds as many files open at once as storage allows, each a different
//      file, and checks that storage rejects one more;
//   7. replaces a small file twice in the safe way (core/file_replacement.h),
//      and checks that it holds the second contents;
//   8. removes everything it created, one file each Tick(), also when it
//      has failed.
//
// It does one small piece of work each Tick(), so that the application
// keeps running around it: the panel refreshes and the buttons work while
// the card is busy. That is itself part of what the check tests, since the
// card and the panel share their wires. So the check also keeps the loop's
// pause before each turn (it leaves DeviceCheck::WorkWaiting() false),
// which leaves time for the panel and the buttons to be used during a run.
// For the same reason, the total time the check takes means little. The
// hardware layer records the time of each read and write of the card in
// the trace.
//
// Used by one task. It is about 9 KB, most of it buffers.
class StorageCheck final : public reader::DeviceCheck {
 public:
  enum class State : std::uint8_t {
    kIdle,  // Never run.
    kRunning,
    kPassed,
    kFailed,
  };

  // What the check is doing, or was doing when it failed. The trace shows
  // these numbers.
  enum class Step : std::uint8_t {
    kNone = 0,
    kMakeDirectory = 1,
    kCreateFile = 2,
    kWrite = 3,
    kSync = 4,
    kReopen = 5,
    kRead = 6,
    kReadScattered = 7,
    kReplace = 8,
    kReplaceAgain = 9,
    kReadReplaced = 10,
    kCleanUp = 11,
    // These four come after kReadScattered: they were added later, and a
    // step keeps its number.
    kUpdate = 12,
    kAppend = 13,
    kReadUpdated = 14,
    kOpenMany = 15,
    // Only after a failure, before kCleanUp: finishes or undoes the
    // replacement that the failure interrupted.
    kRecover = 16,
  };

  static constexpr std::size_t kBlockBytes = 4096;
  static constexpr std::size_t kBlocks = 64;
  static constexpr std::size_t kScatteredReads = 16;
  static constexpr std::size_t kScatteredBytes = 512;
  // The block that the check overwrites once it opens the file to change
  // it.
  static constexpr std::size_t kChangedBlock = 21;

  explicit StorageCheck(core::Storage& storage) noexcept;

  StorageCheck(const StorageCheck&) = delete;
  StorageCheck& operator=(const StorageCheck&) = delete;
  ~StorageCheck() override = default;

  // Starts a run from the beginning, unless one is under way.
  void Begin() noexcept override;

  // Does the next piece of a run, if one is under way.
  void Tick() noexcept override;

  bool Working() const noexcept override { return state_ == State::kRunning; }

  // kRunning until the check has removed what it created, also after a
  // failure.
  State CurrentState() const noexcept { return state_; }
  // After a failure: the step that failed, and the status storage returned,
  // which is kOk if storage did what the check requested but the bytes were
  // wrong.
  Step FailedStep() const noexcept { return failedStep_; }
  core::StorageStatus FailedStatus() const noexcept { return failedStatus_; }

 private:
  void WriteBlock() noexcept;
  void ReadBlock() noexcept;
  void ReadScattered() noexcept;
  void Update() noexcept;
  void Append() noexcept;
  void ReadUpdated() noexcept;
  void OpenMany() noexcept;
  void CloseMany() noexcept;
  void Replace(std::uint8_t fill, std::size_t length) noexcept;
  void ReadReplaced() noexcept;
  void CleanUp() noexcept;
  // Moves on to `step`, starting its count again.
  void MoveTo(Step step) noexcept;
  void Finish(bool passed) noexcept;
  // Records the failure, closes the files, and moves on to removing what the
  // check created.
  void Fail(core::StorageStatus status) noexcept;
  bool Failed() const noexcept { return failedStep_ != Step::kNone; }

  core::Storage& storage_;
  State state_ = State::kIdle;
  Step step_ = Step::kNone;
  std::size_t count_ = 0;  // Blocks or pieces done within the step.
  std::uint32_t beganTrace_ = 0;
  Step failedStep_ = Step::kNone;
  core::StorageStatus failedStatus_ = core::StorageStatus::kOk;
  // The files held open at once in kOpenMany.
  std::array<core::FileHandle, core::Storage::kMaxOpen> many_{};

  // Aligned, and a multiple of four bytes long, so that a device's card
  // driver uses them as they are.
  alignas(4) std::array<std::uint8_t, kBlockBytes> fileBuffer_{};
  alignas(4) std::array<std::uint8_t, kBlockBytes> data_{};
  alignas(4) std::array<std::uint8_t, 512> replacementBuffer_{};
  core::BlockFile file_;
  core::FileReplacement replacement_;
};

}  // namespace bn::checks

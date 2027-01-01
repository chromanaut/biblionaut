#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include "app/device_check.h"
#include "core/block_file.h"
#include "core/file_replacement.h"
#include "core/storage.h"

namespace bn::checks {

// Tests on a device whether the card stores data correctly, and whether storage
// keeps its rules for open files. docs/storage.md (The storage check) describes
// the check and its output.
//
// The check writes, reads, changes, and replaces files in its own directory,
// and opens as many files at once as storage allows. Then it removes
// everything, even after a failure.
//
// Each Tick() does one small piece of work. On the X4 and the X3 the card
// shares its wires with the panel, so a run also shows whether the panel and
// the buttons work while the card is busy. WorkWaiting() returns false, so that
// the loop pauses between turns and leaves time for the panel and the buttons.
// The length of a run therefore says little about the card's speed: read the
// times of its reads and writes in the trace.
//
// Used by one task.
class StorageCheck final : public reader::DeviceCheck {
 public:
  enum class State : std::uint8_t {
    kIdle,  // Never run.
    kRunning,
    kPassed,
    kFailed,
  };

  // The step that the check is doing, or the step that failed. The trace shows
  // these numbers, so never change one. kUpdate to kOpenMany run between
  // kReadScattered and kReplace.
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
    kUpdate = 12,
    kAppend = 13,
    kReadUpdated = 14,
    kOpenMany = 15,
    // Runs only after a failure, before kCleanUp. Finishes or undoes the
    // replacement that the failure interrupted.
    kRecover = 16,
  };

  static constexpr std::size_t kBlockBytes = 4096;
  static constexpr std::size_t kBlocks = 64;
  static constexpr std::size_t kScatteredReads = 16;
  static constexpr std::size_t kScatteredBytes = 512;
  // The block that the check overwrites.
  static constexpr std::size_t kChangedBlock = 21;

  explicit StorageCheck(core::Storage& storage) noexcept;

  StorageCheck(const StorageCheck&) = delete;
  StorageCheck& operator=(const StorageCheck&) = delete;
  ~StorageCheck() override = default;

  // Starts a run, unless one is active.
  void Begin() noexcept override;

  // Does the next piece of the run, if one is active.
  void Tick() noexcept override;

  bool Working() const noexcept override { return state_ == State::kRunning; }

  // kRunning until the check has removed its files, even after a failure.
  State CurrentState() const noexcept { return state_; }
  // The step that failed in the last run, and the status from storage. The
  // status is kOk if storage reported no error but broke a rule or returned
  // wrong data.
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
  // Starts `step` from its first piece.
  void MoveTo(Step step) noexcept;
  void Finish(bool passed) noexcept;
  // Records the failure, closes the files, and continues with kRecover.
  void Fail(core::StorageStatus status) noexcept;
  bool Failed() const noexcept { return failedStep_ != Step::kNone; }

  core::Storage& storage_;
  State state_ = State::kIdle;
  Step step_ = Step::kNone;
  std::size_t count_ = 0;  // The blocks or pieces done within the step.
  std::uint32_t beganTrace_ = 0;
  Step failedStep_ = Step::kNone;
  core::StorageStatus failedStatus_ = core::StorageStatus::kOk;
  // The files that kOpenMany has open.
  std::array<core::FileHandle, core::Storage::kMaxOpen> many_{};

  // Aligned to four bytes, and a multiple of four bytes long, so that a
  // device's card driver can read into them directly.
  alignas(4) std::array<std::uint8_t, kBlockBytes> fileBuffer_{};
  alignas(4) std::array<std::uint8_t, kBlockBytes> data_{};
  alignas(4) std::array<std::uint8_t, 512> replacementBuffer_{};
  core::BlockFile file_;
  core::FileReplacement replacement_;
};

}  // namespace bn::checks

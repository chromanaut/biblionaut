#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include "core/byte_source.h"
#include "core/job.h"
#include "core/job_run.h"
#include "core/trace.h"
#include "core/work_slice.h"
#include "epub/xml.h"
#include "epub/xml_batch.h"
#include "epub/zip.h"

namespace bn::epub {

// Parses the text of one chapter on a worker task, while the application's task
// passes the previous batch of events to the handler (docs/book-importer.md,
// Parsing chapter text on the second core).
//
// Call Start(), and then Prepare() in each turn of the loop. On kReady, call
// Report(). When Report() returns false, or on kReplay, call Stop().
//
// Only the application's task calls these functions, reads storage, and runs
// the handler. While a job runs, only the worker may use the parser, the ZIP
// reader, and the ZIP reader's window.
class XmlJobs {
 public:
  explicit XmlJobs(core::JobExecutor& executor) noexcept : run_(executor, job_) {}
  XmlJobs(const XmlJobs&) = delete;
  XmlJobs& operator=(const XmlJobs&) = delete;
  ~XmlJobs() = default;

  // Prepares to parse `entry`. Call Start() after XmlParser::Begin(), with an
  // entry that ZipEntryReader has just opened, and before the first Step().
  // Returns false, and leaves `entry` as it was, if the parser cannot use
  // CaptureBatch(), or if the entry is not compressed or is too short to gain
  // from a worker. Otherwise, `entry` and `parser` must stay valid until
  // Stop().
  [[nodiscard]] bool Start(ZipEntryReader& entry, XmlParser& parser) noexcept;
  void Stop() noexcept;

  // Prepare() does one part of the work: it reads at most one block from
  // storage, polls the worker once, or provides one batch. It returns:
  //
  //   kMore     if there is more to do. Call it again.
  //   kWaiting  if the worker has not finished.
  //   kReady    if a batch is ready for Report().
  //   kReplay   if it failed. Parse the chapter again from its start, with
  //             XmlParser::Step().
  enum class Next : std::uint8_t { kMore, kWaiting, kReady, kReplay };
  [[nodiscard]] Next Prepare() noexcept;
  bool WillWake() const noexcept { return run_.WillWake(); }
  // Passes the events of the ready batch to `handler`. With `split`, Report()
  // returns after the event that reaches one of these limits. With `deadline`,
  // it returns after an event if the deadline has passed. Call it again for the
  // rest of the batch. Report() returns false after the last event of the
  // document.
  static constexpr std::size_t kDeliveryTags = 8;
  static constexpr std::size_t kDeliveryBytes = 512;
  [[nodiscard]] bool Report(XmlHandler& handler, bool split = false, const core::Deadline* deadline = nullptr) noexcept;
  void Pause() noexcept { pause_ = true; }
  std::uint32_t Offset() const noexcept { return offset_; }

 private:
  static constexpr std::size_t kRefill = 4096;
  static constexpr std::size_t kInput = 20480;
  static constexpr std::size_t kEvents = 4096;
  using Events = std::array<std::uint8_t, kEvents>;
  struct Batch final : core::Job {
    Batch() noexcept : Job(core::TracePart::kEpub) {}
    bool Step() noexcept override;
    XmlParser* parser = nullptr;
    Events* memory = nullptr;
    XmlBatch events;
    XmlParser::Capture result = XmlParser::Capture::kEnd;
  };

  bool NeedsInput() const noexcept;
  void Submit() noexcept;

  ZipEntryReader* entry_ = nullptr;
  core::ByteSource* raw_ = nullptr;
  std::array<std::uint8_t, kInput> input_{};
  core::MemoryByteSource compressed_{{}};
  std::size_t end_ = 0;
  bool eof_ = false;
  std::array<Events, 2> buffers_{};
  unsigned filling_ = 0;
  XmlBatch delivery_;
  bool more_ = false;
  bool pause_ = false;
  std::uint32_t offset_ = 0;
  Batch job_;
  core::JobRun run_;  // The last member, so that its destructor ends the job first.
};

}  // namespace bn::epub

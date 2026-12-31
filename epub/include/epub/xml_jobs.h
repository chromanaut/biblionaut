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

// One document's content pass. Only the loop touches storage or the
// document handler. The worker owns the parser, ZIP reader and its window
// until collection. The loop can deliver the previous batch meanwhile.
class XmlJobs {
 public:
  explicit XmlJobs(core::JobExecutor& executor) noexcept : run_(executor, job_) {}
  XmlJobs(const XmlJobs&) = delete;
  XmlJobs& operator=(const XmlJobs&) = delete;
  ~XmlJobs() = default;

  // Call after Begin on a freshly opened ZIP entry and before the first
  // parser step. All borrowed objects must remain alive until Stop.
  [[nodiscard]] bool Start(ZipEntryReader& entry, XmlParser& parser) noexcept;
  void Stop() noexcept;

  // A visit either fills at most one block, polls once, or supplies one
  // batch for Report. On kReplay, reopen the chapter with the serial parser.
  enum class Next : std::uint8_t { kMore, kWaiting, kReady, kReplay };
  [[nodiscard]] Next Prepare() noexcept;
  bool WillWake() const noexcept { return run_.WillWake(); }
  // Short delivery yields after the event that reaches either limit.
  // Never split an event or change the size of a parser input piece.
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
  core::JobRun run_;  // Destroy first, before the job or any of its memory.
};

}  // namespace bn::epub

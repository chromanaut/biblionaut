// Times the chapter importer with and without the worker on the second core, and
// compares the bundles (docs/book-importer.md, Parsing chapter text on the second
// core). This is a whole firmware (BN_IMPORT_JOB_CHECK). It embeds its books,
// writes each bundle to RAM, and uses no panel or card.
#include <esp_ipc.h>
#include <esp_rom_sys.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <expected>
#include <memory>
#include <new>
#include <span>
#include <string_view>

#include "books/book_importer.h"
#include "books/work_policy.h"
#include "checks/timed_input.h"
#include "core/checksum.h"
#include "core/input.h"
#include "core/job.h"
#include "core/storage.h"
#include "core/work_slice.h"
#include "epub/bundle.h"
#include "epub/memory_budget.h"
#include "hw/platform.h"

namespace {
namespace core = bn::core;
using bn::reader::BookImporter;
using bn::reader::WorkPolicy;
using core::StorageStatus;
using State = BookImporter::State;
using Bytes = std::span<const std::uint8_t>;
// NOLINTBEGIN(portability-no-assembler): the labels of the embedded files.
extern const std::uint8_t kBook[] asm("alice_epub");
extern const std::uint32_t kBookBytes asm("alice_epub_length");
extern const std::uint8_t kKafka[] asm("kafka_epub");
extern const std::uint32_t kKafkaBytes asm("kafka_epub_length");
extern const std::uint8_t kFaust[] asm("faust_epub");
extern const std::uint32_t kFaustBytes asm("faust_epub_length");
// NOLINTEND(portability-no-assembler)

// A card with two files: the embedded EPUB, which is read-only, and the bundle.
// Only the application's task uses it. Every open of a file returns the same handle.
class Files final : public core::Storage {
 public:
  explicit Files(Bytes book) noexcept : book_(book) {}
  StorageStatus Start() noexcept override { return StorageStatus::kOk; }
  std::expected<core::FileHandle, StorageStatus> Open(std::string_view path, core::OpenMode mode) noexcept override {
    if (path == "/book.epub" && mode == core::OpenMode::kRead) {
      return 0;
    }
    if (path != "/book.bundle") {
      return std::unexpected(StorageStatus::kNotFound);
    }
    if (mode == core::OpenMode::kCreate) {
      size_ = 0;
    }
    return 1;
  }
  void Close(core::FileHandle) noexcept override {}
  std::expected<std::uint32_t, StorageStatus> Size(core::FileHandle file) noexcept override {
    return file == 0 ? static_cast<std::uint32_t>(book_.size()) : size_;
  }
  std::expected<std::size_t, StorageStatus> ReadAt(core::FileHandle file, std::uint32_t pos,
                                                   std::span<std::uint8_t> dst) noexcept override {
    const Bytes src = file == 0 ? book_ : Bundle();
    if (pos >= src.size()) {
      return 0;
    }
    const auto take = std::min<std::size_t>(dst.size(), src.size() - pos);
    std::ranges::copy(src.subspan(pos, take), dst.begin());
    return take;
  }
  StorageStatus WriteAt(core::FileHandle file, std::uint32_t pos, Bytes src) noexcept override {
    if (file != 1 || pos > size_ || src.size() > bytes_.size() - pos) {
      return StorageStatus::kNoSpace;
    }
    std::ranges::copy(src, bytes_.begin() + pos);
    size_ = std::max(size_, static_cast<std::uint32_t>(pos + src.size()));
    return StorageStatus::kOk;
  }
  Bytes Bundle() const noexcept { return std::span(bytes_).first(size_); }
  StorageStatus Sync(core::FileHandle) noexcept override { return StorageStatus::kOk; }
  std::expected<core::FileInfo, StorageStatus> Stat(std::string_view) noexcept override {
    return std::unexpected(StorageStatus::kNotFound);
  }
  StorageStatus Remove(std::string_view) noexcept override { return StorageStatus::kFailed; }
  StorageStatus Rename(std::string_view, std::string_view) noexcept override { return StorageStatus::kFailed; }
  StorageStatus MakeDirectory(std::string_view) noexcept override { return StorageStatus::kFailed; }
  std::expected<core::DirectoryHandle, StorageStatus> OpenDirectory(std::string_view) noexcept override {
    return std::unexpected(StorageStatus::kFailed);
  }
  StorageStatus NextInDirectory(core::DirectoryHandle, std::span<char>, std::size_t&,
                                core::FileInfo&) noexcept override {
    return StorageStatus::kFailed;
  }
  void CloseDirectory(core::DirectoryHandle) noexcept override {}

 private:
  Bytes book_;
  std::array<std::uint8_t, 768 * 1024> bytes_{};
  std::uint32_t size_ = 0;
};

struct Sample {
  std::uint32_t now;
  std::uint32_t idle0;
  std::uint32_t idle1;
};

Sample Read() noexcept {
  // FreeRTOS adds to an idle task's counter only when the task stops running. The
  // call makes core 1's idle task stop even in a run that uses only core 0.
  ESP_ERROR_CHECK(esp_ipc_call_blocking(1, [](void*) {}, nullptr));
  return {static_cast<std::uint32_t>(esp_timer_get_time()),
          static_cast<std::uint32_t>(ulTaskGetIdleRunTimeCounterForCore(0)),
          static_cast<std::uint32_t>(ulTaskGetIdleRunTimeCounterForCore(1))};
}

// Counts the jobs that the worker accepts.
class Counter final : public core::JobExecutor {
 public:
  explicit Counter(core::JobExecutor& worker) noexcept : worker_(worker) {}
  bool Submit(core::Job& job) noexcept override {
    if (!worker_.Submit(job)) {
      return false;
    }
    ++accepted;
    return true;
  }
  bool WakesLoop() const noexcept override { return worker_.WakesLoop(); }
  bool Advance() noexcept override { return worker_.Advance(); }
  void Cancel() noexcept override { worker_.Cancel(); }
  unsigned accepted = 0;

 private:
  core::JobExecutor& worker_;
};

struct Result {
  std::size_t size = 0;
  std::uint32_t checksum = 0;
};

// Measures how long a press waits while the importer works. A timer delivers the
// presses. The application's task only collects them, so every run imports the
// same data. `early` is whether a press ends the importer's slice early.
struct InputTrial {
  bn::checks::TimedInput input;
  bool early = false;
  unsigned count = 0;
  unsigned worst = 0;
  unsigned total = 0;

  static void SampleInput(void* context) noexcept {
    auto& trial = *static_cast<InputTrial*>(context);
    (void)trial.input.Sample(static_cast<std::uint64_t>(esp_timer_get_time()));
  }

  bool Arm() noexcept {
    std::array<bn::checks::TimedInput::Step, bn::checks::TimedInput::kCapacity> steps{};
    unsigned delay = 11'000;
    for (auto& step : steps) {
      step = {delay, core::Button::kDown, core::InputEventKind::kPress};
      delay += 23'000;
    }
    return input.Arm(static_cast<std::uint64_t>(esp_timer_get_time()), steps);
  }

  void Collect() noexcept {
    core::InputEvent event{};
    while (input.Next(event)) {
      const auto delay = static_cast<unsigned>(static_cast<std::uint64_t>(esp_timer_get_time()) - event.timeUs);
      worst = std::max(worst, delay);
      total += delay;
      ++count;
    }
  }
};

// Imports the whole book into a new bundle, and logs the times. `jobs` is null for
// an import on one core. With `split`, the importer parses a batch and delivers it
// in separate steps. Returns false if the import fails, if the bundle differs from
// `reference`, or if the worker got no job. An empty `reference` gets this run's
// result. With `trial`, the run also measures presses.
bool Run(Files& files, unsigned round, Counter* jobs, bool split, Result& reference,
         InputTrial* trial = nullptr) noexcept {
  std::unique_ptr<BookImporter> book(new (std::nothrow) BookImporter(files, bn::epub::kBudgetWithPsram));
  if (!book || !book->HasMemory()) {
    return false;
  }
  if (jobs) {
    book->UseJobs(*jobs);
  }
  if (split) {
    book->SplitBatches();
  }
  auto& clock = bn::hw::SystemClock();
  unsigned longest = 0;
  unsigned longestSlice = 0;
  unsigned slices = 0;
  unsigned polls = 0;
  unsigned over = 0;
  const auto finish = [&](bool began, State expected) {
    if (!began) {
      return false;
    }
    bool more = false;
    do {
      // The input trial uses the slices of an import that the reader waits for.
      const auto start = clock.NowUs();
      const auto until = trial ? WorkPolicy::Foreground(start) : WorkPolicy::Background(start);
      const core::Deadline deadline{clock, until, trial && trial->early ? &trial->input : nullptr};
      (void)core::RunSlice(deadline, true, [&] {
        const auto beganUs = clock.NowUs();
        more = book->Step(split && !trial ? &deadline : nullptr);
        const auto elapsed = static_cast<unsigned>(clock.NowUs() - beganUs);
        longest = std::max(longest, elapsed);
        over += elapsed > 2000 ? 1U : 0U;
        return more && !book->WaitingForJob();
      });
      if (trial) {
        trial->Collect();
      }
      ++slices;
      longestSlice = std::max(longestSlice, static_cast<unsigned>(clock.NowUs() - start));
      if (book->JobWillWake()) {
        ++polls;
        bn::hw::WaitForTurn(false);
      }
    } while (more);
    return book->CurrentState() == expected;
  };
  if (!finish(book->OpenBook("/book.epub"), State::kBookOpen)) {
    return false;
  }
  const auto count = book->Package().Spine().size();
  if (!finish(book->BeginBundle("/book.bundle", 0, "jobs"), State::kBookOpen) ||
      !finish(book->BeginAdding("/book.bundle"), State::kAdding)) {
    return false;
  }
  longest = 0;
  longestSlice = 0;
  slices = 0;
  polls = 0;
  over = 0;
  bn::hw::WaitForTurn(false);
  if (trial && !trial->Arm()) {
    return false;
  }
  const Sample start = Read();
  for (std::size_t i = 0; i < count; ++i) {
    if (!finish(book->BeginChapter(i), State::kAdding) || book->Record().state != bn::epub::ChapterState::kWhole) {
      esp_rom_printf("jobs: failed chapter %u state %u %s\n", static_cast<unsigned>(i),
                     static_cast<unsigned>(book->Record().state), book->FailedStatus());
      return false;
    }
  }
  const Sample end = Read();
  book->Close();
  const Result result{files.Bundle().size(), core::Crc32(files.Bundle())};
  if (trial) {
    esp_rom_printf("jobs: input round=%u early=%u us=%u presses=%u total_us=%u max_us=%u late_us=%u crc=%08x\n", round,
                   static_cast<unsigned>(trial->early), end.now - start.now, trial->count, trial->total, trial->worst,
                   trial->input.LateUs(), result.checksum);
    return trial->count == bn::checks::TimedInput::kCapacity && result.size == reference.size &&
           result.checksum == reference.checksum;
  }
  const auto batches = jobs ? jobs->accepted : 0;
  esp_rom_printf("jobs: slices=%u max_slice_us=%u\n", slices, longestSlice);
  esp_rom_printf("jobs: split=%u max_us=%u over_2ms=%u polls=%u\n", static_cast<unsigned>(split), longest, over, polls);
  esp_rom_printf("jobs: import round=%u batches=%u us=%u idle0=%u idle1=%u chapters=%u bytes=%u crc=%08x\n", round,
                 batches, end.now - start.now, end.idle0 - start.idle0, end.idle1 - start.idle1,
                 static_cast<unsigned>(count), static_cast<unsigned>(result.size), result.checksum);
  if (reference.size == 0) {
    reference = result;
  }
  return count > 0 && result.size > 0 && result.size == reference.size && result.checksum == reference.checksum &&
         (jobs == nullptr || batches > 0);
}
bool CompareInput(Files& files, Result& reference) noexcept {
  for (unsigned round = 0; round < 4; ++round) {
    for (unsigned pass = 0; pass < 2; ++pass) {
      auto trial = std::unique_ptr<InputTrial>(new (std::nothrow) InputTrial);
      if (!trial) {
        return false;
      }
      trial->early = (round + pass) % 2 != 0;
      esp_timer_create_args_t args{};
      args.callback = InputTrial::SampleInput;
      args.arg = trial.get();
      args.name = "input trial";
      args.skip_unhandled_events = true;
      esp_timer_handle_t timer = nullptr;
      ESP_ERROR_CHECK(esp_timer_create(&args, &timer));
      ESP_ERROR_CHECK(esp_timer_start_periodic(timer, 1000));
      const bool good = Run(files, round, nullptr, true, reference, trial.get());
      ESP_ERROR_CHECK(esp_timer_stop_blocking(timer, portMAX_DELAY));
      ESP_ERROR_CHECK(esp_timer_delete(timer));
      if (!good) {
        return false;
      }
    }
  }
  return true;
}
}  // namespace

extern "C" void app_main() {
  vTaskDelay(pdMS_TO_TICKS(1500));
  struct SampleBook {
    const char* title;
    Bytes data;
  };
  const std::array books{SampleBook{"Alice", {kBook, kBookBytes}}, SampleBook{"Kafka", {kKafka, kKafkaBytes}},
                         SampleBook{"Faust", {kFaust, kFaustBytes}}};
  auto* worker = bn::hw::SystemJobs(bn::hw::JobUse::kImports);
  bool good = worker != nullptr;
  for (const auto& sample : books) {
    if (!good) {
      break;
    }
    esp_rom_printf("jobs: book=%s\n", sample.title);
    std::unique_ptr<Files> files(new (std::nothrow) Files(sample.data));
    good = files != nullptr;
    Result reference;
    for (unsigned i = 0; i < 4 && good; ++i) {
      // Run each combination of the worker and split batches, and reverse the order
      // in every other round.
      for (unsigned j = 0; j < 4 && good; ++j) {
        Counter jobs(*worker);
        const unsigned mode = i % 2 == 0 ? j : 3 - j;
        good = Run(*files, i, mode >= 2 ? &jobs : nullptr, mode % 2 != 0, reference);
      }
    }
    if (good && std::string_view(sample.title) == "Alice") {
      good = CompareInput(*files, reference);
    }
  }
  esp_rom_printf("jobs: stack_free=%u\n", bn::hw::JobStackFree());
  esp_rom_printf("jobs: %s\n", good ? "passed" : "FAILED");
}

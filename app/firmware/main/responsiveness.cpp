#include "responsiveness.h"

#include <driver/usb_serial_jtag.h>
#include <esp_rom_sys.h>

#include <algorithm>
#include <array>
#include <charconv>
#include <expected>
#include <new>
#include <span>
#include <string>
#include <system_error>

#include "books/card_paths.h"
#include "books/tour_cache.h"
#include "core/log_line.h"
#include "core/metrics.h"
#include "core/start.h"
#include "core/storage.h"
#include "core/trace.h"
#include "hw/platform.h"
#include "hw/refresh_policy.h"
#include "hw/refresh_trials.h"

namespace bn::firmware {
namespace {

using core::StorageStatus;

constexpr std::array<std::string_view, 15> kCases = {"idle",   "forward", "reverse",  "burst",   "switch",
                                                     "reflow", "sleep",   "wake",     "advance", "retreat",
                                                     "rock",   "paced",   "boundary", "cover",   "follow"};

// Returns the number of pages in chapter 2 of the sample book, at the default
// text size and margins. tools/x4-responsiveness.py checks where each page starts.
unsigned TextPages(core::DisplaySize panel) noexcept {
  if (panel.width == 1216 && panel.height == 684) {
    return 4;
  }
  return (panel.width == 960 && panel.height == 540) || (panel.width == 768 && panel.height == 552) ? 6 : 7;
}

std::string_view Turns(std::string_view scenario, unsigned pages) noexcept {
  if (scenario == "advance" || scenario == "boundary") {
    return std::string_view("DDDDDDD").substr(0, scenario == "boundary" ? pages : pages - 1);
  }
  if (scenario == "retreat") {
    return std::string_view("UUUUUU").substr(0, pages - 1);
  }
  if (scenario == "cover") {
    return "DUU";
  }
  if (scenario == "rock" || scenario == "paced") {
    return "DUDU";
  }
  return scenario == "burst" ? "DDUU" : scenario == "reverse" ? "U" : "D";
}

// Sends the counts of lost trace records and frames. A warm run can finish before
// the application first sends its metrics.
bool SendLoss(reader::App& app) noexcept {
  auto* tracer = core::ActiveTracer();
  if (tracer == nullptr) {
    return false;
  }
  app.Flush();
  core::MetricRegistry metrics;
  core::Gauge dropped("trace_dropped", metrics);
  core::Gauge lost("stream_lost", metrics);
  dropped.Set(tracer->DroppedCount());
  lost.Set(app.Stream().LostFrames());
#if defined(BN_PICTURE_JOBS) || defined(BN_IMPORT_JOBS)
  core::Gauge stack("job_stack_free", metrics);
  stack.Set(hw::JobStackFree());
#endif
  return app.Stream().SendMetrics(metrics);
}

bool RemoveTestFile(core::Storage& card, std::string_view path) noexcept {
  const auto status = card.Remove(path);
  return status == StorageStatus::kOk || status == StorageStatus::kNotFound;
}

bool PrepareCard(bool cold, bool second, bool wake) noexcept {
  static_assert(reader::kPlaceFolder == "/.biblionaut/test-places" &&
                reader::kSettingsPath == "/.biblionaut/test-settings" &&
                reader::kLibraryIndexPath == "/.biblionaut/test-library");
  auto& card = hw::SystemStorage();
  if (card.Start() != StorageStatus::kOk) {
    return false;
  }
  for (const std::string_view name : {"01a.epub", "01b.epub"}) {
    const std::string path = "/books/" + std::string(name);
    const std::expected<core::FileInfo, StorageStatus> info = card.Stat(path);
    if (!info || info->isDirectory || info->size != (name == "01a.epub" ? 189249U : 1475470U)) {
      return false;
    }
  }
  if (wake) {
    return !cold;
  }
  if (!RemoveTestFile(card, reader::kSettingsPath) ||
      (cold && second && !RemoveTestFile(card, reader::kLibraryIndexPath))) {
    return false;
  }
  for (const std::string_view name : {"01a.epub", "01b.epub"}) {
    const std::string path = "/books/" + std::string(name);
    if (!RemoveTestFile(card, std::string(reader::kPlaceFolder) + "/" + reader::BundleName(path))) {
      return false;
    }
    if (cold && reader::ClearTourCache(card, "BOOK " + std::string(name)) != StorageStatus::kOk) {
      return false;
    }
    if (!second) {
      break;
    }
  }
  return true;
}

}  // namespace

bool Responsiveness::Prepare() noexcept {
  const auto trials = hw::SystemRefreshTrials();
  if (hw::WhyStarted() != core::StartCause::kHost || trials.profile == nullptr) {
    return false;
  }
  (void)hw::SystemSerial();
  if (!usb_serial_jtag_is_driver_installed()) {
    return false;
  }
  const auto policy = hw::SystemRefreshPolicy();
  esp_rom_printf("BN-RESP device=%s wait_us=%u fast_books=%u fast_chapters=%u\n", trials.profile,
                 static_cast<unsigned>(policy.turnWaitUs), static_cast<unsigned>(policy.fastBookSelection),
                 static_cast<unsigned>(policy.fastChapters));
#if defined(BN_PICTURE_JOBS) && defined(BN_IMPORT_JOBS)
  constexpr auto kJobs = "both";
#elif defined(BN_PICTURE_JOBS)
  constexpr auto kJobs = "picture";
#elif defined(BN_IMPORT_JOBS)
  constexpr auto kJobs = "import";
#else
  constexpr auto kJobs = "serial";
#endif
  esp_rom_printf("BN-RESP jobs=%s\n", kJobs);
  esp_rom_printf("BN-RESP ready\n");
  std::array<char, 64> line{};
  std::size_t used = 0;
  while (used < line.size() && usb_serial_jtag_read_bytes(&line[used], 1, pdMS_TO_TICKS(2000)) == 1) {
    if (line[used] == '\n') {
      break;
    }
    ++used;
  }
  if (used == line.size() || line[used] != '\n') {
    return false;
  }
  std::string_view request(line.data(), used);
  if (!request.starts_with("BN-RESP cold ") && !request.starts_with("BN-RESP warm ")) {
    return false;
  }
  textPages_ = TextPages(hw::SystemDisplay().Size());
  cold_ = request.starts_with("BN-RESP cold ");
  request.remove_prefix(std::string_view("BN-RESP cold ").size());
  const auto space = request.find(' ');
  const auto found = std::ranges::find(kCases, request.substr(0, space));
  if (found == kCases.end() || space == std::string_view::npos) {
    return false;
  }
  scenario_ = *found;
  if (!trials.sleep && (scenario_ == "sleep" || scenario_ == "wake")) {
    return false;
  }
  request.remove_prefix(space + 1);
  constexpr std::string_view kPressure = " pressure";
  pressure_ = request.ends_with(kPressure);
  if (pressure_) {
    if (!trials.pressure) {
      esp_rom_printf("BN-RESP rejected\n");
      return false;
    }
    request.remove_suffix(kPressure.size());
  }
  const auto delay = std::from_chars(request.data(), request.data() + request.size(), delayUs_);
  if (delay.ec != std::errc{} || delay.ptr != request.data() + request.size() || delayUs_ > 250'000 ||
      !PrepareCard(cold_, scenario_ == "switch", scenario_ == "wake")) {
    esp_rom_printf("BN-RESP rejected\n");
    return false;
  }
  return true;
}

// Allocates pairs of small blocks and frees one of each pair on return, so that
// the heap has small gaps. The other blocks stay allocated until the next reset.
// The viewer has already reserved its workspace, and has not opened a book yet.
bool Responsiveness::ApplyPressure(reader::App& app) noexcept {
  if (!pressure_) {
    return true;
  }
  if (switcher_->WorkspaceBytes() == 0) {
    app.Stream().SendText("response: workspace unavailable");
    return false;
  }
  std::array<std::unique_ptr<std::uint8_t[]>, kHeld> gaps;
  for (std::size_t i = 0; i < kHeld; ++i) {
    held_[i].reset(new (std::nothrow) std::uint8_t[20]);
    gaps[i].reset(new (std::nothrow) std::uint8_t[20]);
    if (!held_[i] || !gaps[i]) {
      return false;
    }
  }
  core::LogLine line;
  line.Text("response: workspace bytes=").Number(switcher_->WorkspaceBytes()).Text(" held=").Number(kHeld);
  app.Stream().SendText(line.View());
  return true;
}

void Responsiveness::Sample(void* argument) noexcept {
  auto& workload = *static_cast<Responsiveness*>(argument);
  if (workload.input_.Sample(static_cast<std::uint64_t>(esp_timer_get_time()))) {
    xTaskNotifyGive(workload.loop_);
  }
}

bool Responsiveness::Attach(reader::App& app, reader::ScreenSwitcher* switcher) noexcept {
  if (switcher == nullptr) {
    return false;
  }
  // Without its worker, the viewer would do the work on one core, and the run would
  // measure another configuration than the one it reports.
#ifdef BN_PICTURE_JOBS
  if (app.Device().jobs == nullptr) {
    esp_rom_printf("BN-RESP rejected: picture worker unavailable\n");
    return false;
  }
#endif
#ifdef BN_IMPORT_JOBS
  if (app.Device().importJobs == nullptr) {
    esp_rom_printf("BN-RESP rejected: import worker unavailable\n");
    return false;
  }
#endif
  switcher_ = switcher;
  switcher_->OpenFirstIfMissing();
  loop_ = xTaskGetCurrentTaskHandle();
  esp_timer_create_args_t timer{};
  timer.callback = &Sample;
  timer.arg = this;
  timer.name = "book input";
  timer.skip_unhandled_events = true;
  started_ = app.Device().clock.NowUs();
  return esp_timer_create(&timer, &timer_) == ESP_OK && esp_timer_start_periodic(timer_, 1000) == ESP_OK;
}

bool Responsiveness::Arm(std::string_view buttons, std::uint32_t delayUs, std::uint32_t intervalUs) noexcept {
  std::array<checks::TimedInput::Step, checks::TimedInput::kCapacity> steps{};
  std::size_t n = 0;
  for (const char key : buttons) {
    core::Button button = core::Button::kBack;
    switch (key) {
      case 'D':
        button = core::Button::kDown;
        break;
      case 'U':
        button = core::Button::kUp;
        break;
      case 'C':
        button = core::Button::kConfirm;
        break;
      case 'L':
        button = core::Button::kLeft;
        break;
      case 'B':
        break;
      default:
        return false;
    }
    if (n + 2 > steps.size()) {
      return false;
    }
    steps[n++] = {delayUs, button, core::InputEventKind::kPress};
    steps[n++] = {delayUs + 20'000, button, core::InputEventKind::kRelease};
    delayUs += intervalUs;
  }
  return input_.Arm(static_cast<std::uint64_t>(esp_timer_get_time()), std::span(steps).first(n));
}

bool Responsiveness::Finished(reader::App& app) noexcept {
  const auto now = app.Device().clock.NowUs();
  const auto& book = switcher_->Book();
  const auto fail = [&]() {
    (void)esp_timer_stop(timer_);
    app.Stream().SendText("response: failed");
    return true;
  };
  if (now - started_ > 65'000'000 || book.CurrentState() == reader::BookViewer::State::kFailed) {
    return fail();
  }
  // Check this in every turn, even while the timer still has presses to deliver.
  const bool waiting = app.Device().display.WaitingForTurn();
  if (waiting != waiting_) {
    waiting_ = waiting;
    app.Stream().SendText(waiting ? "response: waiting for turn" : "response: turn wait ended");
  }
  if (!input_.Idle()) {
    return false;
  }
  bool first = false;
  switch (phase_) {
    case Phase::kCover:
      if (book.Shown() == 0) {
        return false;
      }
      if (scenario_ == "wake") {
        app.Stream().SendText("response: wake");
        phase_ = Phase::kResult;
        return false;
      }
      if (book.BookName() != "01a.epub" || !Arm("D", 100'000)) {
        return fail();
      }
      phase_ = Phase::kText;
      return false;
    case Phase::kText:
      if (book.Shown() < 2) {
        return false;
      }
      phase_ = Phase::kReady;
      if (scenario_ == "reverse" && !Arm("D", 100'000)) {
        return fail();
      }
      return false;
    case Phase::kReady: {
      if (scenario_ == "reverse" && book.Shown() < 3) {
        return false;
      }
      // Visit the other pages of the chapter first, so that the viewer has them in
      // its history for the way back.
      if (scenario_ == "retreat" && book.Shown() < textPages_ + 1) {
        if (switcher_->Idle() && !Arm("D", 100'000)) {
          return fail();
        }
        return false;
      }
      const bool interrupt = cold_ && scenario_ != "idle" && scenario_ != "retreat";
      if (interrupt ? !book.ImportingAhead() : !switcher_->Idle()) {
        return false;
      }
      core::LogLine line;
      line.Text("response: start ").Text(scenario_).Text(cold_ ? " cold " : " warm ").Number(delayUs_);
      app.Stream().SendText(line.View());
      before_ = book.Shown();
      if (scenario_ == "sleep") {
        // Send the counts before the hold, because Finished() does not run again
        // after the device sleeps.
        if (!SendLoss(app)) {
          return fail();
        }
        using Step = checks::TimedInput::Step;
        const std::array power = {Step{delayUs_, core::Button::kPower, core::InputEventKind::kPress},
                                  Step{delayUs_ + static_cast<std::uint32_t>(core::kHoldUs), core::Button::kPower,
                                       core::InputEventKind::kHold}};
        phase_ = Phase::kResult;
        return input_.Arm(app.Device().clock.NowUs(), power) ? false : fail();
      }
      if (scenario_ == "follow") {
        phase_ = Phase::kFollow;
        return Arm("DU", delayUs_) ? false : fail();
      }
      if (scenario_ == "switch") {
        sequence_ = "C";
      } else if (scenario_ == "reflow") {
        sequence_ = "CDCDLBB";
      }
      if (!sequence_.empty()) {
        first = true;
        phase_ = Phase::kSequence;
        break;
      }
      phase_ = Phase::kResult;
      return Arm(Turns(scenario_, textPages_), delayUs_, scenario_ == "paced" ? 300'000 : 40'000) ? false : fail();
    }
    case Phase::kFollow:
      // Press 30 ms after the viewer shows the page again, so that every device has
      // the same time to prepare the next page, however long its refresh takes.
      if (book.Shown() < before_ + 2) {
        return false;
      }
      before_ = book.Shown();
      phase_ = Phase::kResult;
      return Arm("D", 30'000) ? false : fail();
    case Phase::kSequence:
      if (!switcher_->Idle()) {
        return false;
      }
      if (sequence_.empty()) {
        // Only the switch scenario gets here, with the book's menu open. Find the
        // Library row from the end of the menu, because a Sleep row may follow it.
        if (!book.MenuOpen() || book.ShownMenuMark() != 0) {
          return fail();
        }
        const auto count = book.ShownMenuCount();
        std::size_t up = 1;
        while (up <= 3 && up <= count && book.ShownMenuLabel(count - up) != "Library") {
          ++up;
        }
        if (up > 3 || up > count) {
          return fail();
        }
        core::LogLine line;
        line.Text("response: books up=").Number(up);
        app.Stream().SendText(line.View());
        sequence_ = std::string_view{"UUUCDC"}.substr(3 - up);
      } else if (scenario_ == "switch" && sequence_ == "C") {
        // Never confirm a different book if the test card has an unexpected order.
        const auto* library = switcher_->Library();
        if (library == nullptr || library->Books().NameAt(library->List().Mark()) != "01b.epub") {
          return fail();
        }
      }
      break;
    case Phase::kResult: {
      // Wait until the viewer has finished importing ahead. A turn to the kept page
      // only pauses the import, and the trace must include the rest of it and the
      // return of the page memory.
      if (book.ImportingAhead() || !switcher_->Idle() || book.MenuOpen() || switcher_->Library() != nullptr ||
          book.Shown() <= before_) {
        return false;
      }
      (void)esp_timer_stop(timer_);
      if (!SendLoss(app)) {
        return fail();
      }
      core::LogLine line;
      line.Text("response: done late_us=")
          .Number(input_.LateUs())
          .Text(" abandoned=")
          .Number(book.ImportsAheadAbandoned())
          .Text(" size=")
          .Number(book.Size())
          .Text(" book=")
          .Text(book.BookName());
      app.Stream().SendText(line.View());
      return true;
    }
  }
  if (!Arm(sequence_.substr(0, 1), first ? delayUs_ : 30'000)) {
    return fail();
  }
  sequence_.remove_prefix(1);
  if (sequence_.empty() && !(first && scenario_ == "switch")) {
    phase_ = Phase::kResult;
  }
  return false;
}

}  // namespace bn::firmware

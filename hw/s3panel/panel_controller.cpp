#include "s3panel/panel_controller.h"

#include <esp_heap_caps.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>

#include "esp32/loop.h"
#include "hw/drive_codes.h"
#include "hw/frame_clock.h"
#include "hw/trace_ids.h"
#include "s3panel/drive_panel.h"

namespace bn::hw {

namespace {

// Four pixels of white.
constexpr std::uint8_t kWhiteByte = 0xFF;

// The refresh task runs on the second core, at a higher priority than
// everything else the firmware runs there, so that nothing delays it past a
// row's time.
constexpr BaseType_t kRefreshCore = 1;
constexpr UBaseType_t kRefreshPriority = 20;
constexpr std::uint32_t kRefreshStackBytes = 6144;

// When the power could not be taken down: how long the refresh task waits
// before it tries again by itself, and how many times Sleep() asks it to,
// and how far apart. Each try also repeats every change that fails
// (parts/tps65185.h).
constexpr TickType_t kDownAgainTicks = pdMS_TO_TICKS(1000);
constexpr int kSleepTries = 5;
constexpr TickType_t kSleepTryTicks = pdMS_TO_TICKS(100);

core::SpanId SpanFor(core::RefreshMode mode) noexcept {
  switch (mode) {
    case core::RefreshMode::kFast:
      return kSpanRefreshFast;
    case core::RefreshMode::kHalf:
      return kSpanRefreshHalf;
    case core::RefreshMode::kFull:
      break;
  }
  return kSpanRefreshFull;
}

// Allocates a row in the form it is sent, in memory the bus can send from.
// Every byte starts as a code that drives nothing, and the bytes after the
// codes stay that way.
std::uint8_t* TakeRow(std::size_t bytes) noexcept {
  auto* row = static_cast<std::uint8_t*>(heap_caps_malloc(bytes, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL));
  if (row != nullptr) {
    std::fill(row, row + bytes, DriveByte(Drive::kNone));
  }
  return row;
}

}  // namespace

bool S3PanelController::Start() noexcept {
  if (!board_.found()) {
    BN_TRACE_INSTANT(kInstantWrongDevice, 0);
    return false;
  }
  // Only a refresh that this program started can be in progress: wait for
  // it to finish, which takes a second at most.
  while (refresh_.Busy()) {
    vTaskDelay(1);
  }
  (void)Busy();  // Records its trace span, if its end has not been seen yet.
  const std::uint32_t began = BN_TRACE_NOW();
  if (imageMemory_ == nullptr) {
    imageMemory_ = static_cast<std::uint8_t*>(heap_caps_malloc(2 * imageBytes_, MALLOC_CAP_SPIRAM));
  }
  for (std::uint8_t*& row : rows_) {
    row = row != nullptr ? row : TakeRow(shape_.SentBytes());
  }
  if (imageMemory_ == nullptr || std::ranges::contains(rows_, nullptr)) {
    return false;
  }
  std::fill_n(imageMemory_, 2 * imageBytes_, kWhiteByte);
  if (task_ == nullptr && xTaskCreatePinnedToCore(&S3PanelController::Work, board_.taskName, kRefreshStackBytes, this,
                                                  kRefreshPriority, &task_, kRefreshCore) != pdPASS) {
    task_ = nullptr;
    return false;
  }
  started_ = true;
  BN_TRACE_TOP_SPAN_SINCE(kSpanPanelStart, began, 0);
  return true;
}

std::span<std::uint8_t> S3PanelController::NextImage() noexcept {
  if (!started_ || Busy()) {
    return {};
  }
  return {imageMemory_ + imageBytes_, imageBytes_};
}

bool S3PanelController::StartRefresh(core::RefreshMode mode) noexcept {
  if (!started_ || Busy()) {
    return false;
  }
  // Publish the start time with the request, even if the worker is already awake.
  busySince_ = BN_TRACE_NOW();
#ifdef BN_FRAME_TRIAL
  firstFrameUs_.store(0, std::memory_order_relaxed);
#endif
  if (!refresh_.Give({.refresh = true, .mode = mode})) {
    return false;
  }
  busySpan_ = SpanFor(mode);
  spanOpen_ = true;
  xTaskNotifyGive(task_);
  return true;
}

bool S3PanelController::Busy() noexcept {
  if (refresh_.Busy()) {
    return true;
  }
  if (spanOpen_) {
    spanOpen_ = false;
    // The power goes down after every refresh, and the span's argument
    // records that. The span itself ends before the power goes down.
    BN_TRACE_TOP_SPAN_SINCE(busySpan_, busySince_, 1);
#if BN_TRACE_LEVEL >= 3
    // Report only after the refresh task has handed both images back.
    // The bus and trace clocks use the same microsecond timer.
    const auto& late = refresh_.LastResult().lateness;
    BN_TRACE_INSTANT(kInstantPanelLateUs, late.totalUs);
    BN_TRACE_INSTANT(kInstantPanelMaxLateUs, late.maxUs);
    BN_TRACE_INSTANT(kInstantPanelLateFrame, late.maxFrame);
    BN_TRACE_INSTANT(kInstantPanelLateRow, late.maxRow);
    BN_TRACE_INSTANT(kInstantPanelLateAt, late.maxUs == 0 ? 0U : late.maxAtUs - busySince_);
    BN_TRACE_INSTANT(kInstantPanelOver2Us, late.over2Us);
    BN_TRACE_INSTANT(kInstantPanelOver10Us, late.over10Us);
#endif
#ifdef BN_FRAME_TRIAL
    BN_TRACE_INSTANT(kInstantPanelFirstFrame, firstFrameUs_.load(std::memory_order_relaxed));
#endif
    BN_TRACE_INSTANT(kInstantPanelLateRows, refresh_.LastResult().lateRows);
    if (refresh_.LastResult().lostRows > 0) {
      BN_TRACE_INSTANT(kInstantPanelRowsLost, refresh_.LastResult().lostRows);
    }
  }
  return false;
}

bool S3PanelController::Sleep() noexcept {
  if (Busy()) {
    return false;
  }
  // The task may still be taking the power down after the last refresh:
  // waits until it has, which takes half a second at most. If it could not,
  // has it try again a few times.
  bool powerDown = true;
  for (int tried = 0; started_ && tried < kSleepTries; ++tried) {
    if (tried > 0) {
      vTaskDelay(kSleepTryTicks);
    }
    if (!refresh_.Give({.refresh = false, .mode = core::RefreshMode::kFull})) {
      break;
    }
    xTaskNotifyGive(task_);
    while (refresh_.Busy()) {
      vTaskDelay(1);
    }
    powerDown = !refresh_.LastResult().powerStuck;
    if (powerDown) {
      break;
    }
  }
  // The images are abandoned, and Start() fills them with white again. The
  // task goes on trying to take down what is still up.
  started_ = false;
  return powerDown;
}

void S3PanelController::Work(void* self) noexcept {
  auto* panel = static_cast<S3PanelController*>(self);
  for (;;) {
    (void)ulTaskNotifyTake(pdTRUE, panel->powerUp_ ? kDownAgainTicks : portMAX_DELAY);
    // Does nothing unless the power stayed up after the last refresh.
    panel->PowerDown();
    // Takes the request, if one was passed: the request and the images
    // belong to this task until it hands the request back.
    const std::optional<Request> request = panel->refresh_.Take();
    if (!request.has_value()) {
      continue;
    }
    if (request->refresh) {
      // Without control over the power, no refresh begins.
      panel->lastResult_ = panel->powerUp_ ? RefreshResult{} : panel->Refresh(request->mode);
    }
    panel->lastResult_.powerStuck = !request->refresh && panel->powerUp_;
    panel->refresh_.Done(panel->lastResult_);
    // The loop learns that the refresh has finished when its wait ends.
    // Waking the loop lets it continue with the panel at once, not after
    // the rest of its pause.
    WakeLoop();
    // Taking the power down needs neither the images nor the rows of codes,
    // which the loop may be using again by now.
    panel->PowerDown();
  }
}

S3PanelController::RefreshResult S3PanelController::Refresh(core::RefreshMode mode) noexcept {
  RefreshResult result;
  const auto up = [this] {
    // Set before the power comes up: a start that fails partway may leave some
    // of it up, which PowerDown() finds out.
    powerUp_ = true;
    awake_.Hold();
    const std::uint32_t upSince = BN_TRACE_NOW();
    const bool isUp = supply_.Up();
    BN_TRACE_TOP_SPAN_SINCE(kSpanPanelPowerOn, upSince, 0);
    return isUp;
  };
  const auto sendFrames = [this, mode, &result] {
    RowLateness* summary = nullptr;
#if BN_TRACE_LEVEL >= 3
    summary = &result.lateness;
#endif
    result.lateRows = SendPhases(LevelPhasesFor(mode, shape_.frames).All(), summary);
    result.lostRows = bus_.LateShifts() + bus_.RefusedShifts();
    return !bus_.Failed();
  };
  // Puts the bus's interrupt on the other core, so that it never holds the
  // gate clock high past a row's time (docs/t5.md).
  const PanelDrive drive = DrivePanel(supply_, bus_, shape_.clockHz, S3PanelBus::InterruptCore::kOther, up, sendFrames);
  if (drive == PanelDrive::kBusHeld) {
    // The rows that the bus lost when it stopped.
    result.lostRows = bus_.LateShifts() + bus_.RefusedShifts();
  }
  result.sent = drive == PanelDrive::kSent;
  if (result.sent) {
    // The panel now shows the next image. A refresh that was not sent
    // leaves both images unchanged.
    std::copy_n(imageMemory_ + imageBytes_, imageBytes_, imageMemory_);
  }
  return result;
}

void S3PanelController::PowerDown() noexcept {
  if (!powerUp_) {
    return;
  }
  const std::uint32_t downSince = BN_TRACE_NOW();
  const bool down = supply_.Down();
  BN_TRACE_TOP_SPAN_SINCE(kSpanPanelPowerOff, downSince, 0);
  if (!down) {
    ++downFailures_;
    BN_TRACE_INSTANT(kInstantPanelPowerStuck, downFailures_);
    return;
  }
  powerUp_ = false;
  downFailures_ = 0;
  awake_.Release();
}

std::uint32_t S3PanelController::SendPhases(std::span<const LevelPhase> phases, RowLateness* summary) noexcept {
  std::uint32_t lateRows = 0;
  const std::span<const std::uint8_t> shown(imageMemory_, imageBytes_);
  const std::span<const std::uint8_t> next(imageMemory_ + imageBytes_, imageBytes_);
  const std::size_t sentBytes = shape_.SentBytes();
  for (const LevelPhase& phase : phases) {
    LevelFrameRows rows(phase.table, shape_.order, size_, shown, next);
    for (std::uint16_t frame = 0; frame < phase.frames; ++frame) {
      lateRows += ClockFrame(bus_, rows, size_.height, std::span<std::uint8_t>(rows_[0], sentBytes),
                             std::span<std::uint8_t>(rows_[1], sentBytes),
                             std::span<const std::uint8_t>(rows_[2], sentBytes), shape_.timing, summary);
      if (bus_.Failed()) {
        // Ending partway leaves pixels between two levels, which is right
        // here. The refresh does not count as shown however it goes on, and
        // the next one drives every pixel, whatever the panel shows
        // (hw/level_panel.h). Until then, each further row would be driven
        // with codes that are not its own, so a long drive would leave the
        // panel worse than a short one.
        return lateRows;
      }
#ifdef BN_FRAME_TRIAL
      if (summary->frames == 1) {
        firstFrameUs_.store(static_cast<std::uint32_t>(bus_.NowUs()) - busySince_, std::memory_order_relaxed);
        WakeLoop();
      }
#endif
    }
  }
  return lateRows;
}

}  // namespace bn::hw

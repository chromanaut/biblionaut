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

// The refresh task has a higher priority than the firmware's other tasks on its
// core, so that none of them delays a row.
constexpr BaseType_t kRefreshCore = 1;
constexpr UBaseType_t kRefreshPriority = 20;
constexpr std::uint32_t kRefreshStackBytes = 6144;

// The time between two tries of the refresh task to switch off power that
// stayed up. Within a try, the power chip's driver repeats each change that
// fails (parts/tps65185.h).
constexpr TickType_t kDownAgainTicks = pdMS_TO_TICKS(1000);
// The number of tries that Sleep() requests, and the time between them.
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

// Allocates a row with its padding, in memory that the bus can send from, and
// fills it with codes that drive nothing. The padding keeps them.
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
  // If Start() runs again during a refresh, wait for the refresh to end, which
  // takes about a second at most.
  while (refresh_.Busy()) {
    vTaskDelay(1);
  }
  (void)Busy();  // Records the trace span of that refresh.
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
  if (!refresh_.Give({.refresh = true, .mode = mode})) {
    return false;
  }
  busySpan_ = SpanFor(mode);
  busySince_ = BN_TRACE_NOW();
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
    // The argument 1 means that the power goes off after the refresh. The span
    // ends before that.
    BN_TRACE_TOP_SPAN_SINCE(busySpan_, busySince_, 1);
#if BN_TRACE_LEVEL >= 3
    // The bus and the trace use the same microsecond timer, so the two times
    // can be subtracted.
    const auto& late = refresh_.LastResult().lateness;
    BN_TRACE_INSTANT(kInstantPanelLateUs, late.totalUs);
    BN_TRACE_INSTANT(kInstantPanelMaxLateUs, late.maxUs);
    BN_TRACE_INSTANT(kInstantPanelLateFrame, late.maxFrame);
    BN_TRACE_INSTANT(kInstantPanelLateRow, late.maxRow);
    BN_TRACE_INSTANT(kInstantPanelLateAt, late.maxUs == 0 ? 0U : late.maxAtUs - busySince_);
    BN_TRACE_INSTANT(kInstantPanelOver2Us, late.over2Us);
    BN_TRACE_INSTANT(kInstantPanelOver10Us, late.over10Us);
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
  // The task may still be switching the power off after the last refresh. A
  // request without a refresh comes back after that. If the power stays up,
  // each further request makes the task try again.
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
  // Start() fills the images with white again. If the power is still up, the
  // task continues to try to switch it off.
  started_ = false;
  return powerDown;
}

void S3PanelController::Work(void* self) noexcept {
  auto* panel = static_cast<S3PanelController*>(self);
  for (;;) {
    (void)ulTaskNotifyTake(pdTRUE, panel->powerUp_ ? kDownAgainTicks : portMAX_DELAY);
    // Does nothing unless the power stayed up after the last refresh.
    panel->PowerDown();
    const std::optional<Request> request = panel->refresh_.Take();
    if (!request.has_value()) {
      continue;
    }
    if (request->refresh) {
      // No refresh may begin while the last one's power is still up.
      panel->lastResult_ = panel->powerUp_ ? RefreshResult{} : panel->Refresh(request->mode);
    }
    panel->lastResult_.powerStuck = !request->refresh && panel->powerUp_;
    panel->refresh_.Done(panel->lastResult_);
    // End the loop's pause, so that it finds the result immediately.
    WakeLoop();
    // The loop may already use the images again. PowerDown() needs neither them
    // nor the rows of codes. The power goes off after every refresh: when it
    // stayed up for the next one, the E-Ink 4 Plus drew a grainy picture
    // (docs/metalio4plus.md).
    panel->PowerDown();
  }
}

S3PanelController::RefreshResult S3PanelController::Refresh(core::RefreshMode mode) noexcept {
  RefreshResult result;
  const auto up = [this] {
    // Set this before the power comes up, because a failed start may leave some
    // of it up.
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
  // The bus's interrupt runs on the other core, where it cannot delay the end
  // of a row (docs/t5.md, Row timing).
  const PanelDrive drive = DrivePanel(supply_, bus_, shape_.clockHz, S3PanelBus::InterruptCore::kOther, up, sendFrames);
  if (drive == PanelDrive::kBusHeld) {
    // The bus still has the counts from the refresh in which it stopped.
    result.lostRows = bus_.LateShifts() + bus_.RefusedShifts();
  }
  result.sent = drive == PanelDrive::kSent;
  if (result.sent) {
    // The panel now shows the next image.
    std::copy_n(imageMemory_ + imageBytes_, imageBytes_, imageMemory_);
  }
  return result;
}

void S3PanelController::PowerDown() noexcept {
  if (!powerUp_) {
    return;
  }
  const std::uint32_t downSince = BN_TRACE_NOW();
  const bool down = PanelDown(supply_, bus_);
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
        // Stop here, although pixels are left between two levels. The next
        // refresh drives every pixel, regardless of what the panel shows
        // (hw/level_panel.h). The remaining frames could drive rows with the
        // codes of other rows, and so leave the panel in a worse state.
        return lateRows;
      }
    }
  }
  return lateRows;
}

}  // namespace bn::hw

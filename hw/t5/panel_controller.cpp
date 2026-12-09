#include "t5/panel_controller.h"

#include <esp_heap_caps.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>

#include "esp32/loop.h"
#include "hw/drive_codes.h"
#include "hw/frame_clock.h"
#include "hw/trace_ids.h"
#include "t5/board.h"

namespace bn::hw {

namespace {

constexpr std::size_t kImageBytes = LevelRowBytes(T5PanelController::kSize.width) * T5PanelController::kSize.height;
constexpr std::size_t kSentBytes = T5PanelBus::kSentBytes;
// Four pixels of white.
constexpr std::uint8_t kWhiteByte = 0xFF;

// The refresh task runs on the second core, at a higher priority than
// everything else the firmware runs there, so that nothing delays it past a
// row's time.
constexpr BaseType_t kRefreshCore = 1;
constexpr UBaseType_t kRefreshPriority = 20;
constexpr std::uint32_t kRefreshStackBytes = 6144;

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
std::uint8_t* TakeRow() noexcept {
  auto* row = static_cast<std::uint8_t*>(heap_caps_malloc(kSentBytes, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL));
  if (row != nullptr) {
    std::fill(row, row + kSentBytes, DriveByte(Drive::kNone));
  }
  return row;
}

}  // namespace

bool T5PanelController::Start() noexcept {
  if (!IsT5()) {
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
    imageMemory_ = static_cast<std::uint8_t*>(heap_caps_malloc(2 * kImageBytes, MALLOC_CAP_SPIRAM));
  }
  for (std::uint8_t*& row : rows_) {
    row = row != nullptr ? row : TakeRow();
  }
  if (imageMemory_ == nullptr || std::ranges::contains(rows_, nullptr)) {
    return false;
  }
  std::fill_n(imageMemory_, 2 * kImageBytes, kWhiteByte);
  if (task_ == nullptr && xTaskCreatePinnedToCore(&T5PanelController::Work, "bn_t5_panel", kRefreshStackBytes, this,
                                                  kRefreshPriority, &task_, kRefreshCore) != pdPASS) {
    task_ = nullptr;
    return false;
  }
  started_ = true;
  BN_TRACE_TOP_SPAN_SINCE(kSpanPanelStart, began, 0);
  return true;
}

std::span<std::uint8_t> T5PanelController::NextImage() noexcept {
  if (!started_ || Busy()) {
    return {};
  }
  return {imageMemory_ + kImageBytes, kImageBytes};
}

bool T5PanelController::StartRefresh(core::RefreshMode mode) noexcept {
  if (!started_ || Busy()) {
    return false;
  }
  if (!refresh_.Give(mode)) {
    return false;
  }
  busySpan_ = SpanFor(mode);
  busySince_ = BN_TRACE_NOW();
  spanOpen_ = true;
  xTaskNotifyGive(task_);
  return true;
}

bool T5PanelController::Busy() noexcept {
  if (refresh_.Busy()) {
    return true;
  }
  if (spanOpen_) {
    spanOpen_ = false;
    // The voltages go down after every refresh, and the span's argument
    // records that.
    BN_TRACE_TOP_SPAN_SINCE(busySpan_, busySince_, 1);
    BN_TRACE_INSTANT(kInstantPanelLateRows, refresh_.LastResult().lateRows);
  }
  return false;
}

bool T5PanelController::Sleep() noexcept {
  if (Busy()) {
    return false;
  }
  // The power chip is asleep after every refresh. The images are abandoned,
  // and Start() fills them with white again.
  started_ = false;
  return true;
}

void T5PanelController::Work(void* self) noexcept {
  auto* panel = static_cast<T5PanelController*>(self);
  for (;;) {
    (void)ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    // Takes the refresh, if one was passed: the refresh and the images
    // belong to this task until it finishes.
    if (const std::optional<core::RefreshMode> mode = panel->refresh_.Take()) {
      panel->refresh_.Done(panel->Refresh(*mode));
      // The loop learns that the refresh has finished when its wait ends.
      // Waking the loop lets it continue with the panel at once, not after
      // the rest of its pause.
      WakeLoop();
    }
  }
}

T5PanelController::RefreshResult T5PanelController::Refresh(core::RefreshMode mode) noexcept {
  RefreshResult result;
  PanelPowerReport report;
  if (!power_.Up(report)) {
    return result;  // Up() switches everything off again when it fails.
  }
  // Puts the bus's interrupt on the other core, so that it never holds the
  // gate clock high past a row's time (docs/t5.md).
  const bool sent = bus_.Start(T5PanelBus::kClockHz, T5PanelBus::InterruptCore::kOther) &&
                    power_.SetOutputEnable(true) && power_.SetMode(true);
  if (sent) {
    result.lateRows = SendPhases(LevelPhasesFor(mode));
  }
  (void)power_.SetMode(false);
  (void)power_.SetOutputEnable(false);
  bus_.Stop();
  (void)power_.Down(report);
  if (sent) {
    // The panel now shows the next image. A refresh that was not sent
    // leaves both images unchanged.
    std::copy_n(imageMemory_ + kImageBytes, kImageBytes, imageMemory_);
  }
  result.sent = sent;
  return result;
}

std::uint32_t T5PanelController::SendPhases(std::span<const LevelPhase> phases) noexcept {
  std::uint32_t lateRows = 0;
  const std::span<const std::uint8_t> shown(imageMemory_, kImageBytes);
  const std::span<const std::uint8_t> next(imageMemory_ + kImageBytes, kImageBytes);
  for (const LevelPhase& phase : phases) {
    LevelFrameRows rows(phase.table, T5PanelBus::kPixelOrder, kSize, shown, next);
    for (std::uint16_t frame = 0; frame < phase.frames; ++frame) {
      lateRows += ClockFrame(bus_, rows, kSize.height, std::span<std::uint8_t>(rows_[0], kSentBytes),
                             std::span<std::uint8_t>(rows_[1], kSentBytes),
                             std::span<const std::uint8_t>(rows_[2], kSentBytes), T5PanelBus::kTiming);
    }
  }
  return lateRows;
}

T5PanelController& T5Panel() noexcept {
  static T5PanelController instance;
  return instance;
}

}  // namespace bn::hw

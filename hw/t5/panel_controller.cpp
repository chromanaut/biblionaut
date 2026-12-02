#include "t5/panel_controller.h"

#include <esp_heap_caps.h>

#include <algorithm>
#include <cstddef>

#include "hw/drive_codes.h"
#include "hw/frame_clock.h"
#include "hw/trace_ids.h"
#include "t5/board.h"

namespace bn::hw {

namespace {

constexpr std::size_t kPlaneBytes = T5PanelController::kSize.RowBytes() * T5PanelController::kSize.height;
constexpr std::size_t kSentBytes = T5PanelBus::kSentBytes;

// The refresh task: on the second core, above everything else the
// firmware runs there, so that nothing comes between it and a row's time.
constexpr BaseType_t kRefreshCore = 1;
constexpr UBaseType_t kRefreshPriority = 20;
constexpr std::uint32_t kRefreshStackBytes = 6144;

// Pixels turning white take longer than pixels turning black: a fast
// refresh drives every changed pixel, and then those turning white on
// their own.
constexpr DriveTable kDriveToWhiteOnly{Drive::kNone, Drive::kWhite, Drive::kNone, Drive::kNone};

// Each refresh's frames, as first light found them on the T5's panel
// (docs/t5.md): four frames of 50 us make black, and pixels turning white
// want four more. The full refresh clears the panel to black and to white
// first, ten frames each; the half refresh does so by four.
constexpr std::array<RefreshPhase, 2> kFastPhases = {{{kDriveChanges, 4}, {kDriveToWhiteOnly, 4}}};
constexpr std::array<RefreshPhase, 3> kHalfPhases = {{{kDriveAllBlack, 4}, {kDriveAllWhite, 4}, {kDriveToPicture, 4}}};
constexpr std::array<RefreshPhase, 3> kFullPhases = {
    {{kDriveAllBlack, 10}, {kDriveAllWhite, 10}, {kDriveToPicture, 4}}};

std::span<const RefreshPhase> PhasesFor(core::RefreshMode mode) noexcept {
  switch (mode) {
    case core::RefreshMode::kFast:
      return kFastPhases;
    case core::RefreshMode::kHalf:
      return kHalfPhases;
    case core::RefreshMode::kFull:
      break;
  }
  return kFullPhases;
}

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

// A row as it is sent, in memory the bus can send from: all of it nothing
// to begin with, which the bytes after the codes stay.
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
  // A refresh of this program's own is the only one that can be in
  // progress: it is let finish, which takes a second at the most.
  while (busy_.load(std::memory_order_acquire)) {
    vTaskDelay(1);
  }
  (void)Busy();  // Its trace span, if it was not yet seen to end.
  const std::uint32_t began = BN_TRACE_NOW();
  if (planeMemory_ == nullptr) {
    planeMemory_ = static_cast<std::uint8_t*>(heap_caps_malloc(2 * kPlaneBytes, MALLOC_CAP_SPIRAM));
  }
  for (std::uint8_t*& row : rows_) {
    row = row != nullptr ? row : TakeRow();
  }
  if (planeMemory_ == nullptr || std::find(rows_.begin(), rows_.end(), nullptr) != rows_.end()) {
    return false;
  }
  planes_ = SoftPlanes(kSize, std::span<std::uint8_t>(planeMemory_, kPlaneBytes),
                       std::span<std::uint8_t>(planeMemory_ + kPlaneBytes, kPlaneBytes));
  planes_.FillWhite();
  if (task_ == nullptr && xTaskCreatePinnedToCore(&T5PanelController::Work, "bn_t5_panel", kRefreshStackBytes, this,
                                                  kRefreshPriority, &task_, kRefreshCore) != pdPASS) {
    task_ = nullptr;
    return false;
  }
  started_ = true;
  BN_TRACE_TOP_SPAN_SINCE(kSpanPanelStart, began, 0);
  return true;
}

bool T5PanelController::WriteRows(DisplayPlane plane, std::uint16_t firstRow,
                                  std::span<const std::uint8_t> rows) noexcept {
  if (!started_ || Busy()) {
    return false;
  }
  BN_TRACE_SCOPE_ARG(kSpanPanelWrite, static_cast<std::uint32_t>(rows.size()));
  return planes_.WriteRows(plane, firstRow, rows);
}

bool T5PanelController::WriteWindow(DisplayPlane plane, DisplayWindow window,
                                    std::span<const std::uint8_t> data) noexcept {
  if (!started_ || Busy()) {
    return false;
  }
  BN_TRACE_SCOPE_ARG(kSpanPanelWindow, static_cast<std::uint32_t>(data.size()));
  return planes_.WriteWindow(plane, window, data);
}

bool T5PanelController::ReadRows(DisplayPlane plane, std::uint16_t firstRow, std::span<std::uint8_t> rows) noexcept {
  if (!started_ || Busy()) {
    return false;
  }
  BN_TRACE_SCOPE_ARG(kSpanPanelRead, static_cast<std::uint32_t>(rows.size()));
  return planes_.ReadRows(plane, firstRow, rows);
}

bool T5PanelController::StartRefresh(core::RefreshMode mode, AfterRefresh /*after*/) noexcept {
  if (!started_ || Busy()) {
    return false;
  }
  requested_ = mode;
  busySpan_ = SpanFor(mode);
  busySince_ = BN_TRACE_NOW();
  spanOpen_ = true;
  // Last, so that the task sees what is above once it is told.
  busy_.store(true, std::memory_order_release);
  xTaskNotifyGive(task_);
  return true;
}

bool T5PanelController::Busy() noexcept {
  if (busy_.load(std::memory_order_acquire)) {
    return true;
  }
  if (spanOpen_) {
    spanOpen_ = false;
    // The voltages go down after every refresh: the span's argument says so.
    BN_TRACE_TOP_SPAN_SINCE(busySpan_, busySince_, 1);
  }
  return false;
}

bool T5PanelController::PowerOff() noexcept {
  // Every refresh has taken the voltages down already.
  return started_ && !Busy();
}

bool T5PanelController::Sleep() noexcept {
  if (Busy()) {
    return false;
  }
  // The power chip is asleep after every refresh; the planes are given up,
  // as a controller's are, and Start() makes them white again.
  started_ = false;
  return true;
}

void T5PanelController::Work(void* self) noexcept {
  auto* panel = static_cast<T5PanelController*>(self);
  for (;;) {
    (void)ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    // What StartRefresh() wrote before it set busy_ is seen once busy_ is.
    if (!panel->busy_.load(std::memory_order_acquire)) {
      continue;
    }
    panel->Refresh(panel->requested_);
    panel->busy_.store(false, std::memory_order_release);
  }
}

void T5PanelController::Refresh(core::RefreshMode mode) noexcept {
  lastSent_ = false;
  lastLateRows_ = 0;
  PanelPowerReport report;
  if (!power_.Up(report)) {
    return;  // Up() takes everything down again when it fails.
  }
  // The bus's interrupt on the other core, so that it never holds the gate
  // clock high past a row's time (docs/t5.md).
  bool sent = bus_.Start(T5PanelBus::kClockHz, T5PanelBus::InterruptCore::kOther) && power_.SetOutputEnable(true) &&
              power_.SetMode(true);
  sent = sent && SendPhases(PhasesFor(mode));
  (void)power_.SetMode(false);
  (void)power_.SetOutputEnable(false);
  bus_.Stop();
  (void)power_.Down(report);
  if (sent) {
    // What the panel now shows is the new image; a refresh that was not
    // sent leaves both planes as they were, and the panel too.
    planes_.CopyNewToOld();
  }
  lastSent_ = sent;
}

bool T5PanelController::SendPhases(std::span<const RefreshPhase> phases) noexcept {
  const std::span<const std::uint8_t> shown = planes_.Plane(DisplayPlane::kOld);
  const std::span<const std::uint8_t> next = planes_.Plane(DisplayPlane::kNew);
  for (const RefreshPhase& phase : phases) {
    PlaneFrameRows rows(phase.table, T5PanelBus::kPixelOrder, kSize, shown, next);
    for (std::uint16_t frame = 0; frame < phase.frames; ++frame) {
      lastLateRows_ += ClockFrame(bus_, rows, kSize.height, std::span<std::uint8_t>(rows_[0], kSentBytes),
                                  std::span<std::uint8_t>(rows_[1], kSentBytes),
                                  std::span<const std::uint8_t>(rows_[2], kSentBytes), T5PanelBus::kTiming);
    }
  }
  return true;
}

T5PanelController& T5Panel() noexcept {
  static T5PanelController instance;
  return instance;
}

}  // namespace bn::hw

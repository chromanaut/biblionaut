#pragma once

#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <array>
#include <atomic>
#include <cstdint>
#include <span>

#include "core/display.h"
#include "core/trace.h"
#include "hw/plane_controller.h"
#include "hw/plane_frames.h"
#include "hw/soft_planes.h"
#include "t5/panel_bus.h"
#include "t5/panel_power.h"

// The T5's panel as a controller of the firmware's own (hw/plane_controller.h).
//
// The panel has none: the processor sends every frame of a refresh itself
// (t5/panel_bus.h, hw/frame_clock.h). So its two planes are kept in PSRAM
// (hw/soft_planes.h), kept by copying, and a refresh is sent from them by a
// task of its own on the second core: the voltages up (t5/panel_power.h),
// the frames of the refresh's phases, each pixel driven by a table from the
// old-image plane to the new, and the voltages down. Busy() is true until it
// has done, and nothing is written to the planes meanwhile.
//
// It shows two grays between black and white, by a gray pass after a
// picture has been shown with its grays black (StartGrayRefresh()): the
// pixels the old-image plane marks are driven some frames toward white, and
// those it marks that the new-image plane does not, the light grays, some
// frames more. Like any refresh it then copies the new image into the old,
// which is what PlanePanel takes a panel that copies to do.
//
// Every refresh takes the voltages down after it, whatever it is asked
// (AfterRefresh): bringing them up again takes about 33 ms and taking them
// down about 180, which a refresh pays each time.
//
// The panel is turned a quarter clockwise in the T5 as it is held: the
// panel's first row is the right edge, and its first column the top.
//
// It is a T5's alone: Start() refuses on any other board.

namespace bn::hw {

class T5PanelController final : public PlaneController {
 public:
  static constexpr core::DisplaySize kSize{.width = 960, .height = T5PanelBus::kRows};

  core::DisplaySize Size() const noexcept override { return kSize; }
  core::PanelTurn ReadingTurn() const noexcept override { return core::PanelTurn::kClockwise; }
  PlaneKeeping PlanesKept() const noexcept override { return PlaneKeeping::kCopying; }
  // Black, white, and the two grays of the gray pass.
  std::uint32_t Levels() const noexcept override { return 4; }
  [[nodiscard]] bool Start() noexcept override;
  [[nodiscard]] bool WriteRows(DisplayPlane plane, std::uint16_t firstRow,
                               std::span<const std::uint8_t> rows) noexcept override;
  [[nodiscard]] bool WriteWindow(DisplayPlane plane, DisplayWindow window,
                                 std::span<const std::uint8_t> data) noexcept override;
  [[nodiscard]] bool ReadRows(DisplayPlane plane, std::uint16_t firstRow,
                              std::span<std::uint8_t> rows) noexcept override;
  [[nodiscard]] bool StartRefresh(core::RefreshMode mode, AfterRefresh after) noexcept override;
  [[nodiscard]] bool StartGrayRefresh(AfterRefresh after) noexcept override;
  bool Busy() noexcept override;
  [[nodiscard]] bool PowerOff() noexcept override;
  [[nodiscard]] bool Sleep() noexcept override;

  // What the last refresh came to, once Busy() is false: whether it was
  // sent, and how many of its rows were driven longer than their time.
  bool LastSent() const noexcept { return lastSent_; }
  std::uint32_t LastLateRows() const noexcept { return lastLateRows_; }

 private:
  static void Work(void* self) noexcept;
  // Hands the refresh task its next refresh: of `mode`, or the gray pass.
  bool Ask(core::RefreshMode mode, bool grays, core::SpanId span) noexcept;
  // On the refresh task: one refresh of `mode`, or the gray pass, the
  // voltages up and down.
  void Refresh(core::RefreshMode mode, bool grays) noexcept;
  bool SendPhases(std::span<const RefreshPhase> phases) noexcept;

  T5PanelPower power_{kT5VcomMv};
  T5PanelBus bus_;
  // Both planes, one after the other, in PSRAM; and three rows of codes as
  // they are sent, in memory the bus can send from: two used in turn, and
  // one that drives nothing.
  std::uint8_t* planeMemory_ = nullptr;
  std::array<std::uint8_t*, 3> rows_{};
  SoftPlanes planes_{kSize, {}, {}};
  TaskHandle_t task_ = nullptr;
  bool started_ = false;

  // The refresh asked for, written before the refresh task is told and read
  // by it after; busy_ is set true by StartRefresh() and false by the task,
  // and what the task wrote before it (planes, results) is the caller's
  // once it reads false.
  core::RefreshMode requested_ = core::RefreshMode::kFull;
  bool grayRequested_ = false;  // The gray pass, in place of a refresh of requested_.
  std::atomic<bool> busy_{false};
  bool lastSent_ = false;
  std::uint32_t lastLateRows_ = 0;

  // The refresh in progress, for its trace span when Busy() sees it end.
  bool spanOpen_ = false;
  std::uint32_t busySince_ = 0;
  core::SpanId busySpan_{};
};

// The one T5 panel.
T5PanelController& T5Panel() noexcept;

}  // namespace bn::hw

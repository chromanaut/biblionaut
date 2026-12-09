#pragma once

#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <array>
#include <cstdint>
#include <span>

#include "core/display.h"
#include "core/trace.h"
#include "hw/handoff.h"
#include "hw/level_controller.h"
#include "hw/level_frames.h"
#include "t5/panel_bus.h"
#include "t5/panel_power.h"

// The T5's panel, driven by a controller that the firmware implements
// itself, which keeps two images in four levels (hw/level_controller.h).
//
// The panel has no controller: the processor sends every frame of a refresh
// itself (t5/panel_bus.h, hw/frame_clock.h). So this class keeps the image
// the panel shows and the next one in PSRAM, at two bits per pixel, and a
// dedicated task on the second core sends a refresh from them. The task
// brings the voltages up (t5/panel_power.h), sends the frames of the
// refresh's phases, and switches the voltages off. In each frame, a table
// drives each pixel from its level in one image to its level in the other
// (hw/level_frames.h, LevelPhasesFor()). The task then copies the next
// image over the one shown. Busy() is true until the task has finished, and
// nothing writes to the images meanwhile: a Handoff (hw/handoff.h) passes
// the refresh to the task and back, and while the task holds the refresh,
// the images belong to the task.
//
// Every refresh switches the voltages off afterward, so each refresh spends
// about 33 ms to bring them up again and about 180 ms to switch them off.
//
// The panel is turned a quarter clockwise in the T5 as it is held: the
// panel's first row is the right edge, and its first column the top.
//
// It works only on a T5: Start() fails on any other board.

namespace bn::hw {

class T5PanelController final : public LevelController {
 public:
  static constexpr core::DisplaySize kSize{.width = 960, .height = T5PanelBus::kRows};

  core::DisplaySize Size() const noexcept override { return kSize; }
  core::PanelTurn ReadingTurn() const noexcept override { return core::PanelTurn::kClockwise; }
  [[nodiscard]] bool Start() noexcept override;
  std::span<std::uint8_t> NextImage() noexcept override;
  [[nodiscard]] bool StartRefresh(core::RefreshMode mode) noexcept override;
  bool Busy() noexcept override;
  bool LastSent() const noexcept override { return refresh_.LastResult().sent; }
  [[nodiscard]] bool Sleep() noexcept override;

  // How many of the last refresh's rows were driven past their time. Valid
  // once Busy() is false.
  std::uint32_t LastLateRows() const noexcept { return refresh_.LastResult().lateRows; }

 private:
  // The result of a refresh: whether it was sent, and how many of its rows
  // were driven past their time.
  struct RefreshResult {
    bool sent = false;
    std::uint32_t lateRows = 0;
  };

  static void Work(void* self) noexcept;
  // Runs on the refresh task: one refresh of `mode`, bringing the voltages up
  // and down.
  RefreshResult Refresh(core::RefreshMode mode) noexcept;
  // Returns the number of rows driven past their time.
  std::uint32_t SendPhases(std::span<const LevelPhase> phases) noexcept;

  T5PanelPower power_{kT5VcomMv};
  T5PanelBus bus_;
  // Both images, the one shown and then the next, in PSRAM; and three rows
  // of codes in the form they are sent, in memory the bus can send from:
  // two that the code uses alternately, and one that drives nothing.
  std::uint8_t* imageMemory_ = nullptr;
  std::array<std::uint8_t*, 3> rows_{};
  TaskHandle_t task_ = nullptr;
  bool started_ = false;

  // The refresh, which StartRefresh() passes to the task and the task passes
  // back when it is over. The images and the rows of codes go with it: they
  // belong to the task while it holds the refresh.
  Handoff<core::RefreshMode, RefreshResult> refresh_;

  // The refresh in progress, for its trace span when Busy() detects its end.
  bool spanOpen_ = false;
  std::uint32_t busySince_ = 0;
  core::SpanId busySpan_{};
};

// The one T5 panel.
T5PanelController& T5Panel() noexcept;

}  // namespace bn::hw

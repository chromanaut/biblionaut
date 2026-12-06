#pragma once

#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <array>
#include <atomic>
#include <cstdint>
#include <span>

#include "core/display.h"
#include "core/trace.h"
#include "hw/level_controller.h"
#include "hw/level_frames.h"
#include "t5/panel_bus.h"
#include "t5/panel_power.h"

// The T5's panel as a controller of the firmware's own, keeping two images
// in four levels (hw/level_controller.h).
//
// The panel has none: the processor sends every frame of a refresh itself
// (t5/panel_bus.h, hw/frame_clock.h). So the image it shows and the next
// are kept in PSRAM, two bits a pixel, and a refresh is sent from them by a
// task of its own on the second core: the voltages up (t5/panel_power.h),
// the frames of the refresh's phases, each pixel driven by a table from its
// level in the one image to its level in the other (hw/level_frames.h,
// LevelPhasesFor()), and the voltages down. It then copies the next image
// over the one shown. Busy() is true until it has done, and nothing is
// written to the images meanwhile.
//
// Every refresh takes the voltages down after it: bringing them up again
// takes about 33 ms and taking them down about 180, which a refresh pays
// each time.
//
// The panel is turned a quarter clockwise in the T5 as it is held: the
// panel's first row is the right edge, and its first column the top.
//
// It is a T5's alone: Start() refuses on any other board.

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
  bool LastSent() const noexcept override { return lastSent_; }
  [[nodiscard]] bool Sleep() noexcept override;

  // How many of the last refresh's rows were driven longer than their
  // time, once Busy() is false.
  std::uint32_t LastLateRows() const noexcept { return lastLateRows_; }

 private:
  static void Work(void* self) noexcept;
  // On the refresh task: one refresh of `mode`, the voltages up and down.
  void Refresh(core::RefreshMode mode) noexcept;
  void SendPhases(std::span<const LevelPhase> phases) noexcept;

  T5PanelPower power_{kT5VcomMv};
  T5PanelBus bus_;
  // Both images, the one shown and then the next, in PSRAM; and three rows
  // of codes as they are sent, in memory the bus can send from: two used in
  // turn, and one that drives nothing.
  std::uint8_t* imageMemory_ = nullptr;
  std::array<std::uint8_t*, 3> rows_{};
  TaskHandle_t task_ = nullptr;
  bool started_ = false;

  // The refresh asked for, written before the refresh task is told and read
  // by it after; busy_ is set true by StartRefresh() and false by the task,
  // and what the task wrote before it (images, results) is the caller's
  // once it reads false.
  core::RefreshMode requested_ = core::RefreshMode::kFull;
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

#pragma once

#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "core/display.h"
#include "core/trace.h"
#include "hw/handoff.h"
#include "hw/level_controller.h"
#include "hw/level_frames.h"
#include "s3panel/panel_bus.h"
#include "s3panel/panel_supply.h"

// A panel with no controller, driven by a controller that the firmware
// implements itself, which keeps two images in four levels
// (hw/level_controller.h). The T5 (t5/panel_controller.h), the PaperS3
// (papers3/panel.h) and the Metalio E-Ink 4 Plus (metalio4plus/panel.h)
// each make one, with their own pins, panel, power and orientation.
//
// The panel has no controller: the processor sends every frame of a refresh
// itself (s3panel/panel_bus.h, hw/frame_clock.h). So this class keeps the
// image the panel shows and the next one in PSRAM, at two bits per pixel,
// and a dedicated task on the second core sends a refresh from them. The
// task brings the panel's power up (s3panel/panel_supply.h), sends the
// frames of the refresh's phases, and switches the power off. In each
// frame, a table drives each pixel from its level in one image to its level
// in the other (hw/level_frames.h, LevelPhasesFor()). The task then copies
// the next image over the one shown. Busy() is true until the task has
// finished, and nothing writes to the images meanwhile: a Handoff
// (hw/handoff.h) passes the refresh to the task and back, and while the task
// holds the refresh, the images belong to the task.
//
// It works only on the board it was made for: Start() fails on any other.

namespace bn::hw {

// What a board gives its panel controller beyond the pins and the power.
struct S3PanelBoard {
  // Whether the firmware runs on this board.
  bool (*found)() noexcept;
  // How the panel is turned in the board as it is held to read.
  core::PanelTurn turn;
  // The name of the refresh task.
  const char* taskName;
};

class S3PanelController final : public LevelController {
 public:
  S3PanelController(PanelSupply& supply, const S3PanelPins& pins, const S3PanelShape& shape,
                    const S3PanelBoard& board) noexcept
      : supply_(supply),
        bus_(pins, shape),
        shape_(shape),
        size_{.width = shape.width, .height = shape.rows},
        imageBytes_(LevelRowBytes(shape.width) * shape.rows),
        board_(board) {}

  core::DisplaySize Size() const noexcept override { return size_; }
  core::PanelTurn ReadingTurn() const noexcept override { return board_.turn; }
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
  // Runs on the refresh task: one refresh of `mode`, bringing the power up
  // and down.
  RefreshResult Refresh(core::RefreshMode mode) noexcept;
  // Returns the number of rows driven past their time.
  std::uint32_t SendPhases(std::span<const LevelPhase> phases) noexcept;

  PanelSupply& supply_;
  S3PanelBus bus_;
  const S3PanelShape shape_;
  const core::DisplaySize size_;
  // The bytes of each image.
  const std::size_t imageBytes_;
  const S3PanelBoard board_;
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

}  // namespace bn::hw

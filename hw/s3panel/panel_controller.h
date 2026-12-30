#pragma once

#include <freertos/FreeRTOS.h>  // IWYU pragma: keep (task.h requires it before itself)
#include <freertos/task.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#ifdef BN_FRAME_TRIAL
#include <atomic>
#endif

#include "core/display.h"
#include "core/handoff.h"
#include "core/trace.h"
#include "esp32/loop.h"
#include "hw/frame_clock.h"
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
// task brings the panel's power up (s3panel/panel_supply.h) and sends the
// frames of the refresh's phases. In each frame, a table drives each pixel
// from its level in one image to its level in the other
// (hw/level_frames.h, LevelPhasesFor()). The task then copies the next
// image over the one shown. Busy() is true until then, and nothing writes
// to the images meanwhile: a Handoff (core/handoff.h) passes the refresh to
// the task and back, and while the task holds the refresh, the images
// belong to the task.
//
// The task takes the power down after it has handed the refresh back, so
// Busy() does not wait for the voltages to fall. A refresh that is passed to
// the task meanwhile begins when they have. The task never keeps the power
// up for the next refresh: on the E-Ink 4 Plus, that left the picture grainy
// (docs/metalio4plus.md). The power and the bus belong to the task at all
// times, and nothing else uses them. Sleep() waits until the task has taken
// the power down.
//
// If the power cannot be taken down, the task keeps the chip awake and tries
// again every second, and before it does anything else that it is asked to.
// It starts no refresh meanwhile. Each failure goes into the trace
// (kInstantPanelPowerStuck), and Sleep() returns false if the power is still
// up after several more tries.
//
// A refresh some of whose rows did not reach the panel in time goes into the
// trace as well (kInstantPanelRowsLost). A few late rows leave the refresh
// sent but not exact (LastExact()). If the bus fails (S3PanelBus::Failed()),
// the refresh ends there and was not sent: the task switches the panel off at
// once, not after the rest of the frames.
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
#ifdef BN_FRAME_TRIAL
  bool FirstFrameSent() const noexcept { return firstFrameUs_.load(std::memory_order_relaxed) != 0; }
#endif
  bool LastSent() const noexcept override { return refresh_.LastResult().sent; }
  bool LastExact() const noexcept override { return refresh_.LastResult().lostRows == 0; }
  [[nodiscard]] bool Sleep() noexcept override;

 private:
  // What the loop hands the refresh task: a refresh of `mode`, or a request
  // that does nothing. The task takes a request only once the power of the
  // refresh before it is down, so Sleep() passes one that does nothing and
  // waits until it comes back.
  struct Request {
    bool refresh = false;
    core::RefreshMode mode = core::RefreshMode::kFull;
  };

  // The result of a refresh: whether it was sent, how many of its rows were
  // driven past their time, and how many reached the panel late or not at
  // all.
  struct RefreshResult {
    bool sent = false;
    std::uint32_t lateRows = 0;
    std::uint32_t lostRows = 0;
    // For a request that does nothing: the power is still up, although the
    // task tried to take it down before it handed the request back.
    bool powerStuck = false;
#if BN_TRACE_LEVEL >= 3
    RowLateness lateness;
#endif
  };

  static void Work(void* self) noexcept;
  // The next two run on the refresh task.
  // One refresh of `mode`. It brings the power up, and leaves it up for
  // PowerDown(), whether or not the refresh was sent.
  RefreshResult Refresh(core::RefreshMode mode) noexcept;
  // Takes the power down, if Refresh() left it up or an earlier call could
  // not. powerUp_ stays set if this one could not either.
  void PowerDown() noexcept;
  // Sends the frames of each phase, or fewer if the bus fails. Returns the
  // number of rows driven past their time.
  std::uint32_t SendPhases(std::span<const LevelPhase> phases, RowLateness* summary) noexcept;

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

  // The request, which StartRefresh() or Sleep() passes to the task and the
  // task passes back when it is over. The images and the rows of codes go
  // with it: they belong to the task while it holds the request.
  core::Handoff<Request, RefreshResult> refresh_;

  // The refresh task's own: whether the panel's power may be up, how many
  // times in a row taking it down has failed, and the last refresh's result,
  // which the task hands back again with a request that does nothing.
  bool powerUp_ = false;
  std::uint32_t downFailures_ = 0;
  RefreshResult lastResult_;
  // Keeps the chip awake while the power is up: once the refresh is handed
  // back, the loop may become idle before the voltages have fallen, and a
  // firmware with power management could sleep then.
  AwakeHold awake_{"panel"};

  // The refresh in progress, for its trace span when Busy() detects its end.
#ifdef BN_FRAME_TRIAL
  // The only progress the loop may read before the task hands the images back.
  // Zero until the first frame ends, then its offset from busySince_.
  std::atomic<std::uint32_t> firstFrameUs_{0};
#endif
  bool spanOpen_ = false;
  std::uint32_t busySince_ = 0;
  core::SpanId busySpan_{};
};

}  // namespace bn::hw

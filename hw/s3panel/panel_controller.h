#pragma once

#include <freertos/FreeRTOS.h>  // IWYU pragma: keep (task.h requires it before itself)
#include <freertos/task.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "core/display.h"
#include "core/handoff.h"
#include "core/trace.h"
#include "esp32/loop.h"
#include "hw/frame_clock.h"
#include "hw/level_controller.h"
#include "hw/level_frames.h"
#include "s3panel/panel_bus.h"
#include "s3panel/panel_supply.h"

namespace bn::hw {

// A board's part of its panel controller, besides the pins and the power.
struct S3PanelBoard {
  // Returns whether the firmware runs on this board.
  bool (*found)() noexcept;
  // The panel's rotation in the board as the reader holds it.
  core::PanelTurn turn;
  // The name of the refresh task.
  const char* taskName;
};

// The controller of a panel that has no controller chip. The processor sends
// every frame of a refresh itself (docs/panel-and-buttons.md, Panels driven by
// the processor).
//
// This class keeps the image that the panel shows and the next one in PSRAM. A
// task on the second core brings the panel's power up, sends the frames, copies
// the next image over the image shown, and hands both images back to the loop.
// Until then, Busy() is true, and the caller must not write to the images. The
// task then switches the power off, and starts no refresh until it is off.
//
// If the power stays up, the task keeps the chip awake, and tries again every
// second and before each request. Sleep() waits for the power to go off, and
// returns false if it stays up after several more tries.
//
// If a few rows were late, the refresh counts as sent but not exact
// (LastExact()). If the bus fails, the task ends the refresh at once, and the
// refresh counts as not sent.
//
// Start() fails on every board other than `board`. `supply` must outlive the
// controller. One task calls the public functions.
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
  bool LastExact() const noexcept override { return refresh_.LastResult().lostRows == 0; }
  [[nodiscard]] bool Sleep() noexcept override;

 private:
  // A request from the loop to the refresh task. Before the task takes a
  // request, it tries to switch off power that is still on. Sleep() therefore
  // sends a request without a refresh, and waits for the task to hand it back.
  struct Request {
    bool refresh = false;
    core::RefreshMode mode = core::RefreshMode::kFull;
  };

  struct RefreshResult {
    bool sent = false;
    std::uint32_t lateRows = 0;  // Rows that the panel drove past their time.
    std::uint32_t lostRows = 0;  // Rows that reached the panel late or not at all.
    // Whether the power is still on. Set only for a request without a refresh.
    bool powerStuck = false;
#if BN_TRACE_LEVEL >= 3
    RowLateness lateness;
#endif
  };

  // The refresh task. It alone calls the functions below.
  static void Work(void* self) noexcept;
  // Refreshes the panel, and leaves the power up for PowerDown(), also if the
  // refresh fails.
  RefreshResult Refresh(core::RefreshMode mode) noexcept;
  // Switches the power off if it may be up (powerUp_). If that fails, powerUp_
  // stays set.
  void PowerDown() noexcept;
  // Sends the frames of each phase, until the bus fails. Returns the number of
  // rows that the panel drove past their time.
  std::uint32_t SendPhases(std::span<const LevelPhase> phases, RowLateness* summary) noexcept;

  PanelSupply& supply_;
  S3PanelBus bus_;
  const S3PanelShape shape_;
  const core::DisplaySize size_;
  const std::size_t imageBytes_;  // The size of one image.
  const S3PanelBoard board_;
  // Both images, in PSRAM: the image that the panel shows, and then the next
  // image.
  std::uint8_t* imageMemory_ = nullptr;
  // Three rows of codes, in memory that the bus can send from. The task uses
  // the first two alternately, and the third drives nothing.
  std::array<std::uint8_t*, 3> rows_{};
  TaskHandle_t task_ = nullptr;
  bool started_ = false;

  // Passes a request to the task and back. While the task has the request, only
  // the task may use the images and the rows of codes.
  core::Handoff<Request, RefreshResult> refresh_;

  // Only the refresh task uses the members from here to awake_.
  bool powerUp_ = false;            // Whether the panel's power may be up.
  std::uint32_t downFailures_ = 0;  // The failed tries to switch the power off, in succession.
  // The result of the last refresh. The task also returns it for a request
  // without a refresh.
  RefreshResult lastResult_;
  // Keeps the chip awake while the power is up. The loop may become idle before
  // the voltages are down, and the chip could then sleep.
  AwakeHold awake_{"panel"};

  // The trace span of the current refresh. Busy() records it once the refresh
  // has ended.
  bool spanOpen_ = false;
  std::uint32_t busySince_ = 0;
  core::SpanId busySpan_{};
};

}  // namespace bn::hw

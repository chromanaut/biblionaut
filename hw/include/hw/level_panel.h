#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

#include "core/clock.h"
#include "core/display.h"
#include "hw/level_controller.h"

namespace bn::hw {

// Shows pictures on a panel without a controller chip (hw/level_controller.h).
// docs/panel-and-buttons.md (Panels driven by the processor) explains the
// design.
//
// Callers use core::Display. The panel requests a picture's strips once, and
// releases the picture when the refresh ends. One refresh shows the picture
// with its grays.
//
// A fast refresh needs an exact image of what the panel shows. LevelPanel has
// none after Start(), or after a refresh with late rows
// (LevelController::LastExact()). Until a half or full refresh succeeds, it
// makes a half refresh instead of a fast one, and Prepare() fails.
//
// Unlike PlanePanel, LevelPanel ignores the `restAfterUs` of Show(), because
// the controller switches the drive voltages off after every refresh. Its
// Hurry() does nothing, because there is no gray pass to skip.
//
// The panel fails if the controller rejects a refresh, could not send it in
// full, or does not finish it within kGiveUpUs. It also fails if Sleep() could
// not switch the voltages off. It then reports Failed() and does nothing more
// until Start(). Only Start() and Sleep() can wait.
class LevelPanel final : public core::Display {
 public:
  // How long the panel waits for the end of a refresh before it fails.
  static constexpr std::uint64_t kGiveUpUs = 20'000'000;

  // `controller` and `clock` must outlive this object.
  LevelPanel(LevelController& controller, core::Clock& clock) noexcept;

  core::DisplaySize Size() const noexcept override { return controller_.Size(); }
  core::PanelTurn ReadingTurn() const noexcept override { return controller_.ReadingTurn(); }
  std::uint32_t Levels() const noexcept override { return 4; }

  [[nodiscard]] bool Start() noexcept override;
  [[nodiscard]] bool Show(core::PanelPicture& picture, core::RefreshMode mode,
                          std::uint64_t restAfterUs) noexcept override;
  [[nodiscard]] bool Prepare(core::PanelPicture& picture) noexcept override;
  void Tick(std::uint64_t untilUs) noexcept override;
  bool Busy() const noexcept override { return phase_ != Phase::kIdle; }
  bool WorkWaiting() const noexcept override;
  bool Holding() const noexcept override { return showing_ != nullptr; }
  bool Abandon() noexcept override;
  void Hurry() noexcept override {}
  bool Failed() const noexcept override { return phase_ == Phase::kFailed; }
  const core::ShowReport& LastShow() const noexcept override { return report_; }
  [[nodiscard]] bool Sleep() noexcept override;

 private:
  enum class Phase : std::uint8_t {
    kIdle,        // Nothing.
    kWriting,     // Writing the picture's strips into the next image.
    kRefreshing,  // Waiting for the refresh that shows it.
    kPreparing,   // Writing another picture ahead of its Show().
    kFailed,
  };

  // A pass over a picture's strips.
  struct PassState {
    core::PanelPicture* picture = nullptr;
    bool ahead = false;    // Whether Prepare() began it, not Show().
    std::size_t next = 0;  // The strip to request next.
    std::uint64_t startedUs = 0;
    std::uint32_t traceStartUs = 0;
  };

  void BeginPass(core::PanelPicture& picture, bool ahead) noexcept;
  // Returns whether WriteNextStrip() can continue: the picture has the next
  // strip ready, or the pass is over.
  bool NextStripReady() const noexcept;
  // Writes the pass's next strip. Returns true if the pass is over or has
  // failed.
  bool WriteNextStrip() noexcept;
  // Converts a row of a picture's pixels into the panel's levels.
  void TurnRow(std::span<const std::uint8_t> pixels, std::uint32_t levels, std::span<std::uint8_t> out) const noexcept;
  void EndPass(std::uint64_t now) noexcept;
  // Ends a pass whose picture could not supply a strip.
  void GiveUpPass() noexcept;
  void StartRefresh(std::uint64_t now) noexcept;
  void Fail() noexcept;

  LevelController& controller_;
  core::Clock& clock_;

  Phase phase_ = Phase::kIdle;
  bool started_ = false;
  // Whether the controller's image matches what the panel shows, so that a fast
  // refresh is correct.
  bool shownKnown_ = false;

  // The picture that Show() received, until the panel releases it.
  core::PanelPicture* showing_ = nullptr;
  core::RefreshMode mode_ = core::RefreshMode::kFull;
  // Whether the current pass has found a gray.
  bool graysSeen_ = false;

  // The picture that Prepare() received.
  core::PanelPicture* prepared_ = nullptr;
  bool preparedGrays_ = false;

  PassState pass_;
  std::uint64_t waitSinceUs_ = 0;
  core::ShowReport report_;
};

}  // namespace bn::hw

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "core/clock.h"
#include "core/display.h"
#include "hw/level_controller.h"

namespace bn::hw {

// A panel whose controller keeps the picture it shows and the next picture
// in four levels (hw/level_controller.h). It shows pictures through the
// interface in core/display.h. The T5's panel is one.
//
// The panel asks a picture for its strips once. It converts each strip into
// the panel's four levels, with each pixel at the nearest one, and writes it
// into the next image. Then one refresh shows the picture, including its
// grays. The panel writes nothing again afterwards: the refresh leaves the
// picture in the image shown, which the next fast refresh drives from.
//
// A fast refresh is correct only while the image shown holds what the panel
// shows, which is from the first half or full refresh after Start(). Until
// then, and after a refresh some of whose rows did not reach the panel in
// time (LevelController::LastExact()), the panel makes a half refresh
// instead of a requested fast one.
//
// The panel can write a picture into the next image ahead of showing it
// (Prepare()). Every refresh shows the next image, so a Show() of that picture
// by any refresh starts the refresh at once, or, while the panel is still
// writing the picture, continues the writing from the strip it had reached.
//
// If the controller rejects a refresh, could not send one (LevelController::
// LastSent()), or does not finish one within kGiveUpUs, the panel has failed
// (Failed()). It makes no further call to the picture, which is not on the
// panel, and does nothing more until Start(). It has also failed if Sleep()
// could not switch the drive voltages off.
//
// The controller manages the drive voltages: a panel driven frame by frame
// switches them off after every refresh, once it has reported the refresh
// finished. So the panel ignores how long Show() asks for them to be kept up,
// and a picture has no grays to leave out when it is hurried. No method waits
// except Sleep(): Tick() writes strips until the time it is given.
class LevelPanel final : public core::Display {
 public:
  // If a refresh is still under way after this long, the panel treats it as
  // failed.
  static constexpr std::uint64_t kGiveUpUs = 20'000'000;

  // Both must outlive this object.
  LevelPanel(LevelController& controller, core::Clock& clock) noexcept;

  core::DisplaySize Size() const noexcept override { return controller_.Size(); }
  core::PanelTurn ReadingTurn() const noexcept override { return controller_.ReadingTurn(); }
  std::uint32_t Levels() const noexcept override { return 4; }
  // The images store four pixels per byte.
  std::uint16_t ColumnStep() const noexcept override { return 4; }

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
  // What the panel is doing.
  enum class Phase : std::uint8_t {
    kIdle,        // Nothing; the picture last shown is on the panel.
    kWriting,     // The picture's strips, into the next image.
    kRefreshing,  // The refresh that shows it.
    kPreparing,   // Another picture's strips, into the next image, ahead.
    kFailed,
  };

  // A pass of a picture's strips under way.
  struct PassState {
    core::PanelPicture* picture = nullptr;
    bool ahead = false;    // Written ahead (Prepare()), not to be shown now.
    std::size_t next = 0;  // The strip to request next.
    std::uint64_t startedUs = 0;
    std::uint32_t traceStartUs = 0;
  };

  // Starts a pass of `picture`'s strips.
  void BeginPass(core::PanelPicture& picture, bool ahead) noexcept;
  // Whether the pass's next strip can be written now: the picture has it
  // ready, or the pass is over.
  bool NextStripReady() const noexcept;
  // Writes the pass's next strip. Returns true when the pass is over (or has
  // failed, or was given up).
  bool WriteNextStrip() noexcept;
  // Converts a row of a picture's pixels into the panel's levels, and writes
  // them into `out`.
  void TurnRow(std::span<const std::uint8_t> pixels, std::uint32_t levels, std::span<std::uint8_t> out) const noexcept;
  void EndPass(std::uint64_t now) noexcept;
  // Called when a strip could not be produced or did not fit: abandons the
  // pass, and with it the picture, or whatever the pass was writing the
  // picture for.
  void GiveUpPass() noexcept;
  void StartRefresh(std::uint64_t now) noexcept;
  void Fail() noexcept;

  LevelController& controller_;
  core::Clock& clock_;

  Phase phase_ = Phase::kIdle;
  bool started_ = false;
  // Whether the image shown holds what the panel shows, so that a fast
  // refresh is correct.
  bool shownKnown_ = false;

  // The picture being shown, while the panel holds it, and the refresh that
  // shows it.
  core::PanelPicture* showing_ = nullptr;
  core::RefreshMode mode_ = core::RefreshMode::kFull;
  // Whether the picture written into the next image has a gray in it.
  bool graysSeen_ = false;

  // A picture written ahead into the next image, and whether it has grays.
  core::PanelPicture* prepared_ = nullptr;
  bool preparedGrays_ = false;

  PassState pass_;
  std::uint64_t waitSinceUs_ = 0;
  core::ShowReport report_;

  // Tables that convert a byte of a picture of two levels into two bytes of
  // levels, with the first in the top byte, and a byte of a picture of
  // sixteen levels into a nibble of levels.
  std::array<std::uint16_t, 256> fromTwo_{};
  std::array<std::uint8_t, 256> fromSixteen_{};
};

}  // namespace bn::hw

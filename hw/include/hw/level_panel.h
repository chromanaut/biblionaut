#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "core/clock.h"
#include "core/display.h"
#include "hw/level_controller.h"

namespace bn::hw {

// A panel whose controller keeps the picture it shows and the next in four
// levels (hw/level_controller.h), shown pictures as core/display.h has it:
// the T5's.
//
// A picture is asked for its strips once. Each is turned into the panel's
// four levels, each pixel the nearest, and written into the next image;
// then one refresh shows it, grays and all. Nothing is written again after
// it: the refresh leaves the picture in the image shown, which is what the
// next fast refresh drives from.
//
// A fast refresh is right only while the image shown holds what the panel
// shows: from the first half or full refresh after Start(), for as long as
// every refresh is sent. A fast refresh asked for otherwise is made a half
// one.
//
// The drive voltages are the controller's: a panel driven frame by frame
// takes them down after every refresh, so the time a picture asks them to
// be kept up for is not kept, and a picture has no grays to leave out when
// it is hurried. Nothing waits but Sleep(): Tick() writes strips until the
// time it is given.
class LevelPanel final : public core::Display {
 public:
  // A refresh still under way after this long is taken to have failed.
  static constexpr std::uint64_t kGiveUpUs = 20'000'000;

  // Both outlast this.
  LevelPanel(LevelController& controller, core::Clock& clock) noexcept;

  core::DisplaySize Size() const noexcept override { return controller_.Size(); }
  core::PanelTurn ReadingTurn() const noexcept override { return controller_.ReadingTurn(); }
  std::uint32_t Levels() const noexcept override { return 4; }
  // The images keep four pixels to a byte.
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
    std::size_t next = 0;  // The strip asked for next.
    std::uint64_t startedUs = 0;
    std::uint32_t traceStartUs = 0;
  };

  // Starts a pass of `picture`'s strips.
  void BeginPass(core::PanelPicture& picture, bool ahead) noexcept;
  // The pass's next strip can be written now: the picture has it ready, or
  // the pass is over.
  bool NextStripReady() const noexcept;
  // Writes the pass's next strip. True when the pass is over (or has
  // failed, or was given up).
  bool WriteNextStrip() noexcept;
  // Turns a row of a picture's pixels into the panel's levels, into `out`.
  void TurnRow(std::span<const std::uint8_t> pixels, std::uint32_t levels, std::span<std::uint8_t> out) const noexcept;
  void EndPass(std::uint64_t now) noexcept;
  // A strip could not be had, or did not fit: the pass is given up, and
  // with it the picture, or what it was being written for.
  void GiveUpPass() noexcept;
  void StartRefresh(std::uint64_t now) noexcept;
  void Fail() noexcept;

  LevelController& controller_;
  core::Clock& clock_;

  Phase phase_ = Phase::kIdle;
  bool started_ = false;
  // The image shown holds what the panel shows, so a fast refresh is right.
  bool shownKnown_ = false;

  // The picture being shown, while it is held, and the refresh it is shown
  // by.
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

  // A byte of a picture in two levels as two bytes of levels, the first in
  // the top byte; and a byte of a picture in sixteen as a nibble of levels.
  std::array<std::uint16_t, 256> fromTwo_{};
  std::array<std::uint8_t, 256> fromSixteen_{};
};

}  // namespace bn::hw

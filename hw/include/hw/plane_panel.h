#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "core/clock.h"
#include "core/display.h"
#include "hw/plane_controller.h"

namespace bn::hw {

// A panel whose controller holds two planes of a bit a pixel (the X4's, the
// X3's, and the desktop's simulation of them: hw/plane_controller.h), shown
// pictures as core/display.h has it.
//
// What the controller's planes hold is followed here, by the rules the
// controller keeps them by (PlaneController::PlanesKept()): which of its
// two memories is the new-image plane, what each holds, and what the panel
// shows. So whoever draws needs to know none of it, and this knows, at each
// point, whether a fast refresh would be right:
//
//  - A fast refresh is right only if the old-image plane holds what the
//    panel shows. If it does not, a fast refresh asked for is made a half
//    one, which drives every pixel by the new-image plane alone.
//  - A picture is written in black and white, every pixel that is not white
//    black, into the new-image plane, and for a half or full refresh into
//    the old-image plane too. On a panel that shows four levels, a picture
//    with grays in it is then written again as the marks of its grays, and
//    the gray pass shows them (PlaneController::StartGrayRefresh()).
//  - Once the picture is shown and the drive voltages are switched off, if
//    the old-image plane may not hold the picture in black and white, the
//    picture is written into it once more, so that the next picture can be
//    shown by a fast refresh. Until then the picture is held (Holding()).
//    On any panel that is after a gray pass, which leaves its marks in the
//    planes. On a panel that swaps its planes it is after every switch-off:
//    where the X4's planes are left then follows its rule (as they were when
//    the voltages came on) after fast refreshes alone, and was read back
//    otherwise with a half or full refresh among them; so what either holds
//    is taken not to be known, and a picture written ahead is written
//    again.
//
// A picture's pixels, in any of its levels, are turned into the planes'
// bits through a table for each byte, kChunkBytes of each plane at a time;
// a picture in two levels is written as it is, its bytes being the planes'
// own. Nothing waits but Sleep(): Tick() writes strips until the time it is
// given.
class PlanePanel final : public core::Display {
 public:
  // A refresh, or the switching off of the voltages, still under way after
  // this long is taken to have failed.
  static constexpr std::uint64_t kGiveUpUs = 20'000'000;
  // Bytes of a plane turned from a picture's pixels and written at a time.
  static constexpr std::size_t kChunkBytes = 2048;

  // Both outlast this.
  PlanePanel(PlaneController& controller, core::Clock& clock) noexcept : controller_(controller), clock_(clock) {}

  core::DisplaySize Size() const noexcept override { return controller_.Size(); }
  core::PanelTurn ReadingTurn() const noexcept override { return controller_.ReadingTurn(); }
  std::uint32_t Levels() const noexcept override { return controller_.Levels(); }
  // A plane keeps eight pixels to a byte.
  std::uint16_t ColumnStep() const noexcept override { return 8; }

  [[nodiscard]] bool Start() noexcept override;
  [[nodiscard]] bool Show(core::PanelPicture& picture, core::RefreshMode mode,
                          std::uint64_t restAfterUs) noexcept override;
  [[nodiscard]] bool Prepare(core::PanelPicture& picture) noexcept override;
  void Tick(std::uint64_t untilUs) noexcept override;
  bool Busy() const noexcept override;
  bool WorkWaiting() const noexcept override;
  bool Holding() const noexcept override { return showing_ != nullptr; }
  bool Abandon() noexcept override;
  void Hurry() noexcept override;
  bool Failed() const noexcept override { return phase_ == Phase::kFailed; }
  const core::ShowReport& LastShow() const noexcept override { return report_; }
  [[nodiscard]] bool Sleep() noexcept override;

  // Has both planes read back out of the controller whenever the panel is
  // at rest after something has changed them, and checked against what
  // this believes they hold: whether this code keeps the planes as the
  // controller does. Each plane's check is in the trace (hw/new_plane_held,
  // hw/old_plane_held: 1 as it should, 0 not, 2 if what it should hold is
  // not known), with the counts in the metrics (plane_checks,
  // planes_unexpected). What each plane holds is followed as a sum over its
  // bytes and where they are, which a plane read back is summed the same
  // way to; written in any order, a plane comes to the same sum. A plane
  // that does not hold what it should, or whose contents are not known, is
  // compared with what else it could hold, and the trace says which it
  // matched (hw/new_plane_found, hw/old_plane_found): what the other plane
  // should hold, the picture last shown, the marks of the last gray pass,
  // white, or the picture last written ahead. Reading is
  // slow, a chunk of rows each step of Tick(), and a picture shown or
  // prepared puts it off until the panel is next at rest. A controller
  // that cannot be read is said once (hw/planes_unreadable), and nothing
  // more is read. Call before Start().
  void CheckPlanes() noexcept { checking_ = true; }
  // Planes read back and checked, and found not to hold what they should.
  std::uint32_t PlanesChecked() const noexcept { return planesChecked_; }
  std::uint32_t PlanesUnexpected() const noexcept { return planesUnexpected_; }

 private:
  // What the panel is doing.
  enum class Phase : std::uint8_t {
    kIdle,            // Nothing; the picture shown may be held, the voltages off.
    kWriting,         // The picture's strips, for its refresh.
    kRefreshing,      // The refresh that shows it.
    kGrayWriting,     // Its strips again, as the marks of its grays.
    kGrayRefreshing,  // The gray pass.
    kResting,         // The voltages kept up after it, for another picture.
    kPoweringOff,     // The voltages being switched off.
    kSettling,        // Its strips again, into the old-image plane.
    kPreparing,       // Another picture's strips, into the new-image plane, ahead.
    kFailed,
  };

  // What a pass of a picture's strips writes.
  enum class Pass : std::uint8_t {
    kRefresh = 0,  // Black and white, for its refresh.
    kGrays = 1,    // The marks of its grays.
    kSettle = 2,   // Black and white, into the old-image plane only.
    kPrepare = 3,  // Black and white, into the new-image plane only.
  };

  // What one of the controller's memories holds: not known, the marks of a
  // gray pass, blank (white), or a picture in black and white, by the
  // number it was given when it came here.
  using Content = std::uint32_t;
  static constexpr Content kUnknown = 0;
  static constexpr Content kMarks = 1;
  static constexpr Content kBlank = 2;

  // A pass of a picture's strips under way.
  struct PassState {
    core::PanelPicture* picture = nullptr;
    Pass pass = Pass::kRefresh;
    bool toNew = false;
    bool toOld = false;
    std::size_t next = 0;  // The strip asked for next.
    std::uint64_t startedUs = 0;
    std::uint32_t traceStartUs = 0;
  };

  std::size_t OldIs() const noexcept { return newIs_ ^ 1U; }
  // The old-image plane holds what the panel shows.
  bool FastRight() const noexcept { return shown_ >= kBlank && memory_.at(OldIs()) == shown_; }
  // Starts a pass of `picture`'s strips.
  void BeginPass(core::PanelPicture& picture, Pass pass, bool toNew, bool toOld) noexcept;
  // The pass's next strip can be written now: the picture has it ready, or
  // the pass is over.
  bool NextStripReady() const noexcept;
  // Writes the pass's next strip. True when the pass is over (or has
  // failed, or the picture was given up).
  bool WriteNextStrip() noexcept;
  // Writes rows of one plane, whole rows or a window, as the strip lies.
  bool WritePlane(DisplayPlane plane, const core::PanelRect& rect, std::uint16_t firstRow, std::uint16_t rows,
                  std::span<const std::uint8_t> bits) noexcept;
  // Builds the tables that turn a byte of a picture in `levels` into the
  // planes' bits.
  void BuildTables(std::uint32_t levels) noexcept;
  // The pass is over: what the planes hold, and how long it took.
  void EndPass(std::uint64_t now) noexcept;
  // The grays are left out, some of their marks perhaps written: the
  // voltages switched off.
  void LeaveGraysOut(std::uint64_t now) noexcept;
  // A strip could not be had, or did not fit: the pass is given up, and
  // with it the picture, its grays, or what it was being written for.
  void GiveUpPass(std::uint64_t now) noexcept;
  // Starts the refresh that shows the picture written.
  void StartRefresh(std::uint64_t now) noexcept;
  // The voltages are to go off at the end of the refresh under way, or not.
  bool PowerOffAfter() const noexcept;
  void PowerOn() noexcept;
  void PoweredOff() noexcept;
  // The picture is on the panel, its grays and all: what follows.
  void AfterShown(std::uint64_t now) noexcept;
  // The voltages are off: the picture written again if it has to be.
  void AtRest(std::uint64_t now) noexcept;
  // The picture is done with.
  void Done() noexcept;
  // Waits on the controller. True when it is free; false while it is busy,
  // or if it has been busy too long, and then the panel has failed.
  bool ControllerFree(std::uint64_t now) noexcept;
  void Fail() noexcept;
  // The planes have changed: to be read back at the next rest.
  void Changed() noexcept;
  // Reads the next chunk of a plane back, if a check is due; after the
  // last, records what was found. False if there was nothing to read.
  bool CheckStep() noexcept;
  // Which of the other things a plane could hold the sum `sum` of a plane
  // read back is, the other plane's memory being `other`: as the trace has
  // it (hw/trace_ids.h, new_plane_found).
  std::uint32_t Found(std::uint32_t sum, std::size_t other) const noexcept;
  // What a byte at `position` of a plane adds to the plane's sum.
  static std::uint32_t Sum(std::size_t position, std::uint8_t value) noexcept;

  PlaneController& controller_;
  core::Clock& clock_;

  Phase phase_ = Phase::kIdle;
  bool started_ = false;
  // The panel's levels, and whether the planes may hold grays' marks.
  std::uint32_t panelLevels_ = 2;

  // The controller's two memories: which is the new-image plane, which was
  // when the voltages came on, and what each holds; and what the panel
  // shows, in black and white.
  std::array<Content, 2> memory_{kUnknown, kUnknown};
  std::size_t newIs_ = 0;
  std::size_t newIsAtPowerOn_ = 0;
  bool powered_ = false;
  Content shown_ = kUnknown;
  Content nextContent_ = kBlank + 1;

  // The picture shown, or being shown, while it is held.
  core::PanelPicture* showing_ = nullptr;
  Content showingContent_ = kUnknown;
  core::RefreshMode mode_ = core::RefreshMode::kFull;
  std::uint64_t restAfterUs_ = 0;
  std::uint64_t restUntilUs_ = 0;
  bool hurried_ = false;
  bool graysSeen_ = false;
  bool offAfterRefresh_ = false;  // The refresh under way switches the voltages off at its end.
  Phase afterPrepare_ = Phase::kIdle;

  // A picture written ahead into the new-image plane, and whether it has
  // grays.
  core::PanelPicture* prepared_ = nullptr;
  Content preparedContent_ = kUnknown;
  bool preparedGrays_ = false;

  PassState pass_;
  std::uint64_t waitSinceUs_ = 0;
  core::ShowReport report_;

  // A byte of a picture in its levels, as the bits it comes to: in black
  // and white, the marks of the dark grays, and the marks of either gray;
  // and how many pixels a byte holds.
  std::array<std::uint8_t, 256> blackWhite_{};
  std::array<std::uint8_t, 256> dark_{};
  std::array<std::uint8_t, 256> either_{};
  std::uint32_t pixelsPerByte_ = 8;
  std::uint32_t tableLevels_ = 0;
  // The planes' bits of a chunk of a strip's rows, and of a plane read back.
  std::array<std::uint8_t, kChunkBytes> newBits_{};
  std::array<std::uint8_t, kChunkBytes> oldBits_{};

  // Checking the planes (CheckPlanes()): the sum of what each memory holds,
  // where it is known, and of what the pass under way has written to the
  // new-image plane and the old; whether a check is due, how far it has
  // read (rows of the new-image plane, then of the old), and the sums read.
  bool checking_ = false;
  bool checkDue_ = false;
  std::array<std::uint32_t, 2> memorySum_{};
  std::array<std::uint32_t, 2> passSum_{};
  std::size_t checkRow_ = 0;
  std::array<std::uint32_t, 2> readSum_{};
  std::uint32_t planesChecked_ = 0;
  std::uint32_t planesUnexpected_ = 0;
  // What else a plane read back may be found to hold, as sums: white, the
  // picture last shown in black and white, the two kinds of marks of the
  // last gray pass, and the picture last written ahead.
  std::uint32_t blankSum_ = 0;
  std::uint32_t shownSum_ = 0;
  std::uint32_t darkSum_ = 0;
  std::uint32_t eitherSum_ = 0;
  std::uint32_t aheadSum_ = 0;
  bool shownKnown_ = false;
  bool marksKnown_ = false;
  bool aheadKnown_ = false;
};

}  // namespace bn::hw

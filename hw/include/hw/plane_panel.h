#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "core/clock.h"
#include "core/display.h"
#include "hw/plane_controller.h"

namespace bn::hw {

// A panel whose controller holds two planes of one bit per pixel (the X4's,
// the X3's, and the desktop's simulation of them: hw/plane_controller.h).
// It shows pictures through the interface in core/display.h.
//
// This class tracks what the controller's planes hold, by the rules that the
// controller keeps them by (PlaneController::PlanesKept()): which of its two
// memories is the new-image plane, what each holds, and what the panel
// shows. So the drawing code needs to know none of this, and this class
// knows at each point whether a fast refresh would be correct:
//
//  - A fast refresh is correct only if the old-image plane holds what the
//    panel shows. If it does not, the panel makes a half refresh instead of
//    a requested fast one; a half refresh drives every pixel by the
//    new-image plane alone.
//  - The panel writes a picture in black and white, with every pixel that
//    is not white as black, into the new-image plane, which is all that a
//    refresh of it needs. It writes the picture into the old-image plane too
//    in one case: before a half or full refresh that keeps the drive
//    voltages up, on a panel that swaps its planes. Such a refresh leaves the
//    old-image plane as it was, and a fast refresh may follow before the
//    voltages go off.
//  - On a panel that shows four levels, the panel then writes a picture that
//    has grays a second time, as the marks of its grays, and the gray pass
//    shows them (PlaneController::StartGrayRefresh()).
//  - Once the picture is shown and the drive voltages are switched off, if
//    the old-image plane may not hold the picture in black and white, the
//    panel writes the picture into it once more, so that it can show the
//    next picture by a fast refresh. Until then it holds the picture
//    (Holding()). On any panel, this happens after a gray pass, which leaves
//    its marks in the planes. On a panel that swaps its planes, it happens
//    after every switch-off. Where the X4's planes end up then follows the
//    X4's rule (as they were when the voltages came on) after fast refreshes
//    alone; with a half or full refresh among them, reading the planes back
//    found them elsewhere. So this class treats what either plane holds as
//    not known, and writes a picture written ahead again.
//  - A picture written ahead (Prepare()) goes into the new-image plane alone.
//    A Show() of it while the panel is still writing it continues the writing
//    from the strip it had reached, by any refresh. In the one case above, in
//    which the picture must go into both planes, the panel writes it again in
//    full instead, whether or not it had finished writing it ahead.
//
// The panel converts a picture's pixels, at any of its levels, into the
// planes' bits through a lookup table for each byte, kChunkBytes of each
// plane at a time. It writes a picture of two levels unchanged, because its
// bytes are already the planes' bits. No method waits except Sleep(): Tick()
// writes strips until the time it is given.
//
// If the controller rejects an operation, or stays busy for longer than
// kGiveUpUs, the panel has failed (Failed()), and the trace records what the
// controller was to do (hw/panel_failed). The panel then stops the controller
// (PlaneController::Stop()), so that the drive voltages do not stay on, and
// does nothing more until Start(), which begins as after Sleep(): the panel
// may show part of a picture, and the first picture is shown by a half or
// full refresh.
class PlanePanel final : public core::Display {
 public:
  // If a refresh, or switching the voltages off, is still under way after
  // this long, the panel treats it as failed: a second longer than a
  // driver waits, so that the panel never gives up on work that the driver
  // still expects to end.
  static constexpr std::uint64_t kGiveUpUs = kLongestBusyUs + 1'000'000;
  // How many bytes of a plane the panel converts from a picture's pixels and
  // writes at a time.
  static constexpr std::size_t kChunkBytes = 2048;

  // Both must outlive this object.
  PlanePanel(PlaneController& controller, core::Clock& clock, std::uint64_t turnWaitUs = 0) noexcept
      : controller_(controller), clock_(clock), turnWaitUs_(turnWaitUs) {}

  core::DisplaySize Size() const noexcept override { return controller_.Size(); }
  core::PanelTurn ReadingTurn() const noexcept override { return controller_.ReadingTurn(); }
  std::uint32_t Levels() const noexcept override { return controller_.Levels(); }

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
  void HurryForTurn() noexcept override;
  bool WaitingForTurn() const noexcept override { return phase_ == Phase::kResting && showing_ == nullptr; }
  bool Failed() const noexcept override { return phase_ == Phase::kFailed; }
  const core::ShowReport& LastShow() const noexcept override { return report_; }
  [[nodiscard]] bool Sleep() noexcept override;

  // Makes the panel read both planes back out of the controller whenever it
  // is at rest after something has changed them, and check them against what
  // this class believes they hold. The check shows whether this code tracks
  // the planes the way the controller keeps them. The trace records each
  // plane's check (hw/new_plane_held, hw/old_plane_held: 1 if it held what
  // it should, 0 if not, 2 if what it should hold is not known), and the
  // metrics hold the counts (plane_checks, planes_unexpected). The panel
  // tracks what each plane holds as a sum over its bytes and their
  // positions, and sums a plane read back the same way; a plane written in
  // any order produces the same sum. The panel compares a plane that does not
  // hold what it should, or whose contents are not known, with what else it
  // could hold, and the trace records which one it matched
  // (hw/new_plane_found, hw/old_plane_found): what the other plane should
  // hold, the picture last shown, the marks of the last gray pass, white, or
  // the picture last written ahead. Reading is slow, one chunk of rows in
  // each step of Tick(), and showing or preparing a picture postpones it
  // until the panel is next at rest. If the controller cannot be read, the
  // trace records that once (hw/planes_unreadable), and the panel reads
  // nothing more. Call this before Start().
  void CheckPlanes() noexcept { checking_ = true; }
  // How many planes the panel has read back and checked, and how many it
  // found not to hold what they should.
  std::uint32_t PlanesChecked() const noexcept { return planesChecked_; }
  std::uint32_t PlanesUnexpected() const noexcept { return planesUnexpected_; }

 private:
  // What the panel is doing.
  enum class Phase : std::uint8_t {
    kIdle,            // Nothing; the picture shown may be held, and the voltages are off.
    kWriting,         // The picture's strips, for its refresh.
    kRefreshing,      // The refresh that shows it.
    kGrayWriting,     // Its strips again, as the marks of its grays.
    kGrayRefreshing,  // The gray pass.
    kResting,         // Keeping the voltages up after it, for another picture.
    kPoweringOff,     // Switching the voltages off.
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

  // What the controller was to do when the panel failed. The trace records
  // the number (hw/trace_ids.h, panel_failed), so never renumber one.
  enum class Step : std::uint8_t {
    kStart = 0,     // Start.
    kWrite = 1,     // Accept rows of a picture into a plane.
    kRefresh = 2,   // Make the refresh that shows a picture.
    kGrayPass = 3,  // Make the gray pass.
    kPowerOff = 4,  // Switch the drive voltages off.
    kSleep = 5,     // Enter its lowest-power state.
  };

  // What one of the controller's memories holds: not known, the marks of a
  // gray pass, blank (white), or a picture in black and white, identified by
  // the number that the panel gave the picture when it received it.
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
    std::size_t next = 0;  // The strip to request next.
    std::uint64_t startedUs = 0;
    std::uint32_t traceStartUs = 0;
  };

  std::size_t OldIs() const noexcept { return newIs_ ^ 1U; }
  // Whether the old-image plane holds what the panel shows.
  bool FastRight() const noexcept { return shown_ >= kBlank && memory_.at(OldIs()) == shown_; }
  // Whether the picture being shown must be in both planes before its
  // refresh, rather than in the new-image plane alone.
  bool NeedsBothPlanes() const noexcept;
  // Starts a pass of `picture`'s strips.
  void BeginPass(core::PanelPicture& picture, Pass pass, bool toNew, bool toOld) noexcept;
  // Whether the pass's next strip can be written now: the picture has it
  // ready, or the pass is over.
  bool NextStripReady() const noexcept;
  // Writes the pass's next strip. Returns true when the pass is over (or has
  // failed, or the picture was given up).
  bool WriteNextStrip() noexcept;
  // Writes rows of one plane, as whole rows or as a window, depending on
  // where the strip lies.
  bool WritePlane(DisplayPlane plane, const core::PanelRect& rect, std::uint16_t firstRow, std::uint16_t rows,
                  std::span<const std::uint8_t> bits) noexcept;
  // Builds the tables that convert a byte of a picture with `levels` levels
  // into the planes' bits.
  void BuildTables(std::uint32_t levels) noexcept;
  // Ends the pass, and records what the planes hold and how long the pass
  // took.
  void EndPass(std::uint64_t now) noexcept;
  // Leaves the grays out, perhaps after writing some of their marks, and
  // switches the voltages off.
  void LeaveGraysOut(std::uint64_t now) noexcept;
  // Called when a strip could not be produced or did not fit: abandons the
  // pass, and with it the picture, its grays, or whatever the pass was
  // writing the picture for.
  void GiveUpPass(std::uint64_t now) noexcept;
  // Starts the refresh that shows the picture written.
  void StartRefresh(std::uint64_t now) noexcept;
  void PowerOn() noexcept;
  void PoweredOff() noexcept;
  // Called when the picture, including its grays, is on the panel: starts
  // whatever follows.
  void AfterShown(std::uint64_t now) noexcept;
  // Called when the voltages are off: writes the picture again if needed.
  void AtRest(std::uint64_t now) noexcept;
  // Releases the picture: the panel has finished with it.
  void Done() noexcept;
  // Polls the controller, which is doing `step`. Returns true when it is
  // free, and false while it is busy. If it has been busy too long, the panel
  // fails, and this returns false.
  bool ControllerFree(std::uint64_t now, Step step) noexcept;
  // Stops the controller, which did not do `step`, and records the failure in
  // the trace.
  void Fail(Step step) noexcept;
  // Records that the planes have changed, so that the check reads them back
  // at the next rest.
  void Changed() noexcept;
  // If a check is due, reads the next chunk of a plane back, and after the
  // last chunk records what it found. Returns false if there was nothing to
  // read.
  bool CheckStep() noexcept;
  // Which of the other possible contents of a plane matches `sum`, the sum
  // of a plane read back, where `other` is the other plane's memory. Returns
  // the number that the trace records (hw/trace_ids.h, new_plane_found).
  std::uint32_t Found(std::uint32_t sum, std::size_t other) const noexcept;
  // What a byte at `position` of a plane adds to the plane's sum.
  static std::uint32_t Sum(std::size_t position, std::uint8_t value) noexcept;

  PlaneController& controller_;
  core::Clock& clock_;
  const std::uint64_t turnWaitUs_;

  Phase phase_ = Phase::kIdle;
  bool started_ = false;
  // The panel's levels, and whether the planes may hold grays' marks.
  std::uint32_t panelLevels_ = 2;

  // The controller's two memories: what each holds, which one is the
  // new-image plane, and which one was the new-image plane when the voltages
  // came on. Also what the panel shows, in black and white.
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
  bool turnQueued_ = false;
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

  // Tables that convert a byte of a picture at its levels into plane bits:
  // in black and white, as the marks of the dark grays, and as the marks of
  // either gray. Also how many pixels a byte holds.
  std::array<std::uint8_t, 256> blackWhite_{};
  std::array<std::uint8_t, 256> dark_{};
  std::array<std::uint8_t, 256> either_{};
  std::uint32_t pixelsPerByte_ = 8;
  std::uint32_t tableLevels_ = 0;
  // The planes' bits of a chunk of a strip's rows, and of a plane read back.
  std::array<std::uint8_t, kChunkBytes> newBits_{};
  std::array<std::uint8_t, kChunkBytes> oldBits_{};

  // State for checking the planes (CheckPlanes()). It holds whether a check
  // is due, the sum of what each memory holds where that is known, and the
  // sums of what the pass under way has written to the new-image plane and
  // the old. It also holds how far the check has read (rows of the
  // new-image plane, then of the old) and the sums read.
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

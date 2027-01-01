#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "core/clock.h"
#include "core/display.h"
#include "hw/plane_controller.h"

namespace bn::hw {

// Shows pictures on a panel whose controller keeps two planes of one bit per
// pixel (hw/plane_controller.h). docs/panel-and-buttons.md (The panel's two
// planes) explains the design.
//
// Callers use core::Display, and do not need to know about the planes.
// PlanePanel tracks what each plane holds, and makes a half refresh if a fast
// refresh would be wrong. If Levels() is 4, it shows a picture's grays with a
// second refresh, the gray pass. Holding() stays true while the panel may still
// request the picture's strips.
//
// Tick() does the work: it writes strips until the time that the caller passes.
// No method waits for a refresh to end.
//
// If the controller rejects an operation, or stays busy for longer than
// kGiveUpUs, the panel stops the controller, so that the drive voltages do not
// stay on. It then reports Failed() and does nothing more until Start(). The
// trace records the failed step (hw/panel_failed).
class PlanePanel final : public core::Display {
 public:
  // How long the panel waits for the controller before it fails. This is longer
  // than any driver waits, so that the panel never stops work that the driver
  // still expects to end.
  static constexpr std::uint64_t kGiveUpUs = kLongestBusyUs + 1'000'000;
  // How many bytes of a plane the panel converts and writes at a time.
  static constexpr std::size_t kChunkBytes = 2048;

  // `controller` and `clock` must outlive this object. `turnWaitUs` is how long
  // to keep the voltages on for a queued page turn (HurryForTurn()).
  PlanePanel(PlaneController& controller, core::Clock& clock, std::uint64_t turnWaitUs = 0) noexcept
      : controller_(controller), clock_(clock), turnWaitUs_(turnWaitUs) {}

  core::DisplaySize Size() const noexcept override { return controller_.Size(); }
  core::PanelTurn ReadingTurn() const noexcept override { return controller_.ReadingTurn(); }
  std::uint32_t Levels() const noexcept override { return controller_.Levels(); }
  std::size_t MostPlaneStripBytes() const noexcept override { return kChunkBytes; }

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

  // Turns on the plane check. After each change to the planes, once the panel
  // is at rest, the check reads both planes back and compares them with what
  // this class expects. Call this before Start(). docs/panel-and-buttons.md
  // (The plane check) explains the trace and the metrics that the check writes.
  //
  // Each step of Tick() reads one chunk of rows, and a picture that the panel
  // shows or prepares postpones the check. If the driver cannot read the
  // planes, the check stops.
  void CheckPlanes() noexcept { checking_ = true; }
  // These return how many times the check has read both planes, and how many
  // planes did not hold what they should.
  std::uint32_t PlanesChecked() const noexcept { return planesChecked_; }
  std::uint32_t PlanesUnexpected() const noexcept { return planesUnexpected_; }

 private:
  enum class Phase : std::uint8_t {
    kIdle,            // Nothing. The voltages are off.
    kWriting,         // Writing the picture's strips for its refresh.
    kRefreshing,      // Waiting for that refresh.
    kGrayWriting,     // Writing the marks of its grays.
    kGrayRefreshing,  // Waiting for the gray pass.
    kResting,         // Keeping the voltages on for another picture.
    kPoweringOff,     // Switching the voltages off.
    kSettling,        // Writing the picture into the old-image plane.
    kPreparing,       // Writing another picture ahead of its Show().
    kFailed,
  };

  // The data that a pass over a picture's strips writes. The trace records the
  // number (hw/trace_ids.h, picture_pass), so never renumber these.
  enum class Pass : std::uint8_t {
    kRefresh = 0,  // Black and white, for a refresh.
    kGrays = 1,    // The marks of the grays, into both planes.
    kSettle = 2,   // Black and white, into the old-image plane only.
    kPrepare = 3,  // Black and white, into the new-image plane only.
  };

  // The operation that failed. The trace records the number (hw/trace_ids.h,
  // panel_failed), so never renumber these.
  enum class Step : std::uint8_t {
    kStart = 0,     // Starting the controller.
    kWrite = 1,     // Writing rows into a plane.
    kRefresh = 2,   // The refresh that shows a picture.
    kGrayPass = 3,  // The gray pass.
    kPowerOff = 4,  // Switching the drive voltages off.
    kSleep = 5,     // Putting the controller to sleep.
  };

  // The content of one of the controller's two memories. A value above kBlank
  // means a picture in black and white, and is the number that this class gave
  // the picture.
  using Content = std::uint32_t;
  static constexpr Content kUnknown = 0;
  static constexpr Content kMarks = 1;  // The marks of a picture's grays.
  static constexpr Content kBlank = 2;  // White.

  // The pass in progress.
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
  // Returns whether the old-image plane holds what the panel shows, so that a
  // fast refresh would be correct.
  bool FastRight() const noexcept { return shown_ >= kBlank && memory_.at(OldIs()) == shown_; }
  // Returns whether the picture must be in both planes before its refresh.
  bool NeedsBothPlanes() const noexcept;
  void BeginPass(core::PanelPicture& picture, Pass pass, bool toNew, bool toOld) noexcept;
  // Returns whether WriteNextStrip() can continue: the picture has the next
  // strip ready, or the pass is over.
  bool NextStripReady() const noexcept;
  // Writes the pass's next strip. Returns true if it was the last. If a strip
  // is missing or does not fit, it ends the pass (GiveUpPass()) and returns
  // false. If a write fails, the panel fails, and this may also return true, so
  // the caller must check phase_.
  bool WriteNextStrip() noexcept;
  // Writes strip `index` with the bits that the picture supplies
  // (core::PanelPicture::WriteBits()). Returns false, and writes nothing, if the
  // picture supplies only levels or the strip is larger than kChunkBytes.
  bool WriteStripBits(core::PanelPicture& picture, std::size_t index, const core::PanelRect& rect) noexcept;
  // Writes rows of a strip into the planes of the pass. If a write fails, the
  // panel fails, and this returns false.
  bool WritePlanes(const core::PanelRect& rect, std::uint16_t firstRow, std::uint16_t rows,
                   std::span<const std::uint8_t> newBits, std::span<const std::uint8_t> oldBits) noexcept;
  // Writes rows of a strip into one plane, as whole rows or as a window.
  bool WritePlane(DisplayPlane plane, const core::PanelRect& rect, std::uint16_t firstRow, std::uint16_t rows,
                  std::span<const std::uint8_t> bits) noexcept;
  // Records what the planes hold after the pass, and starts the next phase.
  void EndPass(std::uint64_t now) noexcept;
  // Skips the picture's grays, and switches the voltages off.
  void LeaveGraysOut(std::uint64_t now) noexcept;
  // Ends a pass whose picture could not supply a strip.
  void GiveUpPass(std::uint64_t now) noexcept;
  void StartRefresh(std::uint64_t now) noexcept;
  void PowerOn() noexcept;
  void PoweredOff() noexcept;
  // Starts the next phase once the picture and its grays are on the panel.
  void AfterShown(std::uint64_t now) noexcept;
  // Call this once the voltages are off. If the old-image plane does not hold
  // the picture, starts to write it there again. Otherwise releases the
  // picture.
  void AtRest(std::uint64_t now) noexcept;
  // Releases the picture.
  void Done() noexcept;
  // Returns whether the controller has finished `step`. If the step failed, or
  // has taken too long, the panel fails and this returns false.
  bool ControllerFree(std::uint64_t now, Step step) noexcept;
  // Stops the controller and records that `step` failed.
  void Fail(Step step) noexcept;
  // Requests a check of the planes at the next rest.
  void Changed() noexcept;
  // Reads the next chunk of a plane if a check is due, and reports the result
  // after the last one. Returns false if there is nothing to read.
  bool CheckStep() noexcept;
  // Returns the number that the trace records for a plane with the sum `sum`
  // (hw/trace_ids.h, new_plane_found). `other` is the index of the other
  // plane's memory.
  std::uint32_t Found(std::uint32_t sum, std::size_t other) const noexcept;
  // Returns what a byte at `position` adds to its plane's sum. The sum depends
  // on each byte's position, but not on the order in which the bytes are
  // written.
  static std::uint32_t Sum(std::size_t position, std::uint8_t value) noexcept;

  PlaneController& controller_;
  core::Clock& clock_;
  const std::uint64_t turnWaitUs_;

  Phase phase_ = Phase::kIdle;
  bool started_ = false;
  std::uint32_t panelLevels_ = 2;

  // The contents of each of the controller's two memories, and the index of the
  // memory that is the new-image plane: now, and when the voltages came on.
  std::array<Content, 2> memory_{kUnknown, kUnknown};
  std::size_t newIs_ = 0;
  std::size_t newIsAtPowerOn_ = 0;
  bool powered_ = false;
  Content shown_ = kUnknown;
  Content nextContent_ = kBlank + 1;

  // The picture that Show() received, until the panel releases it.
  core::PanelPicture* showing_ = nullptr;
  Content showingContent_ = kUnknown;
  core::RefreshMode mode_ = core::RefreshMode::kFull;
  std::uint64_t restAfterUs_ = 0;
  std::uint64_t restUntilUs_ = 0;
  bool hurried_ = false;
  bool turnQueued_ = false;
  bool graysSeen_ = false;
  bool offAfterRefresh_ = false;  // Whether the refresh switches the voltages off at its end.
  Phase afterPrepare_ = Phase::kIdle;

  // The picture that Prepare() received.
  core::PanelPicture* prepared_ = nullptr;
  Content preparedContent_ = kUnknown;
  bool preparedGrays_ = false;

  PassState pass_;
  std::uint64_t waitSinceUs_ = 0;
  core::ShowReport report_;

  // The bits of a chunk of rows, which the panel writes or has read back.
  std::array<std::uint8_t, kChunkBytes> newBits_{};
  std::array<std::uint8_t, kChunkBytes> oldBits_{};

  // The plane check (CheckPlanes()). memorySum_ is the sum of what each memory
  // should hold, passSum_ of what the current pass has written to the new-image
  // and the old-image plane, and readSum_ of what the check has read. checkRow_
  // counts the rows of the new-image plane and then those of the old-image
  // plane.
  bool checking_ = false;
  bool checkDue_ = false;
  std::array<std::uint32_t, 2> memorySum_{};
  std::array<std::uint32_t, 2> passSum_{};
  std::size_t checkRow_ = 0;
  std::array<std::uint32_t, 2> readSum_{};
  std::uint32_t planesChecked_ = 0;
  std::uint32_t planesUnexpected_ = 0;
  // The sums of other contents that Found() recognizes: white, the picture last
  // shown, the two marks of the last gray pass, and the picture last written
  // ahead.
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

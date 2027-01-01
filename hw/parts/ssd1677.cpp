#include "parts/ssd1677.h"

#include <esp_rom_sys.h>
#include <esp_timer.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "core/trace.h"
#include "hw/busy_watch.h"
#include "hw/plane_controller.h"
#include "hw/trace_ids.h"
#include "parts/spi_panel_link.h"

namespace bn::hw {

namespace {

// The controller sends at 2.5 MHz at most, far more slowly than it receives.
constexpr int kReadClockHz = 1'000'000;

// The time for which the reset line stays low.
constexpr std::uint32_t kResetUs = 2000;

// The longest that Start() waits for each of its three steps: a soft reset, and
// filling each plane with white. An X4 needs less than 70 ms for the whole
// start. Start() fails at the first step that exceeds this limit, so it never
// keeps a turn of the loop past the watchdog's five seconds
// (app/firmware/main/app_main.cpp).
constexpr std::uint32_t kMostSetUpStepMs = 1000;

// Controller commands.
constexpr std::uint8_t kCmdDriverOutputControl = 0x01;
constexpr std::uint8_t kCmdGateVoltage = 0x03;
constexpr std::uint8_t kCmdSourceVoltage = 0x04;
constexpr std::uint8_t kCmdBoosterSoftStart = 0x0C;
constexpr std::uint8_t kCmdDeepSleep = 0x10;
constexpr std::uint8_t kCmdDataEntryMode = 0x11;
constexpr std::uint8_t kCmdSoftReset = 0x12;
constexpr std::uint8_t kCmdTemperatureSensor = 0x18;
constexpr std::uint8_t kCmdWriteTemperature = 0x1A;
constexpr std::uint8_t kCmdActivate = 0x20;
constexpr std::uint8_t kCmdUpdateControl1 = 0x21;
constexpr std::uint8_t kCmdUpdateControl2 = 0x22;
constexpr std::uint8_t kCmdWriteNewPlane = 0x24;
constexpr std::uint8_t kCmdWriteOldPlane = 0x26;
constexpr std::uint8_t kCmdReadPlane = 0x27;
constexpr std::uint8_t kCmdReadDisplayOptions = 0x2D;
constexpr std::uint8_t kCmdDisplayOptions = 0x37;
constexpr std::uint8_t kCmdWriteVcom = 0x2C;
constexpr std::uint8_t kCmdReadStatus = 0x2F;
constexpr std::uint8_t kCmdWriteWaveform = 0x32;
constexpr std::uint8_t kCmdBorderWaveform = 0x3C;
constexpr std::uint8_t kCmdPlaneToRead = 0x41;
constexpr std::uint8_t kCmdRowAddressRange = 0x45;
constexpr std::uint8_t kCmdColumnAddressRange = 0x44;
constexpr std::uint8_t kCmdFillPlaneA = 0x46;
constexpr std::uint8_t kCmdFillPlaneB = 0x47;
constexpr std::uint8_t kCmdColumnAddress = 0x4E;
constexpr std::uint8_t kCmdRowAddress = 0x4F;

// The steps of an activation, as bits of "update control 2". The controller
// carries out the steps whose bits are set, in this order. The constants are
// plain unsigned numbers, so that combining them stays unsigned arithmetic.
constexpr unsigned kStepClockOn = 0x80;
constexpr unsigned kStepAnalogOn = 0x40;  // The panel's drive voltages.
constexpr unsigned kStepLoadTemperature = 0x20;
constexpr unsigned kStepLoadWaveform = 0x10;
constexpr unsigned kStepDifferential = 0x08;  // Refresh by comparing the two planes.
constexpr unsigned kStepRefresh = 0x04;
constexpr unsigned kStepAnalogOff = 0x02;
constexpr unsigned kStepClockOff = 0x01;

// "Update control 1": whether the controller treats the old-image plane as
// blank.
constexpr std::uint8_t kIgnoreOldPlane = 0x40;
constexpr std::uint8_t kUseBothPlanes = 0x00;

// Returns whether the waveform of the gray pass or of a fast refresh sets the
// panel's border. If so, each refresh with the panel's own waveform must set the
// border again.
constexpr bool BorderChanges(const Ssd1677Panel& panel) noexcept {
  return panel.gray.border != kSsd1677LeaveBorder ||
         (panel.fast != nullptr && panel.fast->border != kSsd1677LeaveBorder);
}

// The longest that the driver waits for the interrupt handler to report the end
// of an activation. After that, only the level of BUSY counts (Busy()).
constexpr std::int64_t kMaxBusyUs = std::int64_t{kLongestBusyUs};

// The longest that the driver waits for BUSY to rise after the command that
// starts an activation. BUSY rises as the controller begins the first step, so
// the limit does not depend on the length of a refresh, which a cold panel
// makes longer. An X4 raises BUSY within 2 ms at every step of its set-up. The
// limit is far longer, because only a controller that ignores the command costs
// the whole wait.
constexpr std::uint32_t kMostBeginUs = 20'000;

constexpr std::uint8_t LowByte(std::uint16_t value) noexcept { return static_cast<std::uint8_t>(value); }
constexpr std::uint8_t HighByte(std::uint16_t value) noexcept { return static_cast<std::uint8_t>(value >> 8U); }

}  // namespace

const std::array<std::uint8_t, 105> kSsd1677GrayTable = {
    // The voltage for each phase, in five groups: neither plane marks the
    // pixel, only the new plane does (the gray pass does not use this group),
    // only the old plane does, both do, and the common electrode.
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,  //
    0x54,
    0x54,
    0x40,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,  //
    0xAA,
    0xA0,
    0xA8,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,  //
    0xA2,
    0x22,
    0x20,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,  //
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,  //
    // The number of frames of each phase: ten groups of four phases and a
    // repeat count. The first three groups have one frame for each phase.
    0x01,
    0x01,
    0x01,
    0x01,
    0x00,  //
    0x01,
    0x01,
    0x01,
    0x01,
    0x00,  //
    0x01,
    0x01,
    0x01,
    0x01,
    0x00,  //
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,  //
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,  //
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,  //
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,  //
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,  //
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,  //
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,  //
    // The frame rate, for each pair of groups.
    0x8F,
    0x8F,
    0x8F,
    0x8F,
    0x8F,  //
};

bool Ssd1677::Start() noexcept {
  // On another board, these pins may be connected to other parts, so the board
  // must first confirm that it has this panel.
  if (panel_.ready == nullptr || !panel_.ready()) {
    return false;
  }
  const std::uint32_t began = BN_TRACE_NOW();
  std::uint32_t busyCycles = 0;
  started_ = SetUp(busyCycles);
  analogOn_ = false;
  // `busyCycles` is the number of set-up steps, of three, that the driver saw
  // on BUSY. If it is less than three, the driver did not see BUSY rise and
  // fall for every step.
  BN_TRACE_TOP_SPAN_SINCE(kSpanPanelStart, began, busyCycles);
  return started_;
}

bool Ssd1677::WriteRows(DisplayPlane plane, std::uint16_t firstRow, std::span<const std::uint8_t> rows) noexcept {
  const std::size_t rowBytes = panel_.size.RowBytes();
  // The controller ignores everything that it receives while it is busy, and
  // reports no error.
  if (!started_ || Busy() || rows.empty() || rows.size() % rowBytes != 0 ||
      firstRow + (rows.size() / rowBytes) > panel_.size.height) {
    return false;
  }
  BN_TRACE_SCOPE_ARG(kSpanPanelWrite, static_cast<std::uint32_t>(rows.size()));
  if (!link_.Hold()) {
    return false;
  }
  const bool sent = SetRows(firstRow, static_cast<std::uint16_t>(rows.size() / rowBytes)) && SendPlane(plane, rows);
  link_.Release();
  return sent;
}

bool Ssd1677::WriteWindow(DisplayPlane plane, DisplayWindow window, std::span<const std::uint8_t> data) noexcept {
  if (!started_ || Busy() || !window.Fits(panel_.size, data.size())) {
    return false;
  }
  BN_TRACE_SCOPE_ARG(kSpanPanelWindow, static_cast<std::uint32_t>(data.size()));
  if (!link_.Hold()) {
    return false;
  }
  const bool sent = SetWindow(window) && SendPlane(plane, data);
  link_.Release();
  return sent;
}

bool Ssd1677::ReadRows(DisplayPlane plane, std::uint16_t firstRow, std::span<std::uint8_t> rows) noexcept {
  const std::size_t rowBytes = panel_.size.RowBytes();
  if (!started_ || Busy() || rows.empty() || rows.size() % rowBytes != 0 ||
      firstRow + (rows.size() / rowBytes) > panel_.size.height) {
    return false;
  }
  BN_TRACE_SCOPE_ARG(kSpanPanelRead, static_cast<std::uint32_t>(rows.size()));
  if (!link_.HoldToRead(kReadClockHz)) {
    return false;
  }
  if (!selfReported_) {
    selfReported_ = true;
    ReportSelf();
  }
  // Select the same rows, in the same order, as for a write. The first byte
  // that the controller returns is meaningless.
  const bool read = SetRows(firstRow, static_cast<std::uint16_t>(rows.size() / rowBytes)) &&
                    link_.Command(kCmdPlaneToRead, static_cast<std::uint8_t>(plane == DisplayPlane::kNew ? 0 : 1)) &&
                    link_.Receive(kCmdReadPlane, 1, rows);
  link_.Release();
  return read;
}

bool Ssd1677::StartRefresh(core::RefreshMode mode, AfterRefresh after) noexcept {
  if (!started_ || Busy()) {
    return false;
  }
  if (panel_.beforeRefresh != nullptr) {
    panel_.beforeRefresh();
  }
  if (mode == core::RefreshMode::kFast) {
    if (panel_.fast != nullptr) {
      return StartWaveformRefresh(*panel_.fast, true, kSpanRefreshFast, after);
    }
  } else if (panel_.full != nullptr) {
    return StartWaveformRefresh(*panel_.full, false,
                                mode == core::RefreshMode::kFull ? kSpanRefreshFull : kSpanRefreshHalf, after);
  }
  unsigned steps = 0;
  core::SpanId span = kSpanRefreshFull;
  switch (mode) {
    case core::RefreshMode::kFull:
      steps = kStepLoadTemperature | kStepLoadWaveform | kStepRefresh;
      break;
    case core::RefreshMode::kHalf:
      steps = kStepClockOn | kStepAnalogOn | kStepLoadWaveform | kStepRefresh;
      span = kSpanRefreshHalf;
      break;
    case core::RefreshMode::kFast:
      steps = kStepLoadWaveform | kStepDifferential | kStepRefresh;
      span = kSpanRefreshFast;
      break;
  }
  if (!analogOn_) {
    steps |= kStepClockOn | kStepAnalogOn;
  }
  const bool powerOff = after == AfterRefresh::kPowerOff;
  if (powerOff) {
    steps |= kStepAnalogOff | kStepClockOff;
  }

  if (!link_.Hold()) {
    return false;
  }
  bool sent = link_.Command(kCmdUpdateControl1, mode == core::RefreshMode::kFast ? kUseBothPlanes : kIgnoreOldPlane);
  if (mode == core::RefreshMode::kHalf) {
    sent = sent && link_.Command(kCmdWriteTemperature, panel_.halfTemperature);
  }
  if (BorderChanges(panel_)) {
    // Another waveform may have changed the border.
    sent = sent && link_.Command(kCmdBorderWaveform, panel_.border);
  }
  sent =
      sent && link_.Command(kCmdUpdateControl2, static_cast<std::uint8_t>(steps)) && Activate(span, powerOff ? 1 : 0);
  link_.Release();
  if (sent) {
    analogOn_ = !powerOff;
  }
  return sent;
}

bool Ssd1677::StartGrayRefresh(AfterRefresh after) noexcept {
  if (!started_ || Busy()) {
    return false;
  }
  if (panel_.beforeRefresh != nullptr) {
    panel_.beforeRefresh();
  }
  return StartWaveformRefresh(panel_.gray, true, kSpanRefreshGray, after);
}

// Sends `waveform`, and starts a refresh with it. The refresh compares both
// planes if `compare` is set, and otherwise treats the old-image plane as
// blank. A later refresh with the panel's own waveform loads that waveform
// again. The driver must be started and idle.
bool Ssd1677::StartWaveformRefresh(const Ssd1677Waveform& waveform, bool compare, core::SpanId span,
                                   AfterRefresh after) noexcept {
  unsigned steps = kStepRefresh;
  if (compare) {
    steps |= kStepDifferential;
  }
  if (!analogOn_) {
    steps |= kStepClockOn | kStepAnalogOn;
  }
  const bool powerOff = after == AfterRefresh::kPowerOff;
  if (powerOff) {
    steps |= kStepAnalogOff | kStepClockOff;
  }
  if (!link_.Hold()) {
    return false;
  }
  const bool sent =
      SendWaveform(waveform) && link_.Command(kCmdUpdateControl1, compare ? kUseBothPlanes : kIgnoreOldPlane) &&
      link_.Command(kCmdUpdateControl2, static_cast<std::uint8_t>(steps)) && Activate(span, powerOff ? 1 : 0);
  link_.Release();
  if (sent) {
    analogOn_ = !powerOff;
  }
  return sent;
}

// Sends a waveform's border setting, if it has one, and then its table and its
// voltages. The caller must hold the bus.
bool Ssd1677::SendWaveform(const Ssd1677Waveform& waveform) noexcept {
  if (waveform.border != kSsd1677LeaveBorder &&
      !link_.Command(kCmdBorderWaveform, static_cast<std::uint8_t>(waveform.border))) {
    return false;
  }
  return link_.SendCommand(kCmdWriteWaveform) && link_.SendData(waveform.table) &&
         link_.Command(kCmdGateVoltage, waveform.gateVoltage) &&
         link_.Command(kCmdSourceVoltage, waveform.sourceVoltages[0], waveform.sourceVoltages[1],
                       waveform.sourceVoltages[2]) &&
         link_.Command(kCmdWriteVcom, waveform.vcom);
}

bool Ssd1677::Busy() noexcept {
  // The controller is busy if the handler is reporting the end of a BUSY
  // period, or if that end is expected and not overdue. Activate() confirms
  // that the controller began. So if the end is overdue and BUSY is low, the
  // controller has finished.
  return link_.Watch().Pending(esp_timer_get_time()) || link_.Working();
}

bool Ssd1677::PowerOff() noexcept {
  if (!started_ || Busy()) {
    return false;
  }
  if (!analogOn_) {
    return true;
  }
  if (!link_.Hold()) {
    return false;
  }
  const bool sent = SendPowerOff();
  link_.Release();
  return sent;
}

bool Ssd1677::Sleep() noexcept {
  if (Busy()) {
    return false;
  }
  if (!started_) {
    return true;
  }
  if (!link_.Hold()) {
    return false;
  }
  if (analogOn_ && SendPowerOff()) {
    WaitUntilIdle(2000);
  }
  // Only a reset wakes the controller from deep sleep. A controller that did
  // not receive the command is awake and still set up, so Stop() can reset it.
  const bool asleep = link_.Command(kCmdDeepSleep, panel_.deepSleepMode);
  link_.Release();
  if (!asleep) {
    return false;
  }
  started_ = false;
  analogOn_ = false;
  return true;
}

void Ssd1677::Stop() noexcept {
  // Reset only a controller that Start() has set up. On another board, these
  // pins may be connected to other parts, and a pulse would wake a controller
  // that is asleep.
  if (!started_) {
    return;
  }
  // The same pulse as in Start() returns the controller to its state at
  // power-on, and so ends a refresh. The datasheet does not state what a reset
  // does to the drive voltages. This driver assumes that they are off after a
  // reset, here and in Start().
  StopExpecting();
  link_.PulseReset(kResetUs);
  started_ = false;
  analogOn_ = false;
}

// Records the controller's status and display options in the trace. The caller
// must hold the bus for reading.
void Ssd1677::ReportSelf() noexcept {
  std::array<std::uint8_t, 1> status{};
  if (link_.Receive(kCmdReadStatus, 0, status)) {
    BN_TRACE_INSTANT(kInstantPanelStatus, status[0]);
  }
  std::array<std::uint8_t, 12> options{};
  if (link_.Receive(kCmdReadDisplayOptions, 0, options)) {
    for (std::size_t i = 0; i < options.size(); i += 4) {
      BN_TRACE_INSTANT(kInstantPanelOptions, (static_cast<std::uint32_t>(options[i]) << 24U) |
                                                 (static_cast<std::uint32_t>(options[i + 1]) << 16U) |
                                                 (static_cast<std::uint32_t>(options[i + 2]) << 8U) | options[i + 3]);
    }
  }
}

// Starts to switch the drive voltages off, with an activation that has only the
// "off" steps. The caller must hold the bus.
bool Ssd1677::SendPowerOff() noexcept {
  if (!link_.Command(kCmdUpdateControl1, kIgnoreOldPlane) ||
      !link_.Command(kCmdUpdateControl2, static_cast<std::uint8_t>(kStepAnalogOff | kStepClockOff)) ||
      !Activate(kSpanPanelPowerOff, 0)) {
    return false;
  }
  analogOn_ = false;
  return true;
}

// Resets the controller, configures it for this panel, and makes both planes
// white. Adds to `busyCycles` the number of steps that the driver saw on BUSY.
bool Ssd1677::SetUp(std::uint32_t& busyCycles) noexcept {
  if (!link_.Attach()) {
    return false;
  }
  // The reset wakes the controller from deep sleep and stops its work. The
  // panel may be in the middle of a refresh that began before this processor
  // restarted.
  StopExpecting();
  link_.Reset(kResetUs, 20);

  if (!link_.Hold()) {
    return false;
  }
  ExpectBusy(kSpanPanelReset, 0);
  bool sent = link_.Command(kCmdSoftReset) && SetUpStepDone(busyCycles);

  const auto lastRow = static_cast<std::uint16_t>(panel_.size.height - 1);
  sent = sent &&
         // Use the controller's own temperature sensor.
         link_.Command(kCmdTemperatureSensor, std::uint8_t{0x80}) &&
         (panel_.displayOptions.empty() ||
          (link_.SendCommand(kCmdDisplayOptions) && link_.SendData(panel_.displayOptions))) &&
         // Set how gradually the drive voltages rise, for this panel.
         link_.Command(kCmdBoosterSoftStart, panel_.boosterSoftStart[0], panel_.boosterSoftStart[1],
                       panel_.boosterSoftStart[2], panel_.boosterSoftStart[3], panel_.boosterSoftStart[4]) &&
         // Set the number of rows, and the order in which the controller scans
         // them.
         link_.Command(kCmdDriverOutputControl, LowByte(lastRow), HighByte(lastRow), std::uint8_t{0x02}) &&
         link_.Command(kCmdBorderWaveform, panel_.border) && SetRows(0, panel_.size.height);

  // The controller can fill a plane by itself.
  constexpr std::uint8_t kAllWhite = 0xF7;
  for (const std::uint8_t fill : {kCmdFillPlaneA, kCmdFillPlaneB}) {
    if (sent) {
      ExpectBusy(kSpanPanelClear, 0);
      sent = link_.Command(fill, kAllWhite) && SetUpStepDone(busyCycles);
    }
  }
  StopExpecting();
  link_.Release();
  return sent;
}

// Waits for a step of the set-up to finish, and adds 1 to `busyCycles` if the
// driver saw the step on BUSY. Returns false if the controller is still busy
// after kMostSetUpStepMs. The set-up then fails without waiting for each later
// step. If the driver never saw BUSY rise, the step counts as done, because it
// may have ended before the driver looked.
bool Ssd1677::SetUpStepDone(std::uint32_t& busyCycles) noexcept {
  busyCycles += WaitUntilIdle(kMostSetUpStepMs) ? 1 : 0;
  return !link_.Working();
}

// Sends pixels into a plane, at the rows or the window that SetRows() or
// SetWindow() selected.
bool Ssd1677::SendPlane(DisplayPlane plane, std::span<const std::uint8_t> data) noexcept {
  return link_.SendCommand(plane == DisplayPlane::kNew ? kCmdWriteNewPlane : kCmdWriteOldPlane) && link_.SendData(data);
}

// Selects `rowCount` whole rows from `firstRow` on for the pixels that follow.
bool Ssd1677::SetRows(std::uint16_t firstRow, std::uint16_t rowCount) noexcept {
  return SetWindow({.firstRow = firstRow,
                    .rows = rowCount,
                    .firstByte = 0,
                    .bytes = static_cast<std::uint16_t>(panel_.size.RowBytes())});
}

// Selects a window, which the pixels that follow fill row by row. The
// controller's horizontal addresses are in pixels.
bool Ssd1677::SetWindow(DisplayWindow window) noexcept {
  // The panel's rows are in the opposite order to the controller's memory. So
  // row 0 has the highest address, and the address decreases from row to row.
  const auto first = static_cast<std::uint16_t>(panel_.size.height - 1 - window.firstRow);
  const auto last = static_cast<std::uint16_t>(first - (window.rows - 1));
  const auto firstColumn = static_cast<std::uint16_t>(window.firstByte * 8);
  const auto lastColumn = static_cast<std::uint16_t>(((window.firstByte + window.bytes) * 8) - 1);
  constexpr std::uint8_t kColumnsUpRowsDown = 0x01;
  return link_.Command(kCmdDataEntryMode, kColumnsUpRowsDown) &&
         link_.Command(kCmdColumnAddressRange, LowByte(firstColumn), HighByte(firstColumn), LowByte(lastColumn),
                       HighByte(lastColumn)) &&
         link_.Command(kCmdRowAddressRange, LowByte(first), HighByte(first), LowByte(last), HighByte(last)) &&
         link_.Command(kCmdColumnAddress, LowByte(firstColumn), HighByte(firstColumn)) &&
         link_.Command(kCmdRowAddress, LowByte(first), HighByte(first));
}

// Starts the steps in "update control 2", and makes the interrupt handler
// record `span` from now until BUSY falls. Returns false if the SPI transfer
// failed or BUSY did not rise. A controller that has no power, is asleep, or is
// held in reset ignores the command, so BUSY would never report an end. The
// caller must hold the bus.
bool Ssd1677::Activate(core::SpanId span, std::uint32_t argument) noexcept {
  ExpectBusy(span, argument);
  if (!link_.Command(kCmdActivate)) {
    StopExpecting();
    return false;
  }
  return link_.Watch().AwaitBegin(
      kMostBeginUs, [this] { return link_.Working(); }, [](std::uint32_t us) { esp_rom_delay_us(us); });
}

// Makes the interrupt handler record `span` from now until BUSY falls. Call
// this just before a command that makes the controller busy.
void Ssd1677::ExpectBusy(core::SpanId span, std::uint32_t argument) noexcept {
  link_.Watch().Expect(link_.NewSpell(span, argument, kMaxBusyUs));
}

// Waits for the end of the work that ExpectBusy() announced. The driver uses
// this only for the short waits of setting up and of switching off before
// sleep. Returns false if the controller never became busy, or did not finish
// in time.
bool Ssd1677::WaitUntilIdle(std::uint32_t timeoutMs) noexcept {
  // BUSY rises within microseconds of the command. Allow 2 ms.
  for (int i = 0; i < 20 && link_.Watch().Now() == BusyWatch::State::kExpecting && !link_.Working(); ++i) {
    esp_rom_delay_us(100);
  }
  if (!link_.Working()) {
    // If the watch still expects an end, BUSY has not risen. Otherwise, the
    // work is already over, and the handler has taken its end
    // (BusyWatch::TakeEnd()).
    return !StopExpecting();
  }
  const bool finished = link_.AwaitSignal(std::int64_t{timeoutMs} * 1000);
  StopExpecting();
  return finished;
}

}  // namespace bn::hw

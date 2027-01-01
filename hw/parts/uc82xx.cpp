#include "parts/uc82xx.h"

#include <esp_rom_sys.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>  // IWYU pragma: keep (FreeRTOS requires it before its other headers.)
#include <freertos/task.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>

#include "core/trace.h"
#include "hw/busy_watch.h"
#include "hw/plane_controller.h"
#include "hw/trace_ids.h"
#include "parts/spi_panel_link.h"

namespace bn::hw {

namespace {

// The commands that only this file sends.
constexpr std::uint8_t kDeepSleep = 0x07;
constexpr std::uint8_t kWriteOldPlane = 0x10;
constexpr std::uint8_t kRefresh = 0x12;
constexpr std::uint8_t kWriteNewPlane = 0x13;
constexpr std::uint8_t kFirstTable = 0x20;  // For the common electrode. The four for the pixels follow.
constexpr std::uint8_t kVcomDataInterval = 0x50;
constexpr std::uint8_t kPartialWindow = 0x90;
constexpr std::uint8_t kPartialIn = 0x91;
constexpr std::uint8_t kPartialOut = 0x92;

// The check byte that the controller requires with the deep sleep command,
// which prevents accidental deep sleep.
constexpr std::uint8_t kDeepSleepCheck = 0xA5;

// Eight white pixels.
constexpr std::uint8_t kAllWhite = 0xFF;

// The longest that the driver waits for the interrupt handler to report the end
// of a refresh. After that, only the level of BUSY counts (Busy()).
constexpr std::int64_t kMaxRefreshUs = std::int64_t{kLongestBusyUs};

}  // namespace

bool Uc82xx::StartPanel() noexcept {
  const std::uint32_t began = BN_TRACE_NOW();
  std::uint32_t busyCycles = 0;
  failed_ = false;
  started_ = SetUp(busyCycles);
  // The count is 1 if the controller became ready after its reset, the only
  // step of the set-up that keeps it busy.
  BN_TRACE_TOP_SPAN_SINCE(kSpanPanelStart, began, busyCycles);
  return started_;
}

bool Uc82xx::WriteRows(DisplayPlane plane, std::uint16_t firstRow, std::span<const std::uint8_t> rows) noexcept {
  const std::size_t rowBytes = panel_.size.RowBytes();
  // The controller ignores everything that it receives while it is busy, and
  // reports no error.
  if (!started_ || Busy() || rows.empty() || rows.size() % rowBytes != 0 ||
      firstRow + (rows.size() / rowBytes) > panel_.size.height) {
    return false;
  }
  BN_TRACE_SCOPE_ARG(kSpanPanelWrite, static_cast<std::uint32_t>(rows.size()));
  return Write(plane,
               {.firstRow = firstRow,
                .rows = static_cast<std::uint16_t>(rows.size() / rowBytes),
                .firstByte = 0,
                .bytes = static_cast<std::uint16_t>(rowBytes)},
               rows);
}

bool Uc82xx::WriteWindow(DisplayPlane plane, DisplayWindow window, std::span<const std::uint8_t> data) noexcept {
  if (!started_ || Busy() || !window.Fits(panel_.size, data.size())) {
    return false;
  }
  BN_TRACE_SCOPE_ARG(kSpanPanelWindow, static_cast<std::uint32_t>(data.size()));
  return Write(plane, window, data);
}

bool Uc82xx::Busy() noexcept {
  // The controller is busy if the handler is reporting the end of a BUSY
  // period, or if that end is expected and not overdue.
  if (Watch().Pending(esp_timer_get_time()) || BusyLow()) {
    return true;
  }
  // The last step is over. Send the next step of the chain, if there is one.
  NoteSpellOver();
  if (next_ >= length_) {
    return false;
  }
  failed_ = !SendNextStep();
  return !failed_;
}

bool Uc82xx::PowerOff() noexcept {
  if (!started_ || Busy()) {
    return false;
  }
  if (!voltagesOn_) {
    return true;
  }
  ClearChain();
  Add({.command = kPowerOff, .bank = nullptr, .span = kSpanPanelPowerOff, .argument = 0});
  return SendNextStep();
}

bool Uc82xx::Sleep() noexcept {
  if (Busy()) {
    return false;
  }
  if (!started_) {
    return true;
  }
  if (!link_.Hold()) {
    return false;
  }
  // Deep sleep leaves the picture on the panel, and only a reset wakes the
  // controller. A controller that did not receive the command is awake and
  // still set up, so Stop() can reset it.
  const bool asleep = (!voltagesOn_ || SwitchOffForSleep()) && Command(kDeepSleep, kDeepSleepCheck);
  link_.Release();
  if (asleep) {
    Forget();
  }
  return asleep;
}

void Uc82xx::Stop() noexcept {
  // Reset only a controller that Start() has set up. On another board, these
  // pins may be connected to other parts, and a pulse would wake a controller
  // that is asleep.
  if (!started_) {
    return;
  }
  StopExpecting();
  BeforeReset();
  link_.PulseReset(panel_.resetUs);
  Forget();
}

bool Uc82xx::StartChain(std::span<const Refresh> refreshes, AfterRefresh after) noexcept {
  if (!started_ || Busy()) {
    return false;
  }
  if (panel_.beforeRefresh != nullptr) {
    panel_.beforeRefresh();
  }
  const bool powerOff = after == AfterRefresh::kPowerOff;
  ClearChain();
  if (!voltagesOn_) {
    Add({.command = kPowerOn, .bank = nullptr, .span = kSpanPanelPowerOn, .argument = 0});
  }
  for (std::size_t i = 0; i < refreshes.size(); ++i) {
    const bool last = i + 1 == refreshes.size();
    Add({.command = kRefresh,
         .bank = refreshes[i].bank,
         .span = refreshes[i].span,
         .argument = last && powerOff ? 1U : 0U});
  }
  if (powerOff) {
    Add({.command = kPowerOff, .bank = nullptr, .span = kSpanPanelPowerOff, .argument = 0});
  }
  return SendNextStep();
}

bool Uc82xx::BeginSpell(std::uint8_t command, core::SpanId span, std::uint32_t argument, std::int64_t maxUs) noexcept {
  return SendAndWatch(command, link_.NewSpell(span, argument, maxUs));
}

bool Uc82xx::AwaitBusyHigh(std::int64_t maxUs) const noexcept {
  const std::int64_t from = esp_timer_get_time();
  while (BusyLow()) {
    const std::int64_t waited = esp_timer_get_time() - from;
    if (waited > maxUs) {
      return false;
    }
    if (waited < 1000) {
      esp_rom_delay_us(10);
    } else {
      vTaskDelay(1);
    }
  }
  return true;
}

void Uc82xx::NoteSpellOver() noexcept {
  if (switchingOff_) {
    switchingOff_ = false;
    voltagesOn_ = false;
  }
}

bool Uc82xx::FillWhite(DisplayPlane plane, std::uint16_t rows) noexcept {
  return link_.SendCommand(plane == DisplayPlane::kOld ? kWriteOldPlane : kWriteNewPlane) &&
         link_.SendRun(
             panel_.size.RowBytes() * rows, kBufferBytes,
             [](std::size_t /*at*/, std::span<std::uint8_t> piece) noexcept { std::ranges::fill(piece, kAllWhite); });
}

// Resets the controller, configures it for this panel, and makes both planes
// white. Adds 1 to `busyCycles` if BUSY is high after the reset.
bool Uc82xx::SetUp(std::uint32_t& busyCycles) noexcept {
  if (!StartBus() || !link_.Attach()) {
    return false;
  }
  // The reset wakes the controller from deep sleep and stops its work. The
  // panel may be in the middle of a refresh that began before this processor
  // restarted.
  StopExpecting();
  BeforeReset();
  Forget();
  link_.Reset(panel_.resetUs, panel_.afterResetMs);
  if (!AwaitBusyHigh(kMaxSettleUs)) {
    return false;
  }
  busyCycles += 1;

  if (!link_.Hold()) {
    return false;
  }
  const bool sent = SendSetUp();
  link_.Release();
  return sent;
}

// Records that the controller is asleep or has been reset.
void Uc82xx::Forget() noexcept {
  ClearChain();
  started_ = false;
  voltagesOn_ = false;
  switchingOff_ = false;
}

void Uc82xx::ClearChain() noexcept {
  length_ = 0;
  next_ = 0;
}

void Uc82xx::Add(const Step& step) noexcept {
  if (length_ < chain_.size()) {
    chain_[length_++] = step;
  }
}

// Sends the chain's next step. The controller must be idle. If the step fails,
// this discards the rest of the chain.
bool Uc82xx::SendNextStep() noexcept {
  if (next_ >= length_) {
    return false;
  }
  const Step step = chain_[next_++];
  if (!link_.Hold()) {
    ClearChain();
    return false;
  }
  const bool sent =
      (step.bank == nullptr || SendBank(*step.bank)) &&
      BeginSpell(step.command, step.span, step.argument, step.command == kRefresh ? kMaxRefreshUs : kMaxPowerUs);
  link_.Release();
  if (!sent) {
    ClearChain();
    return false;
  }
  voltagesOn_ = voltagesOn_ || step.command == kPowerOn;
  switchingOff_ = step.command == kPowerOff;
  return true;
}

// Sends a refresh's waveform. The caller must hold the bus.
bool Uc82xx::SendBank(const Uc82xxBank& bank) noexcept {
  if (!link_.SendCommand(kVcomDataInterval) || !link_.SendData(bank.interval)) {
    return false;
  }
  std::uint8_t command = kFirstTable;
  for (const std::span<const std::uint8_t> table :
       {bank.common, bank.whiteToWhite, bank.blackToWhite, bank.whiteToBlack, bank.blackToBlack}) {
    if (!link_.SendCommand(command++) || !link_.SendData(table)) {
      return false;
    }
  }
  return true;
}

bool Uc82xx::Write(DisplayPlane plane, DisplayWindow window, std::span<const std::uint8_t> data) noexcept {
  if (!link_.Hold()) {
    return false;
  }
  const bool sent = SendWindow(plane, window, data);
  link_.Release();
  // The controller would reject the next write if this write left it at work
  // (uc82xx.h).
  return sent && AwaitBusyHigh(kMaxSettleUs);
}

// Writes `data`, the window's rows in order, into a plane, through the
// controller's partial window. The caller must hold the bus.
bool Uc82xx::SendWindow(DisplayPlane plane, DisplayWindow window, std::span<const std::uint8_t> data) noexcept {
  // The driver sends the rows in reverse (uc82xx.h), so the window's last row
  // is the controller's first.
  const auto lastRow = static_cast<std::uint16_t>(window.firstRow + window.rows - 1);
  const auto firstGate = static_cast<std::uint16_t>(panel_.size.height - 1 - lastRow);
  const auto lastGate = static_cast<std::uint16_t>(panel_.size.height - 1 - window.firstRow);
  const auto firstColumn = static_cast<std::uint16_t>(window.firstByte * 8);
  const auto lastColumn = static_cast<std::uint16_t>(((window.firstByte + window.bytes) * 8) - 1);
  // The last byte of the window command, as the OpenX4 community SDK and
  // FreeInk send it. It affects only a refresh inside the window, and this
  // driver leaves the window before any refresh.
  constexpr std::uint8_t kWindowScan = 0x01;
  // Do not send "data stop" after the data (uc82xx.h).
  const bool sent =
      Command(kPartialIn) &&
      Command(kPartialWindow, HighByte(firstColumn), LowByte(firstColumn), HighByte(lastColumn), LowByte(lastColumn),
              HighByte(firstGate), LowByte(firstGate), HighByte(lastGate), LowByte(lastGate), kWindowScan) &&
      link_.SendCommand(plane == DisplayPlane::kOld ? kWriteOldPlane : kWriteNewPlane) &&
      SendRowsReversed(data, window.bytes);
  // Leave the window even after a failure, so that the next refresh covers the
  // whole panel.
  const bool out = Command(kPartialOut);
  return sent && out;
}

// Sends `data`, rows of `rowBytes` bytes, with the last row first.
bool Uc82xx::SendRowsReversed(std::span<const std::uint8_t> data, std::size_t rowBytes) noexcept {
  const std::size_t wholeRows = kBufferBytes - (kBufferBytes % rowBytes);
  return link_.SendRun(
      data.size(), wholeRows, [data, rowBytes](std::size_t at, std::span<std::uint8_t> piece) noexcept {
        for (std::size_t done = 0; done < piece.size(); done += rowBytes) {
          std::memcpy(piece.data() + done, data.data() + (data.size() - at - done - rowBytes), rowBytes);
        }
      });
}

}  // namespace bn::hw

#include <driver/gpio.h>
#include <driver/spi_master.h>
#include <esp_err.h>
#include <esp_memory_utils.h>
#include <esp_rom_sys.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <utility>

#include "core/trace.h"
#include "hw/plane_controller.h"
#include "hw/platform.h"
#include "hw/trace_ids.h"
#include "x3/waveforms.h"
#include "xteink/board.h"
#include "xteink/panels.h"
#include "xteink/spi_bus.h"

// The Xteink X3's panel: 792 x 528 pixels, black and white, with two grays
// between them after a gray pass, driven by a UC8253 controller over SPI.
//
// The controller keeps two images of the screen in its own memory, the old
// and the new. This driver writes rows of pixels into either, tells the
// controller to refresh the panel from them, and watches its BUSY line,
// which is low while it works, to know when it has finished. It holds no
// copy of the screen itself.
//
// What sets the controller apart from the X4's:
//
//  - It has no waveform of its own. Each refresh is given one, a bank of
//    tables, sent just before it (x3/waveforms.h).
//  - After every refresh it copies the new image into the old (bit 3 of
//    the first byte of its "VCOM and data interval" setting): both then
//    hold what the panel shows. Switching the voltages off changes neither.
//    Found on an X3 by what its refreshes drew.
//  - Switching the drive voltages on and off are commands of their own,
//    each a spell of BUSY. So a refresh is a chain of spells: the voltages
//    on if they are off, the refresh, and the voltages off if asked. The
//    first is sent at once, and each next one when Busy() finds the last
//    one over.
//  - A full refresh is two refreshes. The full table drives each pixel by
//    both planes, and the old-image plane does not hold what the panel
//    shows if the caller has written it, or after a gray pass, or after
//    Start(). The half table drives each pixel by the new-image plane
//    alone, so it goes first and leaves the panel showing the new image;
//    the copy then leaves both planes holding it, and the full table runs
//    on planes that are right.
//  - Its rows land the other way across the panel from the X4's. Rows are
//    sent in reverse order (row y to the controller's row 527 - y), so that
//    the panel turns to be read as the X4's does.
//  - It takes the 26.7 MHz the chip gives below 40, and not 40.
//  - Its memory is not read back: whether it can be is not known.
//  - A write through the partial window ends without "data stop" (11h).
//    Sent after a window into the old-image plane, the one written after
//    the new, it held BUSY low for over a second, with the voltages off:
//    the controller had begun some work of its own. The windows tried on
//    the X3 never sent it, and the set-up sends it only after whole
//    planes, as the SDK does. Each write still waits, a bounded time, for
//    BUSY to be high before it returns, so that nothing a write began has
//    the next one refused.
//
// The command numbers and their meanings are the controller's own. The
// values sent while setting the panel up, and the tables, are the OpenX4
// community SDK's (see THIRD_PARTY.md), which worked them out for this
// panel; the X3 itself showed the rest.

namespace bn::hw {

namespace {

constexpr gpio_num_t kPinSelect = GPIO_NUM_21;
constexpr gpio_num_t kPinDataNotCommand = GPIO_NUM_4;
constexpr gpio_num_t kPinReset = GPIO_NUM_5;
constexpr gpio_num_t kPinBusy = GPIO_NUM_6;  // Low while the controller is working.

constexpr core::DisplaySize kSize{.width = 792, .height = 528};
// 80 MHz divided by 3: the fastest the chip gives below 40 MHz, at which
// the controller takes neither commands nor data.
constexpr int kClockHz = 26'666'667;

// Controller commands.
constexpr std::uint8_t kCmdPanelSetting = 0x00;
constexpr std::uint8_t kCmdPowerSetting = 0x01;
constexpr std::uint8_t kCmdPowerOff = 0x02;
constexpr std::uint8_t kCmdPowerOffSequence = 0x03;
constexpr std::uint8_t kCmdPowerOn = 0x04;
constexpr std::uint8_t kCmdBoosterSoftStart = 0x06;
constexpr std::uint8_t kCmdDeepSleep = 0x07;
constexpr std::uint8_t kCmdWriteOldPlane = 0x10;
constexpr std::uint8_t kCmdDataStop = 0x11;
constexpr std::uint8_t kCmdRefresh = 0x12;
constexpr std::uint8_t kCmdWriteNewPlane = 0x13;
constexpr std::uint8_t kCmdFirstTable = 0x20;  // The common electrode's; the four for the pixels follow it.
constexpr std::uint8_t kCmdPll = 0x30;
constexpr std::uint8_t kCmdVcomDataInterval = 0x50;
constexpr std::uint8_t kCmdResolution = 0x61;
constexpr std::uint8_t kCmdGateSourceStart = 0x65;
constexpr std::uint8_t kCmdVcomDc = 0x82;
constexpr std::uint8_t kCmdPartialWindow = 0x90;
constexpr std::uint8_t kCmdPartialIn = 0x91;
constexpr std::uint8_t kCmdPartialOut = 0x92;
constexpr std::uint8_t kCmdLevelSelection = 0xE1;

// What deep sleep has to be sent with, so that it is not taken by chance.
constexpr std::uint8_t kDeepSleepCheck = 0xA5;
// The second byte of "VCOM and data interval", the same for every bank.
constexpr std::uint8_t kDataInterval = 0x07;

// A refresh's waveform: the first byte of "VCOM and data interval" sent
// with it, and its five tables, in the order of the commands that take
// them (the common electrode's, then (1,1), (0,1), (1,0) and (0,0)).
struct Bank {
  std::uint8_t interval;
  std::array<const x3::Table*, 5> tables;
};

// 29h: the copy of the new image into the old on (bit 3), as the maker's
// own loaders send it with the full table.
constexpr Bank kFullBank = {0x29, {&x3::kFullVcom, &x3::kFullWw, &x3::kFullBw, &x3::kFullWb, &x3::kFullBb}};
// A9h, as the maker's firmware sends the half table, bit 3 on as well.
constexpr Bank kHalfBank = {0xA9, {&x3::kHalfVcom, &x3::kHalfWw, &x3::kHalfBw, &x3::kHalfWb, &x3::kHalfBb}};
constexpr Bank kFastBank = {0x29, {&x3::kFastVcom, &x3::kFastWw, &x3::kFastBw, &x3::kFastWb, &x3::kFastBb}};
// The gray pass's tables, each given to other pixels than the SDK gives it
// to. Measured on an X3, from black, the SDK's (0,1) table makes a light
// gray, its (1,1) table a dark gray, and its (1,0) and (0,0) tables leave a
// pixel black. core/display.h marks a light gray (1,0) and a dark gray
// (1,1), and leaves (0,0) alone: so the light gray's table goes to (1,0),
// the dark gray's stays at (1,1), and the table that drives nothing is
// given to (0,1), which the pass does not use, and to (0,0). The planes are
// then written as the interface has them, for either device. FreeInk does
// the same with these tables for a gray pass of its own (THIRD_PARTY.md).
constexpr Bank kGrayBank = {0x29, {&x3::kGrayVcom, &x3::kGrayWw, &x3::kGrayBb, &x3::kGrayBw, &x3::kGrayBb}};

// A panel that has not reported back after this long never will: a
// refresh, and switching the voltages on or off. Switching them on when
// they are already on is answered with no spell of BUSY at all.
constexpr std::int64_t kMaxRefreshUs = 30'000'000;
constexpr std::int64_t kMaxPowerUs = 2'000'000;
// The longest a write waits for BUSY to be high again after its commands.
constexpr std::int64_t kMaxSettleUs = 1'000'000;

constexpr std::uint8_t LowByte(std::uint16_t value) noexcept { return static_cast<std::uint8_t>(value); }
constexpr std::uint8_t HighByte(std::uint16_t value) noexcept { return static_cast<std::uint8_t>(value >> 8U); }

// At least `milliseconds`, letting other tasks run meanwhile. A delay of n
// ticks ends at the n-th tick from now, which may be only just more than
// n - 1 tick periods away; hence the one extra.
void SleepAtLeastMs(std::uint32_t milliseconds) noexcept { vTaskDelay((milliseconds / portTICK_PERIOD_MS) + 1); }

// Waits for BUSY to be high, for at most `maxUs`: for the first
// millisecond by spinning, and then by yielding. False if it stays low.
bool AwaitBusyHigh(std::int64_t maxUs) noexcept {
  const std::int64_t from = esp_timer_get_time();
  while (gpio_get_level(kPinBusy) == 0) {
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

class X3Display final : public hw::PlaneController {
 public:
  core::DisplaySize Size() const noexcept override { return kSize; }
  // With its rows sent in reverse, the panel turns as the X4's does (see
  // the top of this file).
  core::PanelTurn ReadingTurn() const noexcept override { return core::PanelTurn::kClockwise; }
  std::uint32_t Levels() const noexcept override { return 4; }
  // Every refresh copies the new image into the old (see the top of this
  // file).
  hw::PlaneKeeping PlanesKept() const noexcept override { return hw::PlaneKeeping::kCopying; }

  [[nodiscard]] bool Start() noexcept override {
    // In an X4 these pins reach another controller, of another kind, for
    // which what this driver sends means other things: leave it alone. Its
    // select line, the same pin, is held high, so that it takes no part in
    // what is sent to the card over the same wires.
    const Board board = FindBoard();
    if (board != Board::kX3) {
      gpio_set_level(kPinSelect, 1);
      gpio_set_direction(kPinSelect, GPIO_MODE_OUTPUT);
      gpio_set_level(kPinSelect, 1);
      BN_TRACE_INSTANT(kInstantWrongDevice, std::uint32_t{std::to_underlying(board)});
      return false;
    }
    const std::uint32_t began = BN_TRACE_NOW();
    std::uint32_t busyCycles = 0;
    started_ = SetUp(busyCycles);
    analogOn_ = false;
    // The count is 1 if the controller was seen ready after its reset: its
    // set-up has no other step that it works on.
    BN_TRACE_TOP_SPAN_SINCE(kSpanPanelStart, began, busyCycles);
    return started_;
  }

  [[nodiscard]] bool WriteRows(hw::DisplayPlane plane, std::uint16_t firstRow,
                               std::span<const std::uint8_t> rows) noexcept override {
    const std::size_t rowBytes = kSize.RowBytes();
    // The controller takes nothing while it is busy: what is sent then is
    // lost without a sign.
    if (!started_ || Busy() || rows.empty() || rows.size() % rowBytes != 0 ||
        firstRow + (rows.size() / rowBytes) > kSize.height) {
      return false;
    }
    BN_TRACE_SCOPE_ARG(kSpanPanelWrite, static_cast<std::uint32_t>(rows.size()));
    if (spi_device_acquire_bus(device_, portMAX_DELAY) != ESP_OK) {
      return false;
    }
    const bool sent = SendWindow(plane,
                                 {.firstRow = firstRow,
                                  .rows = static_cast<std::uint16_t>(rows.size() / rowBytes),
                                  .firstByte = 0,
                                  .bytes = static_cast<std::uint16_t>(rowBytes)},
                                 rows);
    spi_device_release_bus(device_);
    // Nothing a write began may have the next refused (see the top of this
    // file).
    return sent && AwaitBusyHigh(kMaxSettleUs);
  }

  [[nodiscard]] bool WriteWindow(hw::DisplayPlane plane, hw::DisplayWindow window,
                                 std::span<const std::uint8_t> data) noexcept override {
    if (!started_ || Busy() || !window.Fits(kSize, data.size())) {
      return false;
    }
    BN_TRACE_SCOPE_ARG(kSpanPanelWindow, static_cast<std::uint32_t>(data.size()));
    if (spi_device_acquire_bus(device_, portMAX_DELAY) != ESP_OK) {
      return false;
    }
    const bool sent = SendWindow(plane, window, data);
    spi_device_release_bus(device_);
    return sent && AwaitBusyHigh(kMaxSettleUs);
  }

  // The controller's memory is not read back.
  [[nodiscard]] bool ReadRows(hw::DisplayPlane plane, std::uint16_t firstRow,
                              std::span<std::uint8_t> rows) noexcept override {
    static_cast<void>(plane);
    static_cast<void>(firstRow);
    static_cast<void>(rows);
    return false;
  }

  [[nodiscard]] bool StartRefresh(core::RefreshMode mode, hw::AfterRefresh after) noexcept override {
    if (!started_ || Busy()) {
      return false;
    }
    const bool powerOff = after == hw::AfterRefresh::kPowerOff;
    const std::uint32_t offAfter = powerOff ? 1U : 0U;
    BeginChain();
    switch (mode) {
      case core::RefreshMode::kFull:
        // Two refreshes: see the top of this file.
        Add({.step = Step::kRefresh, .bank = &kHalfBank, .span = kSpanRefreshFullFirst, .argument = 0});
        Add({.step = Step::kRefresh, .bank = &kFullBank, .span = kSpanRefreshFull, .argument = offAfter});
        break;
      case core::RefreshMode::kHalf:
        Add({.step = Step::kRefresh, .bank = &kHalfBank, .span = kSpanRefreshHalf, .argument = offAfter});
        break;
      case core::RefreshMode::kFast:
        Add({.step = Step::kRefresh, .bank = &kFastBank, .span = kSpanRefreshFast, .argument = offAfter});
        break;
    }
    if (powerOff) {
      Add({.step = Step::kPowerOff, .bank = nullptr, .span = kSpanPanelPowerOff, .argument = 0});
    }
    return SendNextStep();
  }

  [[nodiscard]] bool StartGrayRefresh(hw::AfterRefresh after) noexcept override {
    if (!started_ || Busy()) {
      return false;
    }
    const bool powerOff = after == hw::AfterRefresh::kPowerOff;
    BeginChain();
    Add({.step = Step::kRefresh, .bank = &kGrayBank, .span = kSpanRefreshGray, .argument = powerOff ? 1U : 0U});
    if (powerOff) {
      Add({.step = Step::kPowerOff, .bank = nullptr, .span = kSpanPanelPowerOff, .argument = 0});
    }
    return SendNextStep();
  }

  bool Busy() noexcept override {
    const BusyWatch watch = watch_.load();
    if (watch == BusyWatch::kEnding) {
      return true;  // The handler is about to report the end.
    }
    if (watch == BusyWatch::kExpecting) {
      if (esp_timer_get_time() - busySinceUs_ <= busyMaxUs_) {
        return true;
      }
      StopExpecting();  // It is not going to report back.
    }
    if (gpio_get_level(kPinBusy) == 0) {
      return true;
    }
    // The last spell is over: the next step of the chain, if there is one.
    return next_ < length_ && SendNextStep();
  }

  [[nodiscard]] bool PowerOff() noexcept override {
    if (!started_ || Busy()) {
      return false;
    }
    if (!analogOn_) {
      return true;
    }
    length_ = 0;
    next_ = 0;
    Add({.step = Step::kPowerOff, .bank = nullptr, .span = kSpanPanelPowerOff, .argument = 0});
    return SendNextStep();
  }

  [[nodiscard]] bool Sleep() noexcept override {
    if (Busy()) {
      return false;
    }
    if (!started_) {
      return true;
    }
    if (spi_device_acquire_bus(device_, portMAX_DELAY) != ESP_OK) {
      return false;
    }
    if (analogOn_) {
      ExpectBusy(kSpanPanelPowerOff, 0, kMaxPowerUs);
      if (Command(kCmdPowerOff)) {
        WaitUntilIdle(2000);
      } else {
        StopExpecting();
      }
    }
    // Deep sleep, the picture left on the panel. Only a reset wakes the
    // controller.
    Command(kCmdDeepSleep, kDeepSleepCheck);
    spi_device_release_bus(device_);
    started_ = false;
    analogOn_ = false;
    length_ = 0;
    next_ = 0;
    return true;
  }

 private:
  // A step of a refresh's chain: each is one spell of BUSY.
  enum class Step : std::uint8_t {
    kPowerOn,
    kRefresh,  // With its bank sent first.
    kPowerOff,
  };

  struct Spell {
    Step step;
    const Bank* bank;
    core::SpanId span;  // What the trace calls the spell.
    std::uint32_t argument;
  };

  // Starts a new chain, with the voltages switched on first if they are off.
  void BeginChain() noexcept {
    length_ = 0;
    next_ = 0;
    if (!analogOn_) {
      Add({.step = Step::kPowerOn, .bank = nullptr, .span = kSpanPanelPowerOn, .argument = 0});
    }
  }

  void Add(const Spell& spell) noexcept {
    if (length_ < chain_.size()) {
      chain_[length_++] = spell;
    }
  }

  // Sends the chain's next step, the controller being at rest. If it could
  // not be sent, the rest of the chain is given up.
  bool SendNextStep() noexcept {
    if (next_ >= length_) {
      return false;
    }
    const Spell spell = chain_[next_++];
    if (spi_device_acquire_bus(device_, portMAX_DELAY) != ESP_OK) {
      length_ = 0;
      next_ = 0;
      return false;
    }
    bool sent = true;
    std::uint8_t command = kCmdRefresh;
    std::int64_t maxUs = kMaxRefreshUs;
    switch (spell.step) {
      case Step::kPowerOn:
        command = kCmdPowerOn;
        maxUs = kMaxPowerUs;
        break;
      case Step::kRefresh:
        sent = spell.bank != nullptr && SendBank(*spell.bank);
        break;
      case Step::kPowerOff:
        command = kCmdPowerOff;
        maxUs = kMaxPowerUs;
        break;
    }
    if (sent) {
      ExpectBusy(spell.span, spell.argument, maxUs);
      sent = Command(command);
      if (!sent) {
        StopExpecting();
      }
    }
    spi_device_release_bus(device_);
    if (!sent) {
      length_ = 0;
      next_ = 0;
      return false;
    }
    if (spell.step == Step::kPowerOn) {
      analogOn_ = true;
    } else if (spell.step == Step::kPowerOff) {
      analogOn_ = false;
    }
    return true;
  }

  // Sends a refresh's waveform. The bus must be held.
  bool SendBank(const Bank& bank) noexcept {
    if (!Command(kCmdVcomDataInterval, bank.interval, kDataInterval)) {
      return false;
    }
    for (std::size_t i = 0; i < bank.tables.size(); ++i) {
      if (!SendCommand(static_cast<std::uint8_t>(kCmdFirstTable + i)) || !SendData(*bank.tables[i])) {
        return false;
      }
    }
    return true;
  }

  // Connects to the bus and the panel's pins: once, on the first Start().
  bool Attach() noexcept {
    if (attached_) {
      return true;
    }
    if (!StartSharedSpiBus()) {
      return false;
    }
    spi_device_interface_config_t config = {};
    config.clock_speed_hz = kClockHz;
    config.mode = 0;
    // The select line is driven by hand: it has to stay low across the
    // several transfers that make up one stretch of pixel data.
    config.spics_io_num = -1;
    config.queue_size = 1;
    if (spi_bus_add_device(kSharedSpiHost, &config, &device_) != ESP_OK) {
      return false;
    }

    gpio_set_level(kPinSelect, 1);
    gpio_set_level(kPinDataNotCommand, 1);
    gpio_set_level(kPinReset, 1);
    gpio_config_t outputs = {};
    outputs.pin_bit_mask = (1ULL << unsigned{std::to_underlying(kPinSelect)}) |
                           (1ULL << unsigned{std::to_underlying(kPinDataNotCommand)}) |
                           (1ULL << unsigned{std::to_underlying(kPinReset)});
    outputs.mode = GPIO_MODE_OUTPUT;
    gpio_config(&outputs);

    // The interrupt fires when BUSY rises: the controller has finished.
    gpio_config_t busy = {};
    busy.pin_bit_mask = 1ULL << unsigned{std::to_underlying(kPinBusy)};
    busy.mode = GPIO_MODE_INPUT;
    busy.intr_type = GPIO_INTR_POSEDGE;
    gpio_config(&busy);
    idle_ = xSemaphoreCreateBinaryStatic(&idleStorage_);
    const esp_err_t service = gpio_install_isr_service(0);
    if (idle_ == nullptr || (service != ESP_OK && service != ESP_ERR_INVALID_STATE) ||
        gpio_isr_handler_add(kPinBusy, &OnBusyRose, this) != ESP_OK) {
      return false;
    }
    attached_ = true;
    return true;
  }

  // Resets the controller and configures it for this panel, leaving both
  // planes white. `busyCycles` counts the steps the panel was seen to do.
  bool SetUp(std::uint32_t& busyCycles) noexcept {
    if (!Attach()) {
      return false;
    }
    // A pulse on the reset line. It wakes the controller from deep sleep,
    // and stops whatever it was doing: the panel may be in the middle of a
    // refresh begun before this processor was last restarted.
    StopExpecting();
    length_ = 0;
    next_ = 0;
    gpio_set_level(kPinReset, 1);
    SleepAtLeastMs(20);
    gpio_set_level(kPinReset, 0);
    esp_rom_delay_us(2000);
    gpio_set_level(kPinReset, 1);
    // The SDK's pause after a reset, and then whatever more the controller
    // takes to be ready.
    SleepAtLeastMs(70);
    const std::int64_t waitedFrom = esp_timer_get_time();
    while (gpio_get_level(kPinBusy) == 0 && esp_timer_get_time() - waitedFrom < 1'000'000) {
      vTaskDelay(1);
    }
    if (gpio_get_level(kPinBusy) == 0) {
      return false;
    }
    busyCycles += 1;

    if (spi_device_acquire_bus(device_, portMAX_DELAY) != ESP_OK) {
      return false;
    }
    // The SDK's set-up, as it sends it. The resolution is 792 sources by
    // 600 gates, of which the first 528 reach the glass.
    bool sent =
        Command(kCmdPanelSetting, std::uint8_t{0x3F}, std::uint8_t{0x0A}) &&
        Command(kCmdResolution, std::uint8_t{0x03}, std::uint8_t{0x18}, std::uint8_t{0x02}, std::uint8_t{0x58}) &&
        Command(kCmdGateSourceStart, std::uint8_t{0x00}, std::uint8_t{0x00}, std::uint8_t{0x00}, std::uint8_t{0x00}) &&
        Command(kCmdPowerOffSequence, std::uint8_t{0x20}) &&
        Command(kCmdPowerSetting, std::uint8_t{0x07}, std::uint8_t{0x17}, std::uint8_t{0x3F}, std::uint8_t{0x3F},
                std::uint8_t{0x17}) &&
        Command(kCmdVcomDc, std::uint8_t{0x24}) &&
        Command(kCmdBoosterSoftStart, std::uint8_t{0x25}, std::uint8_t{0x25}, std::uint8_t{0x3C}, std::uint8_t{0x37}) &&
        Command(kCmdPll, std::uint8_t{0x09}) && Command(kCmdLevelSelection, std::uint8_t{0x02});
    // Both planes white. The controller has nothing that fills a plane by
    // itself, so the white is sent, from its first row.
    constexpr std::uint8_t kAllWhite = 0xFF;
    for (const std::uint8_t write : {kCmdWriteOldPlane, kCmdWriteNewPlane}) {
      sent =
          sent && SendCommand(write) && SendFill(kAllWhite, kSize.RowBytes() * kSize.height) && Command(kCmdDataStop);
    }
    spi_device_release_bus(device_);
    return sent;
  }

  // Writes `data`, the window's rows in order, into a plane, through the
  // controller's partial window. The bus must be held.
  bool SendWindow(hw::DisplayPlane plane, hw::DisplayWindow window, std::span<const std::uint8_t> data) noexcept {
    // The rows are reversed (see the top of this file): the window's last
    // row is the controller's first, and is sent first.
    const auto lastRow = static_cast<std::uint16_t>(window.firstRow + window.rows - 1);
    const auto firstGate = static_cast<std::uint16_t>(kSize.height - 1 - lastRow);
    const auto lastGate = static_cast<std::uint16_t>(kSize.height - 1 - window.firstRow);
    const auto firstColumn = static_cast<std::uint16_t>(window.firstByte * 8);
    const auto lastColumn = static_cast<std::uint16_t>(((window.firstByte + window.bytes) * 8) - 1);
    // The window's last byte, as the SDK and FreeInk send it. It bears on a
    // refresh made inside the window, which this driver never makes: the
    // window is left before any refresh.
    constexpr std::uint8_t kWindowScan = 0x01;
    // No "data stop" after the data (see the top of this file).
    const bool sent = Command(kCmdPartialIn) &&
                      Command(kCmdPartialWindow, HighByte(firstColumn), LowByte(firstColumn), HighByte(lastColumn),
                              LowByte(lastColumn), HighByte(firstGate), LowByte(firstGate), HighByte(lastGate),
                              LowByte(lastGate), kWindowScan) &&
                      SendCommand(plane == hw::DisplayPlane::kOld ? kCmdWriteOldPlane : kCmdWriteNewPlane) &&
                      SendRowsReversed(data, window.bytes);
    // Out of the window whatever happened, so that the next refresh is of
    // the whole panel.
    const bool out = Command(kCmdPartialOut);
    return sent && out;
  }

  // A command and its parameter bytes. The bus must be held.
  template <typename... Parameters>
  bool Command(std::uint8_t command, Parameters... parameters) noexcept {
    if (!SendCommand(command)) {
      return false;
    }
    if constexpr (sizeof...(Parameters) > 0) {
      const std::array<std::uint8_t, sizeof...(Parameters)> bytes{parameters...};
      return SendData(bytes);
    }
    return true;
  }

  bool SendCommand(std::uint8_t command) noexcept {
    spi_transaction_t transaction = {};
    transaction.flags = SPI_TRANS_USE_TXDATA;
    transaction.length = 8;
    transaction.tx_data[0] = command;
    gpio_set_level(kPinDataNotCommand, 0);
    gpio_set_level(kPinSelect, 0);
    const esp_err_t result = spi_device_polling_transmit(device_, &transaction);
    gpio_set_level(kPinSelect, 1);
    return result == ESP_OK;
  }

  bool SendData(std::span<const std::uint8_t> data) noexcept {
    gpio_set_level(kPinDataNotCommand, 1);
    gpio_set_level(kPinSelect, 0);
    bool sent = true;
    while (sent && !data.empty()) {
      // Data that DMA can reach, at an aligned address, is sent from where
      // it is. The SPI driver would copy anything else into memory taken
      // from the heap; to keep off the heap it is copied through the
      // buffer here.
      const bool direct = data.size() > 4 && esp_ptr_dma_capable(data.data()) &&
                          (reinterpret_cast<std::uintptr_t>(data.data()) % 4) == 0;
      std::size_t count = std::min(data.size(), direct ? kSpiMaxTransferBytes : buffer_.size());
      if (direct) {
        count -= count % 4;
        sent = Transmit(data.data(), count);
      } else {
        std::memcpy(buffer_.data(), data.data(), count);
        sent = Transmit(buffer_.data(), count);
      }
      data = data.subspan(count);
    }
    gpio_set_level(kPinSelect, 1);
    return sent;
  }

  // Sends `count` bytes of `fill`, as data. The bus must be held.
  bool SendFill(std::uint8_t fill, std::size_t count) noexcept {
    buffer_.fill(fill);
    gpio_set_level(kPinDataNotCommand, 1);
    gpio_set_level(kPinSelect, 0);
    bool sent = true;
    while (sent && count > 0) {
      const std::size_t piece = std::min(count, buffer_.size());
      sent = Transmit(buffer_.data(), piece);
      count -= piece;
    }
    gpio_set_level(kPinSelect, 1);
    return sent;
  }

  // Sends `data`, rows of `rowBytes` bytes each, as data, the last row
  // first. The rows are put in order in the buffer, as many as it holds at
  // a time. The bus must be held.
  bool SendRowsReversed(std::span<const std::uint8_t> data, std::size_t rowBytes) noexcept {
    const std::size_t perPiece = buffer_.size() / rowBytes;
    std::size_t left = data.size() / rowBytes;
    gpio_set_level(kPinDataNotCommand, 1);
    gpio_set_level(kPinSelect, 0);
    bool sent = true;
    while (sent && left > 0) {
      const std::size_t rows = std::min(left, perPiece);
      for (std::size_t i = 0; i < rows; ++i) {
        const std::size_t row = left - 1 - i;
        std::memcpy(buffer_.data() + (i * rowBytes), data.data() + (row * rowBytes), rowBytes);
      }
      sent = Transmit(buffer_.data(), rows * rowBytes);
      left -= rows;
    }
    gpio_set_level(kPinSelect, 1);
    return sent;
  }

  // Sends `count` bytes from `bytes`, which DMA can reach at an aligned
  // address, with the select line already low: the whole words by DMA, and
  // any odd bytes after them inside a transaction of their own.
  bool Transmit(const std::uint8_t* bytes, std::size_t count) noexcept {
    const std::size_t whole = count - (count % 4);
    if (whole > 0) {
      spi_transaction_t transaction = {};
      transaction.flags = SPI_TRANS_DMA_BUFFER_ALIGN_MANUAL;
      transaction.tx_buffer = bytes;
      transaction.length = whole * 8;
      if (spi_device_polling_transmit(device_, &transaction) != ESP_OK) {
        return false;
      }
    }
    if (whole < count) {
      spi_transaction_t transaction = {};
      transaction.flags = SPI_TRANS_USE_TXDATA;
      std::memcpy(transaction.tx_data, bytes + whole, count - whole);
      transaction.length = (count - whole) * 8;
      if (spi_device_polling_transmit(device_, &transaction) != ESP_OK) {
        return false;
      }
    }
    return true;
  }

  // Call just before sending something that makes the controller busy: the
  // interrupt will record `span`, from now until BUSY rises. It is given up
  // on after `maxUs`.
  void ExpectBusy(core::SpanId span, std::uint32_t argument, std::int64_t maxUs) noexcept {
    // A handler still reporting the last spell is reading the values below
    // and has the semaphore to give: wait for it to finish (microseconds),
    // so that its signal is forgotten here and not taken for this spell's.
    // On one core it is never seen: the handler runs to its end first.
    while (watch_.load() == BusyWatch::kEnding) {
    }
    xSemaphoreTake(idle_, 0);  // Forget any earlier signal.
    busySpan_ = span;
    busyArgument_ = argument;
    busySinceTrace_ = BN_TRACE_NOW();
    busySinceUs_ = esp_timer_get_time();
    busyMaxUs_ = maxUs;
    // Last, so that the handler sees the values above once it sees this.
    watch_.store(BusyWatch::kExpecting);
  }

  // Stops waiting for the end of a spell, if the handler has not already
  // taken it. Returns true if it was still to come.
  bool StopExpecting() noexcept {
    BusyWatch expected = BusyWatch::kExpecting;
    return watch_.compare_exchange_strong(expected, BusyWatch::kNone);
  }

  // Waits for what ExpectBusy() announced to finish; for switching the
  // voltages off before sleeping. Returns true if the controller was seen
  // to go busy and finish, false if it never went busy or did not finish
  // in time.
  bool WaitUntilIdle(std::uint32_t timeoutMs) noexcept {
    // BUSY falls within microseconds of the command; allow it 2 ms.
    for (int i = 0; i < 20 && watch_.load() == BusyWatch::kExpecting && gpio_get_level(kPinBusy) != 0; ++i) {
      esp_rom_delay_us(100);
    }
    if (gpio_get_level(kPinBusy) != 0) {
      // Either it has already been and gone, which the interrupt will have
      // taken, or it never came.
      return !StopExpecting();
    }
    const bool finished = xSemaphoreTake(idle_, pdMS_TO_TICKS(timeoutMs) + 1) == pdTRUE;
    StopExpecting();
    return finished;
  }

  static void OnBusyRose(void* context) noexcept { static_cast<X3Display*>(context)->HandleBusyRose(); }

  // In the interrupt handler. Takes the spell from the task in one step, so
  // that only one of the two acts on its end.
  void HandleBusyRose() noexcept {
    BusyWatch expected = BusyWatch::kExpecting;
    if (!watch_.compare_exchange_strong(expected, BusyWatch::kEnding)) {
      return;
    }
    BN_TRACE_TOP_SPAN_SINCE(busySpan_, busySinceTrace_, busyArgument_);
    BaseType_t higherPriorityTaskWoken = pdFALSE;
    xSemaphoreGiveFromISR(idle_, &higherPriorityTaskWoken);
    watch_.store(BusyWatch::kNone);
    if (higherPriorityTaskWoken == pdTRUE) {
      portYIELD_FROM_ISR();
    }
  }

  spi_device_handle_t device_ = nullptr;
  SemaphoreHandle_t idle_ = nullptr;  // Given by the interrupt when BUSY rises.
  StaticSemaphore_t idleStorage_ = {};
  bool attached_ = false;
  bool started_ = false;
  bool analogOn_ = false;  // The panel's drive voltages are up.

  // The steps of the refresh under way, the next to be sent at `next_`: at
  // most the voltages on, two refreshes and the voltages off.
  std::array<Spell, 4> chain_{};
  std::size_t length_ = 0;
  std::size_t next_ = 0;

  // Shared with the interrupt handler, which may run on another core than
  // the task: `watch_` says who has a spell of BUSY, and the values after
  // it describe the spell. The task writes them only while it is kNone, and
  // the handler reads them only while it holds kEnding.
  enum class BusyWatch : std::uint8_t {
    kNone,       // Nothing is waited for.
    kExpecting,  // The task has announced a spell; its end is to come.
    kEnding,     // The handler has taken the end and is reporting it.
  };
  std::atomic<BusyWatch> watch_{BusyWatch::kNone};
  core::SpanId busySpan_{};
  std::uint32_t busyArgument_ = 0;
  std::uint32_t busySinceTrace_ = 0;
  std::int64_t busySinceUs_ = 0;
  // Read by the task alone.
  std::int64_t busyMaxUs_ = kMaxRefreshUs;

  // For what is sent by DMA: eight whole rows, a multiple of four bytes.
  alignas(4) std::array<std::uint8_t, 792> buffer_{};
};

}  // namespace

hw::PlaneController& X3Panel() noexcept {
  static X3Display instance;
  return instance;
}

}  // namespace bn::hw

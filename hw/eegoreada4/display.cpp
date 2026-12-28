#include "eegoreada4/display.h"

#include <driver/gpio.h>
#include <driver/spi_master.h>
#include <esp_err.h>
#include <esp_rom_sys.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <utility>

#include "core/display.h"
#include "core/trace.h"
#include "eegoreada4/board.h"
#include "eegoreada4/busy.h"
#include "eegoreada4/waveforms.h"
#include "esp32/busy_end.h"
#include "esp32/loop.h"
#include "hw/busy_watch.h"
#include "hw/plane_controller.h"
#include "hw/platform.h"
#include "hw/trace_ids.h"

// The panel of the Eegoread A4 and A4 Lite: 768 x 552 pixels, black and white,
// with two grays between them after a gray pass, driven by a UC8279C controller
// on an SPI bus of its own.
//
// The controller keeps two images of the screen in its own memory. This driver
// writes rows of pixels into either, commands the controller to refresh the
// panel from them, and watches its BUSY line, which is low while the controller
// works, to know when it has finished. The driver holds no copy of the screen
// itself.
//
// The controller is a relative of the X3's UC8253 (x3/display.cpp). Like it:
//
//  - It has no waveform of its own. The driver sends one, a bank of tables,
//    just before each refresh (eegoreada4/waveforms.h).
//  - Switching the drive voltages on and off are separate commands, each a spell
//    of BUSY. So a refresh is a chain of spells: the voltages on if they are
//    off, the refresh, and the voltages off if requested. The driver sends the
//    first at once, and each following one when Busy() finds that the previous
//    one is over.
//  - After every refresh it copies the new image into the old, so both then
//    hold what the panel shows. Switching the voltages off changes neither.
//    Testing on an A4 Lite showed this, from what its refreshes drew. FreeInk's
//    driver writes the old image again after each refresh, which is not needed.
//  - The driver sends rows in reverse order (row y to the controller's row
//    551 - y), so that the panel turns for reading as the X4's does.
//
// Unlike it:
//
//  - A half refresh is the maker's, and a full refresh drives each pixel to the
//    other color and back before it. Both depend on the new image alone.
//  - The controller's memory has 600 rows, of which the glass has the first 552.
//    The rest stay white.
//
// The command numbers and their meanings are the controller's own. The values
// sent while setting up the panel come from FreeInk's driver for the A4 (see
// THIRD_PARTY.md), which took them from the maker's firmware.

namespace bn::hw {

namespace {

constexpr spi_host_device_t kHost = SPI3_HOST;
constexpr gpio_num_t kPinClock = GPIO_NUM_42;
constexpr gpio_num_t kPinDataOut = GPIO_NUM_45;
constexpr gpio_num_t kPinSelect = GPIO_NUM_21;
constexpr gpio_num_t kPinDataNotCommand = GPIO_NUM_14;
constexpr gpio_num_t kPinReset = GPIO_NUM_13;
constexpr gpio_num_t kPinBusy = GPIO_NUM_41;  // Low while the controller is working.

// Both models have rounded corners. This estimate leaves 34 pixels clear
// on each side of a line eight pixels from the top or bottom.
constexpr core::DisplaySize kSize{.width = 768, .height = 552, .cornerRadius = 64};
// The rows of the controller's memory.
constexpr std::uint16_t kMemoryRows = 600;
constexpr int kClockHz = 20'000'000;

// Controller commands.
constexpr std::uint8_t kCmdPanelSetting = 0x00;
constexpr std::uint8_t kCmdPowerSetting = 0x01;
constexpr std::uint8_t kCmdPowerOff = 0x02;
constexpr std::uint8_t kCmdPowerOffSequence = 0x03;
constexpr std::uint8_t kCmdPowerOn = 0x04;
constexpr std::uint8_t kCmdBoosterSoftStart = 0x06;
constexpr std::uint8_t kCmdDeepSleep = 0x07;
constexpr std::uint8_t kCmdWriteOldPlane = 0x10;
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

// The check byte that must accompany deep sleep, so that the controller does not
// enter it by accident.
constexpr std::uint8_t kDeepSleepCheck = 0xA5;

// The common electrode's voltage, as the maker's firmware sets it. The best
// value differs a little from one panel to another.
constexpr std::uint8_t kVcom = 0x32;

// "VCOM and data interval", as the maker's firmware sends it. Its top two bits
// choose how the controller drives the edge around the picture: not at all, or
// as a pixel that goes from black to white.
constexpr std::uint8_t kEdgeAlone = 0xD7;
constexpr std::uint8_t kEdgeToWhite = 0x97;

// A refresh's waveform: the "VCOM and data interval" sent with it, a table for
// the common electrode, and one for each combination of a pixel's bits in the
// old and the new image. The tables are in the order of the commands that load
// them.
struct Bank {
  std::uint8_t interval;
  const eegoreada4::Table* common;
  const eegoreada4::Table* whiteToWhite;
  const eegoreada4::Table* blackToWhite;
  const eegoreada4::Table* whiteToBlack;
  const eegoreada4::Table* blackToBlack;
};

// The tables depend on the new image alone, so the old one need not hold what
// the panel shows.
constexpr Bank kFlashBank = {.interval = kEdgeToWhite,
                             .common = &eegoreada4::kFlashCommon,
                             .whiteToWhite = &eegoreada4::kFlashToWhite,
                             .blackToWhite = &eegoreada4::kFlashToWhite,
                             .whiteToBlack = &eegoreada4::kFlashToBlack,
                             .blackToBlack = &eegoreada4::kFlashToBlack};
constexpr Bank kCleanBank = {.interval = kEdgeToWhite,
                             .common = &eegoreada4::kCleanCommon,
                             .whiteToWhite = &eegoreada4::kCleanToWhite,
                             .blackToWhite = &eegoreada4::kCleanToWhite,
                             .whiteToBlack = &eegoreada4::kCleanToBlack,
                             .blackToBlack = &eegoreada4::kCleanToBlack};
constexpr Bank kFastBank = {.interval = kEdgeAlone,
                            .common = &eegoreada4::kFastCommon,
                            .whiteToWhite = &eegoreada4::kFastHold,
                            .blackToWhite = &eegoreada4::kFastToWhite,
                            .whiteToBlack = &eegoreada4::kFastToBlack,
                            .blackToBlack = &eegoreada4::kFastToBlack};
// In a gray pass the two images hold marks, not pictures: a set bit in the old
// one for every gray, and in the new one too for a dark gray
// (PlaneController::StartGrayRefresh()).
constexpr Bank kGrayBank = {.interval = kEdgeAlone,
                            .common = &eegoreada4::kGrayCommon,
                            .whiteToWhite = &eegoreada4::kGrayDark,
                            .blackToWhite = &eegoreada4::kGrayCommon,
                            .whiteToBlack = &eegoreada4::kGrayLight,
                            .blackToBlack = &eegoreada4::kGrayCommon};

// If the panel has not reported back after this long, it never will: one limit
// for a refresh, one for switching the voltages on or off.
constexpr std::int64_t kMaxRefreshUs = std::int64_t{kLongestBusyUs};
constexpr std::int64_t kMaxPowerUs = 2'000'000;
// Before a reset, how long the driver waits for the controller to finish what
// it is doing, which is longer than any refresh takes and shorter than the
// watchdog allows; how long it then waits for the voltages to be off, twice
// what that takes on an A4 Lite; and how many times it tells the controller to
// switch them off.
constexpr std::int64_t kMostFinishingUs = 2'500'000;
constexpr std::int64_t kMostStoppingUs = 100'000;
constexpr int kSwitchOffTries = 3;
// The longest a write waits for BUSY to be high again after its commands.
constexpr std::int64_t kMaxSettleUs = 1'000'000;
// How long the reset line stays low. FreeInk's notes say that the 2 ms which
// reset the X3's controller are too short for this one.
constexpr std::uint32_t kResetMs = 10;

constexpr std::uint64_t Bit(gpio_num_t pin) noexcept { return 1ULL << static_cast<unsigned>(std::to_underlying(pin)); }
constexpr std::uint8_t LowByte(std::uint16_t value) noexcept { return static_cast<std::uint8_t>(value); }
constexpr std::uint8_t HighByte(std::uint16_t value) noexcept { return static_cast<std::uint8_t>(value >> 8U); }

// Sleeps for at least `milliseconds`, letting other tasks run meanwhile. A delay
// of n ticks ends at the n-th tick from now, which may be only slightly more than
// n - 1 tick periods away; hence the extra tick.
void SleepAtLeastMs(std::uint32_t milliseconds) noexcept { vTaskDelay((milliseconds / portTICK_PERIOD_MS) + 1); }

// Waits for BUSY to be high, for at most `maxUs`: for the first millisecond by
// spinning, and then by yielding. Returns false if BUSY stays low.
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

class EegoreadA4Display final : public PlaneController {
 public:
  core::DisplaySize Size() const noexcept override { return kSize; }
  // With its rows sent in reverse, the panel turns as the X4's does (see the top
  // of this file).
  core::PanelTurn ReadingTurn() const noexcept override { return core::PanelTurn::kClockwise; }
  std::uint32_t Levels() const noexcept override { return 4; }
  // Every refresh copies the new image into the old (see the top of this file).
  PlaneKeeping PlanesKept() const noexcept override { return PlaneKeeping::kCopying; }

  [[nodiscard]] bool Start() noexcept override {
    if (!kEegoreadA4Board.Found()) {
      return false;  // On another board these pins serve other purposes.
    }
    const std::uint32_t began = BN_TRACE_NOW();
    std::uint32_t busyCycles = 0;
    failed_ = false;
    started_ = SetUp(busyCycles);
    // The count is 1 if the controller became ready after its reset: its set-up
    // has no other step that keeps it busy.
    BN_TRACE_TOP_SPAN_SINCE(kSpanPanelStart, began, busyCycles);
    return started_;
  }

  [[nodiscard]] bool WriteRows(DisplayPlane plane, std::uint16_t firstRow,
                               std::span<const std::uint8_t> rows) noexcept override {
    const std::size_t rowBytes = kSize.RowBytes();
    // The controller accepts nothing while it is busy: anything sent then is
    // lost silently.
    if (!started_ || Busy() || rows.empty() || rows.size() % rowBytes != 0 ||
        firstRow + (rows.size() / rowBytes) > kSize.height) {
      return false;
    }
    BN_TRACE_SCOPE_ARG(kSpanPanelWrite, static_cast<std::uint32_t>(rows.size()));
    return SendWindow(plane,
                      {.firstRow = firstRow,
                       .rows = static_cast<std::uint16_t>(rows.size() / rowBytes),
                       .firstByte = 0,
                       .bytes = static_cast<std::uint16_t>(rowBytes)},
                      rows);
  }

  [[nodiscard]] bool WriteWindow(DisplayPlane plane, DisplayWindow window,
                                 std::span<const std::uint8_t> data) noexcept override {
    if (!started_ || Busy() || !window.Fits(kSize, data.size())) {
      return false;
    }
    BN_TRACE_SCOPE_ARG(kSpanPanelWindow, static_cast<std::uint32_t>(data.size()));
    return SendWindow(plane, window, data);
  }

  // This driver does not read back the controller's memory.
  [[nodiscard]] bool ReadRows(DisplayPlane /*plane*/, std::uint16_t /*firstRow*/,
                              std::span<std::uint8_t> /*rows*/) noexcept override {
    return false;
  }

  [[nodiscard]] bool StartRefresh(core::RefreshMode mode, AfterRefresh after) noexcept override {
    switch (mode) {
      case core::RefreshMode::kFull:
        return StartChain(kCleanBank, kSpanRefreshFull, after);
      case core::RefreshMode::kHalf:
        return StartChain(kFlashBank, kSpanRefreshHalf, after);
      case core::RefreshMode::kFast:
        return StartChain(kFastBank, kSpanRefreshFast, after);
    }
    return false;
  }

  [[nodiscard]] bool StartGrayRefresh(AfterRefresh after) noexcept override {
    return StartChain(kGrayBank, kSpanRefreshGray, after);
  }

  bool Busy() noexcept override {
    // The handler is reporting an end, or an end is still expected and not
    // overdue.
    if (watch_.Pending(esp_timer_get_time())) {
      return true;
    }
    if (gpio_get_level(kPinBusy) == 0) {
      return true;
    }
    // The last spell is over: send the chain's next step, if there is one.
    NoteSpellOver();
    if (next_ >= length_) {
      return false;
    }
    failed_ = !SendNextStep();
    return !failed_;
  }

  bool Failed() const noexcept override { return failed_; }

  [[nodiscard]] bool PowerOff() noexcept override {
    if (!started_ || Busy()) {
      return false;
    }
    if (!voltagesOn_) {
      return true;
    }
    ClearChain();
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
    if (voltagesOn_ && !SwitchOffAndWait(kMaxPowerUs)) {
      return false;
    }
    // Deep sleep, which leaves the picture on the panel. Only a reset wakes the
    // controller.
    if (!Command(kCmdDeepSleep, kDeepSleepCheck)) {
      return false;
    }
    Forget();
    return true;
  }

  void Stop() noexcept override {
    // Only a controller that Start() has set up: a pulse would wake one that is
    // asleep.
    if (!started_) {
      return;
    }
    StopExpecting();
    SwitchOffBeforeReset();
    gpio_set_level(kPinReset, 0);
    SleepAtLeastMs(kResetMs);
    gpio_set_level(kPinReset, 1);
    Forget();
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
    core::SpanId span;  // The trace's name for the spell.
    std::uint32_t argument;
  };

  void ClearChain() noexcept {
    length_ = 0;
    next_ = 0;
  }

  void Add(const Spell& spell) noexcept {
    if (length_ < chain_.size()) {
      chain_[length_++] = spell;
    }
  }

  // Records that the controller is asleep or has been reset.
  void Forget() noexcept {
    ClearChain();
    started_ = false;
    voltagesOn_ = false;
    switchingOff_ = false;
  }

  // Records that the controller has finished its last command. Only then are
  // voltages off that it was told to switch off.
  void NoteSpellOver() noexcept {
    if (switchingOff_) {
      switchingOff_ = false;
      voltagesOn_ = false;
    }
  }

  // Switches the voltages off, if they may be on, before the controller is
  // reset: nothing has shown what a reset does to them, and FreeInk's driver
  // switches them off before every reset. A controller at work accepts no
  // command, so this waits for it to finish first. One that never finishes is
  // reset as it is, because only a reset can still stop it.
  void SwitchOffBeforeReset() noexcept {
    std::int64_t mostUs = kMostFinishingUs;
    for (int tried = 0; voltagesOn_ && tried < kSwitchOffTries && AwaitBusyHigh(mostUs); ++tried) {
      NoteSpellOver();
      if (voltagesOn_) {
        (void)SwitchOffAndWait(kMostStoppingUs);
      }
      mostUs = kMostStoppingUs;
    }
  }

  // Starts a refresh with `bank`: the voltages on first if they are off, and off
  // after it if requested.
  bool StartChain(const Bank& bank, core::SpanId span, AfterRefresh after) noexcept {
    if (!started_ || Busy()) {
      return false;
    }
    const bool powerOff = after == AfterRefresh::kPowerOff;
    ClearChain();
    if (!voltagesOn_) {
      Add({.step = Step::kPowerOn, .bank = nullptr, .span = kSpanPanelPowerOn, .argument = 0});
    }
    Add({.step = Step::kRefresh, .bank = &bank, .span = span, .argument = powerOff ? 1U : 0U});
    if (powerOff) {
      Add({.step = Step::kPowerOff, .bank = nullptr, .span = kSpanPanelPowerOff, .argument = 0});
    }
    return SendNextStep();
  }

  // Sends the chain's next step, while the controller is at rest. If the step
  // could not be sent, abandons the rest of the chain.
  bool SendNextStep() noexcept {
    if (next_ >= length_) {
      return false;
    }
    const Spell spell = chain_[next_++];
    bool sent = true;
    std::uint8_t command = kCmdRefresh;
    std::int64_t maxUs = kMaxPowerUs;
    switch (spell.step) {
      case Step::kPowerOn:
        command = kCmdPowerOn;
        // From here on they may be on, even if the driver never sees the
        // controller begin.
        voltagesOn_ = true;
        break;
      case Step::kRefresh:
        sent = spell.bank != nullptr && SendBank(*spell.bank);
        maxUs = kMaxRefreshUs;
        break;
      case Step::kPowerOff:
        command = kCmdPowerOff;
        break;
    }
    if (!sent || !BeginSpell(command, spell.span, spell.argument, maxUs)) {
      ClearChain();
      return false;
    }
    switchingOff_ = spell.step == Step::kPowerOff;
    return true;
  }

  // Sends a refresh's waveform.
  bool SendBank(const Bank& bank) noexcept {
    if (!Command(kCmdVcomDataInterval, bank.interval)) {
      return false;
    }
    const std::array<const eegoreada4::Table*, 5> tables = {bank.common, bank.whiteToWhite, bank.blackToWhite,
                                                            bank.whiteToBlack, bank.blackToBlack};
    for (std::size_t i = 0; i < tables.size(); ++i) {
      if (!SendCommand(static_cast<std::uint8_t>(kCmdFirstTable + i)) || !SendData(*tables[i])) {
        return false;
      }
    }
    return true;
  }

  // Sets up the bus and the panel's pins, once.
  bool Attach() noexcept {
    if (attached_) {
      return true;
    }
    if (!busUp_) {
      spi_bus_config_t bus = {};
      bus.mosi_io_num = kPinDataOut;
      bus.miso_io_num = -1;
      bus.sclk_io_num = kPinClock;
      bus.quadwp_io_num = -1;
      bus.quadhd_io_num = -1;
      bus.max_transfer_sz = static_cast<int>(kBufferBytes);
      if (spi_bus_initialize(kHost, &bus, SPI_DMA_CH_AUTO) != ESP_OK) {
        return false;
      }
      busUp_ = true;
    }
    if (device_ == nullptr) {
      spi_device_interface_config_t config = {};
      config.clock_speed_hz = kClockHz;
      config.mode = 0;
      // The driver sets the select line by hand: it must stay low across the
      // several transfers that make up one run of pixel data.
      config.spics_io_num = -1;
      config.queue_size = 1;
      if (spi_bus_add_device(kHost, &config, &device_) != ESP_OK) {
        return false;
      }
    }

    gpio_set_level(kPinSelect, 1);
    gpio_set_level(kPinDataNotCommand, 1);
    gpio_set_level(kPinReset, 1);
    gpio_config_t outputs = {};
    outputs.pin_bit_mask = Bit(kPinSelect) | Bit(kPinDataNotCommand) | Bit(kPinReset);
    outputs.mode = GPIO_MODE_OUTPUT;
    gpio_config(&outputs);
    // The controller has power and is still listening while the chip sleeps
    // lightly, so none of its lines may float.
    for (const gpio_num_t pin : {kPinClock, kPinDataOut, kPinSelect, kPinDataNotCommand, kPinReset}) {
      KeepPinThroughSleep(pin);
    }

    // The interrupt fires when BUSY rises: the controller has finished.
    gpio_config_t busy = {};
    busy.pin_bit_mask = Bit(kPinBusy);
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
    // A run that crashed may have ended in a refresh, and the controller has
    // kept its voltages on since: it does not restart with the processor.
    const core::StartCause cause = WhyStarted();
    voltagesOn_ = cause == core::StartCause::kCrash || cause == core::StartCause::kWatchdog;
    return true;
  }

  // Resets the controller and configures it for this panel, leaving both
  // planes white. `busyCycles` counts the steps that the panel was observed to
  // perform.
  bool SetUp(std::uint32_t& busyCycles) noexcept {
    if (!Attach()) {
      return false;
    }
    // Pulse the reset line. The pulse wakes the controller from deep sleep and
    // stops whatever it was doing, once its voltages are off.
    StopExpecting();
    SwitchOffBeforeReset();
    Forget();
    gpio_set_level(kPinReset, 1);
    SleepAtLeastMs(20);
    gpio_set_level(kPinReset, 0);
    SleepAtLeastMs(kResetMs);
    gpio_set_level(kPinReset, 1);
    // FreeInk's pause after a reset, and then any further time the controller
    // needs to become ready.
    SleepAtLeastMs(100);
    if (!AwaitBusyHigh(1'000'000)) {
      return false;
    }
    busyCycles += 1;

    // The maker's set-up, as FreeInk sends it.
    bool sent =
        Command(kCmdPanelSetting, std::uint8_t{0x3F}, std::uint8_t{0x4A}) &&
        Command(kCmdPowerOffSequence, std::uint8_t{0x20}) &&
        Command(kCmdPowerSetting, std::uint8_t{0x03}, std::uint8_t{0x00}, std::uint8_t{0x72}, std::uint8_t{0x72}) &&
        Command(kCmdBoosterSoftStart, std::uint8_t{0x25}, std::uint8_t{0x25}, std::uint8_t{0x3C}) &&
        Command(kCmdVcomDc, kVcom) && Command(kCmdPll, std::uint8_t{0x0F}) &&
        Command(kCmdResolution, HighByte(kSize.width), LowByte(kSize.width), HighByte(kMemoryRows),
                LowByte(kMemoryRows)) &&
        Command(kCmdGateSourceStart, std::uint8_t{0x00}, std::uint8_t{0x00}, std::uint8_t{0x00}, std::uint8_t{0x00}) &&
        Command(kCmdLevelSelection, std::uint8_t{0x02});
    // Fill both planes with white, including the rows that the glass does not
    // have. The controller has no command that fills a plane by itself.
    constexpr std::uint8_t kAllWhite = 0xFF;
    for (const std::uint8_t write : {kCmdWriteOldPlane, kCmdWriteNewPlane}) {
      sent = sent && SendCommand(write) && SendFill(kAllWhite, kSize.RowBytes() * kMemoryRows);
    }
    return sent && AwaitBusyHigh(kMaxSettleUs);
  }

  // Writes `data`, the window's rows in order, into a plane, through the
  // controller's partial window.
  bool SendWindow(DisplayPlane plane, DisplayWindow window, std::span<const std::uint8_t> data) noexcept {
    // The rows are reversed (see the top of this file): the window's last row is
    // the controller's first, and is sent first.
    const auto lastRow = static_cast<std::uint16_t>(window.firstRow + window.rows - 1);
    const auto firstGate = static_cast<std::uint16_t>(kSize.height - 1 - lastRow);
    const auto lastGate = static_cast<std::uint16_t>(kSize.height - 1 - window.firstRow);
    const auto firstColumn = static_cast<std::uint16_t>(window.firstByte * 8);
    const auto lastColumn = static_cast<std::uint16_t>(((window.firstByte + window.bytes) * 8) - 1);
    // The window's last byte, as FreeInk sends it. It affects a refresh made
    // inside the window, which this driver never makes.
    constexpr std::uint8_t kWindowScan = 0x01;
    // The bus is the panel's alone. Holding it for the whole window saves the SPI
    // driver from taking it for each transfer.
    if (spi_device_acquire_bus(device_, portMAX_DELAY) != ESP_OK) {
      return false;
    }
    const bool sent = Command(kCmdPartialIn) &&
                      Command(kCmdPartialWindow, HighByte(firstColumn), LowByte(firstColumn), HighByte(lastColumn),
                              LowByte(lastColumn), HighByte(firstGate), LowByte(firstGate), HighByte(lastGate),
                              LowByte(lastGate), kWindowScan) &&
                      SendCommand(plane == DisplayPlane::kOld ? kCmdWriteOldPlane : kCmdWriteNewPlane) &&
                      SendRowsReversed(data, window.bytes);
    // Leave the window whatever happened, so that the next refresh covers the
    // whole panel.
    const bool out = Command(kCmdPartialOut);
    spi_device_release_bus(device_);
    // The X3's controller can turn busy after a window by itself, and then loses
    // the next write. So this driver too waits for BUSY to be high.
    return sent && out && AwaitBusyHigh(kMaxSettleUs);
  }

  // A command and its parameter bytes.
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

  // Sends a command's parameters or a table, as data.
  bool SendData(std::span<const std::uint8_t> data) noexcept {
    return SendRun(data.size(), kBufferBytes, [data](std::size_t at, std::span<std::uint8_t> piece) noexcept {
      std::memcpy(piece.data(), data.data() + at, piece.size());
    });
  }

  // Sends `count` bytes of `value`, as data.
  bool SendFill(std::uint8_t value, std::size_t count) noexcept {
    return SendRun(count, kBufferBytes, [value](std::size_t /*at*/, std::span<std::uint8_t> piece) noexcept {
      std::fill(piece.begin(), piece.end(), value);
    });
  }

  // Sends `data`, rows of `rowBytes` bytes each, as data, the last row first.
  bool SendRowsReversed(std::span<const std::uint8_t> data, std::size_t rowBytes) noexcept {
    const std::size_t wholeRows = kBufferBytes - (kBufferBytes % rowBytes);
    return SendRun(data.size(), wholeRows, [data, rowBytes](std::size_t at, std::span<std::uint8_t> piece) noexcept {
      for (std::size_t done = 0; done < piece.size(); done += rowBytes) {
        std::memcpy(piece.data() + done, data.data() + (data.size() - at - done - rowBytes), rowBytes);
      }
    });
  }

  // Sends `count` bytes as one run of data, with the select line low throughout.
  // The run goes through the buffer, which DMA can reach, as a picture's rows in
  // PSRAM cannot be sent without one: `fill` makes each piece of it there, at
  // most `most` bytes from the byte at `at` of the run.
  template <typename Fill>
  bool SendRun(std::size_t count, std::size_t most, Fill fill) noexcept {
    gpio_set_level(kPinDataNotCommand, 1);
    gpio_set_level(kPinSelect, 0);
    bool sent = true;
    for (std::size_t at = 0; sent && at < count;) {
      const std::size_t piece = std::min(count - at, most);
      fill(at, std::span(buffer_).first(piece));
      sent = Transmit(piece);
      at += piece;
    }
    gpio_set_level(kPinSelect, 1);
    return sent;
  }

  // Sends the buffer's first `count` bytes: the whole words by DMA, and any
  // remaining bytes in a separate transaction. For a length that is not whole
  // words, the SPI driver would allocate a buffer of its own from the heap.
  bool Transmit(std::size_t count) noexcept {
    const std::size_t whole = count - (count % 4);
    if (whole > 0) {
      spi_transaction_t transaction = {};
      transaction.flags = SPI_TRANS_DMA_BUFFER_ALIGN_MANUAL;
      transaction.tx_buffer = buffer_.data();
      transaction.length = whole * 8;
      if (spi_device_polling_transmit(device_, &transaction) != ESP_OK) {
        return false;
      }
    }
    if (whole < count) {
      spi_transaction_t transaction = {};
      transaction.flags = SPI_TRANS_USE_TXDATA;
      std::memcpy(transaction.tx_data, buffer_.data() + whole, count - whole);
      transaction.length = (count - whole) * 8;
      if (spi_device_polling_transmit(device_, &transaction) != ESP_OK) {
        return false;
      }
    }
    return true;
  }

  bool SwitchOffAndWait(std::int64_t maxUs) noexcept {
    if (!BeginSpell(kCmdPowerOff, kSpanPanelPowerOff, 0, maxUs)) {
      return false;
    }
    // The controller may already have finished before we armed the watch.
    const bool finished =
        gpio_get_level(kPinBusy) != 0 || xSemaphoreTake(idle_, pdMS_TO_TICKS(maxUs / 1000) + 1) == pdTRUE;
    StopExpecting();
    if (!finished || gpio_get_level(kPinBusy) == 0) {
      return false;
    }
    voltagesOn_ = false;
    return true;
  }

  // Sends a command that makes the controller busy, and has the interrupt record
  // `span`, from now until BUSY rises at the end. The watch gives up on the spell
  // after `maxUs`. Returns false if the command failed or BUSY never fell.
  bool BeginSpell(std::uint8_t command, core::SpanId span, std::uint32_t argument, std::int64_t maxUs) noexcept {
    // A handler that is still reporting the last spell has the semaphore to
    // give. Once the handler has finished, this code discards its signal, so
    // that the signal does not count as this spell's.
    watch_.Clear();
    xSemaphoreTake(idle_, 0);
    const BusySpell spell = {.span = span,
                             .argument = argument,
                             .sinceTrace = BN_TRACE_NOW(),
                             .sinceUs = esp_timer_get_time(),
                             .maxUs = maxUs};
    if (!Command(command)) {
      return false;
    }
    return eegoreada4::WatchBusy(
        watch_, spell, [](std::uint32_t us) { esp_rom_delay_us(us); }, [] { return gpio_get_level(kPinBusy) == 0; },
        [] { return esp_timer_get_time(); });
  }

  // Stops waiting for the end of a spell, if the handler has not already taken
  // it. Returns true if the end was still pending.
  bool StopExpecting() noexcept { return watch_.StopExpecting(); }

  static void OnBusyRose(void* context) noexcept { static_cast<EegoreadA4Display*>(context)->HandleBusyRose(); }

  // Runs in the interrupt handler when the controller has finished
  // (esp32/busy_end.h).
  void HandleBusyRose() noexcept { ReportBusyEndFromIsr(watch_, idle_); }

  spi_device_handle_t device_ = nullptr;
  SemaphoreHandle_t idle_ = nullptr;  // Given by the interrupt when BUSY rises.
  StaticSemaphore_t idleStorage_ = {};
  bool busUp_ = false;
  bool attached_ = false;
  bool started_ = false;
  bool failed_ = false;
  // The panel's drive voltages may be up: from just before the driver sends the
  // command that switches them on until the controller has finished switching
  // them off, or has been reset.
  bool voltagesOn_ = false;
  // The controller is switching them off (NoteSpellOver()).
  bool switchingOff_ = false;

  // The steps of the refresh in progress, with the next one to send at `next_`:
  // at most the voltages on, the refresh and the voltages off.
  std::array<Spell, 3> chain_{};
  std::size_t length_ = 0;
  std::size_t next_ = 0;

  // Shared with the interrupt handler, which may run on a different core from
  // the task: which side owns a spell of BUSY, and what the spell is
  // (hw/busy_watch.h).
  BusyWatch watch_;

  // The buffer for data sent by DMA: eight whole rows.
  static constexpr std::size_t kBufferBytes = 8 * kSize.RowBytes();
  alignas(4) std::array<std::uint8_t, kBufferBytes> buffer_{};
};

}  // namespace

PlaneController& EegoreadA4Panel() noexcept {
  static EegoreadA4Display instance;
  return instance;
}

}  // namespace bn::hw

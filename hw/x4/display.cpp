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
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <utility>

#include "core/trace.h"
#include "esp32/busy_end.h"
#include "esp32/loop.h"
#include "hw/busy_watch.h"
#include "hw/plane_controller.h"
#include "hw/platform.h"
#include "hw/trace_ids.h"
#include "xteink/board.h"
#include "xteink/panels.h"
#include "xteink/spi_bus.h"

// The Xteink X4's panel: 800 x 480 pixels, black and white, with two grays
// between them after a gray pass, driven by an SSD1677 controller over SPI.
//
// The controller keeps two images of the screen in its own memory. This
// driver writes rows of pixels into either, commands the controller to refresh
// the panel from them, and watches the controller's BUSY line to know when
// it has finished. The driver holds no copy of the screen itself.
//
// The panel's maker has set the controller to swap the roles of its two
// memories after every fast refresh ("RAM ping-pong" in its datasheet).
// Testing found that switching the drive voltages off returns them to their
// original roles after fast refreshes alone, but leaves them in another
// arrangement when a half or full refresh was among them
// (hw/plane_controller.h). The driver passes this behavior on unchanged, and
// core/display.h describes what it means for the code that drives the panel.
// The commands to write and read a plane select it by role, so nothing here
// needs to know which memory is which.
//
// The command numbers and their meanings are the controller's own. The
// values sent while setting up the panel, the order of the steps, and the
// waveform of the gray pass follow the OpenX4 community SDK (see
// THIRD_PARTY.md), which worked them out for this panel.

namespace bn::hw {

namespace {

constexpr gpio_num_t kPinSelect = kPinPanelSelect;
constexpr gpio_num_t kPinDataNotCommand = GPIO_NUM_4;
constexpr gpio_num_t kPinReset = GPIO_NUM_5;
constexpr gpio_num_t kPinBusy = GPIO_NUM_6;  // High while the controller is working.

constexpr core::DisplaySize kSize{.width = 800, .height = 480};
constexpr int kClockHz = 40'000'000;
// The controller sends far more slowly than it receives: 2.5 MHz at most.
constexpr int kReadClockHz = 1'000'000;

// The longest that starting the panel waits for each of its three steps: a
// soft reset, and filling each plane with white. Measured on an X4, the whole
// start takes 66 ms, 42 of them in the reset pulse. A start whose controller
// stays busy gives up after a second, and one whose steps all finish takes
// three seconds at the most, so that a start never keeps a turn of the loop
// past the watchdog's five (app/firmware/main/app_main.cpp).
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

// What an activation does, as bits of "update control 2". The controller
// carries out the steps that are set, in this order. (Plain unsigned, so
// that combining them stays unsigned arithmetic.)
constexpr unsigned kStepClockOn = 0x80;
constexpr unsigned kStepAnalogOn = 0x40;  // The panel's drive voltages.
constexpr unsigned kStepLoadTemperature = 0x20;
constexpr unsigned kStepLoadWaveform = 0x10;
constexpr unsigned kStepDifferential = 0x08;  // Refresh by comparing the two planes.
constexpr unsigned kStepRefresh = 0x04;
constexpr unsigned kStepAnalogOff = 0x02;
constexpr unsigned kStepClockOff = 0x01;

// "Update control 1": treat the old-image plane as blank.
constexpr std::uint8_t kIgnoreOldPlane = 0x40;
constexpr std::uint8_t kUseBothPlanes = 0x00;

// The temperature written before a half refresh, in degrees: telling the
// controller the panel is hot makes it pick its shortest waveform.
constexpr std::uint8_t kHotTemperature = 0x5A;

// The waveform of the gray pass, which the driver sends to the controller in
// place of the panel's own (command 32h), and the drive voltages it runs
// at. The values are the OpenX4 community SDK's own gray table for the X4
// (see THIRD_PARTY.md).
//
// A pixel's two bits, one in each plane, select one of the first four
// groups of ten bytes; the old-image plane's bit is the high one. Each byte
// holds four phases of two bits, and each phase selects the voltage that
// drives the pixel (00 none, 01 toward black, 10 toward white). The groups
// of five after them hold the number of frames each phase lasts. So a
// pixel marked in neither plane is not driven; a pixel marked in the old
// plane alone (10) is driven toward white the longest, to a light gray; and
// a pixel marked in both (11) is driven for less time, to a dark gray.
// Twelve frames in all.
constexpr std::array<std::uint8_t, 105> kGrayWaveform = {
    // The voltage for each phase: neither plane marked; the new plane alone
    // (not used by the gray pass); the old plane alone; both; and the
    // common electrode.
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
    // How long each phase lasts, ten groups of four phases and a repeat
    // count: the first three groups use one frame per phase.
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
constexpr std::uint8_t kGrayGateVoltage = 0x17;
constexpr std::array<std::uint8_t, 3> kGraySourceVoltages = {0x41, 0xA8, 0x32};  // VSH1, VSH2, VSL.
constexpr std::uint8_t kGrayVcom = 0x30;

// If the panel has not reported back after this long, it never will.
constexpr std::int64_t kMaxBusyUs = std::int64_t{hw::kLongestBusyUs};

constexpr std::uint8_t LowByte(std::uint16_t value) noexcept { return static_cast<std::uint8_t>(value); }
constexpr std::uint8_t HighByte(std::uint16_t value) noexcept { return static_cast<std::uint8_t>(value >> 8U); }

// Sleeps for at least `milliseconds`, letting other tasks run meanwhile. A
// delay of n ticks ends at the n-th tick from now, which may be only
// slightly more than n - 1 tick periods away; hence the extra tick.
void SleepAtLeastMs(std::uint32_t milliseconds) noexcept { vTaskDelay((milliseconds / portTICK_PERIOD_MS) + 1); }

class X4Display final : public hw::PlaneController {
 public:
  core::DisplaySize Size() const noexcept override { return kSize; }
  // The panel's rows run across the device, turned a quarter-turn
  // counterclockwise from the way a book is read on it.
  core::PanelTurn ReadingTurn() const noexcept override { return core::PanelTurn::kClockwise; }
  std::uint32_t Levels() const noexcept override { return 4; }
  // The panel's maker has set the controller to swap its memories after a
  // fast refresh, and where switching the voltages off leaves them is not
  // always known (see the top of this file).
  hw::PlaneKeeping PlanesKept() const noexcept override { return hw::PlaneKeeping::kSwapping; }

  [[nodiscard]] bool Start() noexcept override {
    // In an X3 these pins reach a controller of another kind, which would
    // interpret this driver's commands differently, so leave it alone. Hold
    // its select line, the same pin, high, so that the controller ignores
    // what the firmware sends to the card over the same wires.
    const Board board = FindBoard();
    if (board != Board::kX4) {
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
    // The count records how many of the three set-up steps the panel was
    // observed working on: fewer than three means that its BUSY line was
    // not seen to change.
    BN_TRACE_TOP_SPAN_SINCE(kSpanPanelStart, began, busyCycles);
    return started_;
  }

  [[nodiscard]] bool WriteRows(hw::DisplayPlane plane, std::uint16_t firstRow,
                               std::span<const std::uint8_t> rows) noexcept override {
    const std::size_t rowBytes = kSize.RowBytes();
    // The controller accepts nothing while it is busy: anything sent then
    // is lost silently.
    if (!started_ || Busy() || rows.empty() || rows.size() % rowBytes != 0 ||
        firstRow + (rows.size() / rowBytes) > kSize.height) {
      return false;
    }
    BN_TRACE_SCOPE_ARG(kSpanPanelWrite, static_cast<std::uint32_t>(rows.size()));
    if (spi_device_acquire_bus(device_, portMAX_DELAY) != ESP_OK) {
      return false;
    }
    const bool sent = SetRows(firstRow, static_cast<std::uint16_t>(rows.size() / rowBytes)) &&
                      SendCommand(plane == hw::DisplayPlane::kNew ? kCmdWriteNewPlane : kCmdWriteOldPlane) &&
                      SendData(rows);
    spi_device_release_bus(device_);
    return sent;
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
    const bool sent = SetWindow(window) &&
                      SendCommand(plane == hw::DisplayPlane::kNew ? kCmdWriteNewPlane : kCmdWriteOldPlane) &&
                      SendData(data);
    spi_device_release_bus(device_);
    return sent;
  }

  [[nodiscard]] bool ReadRows(hw::DisplayPlane plane, std::uint16_t firstRow,
                              std::span<std::uint8_t> rows) noexcept override {
    const std::size_t rowBytes = kSize.RowBytes();
    if (!started_ || Busy() || rows.empty() || rows.size() % rowBytes != 0 ||
        firstRow + (rows.size() / rowBytes) > kSize.height || !AttachReader()) {
      return false;
    }
    BN_TRACE_SCOPE_ARG(kSpanPanelRead, static_cast<std::uint32_t>(rows.size()));
    if (spi_device_acquire_bus(reader_, portMAX_DELAY) != ESP_OK) {
      return false;
    }
    // Everything goes at the reading rate until the code releases the bus.
    active_ = reader_;
    if (!selfReported_) {
      selfReported_ = true;
      ReportSelf();
    }
    // Select the same rows, in the same order, as a write to them would. The
    // first byte that the controller sends back is meaningless.
    const bool read = SetRows(firstRow, static_cast<std::uint16_t>(rows.size() / rowBytes)) &&
                      Command(kCmdPlaneToRead, static_cast<std::uint8_t>(plane == hw::DisplayPlane::kNew ? 0 : 1)) &&
                      Receive(kCmdReadPlane, 1, rows);
    active_ = device_;
    spi_device_release_bus(reader_);
    return read;
  }

  [[nodiscard]] bool StartRefresh(core::RefreshMode mode, hw::AfterRefresh after) noexcept override {
    if (!started_ || Busy()) {
      return false;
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
    const bool powerOff = after == hw::AfterRefresh::kPowerOff;
    if (powerOff) {
      steps |= kStepAnalogOff | kStepClockOff;
    }

    if (spi_device_acquire_bus(device_, portMAX_DELAY) != ESP_OK) {
      return false;
    }
    bool sent = Command(kCmdUpdateControl1, mode == core::RefreshMode::kFast ? kUseBothPlanes : kIgnoreOldPlane);
    if (mode == core::RefreshMode::kHalf) {
      sent = sent && Command(kCmdWriteTemperature, kHotTemperature);
    }
    sent = sent && Command(kCmdUpdateControl2, static_cast<std::uint8_t>(steps));
    if (sent) {
      ExpectBusy(span, powerOff ? 1 : 0);
      sent = Command(kCmdActivate);
      if (!sent) {
        StopExpecting();
      }
    }
    spi_device_release_bus(device_);
    if (sent) {
      analogOn_ = !powerOff;
    }
    return sent;
  }

  [[nodiscard]] bool StartGrayRefresh(hw::AfterRefresh after) noexcept override {
    if (!started_ || Busy()) {
      return false;
    }
    // The controller compares both planes using the waveform sent here, and
    // does not load the panel's own. The next full or half refresh loads the
    // panel's waveform again.
    unsigned steps = kStepDifferential | kStepRefresh;
    if (!analogOn_) {
      steps |= kStepClockOn | kStepAnalogOn;
    }
    const bool powerOff = after == hw::AfterRefresh::kPowerOff;
    if (powerOff) {
      steps |= kStepAnalogOff | kStepClockOff;
    }
    if (spi_device_acquire_bus(device_, portMAX_DELAY) != ESP_OK) {
      return false;
    }
    bool sent = SendCommand(kCmdWriteWaveform) && SendData(kGrayWaveform) &&
                Command(kCmdGateVoltage, kGrayGateVoltage) &&
                Command(kCmdSourceVoltage, kGraySourceVoltages[0], kGraySourceVoltages[1], kGraySourceVoltages[2]) &&
                Command(kCmdWriteVcom, kGrayVcom) && Command(kCmdUpdateControl1, kUseBothPlanes) &&
                Command(kCmdUpdateControl2, static_cast<std::uint8_t>(steps));
    if (sent) {
      ExpectBusy(kSpanRefreshGray, powerOff ? 1 : 0);
      sent = Command(kCmdActivate);
      if (!sent) {
        StopExpecting();
      }
    }
    spi_device_release_bus(device_);
    if (sent) {
      analogOn_ = !powerOff;
    }
    return sent;
  }

  bool Busy() noexcept override {
    // The handler is reporting an end, or an end is still expected and not
    // overdue.
    if (watch_.Pending(esp_timer_get_time())) {
      return true;
    }
    return gpio_get_level(kPinBusy) != 0;
  }

  [[nodiscard]] bool PowerOff() noexcept override {
    if (!started_ || Busy()) {
      return false;
    }
    if (!analogOn_) {
      return true;
    }
    if (spi_device_acquire_bus(device_, portMAX_DELAY) != ESP_OK) {
      return false;
    }
    const bool sent = SendPowerOff();
    spi_device_release_bus(device_);
    return sent;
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
    if (analogOn_ && SendPowerOff()) {
      WaitUntilIdle(2000);
    }
    // Deep sleep, keeping the planes. Only a reset wakes the controller.
    Command(kCmdDeepSleep, std::uint8_t{0x01});
    spi_device_release_bus(device_);
    started_ = false;
    analogOn_ = false;
    return true;
  }

  void Stop() noexcept override {
    // Only a controller that Start() has set up: in an X3 these pins reach
    // a controller of another kind, and a pulse would wake a controller
    // that is asleep.
    if (!started_) {
      return;
    }
    // The same pulse as Start() sends, which returns the controller to its
    // state at power-on and so ends a refresh. The controller's datasheet
    // does not say what a reset does to the drive voltages; this driver
    // takes them to be off after one, here as in Start().
    StopExpecting();
    gpio_set_level(kPinReset, 0);
    esp_rom_delay_us(2000);
    gpio_set_level(kPinReset, 1);
    started_ = false;
    analogOn_ = false;
  }

 private:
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
    // The driver sets the select line by hand: it must stay low across the
    // several transfers that make up one run of pixel data.
    config.spics_io_num = -1;
    config.queue_size = 1;
    if (spi_bus_add_device(kSharedSpiHost, &config, &device_) != ESP_OK) {
      return false;
    }
    active_ = device_;

    gpio_set_level(kPinSelect, 1);
    gpio_set_level(kPinDataNotCommand, 1);
    gpio_set_level(kPinReset, 1);
    gpio_config_t outputs = {};
    outputs.pin_bit_mask = (1ULL << unsigned{std::to_underlying(kPinSelect)}) |
                           (1ULL << unsigned{std::to_underlying(kPinDataNotCommand)}) |
                           (1ULL << unsigned{std::to_underlying(kPinReset)});
    outputs.mode = GPIO_MODE_OUTPUT;
    gpio_config(&outputs);
    // These keep the panel's controller as it is, including while the chip
    // sleeps: if its reset line were released, the controller could reset.
    KeepPinThroughSleep(kPinSelect);
    KeepPinThroughSleep(kPinDataNotCommand);
    KeepPinThroughSleep(kPinReset);

    // The interrupt fires when BUSY falls: the controller has finished.
    gpio_config_t busy = {};
    busy.pin_bit_mask = 1ULL << unsigned{std::to_underlying(kPinBusy)};
    busy.mode = GPIO_MODE_INPUT;
    busy.intr_type = GPIO_INTR_NEGEDGE;
    gpio_config(&busy);
    idle_ = xSemaphoreCreateBinaryStatic(&idleStorage_);
    const esp_err_t service = gpio_install_isr_service(0);
    if (idle_ == nullptr || (service != ESP_OK && service != ESP_ERR_INVALID_STATE) ||
        gpio_isr_handler_add(kPinBusy, &OnBusyFell, this) != ESP_OK) {
      return false;
    }
    attached_ = true;
    return true;
  }

  // A second device on the same wires, for reading back: the controller
  // answers on the wire that carries data to it, one direction at a time,
  // and slowly. The driver sets it up on the first read, so it does not
  // affect a firmware that never reads.
  bool AttachReader() noexcept {
    if (reader_ != nullptr) {
      return true;
    }
    spi_device_interface_config_t config = {};
    config.clock_speed_hz = kReadClockHz;
    config.mode = 0;
    config.spics_io_num = -1;
    config.queue_size = 1;
    config.flags = SPI_DEVICE_HALFDUPLEX | SPI_DEVICE_3WIRE;
    return spi_bus_add_device(kSharedSpiHost, &config, &reader_) == ESP_OK;
  }

  // Records what the controller reports about itself. The reading device
  // must hold the bus.
  void ReportSelf() noexcept {
    std::array<std::uint8_t, 1> status{};
    if (Receive(kCmdReadStatus, 0, status)) {
      BN_TRACE_INSTANT(kInstantPanelStatus, status[0]);
    }
    std::array<std::uint8_t, 12> options{};
    if (Receive(kCmdReadDisplayOptions, 0, options)) {
      for (std::size_t i = 0; i < options.size(); i += 4) {
        BN_TRACE_INSTANT(kInstantPanelOptions, (static_cast<std::uint32_t>(options[i]) << 24U) |
                                                   (static_cast<std::uint32_t>(options[i + 1]) << 16U) |
                                                   (static_cast<std::uint32_t>(options[i + 2]) << 8U) | options[i + 3]);
      }
    }
  }

  // Starts switching the drive voltages off, which the controller does as an
  // activation with only the "off" steps set. The bus must be held.
  bool SendPowerOff() noexcept {
    if (!Command(kCmdUpdateControl1, kIgnoreOldPlane) ||
        !Command(kCmdUpdateControl2, static_cast<std::uint8_t>(kStepAnalogOff | kStepClockOff))) {
      return false;
    }
    ExpectBusy(kSpanPanelPowerOff, 0);
    if (!Command(kCmdActivate)) {
      StopExpecting();
      return false;
    }
    analogOn_ = false;
    return true;
  }

  // Resets the controller and configures it for this panel, leaving both
  // planes white. `busyCycles` counts the steps that the panel was observed
  // to perform.
  bool SetUp(std::uint32_t& busyCycles) noexcept {
    if (!Attach()) {
      return false;
    }
    // Pulse the reset line. The pulse wakes the controller from deep sleep
    // and stops whatever it was doing: the panel may be in the middle of a
    // refresh that began before this processor last restarted.
    StopExpecting();
    gpio_set_level(kPinReset, 1);
    SleepAtLeastMs(20);
    gpio_set_level(kPinReset, 0);
    esp_rom_delay_us(2000);
    gpio_set_level(kPinReset, 1);
    SleepAtLeastMs(20);

    if (spi_device_acquire_bus(device_, portMAX_DELAY) != ESP_OK) {
      return false;
    }
    ExpectBusy(kSpanPanelReset, 0);
    bool sent = Command(kCmdSoftReset) && SetUpStepDone(busyCycles);

    const auto lastRow = static_cast<std::uint16_t>(kSize.height - 1);
    sent = sent &&
           // Use the controller's own temperature sensor.
           Command(kCmdTemperatureSensor, std::uint8_t{0x80}) &&
           // How gently the drive voltages come up: values for this panel.
           Command(kCmdBoosterSoftStart, std::uint8_t{0xAE}, std::uint8_t{0xC7}, std::uint8_t{0xC3}, std::uint8_t{0xC0},
                   std::uint8_t{0x40}) &&
           // The number of rows, and the order they are scanned in.
           Command(kCmdDriverOutputControl, LowByte(lastRow), HighByte(lastRow), std::uint8_t{0x02}) &&
           Command(kCmdBorderWaveform, std::uint8_t{0x01}) && SetRows(0, kSize.height);

    // Fill both planes with white, which the controller can do by itself.
    constexpr std::uint8_t kAllWhite = 0xF7;
    for (const std::uint8_t fill : {kCmdFillPlaneA, kCmdFillPlaneB}) {
      if (sent) {
        ExpectBusy(kSpanPanelClear, 0);
        sent = Command(fill, kAllWhite) && SetUpStepDone(busyCycles);
      }
    }
    StopExpecting();
    spi_device_release_bus(device_);
    return sent;
  }

  // Waits for a step of the set-up to finish, and counts it in `busyCycles` if
  // the panel was seen working on it. Returns false if the controller is still
  // busy after kMostSetUpStepMs: it does not answer, and the set-up gives up
  // rather than wait for each later step as well. A step that BUSY was never
  // seen to start counts as done: it may have ended too soon to be seen.
  bool SetUpStepDone(std::uint32_t& busyCycles) noexcept {
    busyCycles += WaitUntilIdle(kMostSetUpStepMs) ? 1 : 0;
    return gpio_get_level(kPinBusy) == 0;
  }

  // Points the controller at `rowCount` whole rows starting at `firstRow`,
  // so that the pixel data that follows lands there.
  bool SetRows(std::uint16_t firstRow, std::uint16_t rowCount) noexcept {
    return SetWindow({.firstRow = firstRow,
                      .rows = rowCount,
                      .firstByte = 0,
                      .bytes = static_cast<std::uint16_t>(kSize.RowBytes())});
  }

  // Points the controller at a window, so that the pixel data that follows
  // fills it row by row. Its horizontal addresses are in pixels.
  bool SetWindow(hw::DisplayWindow window) noexcept {
    // The panel is mounted with its rows in the opposite order to the
    // controller's memory, so row 0 is the highest address and the address
    // counts down as rows are written.
    const auto first = static_cast<std::uint16_t>(kSize.height - 1 - window.firstRow);
    const auto last = static_cast<std::uint16_t>(first - (window.rows - 1));
    const auto firstColumn = static_cast<std::uint16_t>(window.firstByte * 8);
    const auto lastColumn = static_cast<std::uint16_t>(((window.firstByte + window.bytes) * 8) - 1);
    constexpr std::uint8_t kColumnsUpRowsDown = 0x01;
    return Command(kCmdDataEntryMode, kColumnsUpRowsDown) &&
           Command(kCmdColumnAddressRange, LowByte(firstColumn), HighByte(firstColumn), LowByte(lastColumn),
                   HighByte(lastColumn)) &&
           Command(kCmdRowAddressRange, LowByte(first), HighByte(first), LowByte(last), HighByte(last)) &&
           Command(kCmdColumnAddress, LowByte(firstColumn), HighByte(firstColumn)) &&
           Command(kCmdRowAddress, LowByte(first), HighByte(first));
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
    const esp_err_t result = spi_device_polling_transmit(active_, &transaction);
    gpio_set_level(kPinSelect, 1);
    return result == ESP_OK;
  }

  bool SendData(std::span<const std::uint8_t> data) noexcept {
    gpio_set_level(kPinDataNotCommand, 1);
    gpio_set_level(kPinSelect, 0);
    bool sent = true;
    while (sent && !data.empty()) {
      spi_transaction_t transaction = {};
      std::size_t count = 0;
      if (data.size() <= sizeof(transaction.tx_data)) {
        // A few bytes travel inside the transaction itself.
        count = data.size();
        transaction.flags = SPI_TRANS_USE_TXDATA;
        std::memcpy(transaction.tx_data, data.data(), count);
      } else {
        // More bytes go by DMA, which needs memory it can reach, at an
        // aligned address. Data that qualifies is sent in place. The SPI
        // driver would copy any other data into memory allocated from the
        // heap; to avoid the heap, this code copies it through a small
        // buffer instead.
        const bool direct =
            esp_ptr_dma_capable(data.data()) && (reinterpret_cast<std::uintptr_t>(data.data()) % 4) == 0;
        count = std::min(data.size(), direct ? kSpiMaxTransferBytes : bounce_.size());
        count -= count % 4;  // The leftover bytes go in the next round, inside the transaction.
        if (direct) {
          transaction.tx_buffer = data.data();
        } else {
          std::memcpy(bounce_.data(), data.data(), count);
          transaction.tx_buffer = bounce_.data();
        }
        transaction.flags = SPI_TRANS_DMA_BUFFER_ALIGN_MANUAL;
      }
      transaction.length = count * 8;
      sent = spi_device_polling_transmit(active_, &transaction) == ESP_OK;
      data = data.subspan(count);
    }
    gpio_set_level(kPinSelect, 1);
    return sent;
  }

  // Sends `command` and reads the controller's answer: `skip` meaningless
  // bytes, then enough bytes to fill `out`. The select line stays low from
  // the command to the last byte, which signals the controller to send the
  // answer. The reading device must hold the bus.
  bool Receive(std::uint8_t command, std::size_t skip, std::span<std::uint8_t> out) noexcept {
    spi_transaction_t send = {};
    send.flags = SPI_TRANS_USE_TXDATA;
    send.length = 8;
    send.tx_data[0] = command;
    gpio_set_level(kPinDataNotCommand, 0);
    gpio_set_level(kPinSelect, 0);
    bool received = spi_device_polling_transmit(reader_, &send) == ESP_OK;
    gpio_set_level(kPinDataNotCommand, 1);
    for (; received && skip > 0; --skip) {
      spi_transaction_t discard = {};
      discard.flags = SPI_TRANS_USE_RXDATA;
      discard.rxlength = 8;
      received = spi_device_polling_transmit(reader_, &discard) == ESP_OK;
    }
    while (received && !out.empty()) {
      spi_transaction_t transaction = {};
      std::size_t count = 0;
      if (out.size() <= sizeof(transaction.rx_data)) {
        // A few bytes arrive inside the transaction itself.
        count = out.size();
        transaction.flags = SPI_TRANS_USE_RXDATA;
        transaction.rxlength = count * 8;
        received = spi_device_polling_transmit(reader_, &transaction) == ESP_OK;
        std::memcpy(out.data(), transaction.rx_data, count);
      } else {
        // More bytes come by DMA, through the small buffer, for the reasons
        // given in SendData().
        count = std::min(out.size(), bounce_.size());
        count -= count % 4;
        transaction.rx_buffer = bounce_.data();
        transaction.rxlength = count * 8;
        received = spi_device_polling_transmit(reader_, &transaction) == ESP_OK;
        std::memcpy(out.data(), bounce_.data(), count);
      }
      out = out.subspan(count);
    }
    gpio_set_level(kPinSelect, 1);
    return received;
  }

  // Call just before sending something that makes the controller busy: the
  // interrupt will record `span`, from now until BUSY falls.
  void ExpectBusy(core::SpanId span, std::uint32_t argument) noexcept {
    // A handler that is still reporting the last spell has the semaphore to
    // give. Once the handler has finished, this code discards its signal,
    // so that the signal does not count as this spell's.
    watch_.Clear();
    xSemaphoreTake(idle_, 0);
    watch_.Expect({.span = span,
                   .argument = argument,
                   .sinceTrace = BN_TRACE_NOW(),
                   .sinceUs = esp_timer_get_time(),
                   .maxUs = kMaxBusyUs});
  }

  // Stops waiting for the end of a spell, if the handler has not already
  // taken it. Returns true if the end was still pending.
  bool StopExpecting() noexcept { return watch_.StopExpecting(); }

  // Waits for the work that ExpectBusy() announced to finish; used for the
  // short pauses of setting up and powering off. Returns true if the
  // controller went busy and finished, false if it never went busy or did
  // not finish in time.
  bool WaitUntilIdle(std::uint32_t timeoutMs) noexcept {
    // BUSY rises within microseconds of the command; allow it 2 ms.
    for (int i = 0; i < 20 && watch_.Now() == BusyWatch::State::kExpecting && gpio_get_level(kPinBusy) == 0; ++i) {
      esp_rom_delay_us(100);
    }
    if (gpio_get_level(kPinBusy) == 0) {
      // Either the spell has already come and gone, and the interrupt has
      // taken its end, or it never came.
      return !StopExpecting();
    }
    const bool finished = xSemaphoreTake(idle_, pdMS_TO_TICKS(timeoutMs) + 1) == pdTRUE;
    StopExpecting();
    return finished;
  }

  static void OnBusyFell(void* context) noexcept { static_cast<X4Display*>(context)->HandleBusyFell(); }

  // Runs in the interrupt handler when the controller has finished
  // (esp32/busy_end.h).
  void HandleBusyFell() noexcept { ReportBusyEndFromIsr(watch_, idle_); }

  spi_device_handle_t device_ = nullptr;
  spi_device_handle_t reader_ = nullptr;  // For reading back: see AttachReader().
  spi_device_handle_t active_ = nullptr;  // The device that commands and data currently go through.
  bool selfReported_ = false;
  SemaphoreHandle_t idle_ = nullptr;  // Given by the interrupt when BUSY falls.
  StaticSemaphore_t idleStorage_ = {};
  bool attached_ = false;
  bool started_ = false;
  bool analogOn_ = false;  // The panel's drive voltages are up.

  // Shared with the interrupt handler, which may run on a different core
  // from the task: which side owns a spell of BUSY, and what the spell is
  // (hw/busy_watch.h).
  BusyWatch watch_;

  alignas(4) std::array<std::uint8_t, 256> bounce_{};
};

}  // namespace

hw::PlaneController& X4Panel() noexcept {
  static X4Display instance;
  return instance;
}

}  // namespace bn::hw

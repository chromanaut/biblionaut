#pragma once

#include <driver/gpio.h>
#include <driver/spi_master.h>
#include <freertos/FreeRTOS.h>  // IWYU pragma: keep (FreeRTOS requires it before its other headers.)
#include <freertos/semphr.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "core/display.h"
#include "core/trace.h"
#include "hw/busy_watch.h"
#include "hw/plane_controller.h"

// Solomon Systech's SSD1677, the controller of an e-ink panel of up to 960 by
// 680 pixels, on SPI. The X4 and the Metalio E-Ink 4 each have a panel of 800
// by 480 on one.
//
// The controller keeps two images of the screen in its own memory. This
// driver writes rows of pixels into either, commands the controller to refresh
// the panel from them, and watches the controller's BUSY line to know when
// it has finished. The driver holds no copy of the screen itself.
//
// A panel's maker can set the controller to swap the roles of its two
// memories after every fast refresh ("RAM ping-pong" in its datasheet), in
// the controller's own settings or with a command as the panel is set up.
// hw/plane_controller.h describes what that means for the code that drives
// the panel, and what switching the drive voltages off does to the roles.
// The commands to write and read a plane select it by role, so nothing here
// needs to know which memory is which.
//
// The command numbers and their meanings are the controller's own. A board
// states everything about its panel that the controller leaves open
// (Ssd1677Panel): its wiring, the values sent while setting it up, and the
// waveform tables that the driver sends to the controller in place of the
// panel's own.

namespace bn::hw {

// For Ssd1677Waveform::border: the waveform leaves the panel's border as the
// last refresh set it.
inline constexpr int kSsd1677LeaveBorder = -1;

// A waveform that the driver sends to the controller (command 32h) in place
// of the one the panel's maker stored in it, with the drive voltages it runs
// at.
//
// The table is the controller's own format. A pixel's two bits, one in each
// plane, select one of the first four groups of ten bytes; the old-image
// plane's bit is the high one. The fifth group is the common electrode's.
// Each byte holds four phases of two bits, and each phase selects the voltage
// that drives the pixel (00 none, 01 toward black, 10 toward white, 11 toward
// black at the lower of the two positive voltages). The ten
// groups of five after them hold the number of frames each phase lasts and a
// repeat count, and the last five bytes the frame rate for each pair of
// groups.
struct Ssd1677Waveform {
  std::span<const std::uint8_t> table;  // 105 bytes.
  std::uint8_t gateVoltage = 0;
  std::array<std::uint8_t, 3> sourceVoltages{};  // VSH1, VSH2, VSL.
  std::uint8_t vcom = 0;
  // What the panel's border does during the refresh (command 3Ch), or
  // kSsd1677LeaveBorder to leave it as the last refresh set it.
  int border = kSsd1677LeaveBorder;
};

// The waveform table of the gray pass (PlaneController::StartGrayRefresh()),
// which is the OpenX4 community SDK's own gray table for the X4 (see
// THIRD_PARTY.md). A pixel marked in neither plane is not driven; a pixel
// marked in the old plane alone (10) is driven toward white the longest, to
// a light gray; and a pixel marked in both (11) is driven for less time, to
// a dark gray. Twelve frames in all. Each board states the voltages it runs
// at on its panel.
extern const std::array<std::uint8_t, 105> kSsd1677GrayTable;

// Everything a board states about its panel.
struct Ssd1677Panel {
  // The wiring. The board sets up the SPI bus `host`; the driver adds itself
  // to it. BUSY reads high while the controller is working.
  spi_host_device_t host = SPI2_HOST;
  gpio_num_t select = GPIO_NUM_NC;
  gpio_num_t dataNotCommand = GPIO_NUM_NC;
  gpio_num_t reset = GPIO_NUM_NC;
  gpio_num_t busy = GPIO_NUM_NC;
  // The rate at which the driver sends. The controller sends far more
  // slowly than it receives, 2.5 MHz at most, and the driver reads at 1 MHz.
  int clockHz = 0;
  // The most that one transfer on the bus carries (the bus's
  // max_transfer_sz).
  std::size_t mostTransferBytes = 0;

  // Called at the beginning of every Start(), before the driver touches a
  // pin. It returns whether this is the board the panel belongs to and its
  // SPI bus is set up. If it returns false, the driver leaves the panel
  // alone and Start() fails.
  bool (*ready)() noexcept = nullptr;

  // Called at the beginning of every refresh, before the driver sends any of
  // it, for a board that has something to settle before the panel changes.
  // It may wait. Null where the board has nothing.
  void (*beforeRefresh)() noexcept = nullptr;

  core::DisplaySize size{};
  // How the panel is turned in the device (PlaneController::ReadingTurn()).
  core::PanelTurn turn = core::PanelTurn::kNone;
  // How the controller keeps its planes as this panel's maker has set it,
  // or as `displayOptions` sets it (PlaneController::PlanesKept()).
  PlaneKeeping planesKept = PlaneKeeping::kSwapping;

  // How gently the drive voltages come up (command 0Ch).
  std::array<std::uint8_t, 5> boosterSoftStart{};
  // The controller's display options (command 37h), ten bytes, sent as the
  // panel is set up; empty to leave them as the panel's maker stored them.
  std::span<const std::uint8_t> displayOptions;
  // What the panel's border does during a full or half refresh with the
  // panel's own waveform (command 3Ch). The driver sends it as it sets the
  // panel up, and again before each such refresh if a waveform that the
  // driver sends changes it.
  std::uint8_t border = 0x01;
  // The temperature written before a half refresh with the panel's own
  // waveform, in degrees: telling the controller the panel is hot makes it
  // pick its shortest waveform.
  std::uint8_t halfTemperature = 0;
  // The mode of the controller's deep sleep (command 10h): 1 keeps the
  // planes, 3 does not.
  std::uint8_t deepSleepMode = 0x01;

  // The waveform of a full refresh, on a panel whose maker stored none in
  // the controller; null to use the panel's own. The driver then has no
  // shorter one that flashes, so a half refresh is the same refresh.
  const Ssd1677Waveform* full = nullptr;
  // The waveform of a fast refresh, on such a panel; null to use the
  // panel's own.
  const Ssd1677Waveform* fast = nullptr;
  // The waveform of the gray pass.
  Ssd1677Waveform gray;
};

// One panel on an SSD1677. A board makes one, with what it states about its
// panel, and returns it as the firmware's plane controller. Not for use from
// two tasks at once; the interrupt handler of BUSY shares only `watch_` and
// the semaphore with the task (hw/busy_watch.h).
class Ssd1677 final : public PlaneController {
 public:
  // `panel` must outlive the driver.
  explicit constexpr Ssd1677(const Ssd1677Panel& panel) noexcept : panel_(panel) {}

  core::DisplaySize Size() const noexcept override { return panel_.size; }
  core::PanelTurn ReadingTurn() const noexcept override { return panel_.turn; }
  std::uint32_t Levels() const noexcept override { return 4; }
  PlaneKeeping PlanesKept() const noexcept override { return panel_.planesKept; }

  [[nodiscard]] bool Start() noexcept override;
  [[nodiscard]] bool WriteRows(DisplayPlane plane, std::uint16_t firstRow,
                               std::span<const std::uint8_t> rows) noexcept override;
  [[nodiscard]] bool WriteWindow(DisplayPlane plane, DisplayWindow window,
                                 std::span<const std::uint8_t> data) noexcept override;
  [[nodiscard]] bool ReadRows(DisplayPlane plane, std::uint16_t firstRow,
                              std::span<std::uint8_t> rows) noexcept override;
  [[nodiscard]] bool StartRefresh(core::RefreshMode mode, AfterRefresh after) noexcept override;
  [[nodiscard]] bool StartGrayRefresh(AfterRefresh after) noexcept override;
  bool Busy() noexcept override;
  [[nodiscard]] bool PowerOff() noexcept override;
  [[nodiscard]] bool Sleep() noexcept override;
  void Stop() noexcept override;

 private:
  bool Attach() noexcept;
  bool AttachReader() noexcept;
  void ReportSelf() noexcept;
  bool SendPowerOff() noexcept;
  bool SetUp(std::uint32_t& busyCycles) noexcept;
  bool SetUpStepDone(std::uint32_t& busyCycles) noexcept;
  bool SetRows(std::uint16_t firstRow, std::uint16_t rowCount) noexcept;
  bool SetWindow(DisplayWindow window) noexcept;
  bool StartWaveformRefresh(const Ssd1677Waveform& waveform, bool compare, core::SpanId span,
                            AfterRefresh after) noexcept;
  bool SendWaveform(const Ssd1677Waveform& waveform) noexcept;

  // A command and its parameter bytes. The bus must be held.
  template <typename... Parameters>
  bool Command(std::uint8_t command, Parameters... parameters) noexcept;
  bool SendCommand(std::uint8_t command) noexcept;
  bool SendData(std::span<const std::uint8_t> data) noexcept;
  bool Receive(std::uint8_t command, std::size_t skip, std::span<std::uint8_t> out) noexcept;

  bool Activate(core::SpanId span, std::uint32_t argument) noexcept;
  void ExpectBusy(core::SpanId span, std::uint32_t argument) noexcept;
  bool StopExpecting() noexcept { return watch_.StopExpecting(); }
  bool WaitUntilIdle(std::uint32_t timeoutMs) noexcept;
  static void OnBusyFell(void* context) noexcept;

  const Ssd1677Panel& panel_;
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

}  // namespace bn::hw

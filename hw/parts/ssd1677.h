#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "core/display.h"
#include "core/trace.h"
#include "hw/plane_controller.h"
#include "parts/spi_panel_link.h"

// Solomon Systech's SSD1677, an SPI controller for e-ink panels of up to 960 by
// 680 pixels. The X4 and the Metalio E-Ink 4 each have one, with a panel of 800
// by 480. docs/panel-and-buttons.md explains how the firmware uses it.
//
// The controller keeps two images of the screen in its own memory. This driver
// writes rows of pixels into either image, commands the controller to refresh
// the panel from them, and watches BUSY, which is high while the controller
// works (parts/spi_panel_link.h). The driver keeps no copy of the screen.
//
// A panel's maker can configure the controller to swap the roles of its two
// memories after every fast refresh ("RAM ping-pong" in the datasheet). The
// controller's stored settings or a command during set-up can enable this.
// hw/plane_controller.h describes what the swap, and switching the drive
// voltages off, require of the code that drives the panel. The commands that
// write and read a plane select it by role, so this driver does not track which
// memory has which role.
//
// A board states in Ssd1677Panel what the controller leaves open: the wiring,
// the set-up values, and the waveforms that the driver sends in place of the
// panel's own.

namespace bn::hw {

// A value of Ssd1677Waveform::border: the waveform leaves the panel's border as
// the previous refresh set it.
inline constexpr int kSsd1677LeaveBorder = -1;

// A waveform, with its drive voltages, that the driver sends to the controller
// (command 32h) in place of the waveform that the panel's maker stored there.
//
// The table has the controller's format:
//
//   - Five groups of ten bytes select voltages. A pixel's two bits, one from
//     each plane, select one of the first four groups, with the old-image
//     plane's bit as the high bit. The fifth group is for the common electrode.
//     Each byte holds four phases of two bits, and a phase selects the voltage
//     that drives the pixel: 00 none, 01 toward black, 10 toward white, and 11
//     toward black at the lower of the two positive voltages.
//   - Ten groups of five bytes hold the number of frames of each of four
//     phases, and a repeat count.
//   - The last five bytes hold the frame rate for each pair of those ten
//     groups.
struct Ssd1677Waveform {
  std::span<const std::uint8_t> table;  // 105 bytes.
  std::uint8_t gateVoltage = 0;
  std::array<std::uint8_t, 3> sourceVoltages{};  // VSH1, VSH2, VSL.
  std::uint8_t vcom = 0;
  // The setting of the panel's border during the refresh (command 3Ch), or
  // kSsd1677LeaveBorder to leave it as the previous refresh set it.
  int border = kSsd1677LeaveBorder;
};

// The waveform table of the gray pass (PlaneController::StartGrayRefresh()),
// which is the OpenX4 community SDK's gray table for the X4 (THIRD_PARTY.md).
// It has twelve frames. It does not drive a pixel that neither plane marks. It
// drives a pixel that only the old plane marks (10) toward white for the
// longest time, to a light gray. It drives a pixel that both planes mark (11)
// for less time, to a dark gray. Each board states the voltages for its panel.
extern const std::array<std::uint8_t, 105> kSsd1677GrayTable;

// What a board states about its panel.
struct Ssd1677Panel {
  SpiPanelWiring wiring;

  // Start() calls this first, before the driver touches a pin. It returns
  // whether the device is the board that has this panel and the board has set
  // up the SPI bus. If it returns false, Start() fails and leaves the pins
  // alone.
  bool (*ready)() noexcept = nullptr;

  // The driver calls this at the beginning of every refresh, before it sends
  // any command. A board uses it to confirm that the press that started the
  // device was long enough (hw/power_on_hold.h). It may wait. Null if the board
  // does not need it.
  void (*beforeRefresh)() noexcept = nullptr;

  core::DisplaySize size{};
  // The turn of the panel in the device (PlaneController::ReadingTurn()).
  core::PanelTurn turn = core::PanelTurn::kNone;
  // How the controller keeps its planes (PlaneController::PlanesKept()), as the
  // panel's maker or `displayOptions` configured it.
  PlaneKeeping planesKept = PlaneKeeping::kSwapping;

  // The soft-start setting, which controls how gradually the drive voltages
  // rise (command 0Ch).
  std::array<std::uint8_t, 5> boosterSoftStart{};
  // The controller's display options (command 37h), ten bytes, which the driver
  // sends as it sets up the panel. Empty to keep the options that the panel's
  // maker stored.
  std::span<const std::uint8_t> displayOptions;
  // The setting of the panel's border during a refresh with the panel's own
  // waveform (command 3Ch). The driver sends the setting as it sets
  // up the panel. If another waveform changes the border, the driver also sends
  // the setting before each refresh with the panel's own waveform.
  std::uint8_t border = 0x01;
  // The temperature, in degrees, that the driver writes before a half refresh
  // with the panel's own waveform. A high temperature makes the controller
  // select its shortest waveform.
  std::uint8_t halfTemperature = 0;
  // The mode of the controller's deep sleep (command 10h): 1 keeps the planes,
  // and 3 does not.
  std::uint8_t deepSleepMode = 0x01;

  // The waveform of a full refresh, for a panel whose maker stored none in the
  // controller. Null to use the panel's own. The driver also uses it for a half
  // refresh, because it has no shorter waveform that flashes.
  const Ssd1677Waveform* full = nullptr;
  // The waveform of a fast refresh, for a panel whose maker stored none in the
  // controller. Null to use the panel's own.
  const Ssd1677Waveform* fast = nullptr;
  // The waveform of the gray pass.
  Ssd1677Waveform gray;
};

// One panel on an SSD1677. A board constructs it with the description of its
// panel, and returns it as the firmware's plane controller. Not for use from
// two tasks at once.
class Ssd1677 final : public PlaneController {
 public:
  // `panel` must outlive the driver.
  explicit constexpr Ssd1677(const Ssd1677Panel& panel) noexcept
      : panel_(panel), link_(panel.wiring, SpiPanelLink::Busy::kHigh, buffer_) {}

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
  void ReportSelf() noexcept;
  bool SendPowerOff() noexcept;
  bool SetUp(std::uint32_t& busyCycles) noexcept;
  bool SetUpStepDone(std::uint32_t& busyCycles) noexcept;
  bool SetRows(std::uint16_t firstRow, std::uint16_t rowCount) noexcept;
  bool SetWindow(DisplayWindow window) noexcept;
  bool StartWaveformRefresh(const Ssd1677Waveform& waveform, bool compare, core::SpanId span,
                            AfterRefresh after) noexcept;
  bool SendWaveform(const Ssd1677Waveform& waveform) noexcept;

  bool SendPlane(DisplayPlane plane, std::span<const std::uint8_t> data) noexcept;

  bool Activate(core::SpanId span, std::uint32_t argument) noexcept;
  void ExpectBusy(core::SpanId span, std::uint32_t argument) noexcept;
  bool StopExpecting() noexcept { return link_.Watch().StopExpecting(); }
  bool WaitUntilIdle(std::uint32_t timeoutMs) noexcept;

  const Ssd1677Panel& panel_;
  alignas(4) std::array<std::uint8_t, 256> buffer_{};  // For data that DMA cannot send in place.
  SpiPanelLink link_;
  bool selfReported_ = false;
  bool started_ = false;
  bool analogOn_ = false;  // Whether the panel's drive voltages are up.
};

}  // namespace bn::hw

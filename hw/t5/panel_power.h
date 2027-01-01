#pragma once

#include <driver/i2c_master.h>

#include <cstdint>

#include "parts/tps65185.h"
#include "s3panel/panel_supply.h"

#ifndef BN_T5_VCOM_MV
#define BN_T5_VCOM_MV 1380
#endif

// The T5's panel power: a TPS65185 (parts/tps65185.h), whose WAKEUP, PWRUP
// and VCOM_CTRL are on the expander (t5/board.h), and the panel's OE and
// MODE, which are on the same port of the expander.
//
// Drive() enables the panel's drivers (OE), once the lines they read are
// driven (t5/panel_bus.h): if those lines floated, the gate driver's clock
// could select rows at random. It then raises MODE, which stays high while
// frames are being sent. StopDriving() lowers MODE and then OE, and tries OE
// again if the expander does not accept the change. If the expander accepts
// none, DriversOff() returns false, and the lines stay driven until Down()
// has succeeded (s3panel/drive_panel.h), which lowers OE and MODE with the
// first of the chip's lines. The order of the expander's lines matches
// LilyGo's for the board (THIRD_PARTY.md); the code is our own.
//
// Only one task at a time may use it.

namespace bn::hw {

// What a power-up and a power-down did. The T5 has a fixed 10 kOhm resistor
// where the chip's thermistor would be, so the temperature is about 25 C
// whatever the panel's temperature.
using PanelPowerReport = Tps65185::Report;

// The panel's VCOM in millivolts below 0, as the build sets it
// (app/firmware/CMakeLists.txt, docs/t5.md).
inline constexpr std::uint16_t kT5VcomMv = BN_T5_VCOM_MV;

class T5PanelPower final : public PanelSupply, private Tps65185::Port {
 public:
  // VCOM in millivolts below 0, as printed on the panel (-1.6 V is 1600).
  explicit T5PanelPower(std::uint16_t vcomMv) noexcept
      : chip_(*this, vcomMv, {.readVcomBack = true, .readTemperature = true}) {}

  // These do what the TPS65185's do (parts/tps65185.h). Up() and
  // UpToMeasureVcom() also fail, and drive nothing, on another board.
  [[nodiscard]] bool Up() noexcept override { return AddChip() && chip_.Up(report_); }
  [[nodiscard]] bool UpToMeasureVcom() noexcept { return AddChip() && chip_.UpToMeasureVcom(report_); }
  [[nodiscard]] bool StartVcomMeasurement() noexcept { return chip_.StartVcomMeasurement(); }
  [[nodiscard]] bool VcomMeasured(bool& done, std::uint16_t& mv) noexcept { return chip_.VcomMeasured(done, mv); }
  void SetVcom(std::uint16_t mv) noexcept { chip_.SetVcom(mv); }
  std::uint16_t Vcom() const noexcept { return chip_.Vcom(); }
  [[nodiscard]] bool Drive() noexcept override { return SetOutputEnable(true) && SetMode(true); }
  void StopDriving() noexcept override;
  [[nodiscard]] bool DriversOff() const noexcept override { return !driversMayBeOn_; }
  [[nodiscard]] bool Down() noexcept override { return chip_.Down(report_); }

  // What the last power-up did, and the power-down after it.
  const PanelPowerReport& Report() const noexcept { return report_; }

 private:
  bool AddChip() noexcept;
  // Each fails unless the voltages are up.
  bool SetOutputEnable(bool high) noexcept;
  bool SetMode(bool high) noexcept;
  bool SetOutputs(unsigned outputs) noexcept;

  // The TPS65185's port.
  bool SetLines(unsigned lines) noexcept override;
  bool Read(std::uint8_t reg, std::uint8_t& value) noexcept override;
  bool Write(std::uint8_t reg, std::uint8_t value) noexcept override;
  std::uint64_t NowUs() noexcept override;
  void WaitUs(std::uint32_t us) noexcept override;

  Tps65185 chip_;
  PanelPowerReport report_;
  i2c_master_dev_handle_t device_ = nullptr;
  unsigned outputs_ = 0;  // The expander's, as last set.
  // Set before OE rises, since a write that failed may have reached the
  // expander, and cleared once the expander has accepted one with OE low.
  bool driversMayBeOn_ = false;
};

}  // namespace bn::hw

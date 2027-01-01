#pragma once

#include <driver/i2c_master.h>

#include <cstdint>

#include "parts/tps65185.h"
#include "s3panel/panel_supply.h"

#ifndef BN_T5_VCOM_MV
#define BN_T5_VCOM_MV 1380
#endif

namespace bn::hw {

// The results of a power-up and of the power-down after it. The temperature is
// always about 25 C, because the T5 has a fixed 10 kOhm resistor in place of
// the chip's thermistor.
using PanelPowerReport = Tps65185::Report;

// The panel's VCOM in millivolts below 0, as the build sets it (docs/t5.md,
// VCOM).
inline constexpr std::uint16_t kT5VcomMv = BN_T5_VCOM_MV;

// The power of the T5's panel: a TPS65185 (parts/tps65185.h), and the panel's
// OE and MODE. The chip's control lines, OE, and MODE are outputs of one port
// of the expander (t5/board.h). docs/t5.md (The panel's voltages) gives the
// order of the steps. The order of the expander's lines matches LilyGo's code
// for the board (THIRD_PARTY.md).
//
// Drive() enables the panel's drivers (OE), so the caller must already drive
// the panel's lines. StopDriving() tries repeatedly to lower OE. If the
// expander does not accept the change, DriversOff() returns false, and the
// caller must keep the lines driven until Down() returns true.
//
// Only one task at a time may use it.
class T5PanelPower final : public PanelSupply, private Tps65185::Port {
 public:
  // `vcomMv` is VCOM in millivolts below 0 (-1.6 V is 1600).
  explicit T5PanelPower(std::uint16_t vcomMv) noexcept
      : chip_(*this, vcomMv, {.readVcomBack = true, .readTemperature = true}) {}

  // Each calls the function of the same name in Tps65185. Up() and
  // UpToMeasureVcom() also fail on another board, where they drive nothing.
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

  // Returns the results of the last power-up, and of the power-down after it.
  const PanelPowerReport& Report() const noexcept { return report_; }

 private:
  bool AddChip() noexcept;
  // SetOutputEnable() and SetMode() fail unless the voltages are up.
  bool SetOutputEnable(bool high) noexcept;
  bool SetMode(bool high) noexcept;
  bool SetOutputs(unsigned outputs) noexcept;

  // Tps65185::Port:
  bool SetLines(unsigned lines) noexcept override;
  bool Read(std::uint8_t reg, std::uint8_t& value) noexcept override;
  bool Write(std::uint8_t reg, std::uint8_t value) noexcept override;
  std::uint64_t NowUs() noexcept override;
  void WaitUs(std::uint32_t us) noexcept override;

  Tps65185 chip_;
  PanelPowerReport report_;
  i2c_master_dev_handle_t device_ = nullptr;
  unsigned outputs_ = 0;  // The panel's outputs that the expander last accepted.
  // Whether OE may be high. SetOutputs() sets this before it raises OE, because
  // a write that fails may still have reached the expander. SetOutputs() clears
  // this once the expander has accepted a write with OE low.
  bool driversMayBeOn_ = false;
};

}  // namespace bn::hw

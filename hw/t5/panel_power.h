#pragma once

#include <driver/i2c_master.h>

#include <cstdint>

#ifndef BN_T5_VCOM_MV
#define BN_T5_VCOM_MV 1380
#endif

// The T5's panel power: a TPS65185, which generates the panel's voltages
// (about +15 V and -15 V for its columns, +22 V and -20 V for its rows, and
// VCOM) and switches its 3.3 V supply. Its WAKEUP, PWRUP and VCOM_CTRL are
// on the expander (t5/board.h), and its registers on I2C at 0x68.
//
// Up() follows the chip's datasheet (TI SLVSAQ8G). It sets WAKEUP high,
// which wakes the chip's I2C; reads its revision, to confirm that the chip
// is there; sets VCOM; raises PWRUP, whose rising edge brings the rails up
// in the chip's fixed order; switches on the panel's 3.3 V and every rail's
// own enable (ENABLE 0x3F), as LilyGo's code and the T5S3-Reader do on this
// board; waits for the rails in the power-good register; and then sets
// VCOM_CTRL, which drives VCOM. The panel's drivers are enabled (OE)
// separately, once the lines they read are driven (t5/panel_bus.h): if
// those lines floated, the gate driver's clock could select rows at random.
// Down() undoes all of this in the opposite order and leaves the chip
// asleep, the state in which the T5 keeps it (t5/board.h). The order of the
// expander's lines matches LilyGo's for the board (THIRD_PARTY.md); the
// code is our own.
//
// It never sets the bit of VCOM2 that stores VCOM in the chip permanently
// (PROG). It sets the bit that measures the panel's VCOM (ACQ) only in
// StartVcomMeasurement(), which first light calls. Up() reads the register
// and writes back only VCOM's top bit. Only one task at a time may use the
// chip.

namespace bn::hw {

struct PanelPowerReport {
  std::uint8_t revision = 0;  // REVID: 0x45, 0x55 or 0x65 for a TPS65185.
  std::uint16_t vcomMv = 0;   // VCOM as read back, in millivolts below 0.
  // The reading of the chip's thermistor input. The T5 has a fixed 10 kOhm
  // resistor where the thermistor would be, so this is about 25 C whatever
  // the panel's temperature.
  int temperatureC = 0;
  bool temperatureRead = false;
  std::uint8_t powerGood = 0;  // The PG register when the rails were last checked.
  std::uint8_t faults1 = 0;    // INT1 and INT2, read when a step failed.
  std::uint8_t faults2 = 0;
  std::uint32_t railsUpUs = 0;    // From PWRUP to every rail good.
  std::uint32_t railsDownUs = 0;  // From PWRUP low to every rail off.
  const char* failed = nullptr;   // The step that failed, or none.
};

// The panel's VCOM in millivolts below 0, as the build sets it
// (app/firmware/CMakeLists.txt, docs/t5.md).
inline constexpr std::uint16_t kT5VcomMv = BN_T5_VCOM_MV;

class T5PanelPower {
 public:
  // VCOM in millivolts below 0, as printed on the panel (-1.6 V is 1600).
  explicit T5PanelPower(std::uint16_t vcomMv) noexcept : vcomMv_(vcomMv) {}

  // Brings the voltages up. If a step fails, switches everything off again
  // and returns false; `report` names the step.
  [[nodiscard]] bool Up(PanelPowerReport& report) noexcept;

  // VCOM measured by the chip (its datasheet, 8.3.7.1).
  // UpToMeasureVcom() brings the rails up with VCOM floating, not driven.
  // Then, while the panel is scanned with frames that drive no pixel, the
  // caller starts the chip's measurement of the panel's kick-back voltage
  // (eight conversions averaged) and waits for it. The firmware never
  // stores the result in the chip (it never sets VCOM2's PROG): the result
  // is for SetVcom(). Down() ends the measurement.
  [[nodiscard]] bool UpToMeasureVcom(PanelPowerReport& report) noexcept;
  [[nodiscard]] bool StartVcomMeasurement() noexcept;
  // Whether the measurement has finished, and if it has, its result in
  // millivolts below 0. Returns false if the chip could not be read.
  [[nodiscard]] bool VcomMeasured(bool& done, std::uint16_t& mv) noexcept;

  // VCOM for the next Up(), in millivolts below 0.
  void SetVcom(std::uint16_t mv) noexcept { vcomMv_ = mv; }
  std::uint16_t Vcom() const noexcept { return vcomMv_; }

  // OE, which enables the panel's drivers, and MODE, high while frames are
  // being sent. Use them only while the voltages are up and the lines are
  // driven.
  [[nodiscard]] bool SetOutputEnable(bool high) noexcept;
  [[nodiscard]] bool SetMode(bool high) noexcept;

  // Switches the voltages off and puts the chip to sleep. Returns false if it
  // did not see the rails go down in time; it puts the chip to sleep
  // regardless.
  bool Down(PanelPowerReport& report) noexcept;

  bool IsUp() const noexcept { return up_; }

 private:
  bool Up(PanelPowerReport& report, bool driveVcom) noexcept;
  bool Read(std::uint8_t reg, std::uint8_t& value) noexcept;
  bool Write(std::uint8_t reg, std::uint8_t value) noexcept;
  bool SetOutputs(unsigned outputs) noexcept;
  bool Fail(PanelPowerReport& report, const char* step) noexcept;

  std::uint16_t vcomMv_;
  i2c_master_dev_handle_t chip_ = nullptr;
  unsigned outputs_ = 0;
  bool up_ = false;
  bool floating_ = false;  // VCOM is floating, to be measured.
};

}  // namespace bn::hw

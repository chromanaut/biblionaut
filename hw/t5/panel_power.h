#pragma once

#include <driver/i2c_master.h>

#include <cstdint>

#ifndef BN_T5_VCOM_MV
#define BN_T5_VCOM_MV 1380
#endif

// The T5's panel power: a TPS65185, which makes the panel's voltages (about
// +15 V and -15 V for its columns, +22 V and -20 V for its rows, and VCOM)
// and switches its 3.3 V supply. Its WAKEUP, PWRUP and VCOM_CTRL are on the
// expander (t5/board.h), and its registers on I2C at 0x68.
//
// Up() follows the chip's datasheet (TI SLVSAQ8G): WAKEUP high, which wakes
// its I2C; its revision read, to know it is there; VCOM set; a rising edge
// on PWRUP, which brings the rails up in the order the chip keeps; the
// panel's 3.3 V and every rail's own enable switched on (ENABLE 0x3F), as
// LilyGo's code and the T5S3-Reader do on this board; the rails awaited in
// the power-good register; then VCOM_CTRL, which drives VCOM. The panel's drivers are enabled (OE)
// apart, once the lines they read are driven (t5/panel_bus.h): floating,
// the gate driver's clock could choose rows at random. Down() takes it all
// in the opposite order and leaves the chip asleep, as the T5 is kept
// (t5/board.h). The order of the expander's lines matches LilyGo's for the
// board (THIRD_PARTY.md); the code is our own.
//
// It never sets the bit of VCOM2 that stores VCOM in the chip for good
// (PROG). It sets the bit that measures the panel's VCOM (ACQ) only in
// StartVcomMeasurement(), which first light calls. Up() reads the register
// and writes back only VCOM's top bit. Used by one task at a time.

namespace bn::hw {

struct PanelPowerReport {
  std::uint8_t revision = 0;  // REVID: 0x45, 0x55 or 0x65 for a TPS65185.
  std::uint16_t vcomMv = 0;   // VCOM as read back, in millivolts below 0.
  // What the chip's thermistor input reads. The T5 has a fixed 10 kOhm
  // resistor where the thermistor would be, so this is about 25 C whatever
  // the panel's temperature.
  int temperatureC = 0;
  bool temperatureRead = false;
  std::uint8_t powerGood = 0;  // The PG register when the rails were last looked at.
  std::uint8_t faults1 = 0;    // INT1 and INT2, read when a step failed.
  std::uint8_t faults2 = 0;
  std::uint32_t railsUpUs = 0;    // From PWRUP to every rail good.
  std::uint32_t railsDownUs = 0;  // From PWRUP low to every rail off.
  const char* failed = nullptr;   // The step that failed, or none.
};

// The panel's VCOM in millivolts below 0, as the build gives it
// (app/firmware/CMakeLists.txt, docs/t5.md).
inline constexpr std::uint16_t kT5VcomMv = BN_T5_VCOM_MV;

class T5PanelPower {
 public:
  // VCOM in millivolts below 0, as printed on the panel (-1.6 V is 1600).
  explicit T5PanelPower(std::uint16_t vcomMv) noexcept : vcomMv_(vcomMv) {}

  // Brings the voltages up. False, with everything taken down again, if a
  // step fails; `report` says which.
  [[nodiscard]] bool Up(PanelPowerReport& report) noexcept;

  // VCOM measured by the chip (its datasheet, 8.3.7.1): the rails up with
  // VCOM let float and not driven; then, while the panel is scanned with
  // frames that drive no pixel, the chip's measurement of the panel's
  // kick-back voltage, eight conversions averaged, started and awaited.
  // The result is never stored in the chip (VCOM2's PROG is never set):
  // it is for SetVcom(). Down() ends it.
  [[nodiscard]] bool UpToMeasureVcom(PanelPowerReport& report) noexcept;
  [[nodiscard]] bool StartVcomMeasurement() noexcept;
  // Whether the measurement is done, and if it is, its result in
  // millivolts below 0. False if the chip could not be asked.
  [[nodiscard]] bool VcomMeasured(bool& done, std::uint16_t& mv) noexcept;

  // VCOM for the next Up(), in millivolts below 0.
  void SetVcom(std::uint16_t mv) noexcept { vcomMv_ = mv; }
  std::uint16_t Vcom() const noexcept { return vcomMv_; }

  // OE, which enables the panel's drivers, and MODE, high while frames are
  // being sent. Only while the voltages are up, and the lines driven.
  [[nodiscard]] bool SetOutputEnable(bool high) noexcept;
  [[nodiscard]] bool SetMode(bool high) noexcept;

  // Takes the voltages down and puts the chip to sleep. False if the rails
  // were not seen to go down in time; the chip is put to sleep regardless.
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
  bool floating_ = false;  // VCOM let float, to be measured.
};

}  // namespace bn::hw

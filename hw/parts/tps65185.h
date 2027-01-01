#pragma once

#include <cstdint>

// TI's TPS65185, the power chip of a panel without a controller. It generates
// the panel's voltages (about +15 V and -15 V for the columns, +22 V and -20 V
// for the rows, and VCOM), and switches the panel's 3.3 V supply. The T5 and
// the Metalio E-Ink 4 Plus each have one. Its registers are on I2C, and its
// control lines, WAKEUP, PWRUP, and VCOM_CTRL, are on an I2C expander.
// docs/t5.md (First light) and docs/panel-and-buttons.md (Panel power and
// completion) explain the sequence.
//
// Up() follows the chip's datasheet (TI SLVSAQ8G), and Down() undoes its steps
// in the opposite order and puts the chip to sleep. A sleeping chip generates
// no voltage: if WAKEUP falls while a rail is up, the chip first lowers the
// rails in its fixed order (section 8.4.4.6).
//
// The expander keeps its lines while the processor restarts or sleeps, so a
// line that Down() failed to lower stays high until something lowers it. Down()
// therefore tries each change several times, and returns whether the expander
// accepted the last change, which puts the chip to sleep. While Down() returns
// false, the voltages may be up, and the caller must call it again.
//
// The driver never sets VCOM2's PROG bit, which stores VCOM in the chip
// permanently.
//
// A board provides the lines, the bus, and the clock through a Port, so the
// desktop tests run the driver on a model of the chip
// (tests/unit/hw/tps65185_test.cpp). Used by one task at a time.

namespace bn::hw {

class Tps65185 {
 public:
  static constexpr std::uint8_t kAddress = 0x68;

  // The chip's control lines, as bits of the value that Port::SetLines()
  // receives.
  static constexpr unsigned kWakeUp = 0x01U;
  static constexpr unsigned kPowerUp = 0x02U;
  static constexpr unsigned kVcomControl = 0x04U;

  // The most times that the firmware tries each change that lowers these lines:
  // in this driver, as a board starts (t5/expander_start.h,
  // metalio4plus/panel_lines.h), and before the Metalio E-Ink 4 Plus sleeps.
  // The expander shares its bus with other parts, and one lost transfer must
  // not leave the voltages up. The firmware waits 1 ms between two tries. As
  // the E-Ink 4 Plus starts or sleeps, it instead waits until the next tick,
  // for up to 10 ms. A try takes up to 20 ms if the bus does not answer
  // (kBoardI2cTimeoutMs, esp32/bring_up.h). This number is a choice, not the
  // result of a measurement.
  static constexpr int kLowerTries = 5;

  class Port {
   public:
    // Drives the three lines: those in `lines` high, and the others low. If the
    // expander also has the enables of the panel's drivers, this lowers them in
    // the same change. Returns false if the expander did not accept the change.
    virtual bool SetLines(unsigned lines) noexcept = 0;
    // Read or write a register of the chip. Each returns false if the chip did
    // not answer.
    virtual bool Read(std::uint8_t reg, std::uint8_t& value) noexcept = 0;
    virtual bool Write(std::uint8_t reg, std::uint8_t value) noexcept = 0;
    virtual std::uint64_t NowUs() noexcept = 0;
    virtual void WaitUs(std::uint32_t us) noexcept = 0;

   protected:
    ~Port() = default;  // Never destroyed through the interface.
  };

  // Optional reads in Up(). Each adds a few transfers to every Up().
  struct Checks {
    bool readVcomBack = false;     // VCOM, after setting it.
    bool readTemperature = false;  // The chip's thermistor input.
  };

  struct Report {
    std::uint8_t revision = 0;  // REVID: 0x45, 0x55, 0x65, or 0x66 for a TPS65185.
    bool answered = false;      // The chip returned a revision, even if it is not one of those.
    std::uint16_t vcomMv = 0;   // VCOM as read back, in millivolts below 0 (Checks::readVcomBack).
    int temperatureC = 0;       // Checks::readTemperature.
    bool temperatureRead = false;
    std::uint8_t powerGood = 0;  // The PG register, as last read.
    std::uint8_t faults1 = 0;    // INT1 and INT2, read when a step failed.
    std::uint8_t faults2 = 0;
    std::uint32_t railsUpUs = 0;    // From PWRUP high to every rail good.
    std::uint32_t railsDownUs = 0;  // From PWRUP low to every rail off.
    bool railsSeenDown = false;     // Whether Down() read every rail as off before it put the chip to sleep.
    const char* failed = nullptr;   // The step that failed, or null.
  };

  // `vcomMv` is VCOM in millivolts below 0 (1600 is -1.6 V). `port` must
  // outlive the driver.
  Tps65185(Port& port, std::uint16_t vcomMv, const Checks& checks) noexcept
      : port_(port), vcomMv_(vcomMv), checks_(checks) {}

  // Brings the voltages up. If a step fails, calls Down() and returns false,
  // and `report` names the step. The caller must then call Down() too, which
  // returns whether the chip sleeps.
  [[nodiscard]] bool Up(Report& report) noexcept { return Up(report, true); }

  // Measure the panel's VCOM with the chip (section 8.3.7.1). UpToMeasureVcom()
  // brings the rails up, and leaves VCOM floating. The caller then scans the
  // panel with frames that drive no pixel, calls StartVcomMeasurement(), and
  // polls VcomMeasured(). The chip measures the panel's kick-back voltage, and
  // averages eight conversions. Down() ends the measurement. Pass the result to
  // SetVcom(): the driver never stores it in the chip.
  [[nodiscard]] bool UpToMeasureVcom(Report& report) noexcept;
  [[nodiscard]] bool StartVcomMeasurement() noexcept;
  // Sets `done` to whether the measurement has finished, and if so, `mv` to its
  // result in millivolts below 0. Returns false if the driver could not read
  // the chip.
  [[nodiscard]] bool VcomMeasured(bool& done, std::uint16_t& mv) noexcept;

  // The VCOM of the next Up(), in millivolts below 0.
  void SetVcom(std::uint16_t mv) noexcept { vcomMv_ = mv; }
  std::uint16_t Vcom() const noexcept { return vcomMv_; }

  // Switches the voltages off and puts the chip to sleep. Returns true if the
  // expander accepted the change that puts the chip to sleep, or if the chip
  // was already asleep. If it returns false, the voltages may be up, and the
  // caller must call it again. That second call lowers all three lines in one
  // change. If the driver did not see the rails fall, `report` records that,
  // but the chip still sleeps and lowers them itself.
  [[nodiscard]] bool Down(Report& report) noexcept;

  bool IsUp() const noexcept { return up_; }

 private:
  bool Up(Report& report, bool driveVcom) noexcept;
  bool Raise(unsigned lines) noexcept;
  bool Lower(unsigned lines) noexcept;
  bool Wake(Report& report) noexcept;
  bool SendVcom(Report& report) noexcept;
  void ReadTemperature(Report& report) noexcept;
  bool Fail(Report& report, const char* step) noexcept;

  Port& port_;
  std::uint16_t vcomMv_;
  const Checks checks_;
  // The lines that the expander has accepted as high, except those that Lower()
  // has since tried to lower. Because of this, a power-down never raises a line
  // that it has tried to lower.
  unsigned lines_ = 0;
  bool awake_ = false;  // Whether a line may be high, so that Down() has work to do.
  bool up_ = false;
  bool floating_ = false;  // Whether VCOM may be floating for a measurement.
};

}  // namespace bn::hw

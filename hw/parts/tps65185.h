#pragma once

#include <cstdint>

// TI's TPS65185, which generates the voltages of a panel with no controller
// (about +15 V and -15 V for its columns, +22 V and -20 V for its rows, and
// VCOM) and switches the panel's 3.3 V supply. The T5 and the Metalio E-Ink
// 4 Plus each have one, with its registers on I2C and its three control
// lines, WAKEUP, PWRUP and VCOM_CTRL, on an I2C expander.
//
// Up() follows the chip's datasheet (TI SLVSAQ8G). It sets WAKEUP high,
// which wakes the chip's I2C; reads its revision, to confirm that the chip
// is there; sets VCOM; raises PWRUP, whose rising edge brings the rails up
// in the chip's fixed order; switches on the panel's 3.3 V and every rail's
// own enable (ENABLE 0x3F), as the makers of both boards do; waits for the
// rails in the power-good register; and then raises VCOM_CTRL, which drives
// VCOM. Down() undoes all of this in the opposite order and leaves the chip
// asleep. Asleep, the chip switches everything off itself: if WAKEUP falls
// while a rail is up, the chip first takes the rails down in the same order
// (section 8.4.4.6).
//
// The expander keeps its lines while the processor restarts or sleeps, so a
// line that Down() failed to lower stays high until something lowers it.
// Down() therefore tries each change several times and returns whether the
// last one, which puts the chip to sleep, was made. While it returns false
// the voltages may be up, and the caller must call it again.
//
// The driver never sets the bit of VCOM2 that stores VCOM in the chip
// permanently (PROG). It sets the bit that measures the panel's VCOM (ACQ)
// only in StartVcomMeasurement().
//
// A board gives the driver its lines, its bus and its clock through a Port,
// so the desktop tests run the driver on a model of the chip
// (tests/unit/hw/tps65185_test.cpp). Only one task at a time may use it.

namespace bn::hw {

class Tps65185 {
 public:
  static constexpr std::uint8_t kAddress = 0x68;

  // The chip's control lines, as bits of the value that Port::SetLines()
  // receives.
  static constexpr unsigned kWakeUp = 0x01U;
  static constexpr unsigned kPowerUp = 0x02U;
  static constexpr unsigned kVcomControl = 0x04U;

  // How many times the firmware tries each change that lowers these lines:
  // here, as a board starts (t5/expander_start.h, metalio4plus/panel_lines.h)
  // and before it sleeps. The expander shares its bus with other parts, and one
  // lost transfer must not leave the voltages up. Between two tries it waits
  // 1 ms, or, where the Metalio E-Ink 4 Plus starts or sleeps, until the next
  // tick, up to 10 ms. A try itself takes up to 20 ms if the bus does not
  // answer (kBoardI2cTimeoutMs, esp32/bring_up.h). The number was chosen, not
  // measured.
  static constexpr int kLowerTries = 5;

  class Port {
   public:
    // Drives the three lines: those in `lines` high, the others low. If the
    // expander also carries the enables of the panel's drivers, this lowers
    // them in the same change. Returns false if the expander did not accept
    // the change.
    virtual bool SetLines(unsigned lines) noexcept = 0;
    // Reads or writes a register of the chip. Each returns false if the chip
    // did not answer.
    virtual bool Read(std::uint8_t reg, std::uint8_t& value) noexcept = 0;
    virtual bool Write(std::uint8_t reg, std::uint8_t value) noexcept = 0;
    virtual std::uint64_t NowUs() noexcept = 0;
    virtual void WaitUs(std::uint32_t us) noexcept = 0;

   protected:
    ~Port() = default;  // Never destroyed through the interface.
  };

  // What Up() reads besides what it needs. Each is some transfers more in
  // every Up().
  struct Checks {
    bool readVcomBack = false;     // VCOM, after setting it.
    bool readTemperature = false;  // The chip's thermistor input.
  };

  struct Report {
    std::uint8_t revision = 0;  // REVID: 0x45, 0x55, 0x65 or 0x66 for a TPS65185.
    bool answered = false;      // The chip returned a revision, whether or not it is one of those.
    std::uint16_t vcomMv = 0;   // VCOM as read back, in millivolts below 0 (Checks::readVcomBack).
    int temperatureC = 0;       // Checks::readTemperature.
    bool temperatureRead = false;
    std::uint8_t powerGood = 0;  // The PG register when the rails were last checked.
    std::uint8_t faults1 = 0;    // INT1 and INT2, read when a step failed.
    std::uint8_t faults2 = 0;
    std::uint32_t railsUpUs = 0;    // From PWRUP to every rail good.
    std::uint32_t railsDownUs = 0;  // From PWRUP low to every rail off.
    bool railsSeenDown = false;     // Down() read every rail off before it put the chip to sleep.
    const char* failed = nullptr;   // The step that failed, or none.
  };

  // `vcomMv` is VCOM in millivolts below 0 (-1.6 V is 1600). `port` must
  // outlive the driver.
  Tps65185(Port& port, std::uint16_t vcomMv, const Checks& checks) noexcept
      : port_(port), vcomMv_(vcomMv), checks_(checks) {}

  // Brings the voltages up. If a step fails, takes them down again as Down()
  // does and returns false; `report` names the step. The caller then calls
  // Down() as well, which returns whether they are down.
  [[nodiscard]] bool Up(Report& report) noexcept { return Up(report, true); }

  // VCOM measured by the chip (section 8.3.7.1). UpToMeasureVcom() brings
  // the rails up with VCOM floating, not driven. Then, while the panel is
  // scanned with frames that drive no pixel, the caller starts the chip's
  // measurement of the panel's kick-back voltage (eight conversions
  // averaged) and waits for it. The driver never stores the result in the
  // chip: the result is for SetVcom(). Down() ends the measurement.
  [[nodiscard]] bool UpToMeasureVcom(Report& report) noexcept;
  [[nodiscard]] bool StartVcomMeasurement() noexcept;
  // Sets `done` to whether the measurement has finished, and `mv` to its
  // result in millivolts below 0 if it has. Returns false if the chip could
  // not be read.
  [[nodiscard]] bool VcomMeasured(bool& done, std::uint16_t& mv) noexcept;

  // VCOM for the next Up(), in millivolts below 0.
  void SetVcom(std::uint16_t mv) noexcept { vcomMv_ = mv; }
  std::uint16_t Vcom() const noexcept { return vcomMv_; }

  // Switches the voltages off and puts the chip to sleep. Returns true once
  // the chip has been told to sleep, and at once if it already has been.
  // Returns false if the expander accepted no change that does so: the
  // voltages may be up, and the caller calls this again. A second call
  // lowers all three lines at once. If the rails were not seen to fall,
  // `report` says so, but the chip sleeps nevertheless and takes them down
  // itself.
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
  // The lines that the expander is known to hold high, less those that
  // Lower() has tried to lower since. So a power-down never raises a line
  // again after it has tried to lower it.
  unsigned lines_ = 0;
  bool awake_ = false;  // A line may be high: Down() has something to do.
  bool up_ = false;
  bool floating_ = false;  // VCOM is floating, to be measured.
};

}  // namespace bn::hw

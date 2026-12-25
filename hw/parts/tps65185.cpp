#include "parts/tps65185.h"

#include <algorithm>
#include <array>
#include <cstdint>

#include "parts/try_again.h"

namespace bn::hw {

namespace {

constexpr std::uint8_t kTemperature = 0x00;  // TMST_VALUE, degrees, signed.
constexpr std::uint8_t kEnable = 0x01;
constexpr std::uint8_t kVcom1 = 0x03;  // VCOM's low eight bits, in 10 mV.
constexpr std::uint8_t kVcom2 = 0x04;  // VCOM's ninth bit, and the bits the firmware never sets.
constexpr std::uint8_t kInterrupts1 = 0x07;
constexpr std::uint8_t kInterrupts2 = 0x08;
constexpr std::uint8_t kThermistor = 0x0D;  // TMST1.
constexpr std::uint8_t kPowerGood = 0x0F;
constexpr std::uint8_t kRevision = 0x10;

constexpr std::uint8_t kEnableAll = 0x3F;       // ENABLE: V3P3_EN and every rail's.
constexpr unsigned kVcom2Kept = 0x1EU;          // AVG and the unused bits; ACQ, PROG and HiZ cleared.
constexpr unsigned kVcomHigh = 0x01U;           // VCOM2's VCOM[8].
constexpr unsigned kVcomAcquire = 0x80U;        // VCOM2's ACQ: measure the kick-back voltage.
constexpr unsigned kVcomFloat = 0x20U;          // VCOM2's HiZ.
constexpr unsigned kVcomAverageEight = 0x18U;   // VCOM2's AVG: eight conversions.
constexpr unsigned kVcomAcquired = 0x02U;       // INT1's ACQC.
constexpr std::uint8_t kReadThermistor = 0x80;  // TMST1's READ_THERM.
constexpr unsigned kEndOfConversion = 0x01U;    // INT2's EOC.
constexpr unsigned kEveryRailGood = 0xFAU;      // VB, VDDH, VN, VPOS, VEE and VNEG.
constexpr unsigned kMostVcomSteps = 0x1FFU;     // VCOM's nine bits.

constexpr std::array<std::uint8_t, 4> kRevisions = {0x45, 0x55, 0x65, 0x66};

// The timeout for each wait. The rails come up in four steps of about 6 ms
// after the boost converters; they go down in four, and the negative
// converter stays up 100 ms afterward to discharge them.
constexpr std::uint64_t kWakeUs = 50'000;
constexpr std::uint64_t kConversionUs = 20'000;
constexpr std::uint64_t kRailsUpUs = 200'000;
constexpr std::uint64_t kRailsDownUs = 400'000;
constexpr std::uint32_t kPollUs = 1'000;

// How many times a power-down tries to lower a line, kPollUs apart.
constexpr int kLowerTries = 3;

// A register's value as unsigned, for masking.
constexpr unsigned Bits(std::uint8_t value) noexcept { return value; }

constexpr std::uint16_t Millivolts(std::uint8_t low, std::uint8_t high) noexcept {
  return static_cast<std::uint16_t>((((Bits(high) & kVcomHigh) << 8U) | Bits(low)) * 10U);
}

}  // namespace

bool Tps65185::Raise(unsigned lines) noexcept {
  // Whether or not the expander confirms the change, it may have made it.
  awake_ = true;
  if (!port_.SetLines(lines)) {
    return false;
  }
  lines_ = lines;
  return true;
}

bool Tps65185::Lower(unsigned lines) noexcept {
  lines_ &= lines;
  return TryAgain(kLowerTries, [this, lines] { return port_.SetLines(lines); }, [this] { port_.WaitUs(kPollUs); });
}

bool Tps65185::Fail(Report& report, const char* step) noexcept {
  report.failed = step;
  (void)port_.Read(kInterrupts1, report.faults1);
  (void)port_.Read(kInterrupts2, report.faults2);
  Report down;
  (void)Down(down);
  return false;
}

// Reads the chip's revision until it is one of a TPS65185's. On an E-Ink 4
// Plus, one wake in about 200 answered with another byte at first, so a byte
// that is no revision is read again until the chip has had its time to wake.
bool Tps65185::Wake(Report& report) noexcept {
  const std::uint64_t woke = port_.NowUs();
  for (;;) {
    if (port_.Read(kRevision, report.revision)) {
      report.answered = true;
      if (std::ranges::contains(kRevisions, report.revision)) {
        return true;
      }
    }
    if (port_.NowUs() - woke > kWakeUs) {
      return false;
    }
    port_.WaitUs(kPollUs);
  }
}

// Sets VCOM, in nine bits of 10 mV steps, and keeps VCOM2's other bits.
bool Tps65185::SendVcom(Report& report) noexcept {
  const unsigned steps = (static_cast<unsigned>(vcomMv_) + 5U) / 10U;
  std::uint8_t vcom2 = 0;
  if (steps > kMostVcomSteps || !port_.Write(kVcom1, static_cast<std::uint8_t>(steps & 0xFFU)) ||
      !port_.Read(kVcom2, vcom2) ||
      !port_.Write(kVcom2, static_cast<std::uint8_t>((Bits(vcom2) & kVcom2Kept) | ((steps >> 8U) & kVcomHigh)))) {
    return Fail(report, "setting VCOM");
  }
  if (checks_.readVcomBack) {
    std::uint8_t low = 0;
    std::uint8_t high = 0;
    if (!port_.Read(kVcom1, low) || !port_.Read(kVcom2, high)) {
      return Fail(report, "reading VCOM back");
    }
    report.vcomMv = Millivolts(low, high);
  }
  return true;
}

// Reads the chip's thermistor input. It requests a conversion and waits for
// INT2's end of conversion, which is latched (TMST1's CONV_END reads 1 before
// a conversion has begun as well as after it). It reads INT2 first, which
// clears it. A failure leaves the temperature unread and nothing else.
void Tps65185::ReadTemperature(Report& report) noexcept {
  std::uint8_t flags = 0;
  if (!port_.Read(kInterrupts2, flags) || !port_.Write(kThermistor, kReadThermistor)) {
    return;
  }
  const std::uint64_t asked = port_.NowUs();
  flags = 0;
  while (port_.Read(kInterrupts2, flags) && (Bits(flags) & kEndOfConversion) == 0 &&
         port_.NowUs() - asked < kConversionUs) {
    port_.WaitUs(kPollUs);
  }
  std::uint8_t degrees = 0;
  if ((Bits(flags) & kEndOfConversion) != 0 && port_.Read(kTemperature, degrees)) {
    // Degrees, in two's complement.
    report.temperatureC = degrees < 0x80 ? static_cast<int>(degrees) : static_cast<int>(degrees) - 256;
    report.temperatureRead = true;
  }
}

bool Tps65185::Up(Report& report, bool driveVcom) noexcept {
  report = {};
  if (up_) {
    return true;
  }
  // Wake the chip with nothing powered, so that its I2C answers.
  if (!Raise(kWakeUp)) {
    return Fail(report, "WAKEUP");
  }
  if (!Wake(report)) {
    return Fail(report, report.answered ? "waking: not a TPS65185" : "waking: no answer at 0x68");
  }
  if (!SendVcom(report)) {
    return false;
  }
  if (checks_.readTemperature) {
    ReadTemperature(report);
  }

  // Bring up the rails with a rising edge on PWRUP; then switch on the
  // panel's 3.3 V and every rail's own enable at once.
  if (!Raise(kWakeUp | kPowerUp)) {
    return Fail(report, "PWRUP");
  }
  const std::uint64_t raised = port_.NowUs();
  if (!port_.Write(kEnable, kEnableAll)) {
    return Fail(report, "switching on the rails and the panel's 3.3 V");
  }
  while (!port_.Read(kPowerGood, report.powerGood) || (Bits(report.powerGood) & kEveryRailGood) != kEveryRailGood) {
    if (port_.NowUs() - raised > kRailsUpUs) {
      return Fail(report, "the rails did not come up");
    }
    port_.WaitUs(kPollUs);
  }
  report.railsUpUs = static_cast<std::uint32_t>(port_.NowUs() - raised);

  // Drive VCOM, unless it is to be measured.
  if (driveVcom) {
    if (!Raise(kWakeUp | kPowerUp | kVcomControl)) {
      return Fail(report, "VCOM_CTRL");
    }
    port_.WaitUs(kPollUs);
  }
  up_ = true;
  return true;
}

bool Tps65185::UpToMeasureVcom(Report& report) noexcept {
  if (!Up(report, false)) {
    return false;
  }
  // Even a write that fails may have reached the chip, so Down() stops VCOM
  // floating from here on.
  floating_ = true;
  std::uint8_t vcom2 = 0;
  if (!port_.Read(kVcom2, vcom2) ||
      !port_.Write(kVcom2, static_cast<std::uint8_t>((Bits(vcom2) & (kVcom2Kept | kVcomHigh)) | kVcomFloat |
                                                     kVcomAverageEight))) {
    return Fail(report, "letting VCOM float");
  }
  return true;
}

bool Tps65185::StartVcomMeasurement() noexcept {
  std::uint8_t flags = 0;
  std::uint8_t vcom2 = 0;
  // Read INT1 first, which clears it, so that ACQC belongs to this
  // measurement.
  return floating_ && port_.Read(kInterrupts1, flags) && port_.Read(kVcom2, vcom2) &&
         port_.Write(kVcom2, static_cast<std::uint8_t>((Bits(vcom2) & (kVcom2Kept | kVcomHigh)) | kVcomFloat |
                                                       kVcomAverageEight | kVcomAcquire));
}

bool Tps65185::VcomMeasured(bool& done, std::uint16_t& mv) noexcept {
  done = false;
  std::uint8_t flags = 0;
  if (!floating_ || !port_.Read(kInterrupts1, flags)) {
    return false;
  }
  if ((Bits(flags) & kVcomAcquired) == 0) {
    return true;
  }
  std::uint8_t low = 0;
  std::uint8_t high = 0;
  if (!port_.Read(kVcom1, low) || !port_.Read(kVcom2, high)) {
    return false;
  }
  mv = Millivolts(low, high);
  done = true;
  return true;
}

bool Tps65185::Down(Report& report) noexcept {
  up_ = false;
  if (!awake_) {
    return true;
  }
  if (lines_ != 0) {
    // Switch off the drivers and VCOM first, then the rails, which go down in
    // the chip's fixed order.
    (void)Lower(lines_ & (kWakeUp | kPowerUp));
    const bool lowered = Lower(kWakeUp);
    const std::uint64_t since = port_.NowUs();
    // The rails fall only once PWRUP has: without that, waiting for them
    // would only keep them up for longer.
    while (lowered && port_.NowUs() - since <= kRailsDownUs) {
      if (port_.Read(kPowerGood, report.powerGood) && (Bits(report.powerGood) & kEveryRailGood) == 0) {
        report.railsSeenDown = true;
        break;
      }
      port_.WaitUs(kPollUs);
    }
    report.railsDownUs = static_cast<std::uint32_t>(port_.NowUs() - since);
    // Stop VCOM floating, as the datasheet's calibration procedure ends.
    if (floating_) {
      std::uint8_t vcom2 = 0;
      if (port_.Read(kVcom2, vcom2)) {
        (void)port_.Write(kVcom2, static_cast<std::uint8_t>(Bits(vcom2) & (kVcom2Kept | kVcomHigh)));
      }
    }
    if (!report.railsSeenDown && report.failed == nullptr) {
      report.failed = "the rails were not seen to go down";
    }
  }
  floating_ = false;
  // Put the chip to sleep, whatever the rails reported: asleep, it switches
  // everything off itself, including the panel's 3.3 V.
  if (!Lower(0)) {
    report.failed = "putting the chip to sleep";
    return false;
  }
  awake_ = false;
  return true;
}

}  // namespace bn::hw

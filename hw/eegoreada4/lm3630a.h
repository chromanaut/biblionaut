#pragma once

#include <cstdint>

namespace bn::hw {

// Controls TI's LM3630A, which drives the front light of the Eegoread A4: warm
// LEDs on bank A, and cool LEDs on bank B (docs/eegoreada4.md, The front
// light).
//
// The caller provides the bus and the enable pin (Port), which must outlast
// this object. Call Probe() first, and Set() only if it returned true. Only one
// task may call at a time.
class Lm3630a {
 public:
  static constexpr std::uint8_t kAddress = 0x36;
  // The brightness code of each bank. 0 is off.
  struct Codes {
    std::uint8_t warm;
    std::uint8_t cool;

    bool operator==(const Codes&) const = default;
  };

  // Each function that returns a bool returns false if it failed.
  class Port {
   public:
    virtual bool Enable(bool high) noexcept = 0;
    virtual bool Write(std::uint8_t reg, std::uint8_t value) noexcept = 0;
    virtual bool Read(std::uint8_t reg, std::uint8_t& value) noexcept = 0;
    virtual void Wait(unsigned ms) noexcept = 0;

   protected:
    ~Port() = default;
  };

  explicit Lm3630a(Port& port) noexcept : port_(port) {}

  // Returns whether the chip answers with its reset values. Leaves the LEDs and
  // the enable pin off.
  [[nodiscard]] bool Probe() noexcept;
  // Returns the codes for a brightness, out of core::kLightWhole, and a warmth,
  // out of core::kWarmthMost.
  static Codes Mix(std::uint16_t thousandths, std::uint8_t warmth) noexcept;
  // Sets the light to a brightness and a warmth, as for Mix(). A brightness of
  // 0 switches the chip off at its enable pin. So does any fault or failed
  // transfer, after which this returns false.
  [[nodiscard]] bool Set(std::uint16_t thousandths, std::uint8_t warmth) noexcept;

 private:
  bool Matches(std::uint8_t reg, std::uint8_t value) noexcept;
  bool Program(std::uint8_t reg, std::uint8_t value) noexcept;
  bool Reset() noexcept;
  bool Wake() noexcept;
  bool Healthy() noexcept;
  bool StartupHealthy(std::uint8_t allowed) noexcept;
  bool Drive(Codes next) noexcept;

  Port& port_;
  Codes active_{};
};

}  // namespace bn::hw

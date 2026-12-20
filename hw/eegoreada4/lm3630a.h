#pragma once

#include <cstdint>

namespace bn::hw {

// The A4 connects the warm string to bank A and the cool one to B.
// One caller at a time, including when the reader goes to sleep.
class Lm3630a {
 public:
  static constexpr std::uint8_t kAddress = 0x36;
  struct Codes {
    std::uint8_t warm;
    std::uint8_t cool;

    bool operator==(const Codes&) const = default;
  };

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

  // Probe once with both outputs off. The Lite has no light.
  [[nodiscard]] bool Probe() noexcept;
  static Codes Mix(std::uint16_t thousandths, std::uint8_t warmth) noexcept;
  // Zero and any failure lower the hardware enable pin.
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

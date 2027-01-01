#include "parts/bare_i2c.h"

#include <cstdint>

namespace bn::hw {

namespace {

// The bit that ends an address: 1 to read, 0 to write.
constexpr unsigned kReadBit = 1U;
constexpr unsigned kTopBit = 0x80U;
constexpr std::uint8_t kEveryLine = 0xFF;
// The most clocks that a part needs to reach the end of its byte: eight bits
// and the acknowledgment.
constexpr int kClocksToFree = 9;

}  // namespace

// Releases the clock, and waits until it is high, because a part may hold it
// low until it is ready. Returns false if it stays low.
bool BareI2c::RaiseClock() noexcept {
  pins_.SetClock(true);
  pins_.HalfBit();
  for (int waited = 0; !pins_.Clock(); ++waited) {
    if (waited == kMostStretch) {
      return false;
    }
    pins_.HalfBit();
  }
  return true;
}

// Sends a start or a repeated start: the data line falls while the clock is
// high. Returns false if a part holds either line low. Without this check, a
// data line that is stuck low would read as the acknowledgment of every byte.
bool BareI2c::Start() noexcept {
  pins_.SetData(true);
  pins_.HalfBit();
  if (!RaiseClock() || !pins_.Data()) {
    return false;
  }
  pins_.SetData(false);
  pins_.HalfBit();
  pins_.SetClock(false);
  pins_.HalfBit();
  return true;
}

// Sends a stop: the data line rises while the clock is high.
void BareI2c::Stop() noexcept {
  pins_.SetData(false);
  pins_.HalfBit();
  (void)RaiseClock();
  pins_.SetData(true);
  pins_.HalfBit();
}

void BareI2c::Free() noexcept {
  pins_.SetData(true);
  pins_.HalfBit();
  for (int clock = 0; clock < kClocksToFree && !pins_.Data(); ++clock) {
    pins_.SetClock(false);
    pins_.HalfBit();
    (void)RaiseClock();
  }
}

// Sends a byte, highest bit first. Returns whether the part acknowledged it.
bool BareI2c::SendByte(std::uint8_t byte) noexcept {
  for (unsigned bit = kTopBit; bit != 0; bit >>= 1U) {
    pins_.SetData((unsigned{byte} & bit) != 0);
    pins_.HalfBit();
    if (!RaiseClock()) {
      return false;
    }
    pins_.SetClock(false);
  }
  pins_.SetData(true);
  pins_.HalfBit();
  if (!RaiseClock()) {
    return false;
  }
  const bool acknowledged = !pins_.Data();
  pins_.SetClock(false);
  pins_.HalfBit();
  return acknowledged;
}

// Reads one byte, and does not acknowledge it, so that the part sends no more.
bool BareI2c::ReadByte(std::uint8_t& byte) noexcept {
  unsigned value = 0;
  pins_.SetData(true);
  for (int bit = 0; bit < 8; ++bit) {
    pins_.HalfBit();
    if (!RaiseClock()) {
      return false;
    }
    value = (value << 1U) | (pins_.Data() ? 1U : 0U);
    pins_.SetClock(false);
  }
  pins_.HalfBit();
  if (!RaiseClock()) {
    return false;
  }
  pins_.SetClock(false);
  pins_.HalfBit();
  byte = static_cast<std::uint8_t>(value);
  return true;
}

bool BareI2c::Write(std::uint8_t address, std::uint8_t reg, std::uint8_t value) noexcept {
  const bool sent =
      Start() && SendByte(static_cast<std::uint8_t>(unsigned{address} << 1U)) && SendByte(reg) && SendByte(value);
  Stop();
  return sent;
}

bool BareI2c::Read(std::uint8_t address, std::uint8_t reg, std::uint8_t& value) noexcept {
  const unsigned written = unsigned{address} << 1U;
  const bool read = Start() && SendByte(static_cast<std::uint8_t>(written)) && SendByte(reg) && Start() &&
                    SendByte(static_cast<std::uint8_t>(written | kReadBit)) && ReadByte(value);
  Stop();
  return read;
}

bool BareI2c::LowerLines(std::uint8_t address, std::uint8_t outputs, std::uint8_t lines) noexcept {
  for (int tried = 0; tried < kTries; ++tried) {
    Free();
    std::uint8_t levels = 0;
    if (lines != kEveryLine && !Read(address, outputs, levels)) {
      levels = 0;
    }
    if (Write(address, outputs, static_cast<std::uint8_t>(unsigned{levels} & ~unsigned{lines}))) {
      return true;
    }
  }
  return false;
}

}  // namespace bn::hw

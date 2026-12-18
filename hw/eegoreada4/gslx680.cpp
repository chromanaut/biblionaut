#include "eegoreada4/gslx680.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

#include "core/input.h"
#include "hw/touch_turns.h"

namespace bn::hw {
namespace {

using Port = Gslx680::Port;
using Pair = std::array<std::uint8_t, 8>;
constexpr std::uint32_t kSignature = 0x47534C3D;
constexpr std::uint32_t kBaselineScans = 64;
constexpr std::uint32_t kBezel = 0xFFFFFFFFU;

std::uint32_t Word(const Pair& bytes, std::size_t offset) noexcept {
  return std::uint32_t{bytes[offset]} | (std::uint32_t{bytes[offset + 1]} << 8U) |
         (std::uint32_t{bytes[offset + 2]} << 16U) | (std::uint32_t{bytes[offset + 3]} << 24U);
}

bool Set(Port& port, std::uint8_t reg, std::uint8_t value, unsigned delayMs) noexcept {
  if (!port.Write(reg, {&value, 1})) {
    return false;
  }
  if (delayMs != 0) {
    port.Wait(delayMs);
  }
  return true;
}

bool Halt(Port& port) noexcept {
  constexpr std::array<std::uint8_t, 4> kZero{};
  if (!Set(port, 0xE0, 0x88, 20) || !Set(port, 0xE4, 4, 10) || !port.Write(0xBC, kZero)) {
    return false;
  }
  port.Wait(10);
  return true;
}

// Keep the reset sequence and timing used to test this program on the Lite.
// The first read primes the page selector and may fail just after reset.
bool Prepare(Port& port) noexcept {
  std::array<std::uint8_t, 1> page{};
  if (!port.Reset()) {
    return false;
  }
  (void)port.Read(0xF0, page);
  port.Wait(2);
  if (!Set(port, 0xF0, 0x12, 2) || !port.Read(0xF0, page)) {
    return false;
  }
  for (int pass = 0; pass < 2; ++pass) {
    if (!Set(port, 0xE0, 0x88, 20) || !Set(port, 0x80, 3, 5) || !Set(port, 0xE4, 4, 5) || !Set(port, 0xE0, 0, 20) ||
        !Halt(port) || (pass == 0 && !Halt(port))) {
      return false;
    }
  }
  return true;
}

}  // namespace

bool Gslx680::Start(Port& port, std::span<const std::uint8_t> program) noexcept {
  *this = {};
  if (program.size() != kProgramBytes || !Prepare(port)) {
    return false;
  }
  for (std::size_t i = 0; i < program.size(); i += kPageBytes) {
    if (program[i] != i / kPageBytes || !Set(port, 0xF0, program[i], 0) || !port.Write(0, program.subspan(i + 1, 64)) ||
        !port.Write(0x40, program.subspan(i + 65, 64))) {
      return false;
    }
  }
  if (!Set(port, 0xE0, 0, 0)) {
    return false;
  }
  // A prior signature can survive reset. Require a live, advancing heartbeat.
  std::uint32_t previous = 0;
  for (unsigned attempt = 0; attempt < 100; ++attempt) {
    port.Wait(20);
    Pair state{};
    if (!port.Read(0xB0, state)) {
      return false;
    }
    const auto scan = Word(state, 4);
    if (Word(state, 0) == kSignature && scan > kBaselineScans) {
      if (previous != 0 && scan > previous) {
        lastScan_ = previous;
        failed_ = false;
        return true;
      }
      previous = scan;
    } else {
      previous = 0;
    }
  }
  return false;
}

std::optional<core::InputEvent> Gslx680::Miss(std::uint64_t nowUs) noexcept {
  // A stalled controller must neither hold a finger forever nor turn the
  // same finger into a second tap. Leave the keys running on persistent faults.
  if (++failures_ >= 3) {
    failed_ = true;
    waitForClear_ = false;
    return finger_.Lift(nowUs);
  }
  return std::nullopt;
}

std::optional<core::InputEvent> Gslx680::Read(Port& port, std::uint64_t nowUs) noexcept {
  if (failed_) {
    return std::nullopt;
  }
  for (int attempt = 0; attempt < 4; ++attempt) {
    Pair report{};
    Pair check{};
    if (!port.Read(0x80, report) || !port.Read(0x80, check)) {
      break;
    }
    const auto scan = Word(report, 0);
    if (scan == 0 || report != check) {
      continue;  // The controller replaced the report between reads.
    }
    Pair state{};
    if (!port.Read(0xB0, state)) {
      break;
    }
    if (Word(state, 0) != kSignature || scan < lastScan_) {
      failed_ = true;  // The program stopped or restarted.
      return finger_.Lift(nowUs);
    }
    if (Word(state, 4) != scan) {
      continue;  // Another scan finished while we checked the heartbeat.
    }
    if (scan == lastScan_) {
      break;
    }
    const auto point = Word(report, 4);
    const auto x = static_cast<std::uint16_t>(point >> 16U);
    const auto y = static_cast<std::uint16_t>(point);
    if (point != 0 && point != kBezel && (x < 32 || x > 608 || y < 32 || y > 864)) {
      break;
    }
    lastScan_ = scan;
    failures_ = 0;
    if (point == 0 || point == kBezel || waitForClear_) {
      // No Home on the Lite. A slide onto the page from the bezel must
      // not start a new gesture before the finger actually lifts.
      waitForClear_ = point != 0;
      return finger_.Lift(nowUs);
    }
    constexpr TouchFrame kFrame{.xMax = 640, .yMax = 896};
    return finger_.Down(PlaceOnPage(x, y, kFrame), nowUs);
  }
  return Miss(nowUs);
}

}  // namespace bn::hw

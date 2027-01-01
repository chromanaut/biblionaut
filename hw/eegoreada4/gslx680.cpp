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
using Burst = std::array<std::uint8_t, 24>;
constexpr std::uint32_t kSignature = 0x47534C47;
constexpr std::uint32_t kBaselineScans = 64;
constexpr std::uint32_t kHome = 0x03A01020;

std::uint32_t Word(std::span<const std::uint8_t> bytes, std::size_t offset) noexcept {
  return std::uint32_t{bytes[offset]} | (std::uint32_t{bytes[offset + 1]} << 8U) |
         (std::uint32_t{bytes[offset + 2]} << 16U) | (std::uint32_t{bytes[offset + 3]} << 24U);
}

struct Report {
  std::uint32_t scan = 0;
  unsigned count = 0;
  bool cancel = false;
  bool home = false;
  unsigned id = 0;
  PagePlace place;  // The last screen contact. Valid only if `id` is not 0.
};

std::optional<Report> Decode(const Burst& bytes) noexcept {
  const auto header = Word(bytes, 0);
  Report report;
  report.scan = Word(bytes, 16);
  report.count = header & 0xFFU;
  report.cancel = (header & 0x100U) != 0;
  if ((header & 0x7E00U) != 0 || report.count > 3) {
    return std::nullopt;
  }
  for (unsigned i = 0; i < 3; ++i) {
    const auto slot = Word(bytes, 4 + 4 * i);
    if (i >= report.count) {
      if (slot != 0) {
        return std::nullopt;
      }
      continue;
    }
    if (slot == kHome && i + 1 == report.count) {
      report.home = true;
      continue;
    }
    // The program lists the screen contacts in the order of their IDs, 1 and 2,
    // and then Home.
    const auto id = slot >> 28U;
    const auto x = static_cast<std::uint16_t>(slot);
    const auto rawX = (slot >> 16U) & 0xFFFU;
    if (report.cancel || id <= report.id || id > 2 || x < 32 || x > 608 || rawX < 32 || rawX > 864) {
      return std::nullopt;
    }
    report.id = id;
    constexpr TouchFrame kFrame{.xMax = 640, .yMax = 896};
    report.place = PlaceOnPage(x, static_cast<std::uint16_t>(896 - rawX), kFrame);
  }
  return report;
}

std::optional<Report> ReadReport(Port& port) noexcept {
  for (unsigned attempt = 0; attempt < 4; ++attempt) {
    Burst bytes{};
    if (!port.Read(0x80, bytes)) {
      break;
    }
    // The program invalidates the trailer before it changes a report, and
    // writes the header last. If the two match, the report did not change
    // during the read.
    const auto header = Word(bytes, 0);
    if ((header & 0x8000U) != 0 && header == Word(bytes, 20) && (header >> 16U) == (Word(bytes, 16) & 0xFFFFU)) {
      return Decode(bytes);
    }
  }
  return std::nullopt;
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

// Resets the controller and prepares it for the program. Keep this sequence and
// its timing, with which the program was tested on an A4 Lite. The first read
// prepares the page selector, and may fail just after a reset.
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

bool Gslx680::Start(Port& port, std::span<const std::uint8_t> program, bool hasLight) noexcept {
  *this = {};
  hasLight_ = hasLight;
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
  // The signature of an earlier run can survive a reset, so it does not prove
  // that the program runs. Also require the scan counter to advance.
  std::uint32_t previous = 0;
  for (unsigned attempt = 0; attempt < 100; ++attempt) {
    port.Wait(20);
    std::array<std::uint8_t, 8> state{};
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

std::optional<core::InputEvent> Gslx680::Cancel(std::uint64_t nowUs) noexcept {
  home_ = {};
  waitForClear_ = !failed_;
  auto event = finger_.Lift(nowUs);
  if (event) {
    event->kind = core::InputEventKind::kTouchCancel;
  }
  return event;
}

std::optional<core::InputEvent> Gslx680::Miss(std::uint64_t nowUs) noexcept {
  if (++failures_ >= 3) {
    failed_ = true;
    return Cancel(nowUs);
  }
  return std::nullopt;
}

std::optional<core::InputEvent> Gslx680::Read(Port& port, std::uint64_t nowUs) noexcept {
  if (failed_) {
    return std::nullopt;
  }
  const auto report = ReadReport(port);
  if (!report || report->scan == lastScan_) {
    return Miss(nowUs);
  }
  if (report->scan - lastScan_ >= 0x80000000U) {
    failed_ = true;  // The counter went back, so the controller restarted. A wrap is not a restart.
    return Cancel(nowUs);
  }
  lastScan_ = report->scan;
  failures_ = 0;

  if (!report->cancel && report->count == 0) {
    waitForClear_ = false;
    if (home_.IsDown()) {
      return home_.Read(false, nowUs, hasLight_);
    }
    return finger_.Lift(nowUs);
  }
  // Read() follows one contact. After a second contact, a change of ID, or
  // a slide between the screen and the bezel, no gesture may begin until
  // nothing is on the glass.
  if (waitForClear_ || report->cancel || report->count != 1 || (home_.IsDown() && !report->home) ||
      (finger_.IsDown() && report->id != fingerId_)) {
    return Cancel(nowUs);
  }
  if (report->home) {
    return home_.Read(true, nowUs, hasLight_);
  }
  fingerId_ = report->id;
  return finger_.Down(report->place, nowUs);
}

}  // namespace bn::hw

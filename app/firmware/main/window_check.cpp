#include "window_check.h"

#include <esp_rom_sys.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "core/display.h"
#include "hw/plane_controller.h"
#include "hw/platform.h"

namespace bn::firmware {

namespace {

// How many whole rows the check writes or reads back at a time.
constexpr std::size_t kBandRows = 80;
// The most bytes in a row of a panel that the check supports, the X4's.
constexpr std::size_t kMostRowBytes = 100;

using Windows = std::array<hw::DisplayWindow, 8>;

// The windows that the check writes over a filled plane: the four corners, a
// column of bytes as tall as the panel, and a few others.
Windows OddWindows(core::DisplaySize size) noexcept {
  const auto lastRow = static_cast<std::uint16_t>(size.height - 1);
  const auto lastByte = static_cast<std::uint16_t>(size.RowBytes() - 1);
  return {{
      {.firstRow = 0, .rows = 1, .firstByte = 0, .bytes = 1},
      {.firstRow = 0, .rows = 1, .firstByte = lastByte, .bytes = 1},
      {.firstRow = lastRow, .rows = 1, .firstByte = 0, .bytes = 1},
      {.firstRow = lastRow, .rows = 1, .firstByte = lastByte, .bytes = 1},
      {.firstRow = 101, .rows = 37, .firstByte = 13, .bytes = 3},
      {.firstRow = 200, .rows = 80, .firstByte = 50, .bytes = static_cast<std::uint16_t>(lastByte + 1 - 50)},
      {.firstRow = 7, .rows = 9, .firstByte = static_cast<std::uint16_t>(lastByte - 1), .bytes = 2},
      {.firstRow = 0, .rows = size.height, .firstByte = 57, .bytes = 1},
  }};
}

alignas(4) std::array<std::uint8_t, kBandRows * kMostRowBytes> buffer{};

// Returns the byte of `seed`'s pattern at a position.
std::uint8_t PatternAt(std::uint32_t seed, std::size_t row, std::size_t byte) noexcept {
  std::uint32_t x = (static_cast<std::uint32_t>(row) * 131U) + (static_cast<std::uint32_t>(byte) * 7919U) + seed;
  x ^= x >> 7U;
  x *= 0x2545F491U;
  x ^= x >> 13U;
  return static_cast<std::uint8_t>(x >> 24U);
}

bool Inside(const hw::DisplayWindow& window, std::size_t row, std::size_t byte) noexcept {
  return row >= window.firstRow && row < std::size_t{window.firstRow} + window.rows && byte >= window.firstByte &&
         byte < std::size_t{window.firstByte} + window.bytes;
}

const char* PlaneName(hw::DisplayPlane plane) noexcept { return plane == hw::DisplayPlane::kNew ? "new" : "old"; }

// Lets the other tasks run. The watchdog stops the firmware if the idle task does
// not run for a few seconds.
void LetOthersRun() noexcept { vTaskDelay(1); }

void WaitForPanel(hw::PlaneController& display) noexcept {
  const std::int64_t began = esp_timer_get_time();
  while (display.Busy() && esp_timer_get_time() - began < 10000000) {
    LetOthersRun();
  }
  LetOthersRun();
}

// Fills `window` of a plane with `seed`'s pattern. Returns false if the panel
// rejects the write.
bool WriteWindow(hw::PlaneController& display, hw::DisplayPlane plane, hw::DisplayWindow window,
                 std::uint32_t seed) noexcept {
  const std::span<std::uint8_t> data = std::span(buffer).first(window.Size());
  for (std::size_t row = 0; row < window.rows; ++row) {
    for (std::size_t byte = 0; byte < window.bytes; ++byte) {
      data[(row * window.bytes) + byte] = PatternAt(seed, window.firstRow + row, window.firstByte + byte);
    }
  }
  return display.WriteWindow(plane, window, data);
}

// Fills a plane with `seed`'s pattern in whole rows. Returns false if the panel
// rejects a write, as the other two functions do.
bool FillByRows(hw::PlaneController& display, hw::DisplayPlane plane, std::uint32_t seed) noexcept {
  const core::DisplaySize size = display.Size();
  const std::size_t rowBytes = size.RowBytes();
  for (std::size_t first = 0; first < size.height; first += kBandRows) {
    // The X3's height is not a multiple of kBandRows, so its last band is shorter.
    const std::size_t rows = std::min(kBandRows, size.height - first);
    const std::span<std::uint8_t> band = std::span(buffer).first(rows * rowBytes);
    for (std::size_t row = 0; row < rows; ++row) {
      for (std::size_t byte = 0; byte < rowBytes; ++byte) {
        band[(row * rowBytes) + byte] = PatternAt(seed, first + row, byte);
      }
    }
    if (!display.WriteRows(plane, static_cast<std::uint16_t>(first), band)) {
      return false;
    }
  }
  return true;
}

// Fills a plane in windows one byte wide and as tall as the panel.
bool FillByColumns(hw::PlaneController& display, hw::DisplayPlane plane, std::uint32_t seed) noexcept {
  const core::DisplaySize size = display.Size();
  for (std::size_t byte = 0; byte < size.RowBytes(); ++byte) {
    if (!WriteWindow(display, plane,
                     {.firstRow = 0, .rows = size.height, .firstByte = static_cast<std::uint16_t>(byte), .bytes = 1},
                     seed)) {
      return false;
    }
  }
  return true;
}

// Fills a plane in windows of eight rows, as wide as the panel.
bool FillByEights(hw::PlaneController& display, hw::DisplayPlane plane, std::uint32_t seed) noexcept {
  const core::DisplaySize size = display.Size();
  for (std::size_t row = 0; row < size.height; row += 8) {
    if (!WriteWindow(display, plane,
                     {.firstRow = static_cast<std::uint16_t>(row),
                      .rows = 8,
                      .firstByte = 0,
                      .bytes = static_cast<std::uint16_t>(size.RowBytes())},
                     seed)) {
      return false;
    }
  }
  return true;
}

// Reads a plane back, and logs to the console whether it holds `seed`'s pattern.
// If `odd` is true, OddWindows() must hold the pattern of `oddSeed` instead.
void Check(hw::PlaneController& display, hw::DisplayPlane plane, const char* how, std::uint32_t seed, bool odd,
           std::uint32_t oddSeed, std::int64_t writeUs) noexcept {
  const core::DisplaySize size = display.Size();
  const std::size_t rowBytes = size.RowBytes();
  const Windows oddWindows = OddWindows(size);
  std::size_t wrong = 0;
  std::size_t firstRow = 0;
  std::size_t firstByte = 0;
  unsigned got = 0;
  unsigned wanted = 0;
  bool read = true;
  for (std::size_t first = 0; read && first < size.height; first += kBandRows) {
    const std::size_t rows = std::min(kBandRows, size.height - first);
    const std::span<std::uint8_t> band = std::span(buffer).first(rows * rowBytes);
    LetOthersRun();
    read = display.ReadRows(plane, static_cast<std::uint16_t>(first), band);
    for (std::size_t row = 0; read && row < rows; ++row) {
      for (std::size_t byte = 0; byte < rowBytes; ++byte) {
        bool inOdd = false;
        for (const hw::DisplayWindow& window : oddWindows) {
          inOdd = inOdd || (odd && Inside(window, first + row, byte));
        }
        const std::uint8_t expected = PatternAt(inOdd ? oddSeed : seed, first + row, byte);
        const std::uint8_t found = band[(row * rowBytes) + byte];
        if (found != expected) {
          if (wrong == 0) {
            firstRow = first + row;
            firstByte = byte;
            got = found;
            wanted = expected;
          }
          ++wrong;
        }
      }
    }
  }
  if (!read) {
    // The X3's driver cannot read the controller's memory. The check then reports
    // only that the driver accepted the write, and its time.
    esp_rom_printf("window check: %s plane, %s: written in %u us; the check cannot read the plane back\n",
                   PlaneName(plane), how, static_cast<unsigned>(writeUs));
    return;
  }
  if (wrong == 0) {
    esp_rom_printf("window check: %s plane, %s: correct, written in %u us\n", PlaneName(plane), how,
                   static_cast<unsigned>(writeUs));
  } else {
    esp_rom_printf(
        "window check: %s plane, %s: WRONG in %u bytes, the first at row %u byte %u (0x%02x, not 0x%02x); "
        "written in %u us\n",
        PlaneName(plane), how, static_cast<unsigned>(wrong), static_cast<unsigned>(firstRow),
        static_cast<unsigned>(firstByte), got, wanted, static_cast<unsigned>(writeUs));
  }
}

using Fill = bool (*)(hw::PlaneController&, hw::DisplayPlane, std::uint32_t) noexcept;

void Try(hw::PlaneController& display, hw::DisplayPlane plane, const char* how, Fill fill,
         std::uint32_t seed) noexcept {
  WaitForPanel(display);
  const std::int64_t began = esp_timer_get_time();
  const bool written = fill(display, plane, seed);
  const std::int64_t took = esp_timer_get_time() - began;
  if (!written) {
    esp_rom_printf("window check: %s plane, %s: the panel rejected the write\n", PlaneName(plane), how);
    return;
  }
  Check(display, plane, how, seed, false, 0, took);
}

}  // namespace

void RunWindowCheck() noexcept {
  hw::PlaneController& display = hw::SystemPlaneController();
  if (!display.Start()) {
    esp_rom_printf("window check: the panel did not start\n");
    return;
  }
  const core::DisplaySize size = display.Size();
  esp_rom_printf("window check: a panel of %u by %u, %u bytes per row\n", static_cast<unsigned>(size.width),
                 static_cast<unsigned>(size.height), static_cast<unsigned>(size.RowBytes()));
  if (size.RowBytes() > kMostRowBytes) {
    esp_rom_printf("window check: the check supports rows of at most %u bytes\n", static_cast<unsigned>(kMostRowBytes));
    return;
  }
  const Windows oddWindows = OddWindows(size);
  std::uint32_t seed = 1;
  for (const hw::DisplayPlane plane : {hw::DisplayPlane::kNew, hw::DisplayPlane::kOld}) {
    // Use another pattern for each write, so that the check notices a write that
    // changed nothing.
    for (int round = 0; round < 2; ++round) {
      Try(display, plane, "whole rows", FillByRows, seed++);
      Try(display, plane, "columns one byte wide", FillByColumns, seed++);
      Try(display, plane, "eight rows at a time", FillByEights, seed++);
    }
    WaitForPanel(display);
    const std::uint32_t base = seed++;
    const std::uint32_t over = seed++;
    if (!FillByRows(display, plane, base)) {
      esp_rom_printf("window check: %s plane: the panel rejected the write in whole rows\n", PlaneName(plane));
      continue;
    }
    const std::int64_t began = esp_timer_get_time();
    bool written = true;
    for (const hw::DisplayWindow& window : oddWindows) {
      written = written && WriteWindow(display, plane, window, over);
    }
    const std::int64_t took = esp_timer_get_time() - began;
    if (!written) {
      esp_rom_printf("window check: %s plane, odd windows: the panel rejected them\n", PlaneName(plane));
      continue;
    }
    Check(display, plane, "odd windows over whole rows", base, true, over, took);
  }
  // Windows that WriteWindow() must reject.
  const std::array<std::uint8_t, 2> two{};
  const bool refused =
      !display.WriteWindow(
          hw::DisplayPlane::kNew,
          {.firstRow = 0, .rows = 1, .firstByte = static_cast<std::uint16_t>(size.RowBytes()), .bytes = 1},
          std::span(two).first(1)) &&
      !display.WriteWindow(hw::DisplayPlane::kNew, {.firstRow = size.height, .rows = 1, .firstByte = 0, .bytes = 1},
                           std::span(two).first(1)) &&
      !display.WriteWindow(hw::DisplayPlane::kNew, {.firstRow = 0, .rows = 1, .firstByte = 0, .bytes = 1}, two);
  esp_rom_printf("window check: windows outside the panel, or with the wrong number of bytes, %s\n",
                 refused ? "rejected" : "NOT REJECTED");
  esp_rom_printf("window check: done\n");
}

}  // namespace bn::firmware

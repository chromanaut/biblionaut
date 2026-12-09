#include "gray_check.h"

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
#include "draw/dither.h"
#include "hw/plane_controller.h"
#include "hw/platform.h"

// Only compiled into a build with BN_GRAY_CHECK.

namespace bn::firmware {

namespace {

// The widest panel the check is made for, the X4's. The X3's is 792.
constexpr std::size_t kMostWidth = 800;
constexpr std::size_t kBandRows = 16;
constexpr std::uint32_t kLevels = 4;

alignas(4) std::array<std::uint8_t, kBandRows*(kMostWidth / 8)> band{};
std::array<std::uint8_t, kMostWidth> row{};
std::array<std::int16_t, draw::Ditherer::ErrorsFor(kMostWidth)> errors{};

// The panel's size, read as the check starts.
std::size_t width = 0;
std::size_t height = 0;
// Where the picture's thirds begin: the patches, the ramp in four levels,
// the ramp in two.
std::size_t fourRampRow = 0;
std::size_t twoRampRow = 0;

// Lets the other tasks run: the watchdog watches the idle task, and ends the
// firmware if the idle task gets no turn for a few seconds.
void LetOthersRun() noexcept { vTaskDelay(1); }

// Waits for the panel to be idle, and returns how long that took, in
// microseconds.
std::int64_t WaitForPanel(hw::PlaneController& display) noexcept {
  const std::int64_t began = esp_timer_get_time();
  while (display.Busy() && esp_timer_get_time() - began < 10000000) {
    LetOthersRun();
  }
  const std::int64_t took = esp_timer_get_time() - began;
  LetOthersRun();
  return took;
}

void Hold(const char* what, unsigned seconds) noexcept {
  esp_rom_printf("gray check: %s; held %u s\n", what, seconds);
  const std::int64_t until = esp_timer_get_time() + (static_cast<std::int64_t>(seconds) * 1000000);
  while (esp_timer_get_time() < until) {
    vTaskDelay(pdMS_TO_TICKS(100));
  }
}

// Which pixels a plane marks, by their level (0 black to 3 white): a set
// bit for each pixel whose level `marks` returns true for.
using Marks = bool (*)(unsigned level) noexcept;

bool WhiteOnly(unsigned level) noexcept { return level == 3; }
bool DarkGray(unsigned level) noexcept { return level == 1; }
bool EitherGray(unsigned level) noexcept { return level == 1 || level == 2; }

// The squares of stage 3, 80 pixels a side: each crosses patches and
// ramps alike, so grays left behind show inside the squares.
bool Square(std::size_t y, std::size_t x) noexcept { return ((y / 80) + (x / 80)) % 2 == 0; }

draw::Ditherer ditherer;
bool dithering = false;

// Writes the levels of the picture's row `y` into `row`. Callers ask for
// rows in order from the top, so that the ramps can be dithered row by row.
void LevelsOf(std::size_t y) noexcept {
  if (y < fourRampRow) {
    for (std::size_t x = 0; x < width; ++x) {
      row[x] = static_cast<std::uint8_t>(x / (width / kLevels));
    }
    return;
  }
  if (y == fourRampRow || y == twoRampRow) {
    dithering = ditherer.Begin(width, y == fourRampRow ? kLevels : 2, errors);
  }
  for (std::size_t x = 0; x < width; ++x) {
    row[x] = static_cast<std::uint8_t>((x * 255) / (width - 1));
  }
  if (!dithering || !ditherer.Row(std::span(row).first(width))) {
    row.fill(0);
    return;
  }
  // Each pixel is now the gray of its level: 0, 85, 170 or 255 in four, 0
  // or 255 in two.
  for (std::uint8_t& pixel : row) {
    pixel = static_cast<std::uint8_t>(pixel / 85);
  }
}

// Writes the whole plane: the picture, marked by `marks`; or the squares.
bool WritePlane(hw::PlaneController& display, hw::DisplayPlane plane, Marks marks, bool squares) noexcept {
  const std::size_t rowBytes = (width + 7) / 8;
  for (std::size_t first = 0; first < height; first += kBandRows) {
    const std::size_t rows = std::min(kBandRows, height - first);
    const std::span<std::uint8_t> rowsOut = std::span(band).first(rows * rowBytes);
    std::fill(rowsOut.begin(), rowsOut.end(), std::uint8_t{0});
    for (std::size_t r = 0; r < rows; ++r) {
      const std::size_t y = first + r;
      LevelsOf(y);
      for (std::size_t x = 0; x < width; ++x) {
        if (squares ? Square(y, x) : marks(row[x])) {
          rowsOut[(r * rowBytes) + (x / 8)] =
              static_cast<std::uint8_t>(rowsOut[(r * rowBytes) + (x / 8)] | (0x80U >> (x % 8)));
        }
      }
    }
    if (!display.WriteRows(plane, static_cast<std::uint16_t>(first), rowsOut)) {
      return false;
    }
  }
  return true;
}

bool Written(bool ok, const char* what, std::int64_t began) noexcept {
  if (ok) {
    esp_rom_printf("gray check: %s written in %u ms\n", what,
                   static_cast<unsigned>((esp_timer_get_time() - began) / 1000));
  } else {
    esp_rom_printf("gray check: %s: the panel rejected the write\n", what);
  }
  return ok;
}

bool Refreshed(hw::PlaneController& display, bool started, const char* what) noexcept {
  if (!started) {
    esp_rom_printf("gray check: %s: the panel did not start it\n", what);
    return false;
  }
  const std::int64_t took = WaitForPanel(display);
  esp_rom_printf("gray check: %s took %u ms\n", what, static_cast<unsigned>(took / 1000));
  return true;
}

// Stages 1 and 2: the picture in black and white, then the gray pass.
bool ShowInGrays(hw::PlaneController& display, hw::AfterRefresh afterHalf, const char* how) noexcept {
  esp_rom_printf("gray check: the picture, %s\n", how);
  std::int64_t began = esp_timer_get_time();
  if (!Written(WritePlane(display, hw::DisplayPlane::kNew, WhiteOnly, false), "black and white", began) ||
      !Refreshed(display, display.StartRefresh(core::RefreshMode::kHalf, afterHalf), "the half refresh")) {
    return false;
  }
  Hold("in black and white, with every gray shown as black", 5);
  began = esp_timer_get_time();
  if (!Written(WritePlane(display, hw::DisplayPlane::kNew, DarkGray, false) &&
                   WritePlane(display, hw::DisplayPlane::kOld, EitherGray, false),
               "the gray planes", began) ||
      !Refreshed(display, display.StartGrayRefresh(hw::AfterRefresh::kPowerOff), "the gray pass")) {
    return false;
  }
  Hold("LOOK NOW: four patches, black to white; the four-level ramp should look smoother than the two-level one", 30);
  return true;
}

}  // namespace

void RunGrayCheck() noexcept {
  hw::PlaneController& display = hw::SystemPlaneController();
  if (!display.Start()) {
    esp_rom_printf("gray check: the panel did not start\n");
    return;
  }
  const core::DisplaySize size = display.Size();
  if (size.width > kMostWidth || size.width < kLevels || size.height < 3) {
    esp_rom_printf("gray check: the check supports panels at most %u pixels wide, not %u by %u\n",
                   static_cast<unsigned>(kMostWidth), static_cast<unsigned>(size.width),
                   static_cast<unsigned>(size.height));
    return;
  }
  width = size.width;
  height = size.height;
  fourRampRow = height / 3;
  twoRampRow = (height * 2) / 3;
  if (!Refreshed(display, display.StartRefresh(core::RefreshMode::kFull, hw::AfterRefresh::kPowerOff),
                 "a full refresh to white") ||
      !ShowInGrays(display, hw::AfterRefresh::kPowerOff, "with the drive voltages off between the refreshes")) {
    return;
  }
  std::int64_t began = esp_timer_get_time();
  if (!Written(WritePlane(display, hw::DisplayPlane::kNew, nullptr, true), "the squares", began) ||
      !Refreshed(display, display.StartRefresh(core::RefreshMode::kHalf, hw::AfterRefresh::kPowerOff),
                 "the half refresh")) {
    return;
  }
  Hold("LOOK NOW: large squares; any trace of the patches or the ramps is grays that the refresh did not clear", 15);
  if (!ShowInGrays(display, hw::AfterRefresh::kStayPowered,
                   "with the drive voltages on from one refresh to the next")) {
    return;
  }
  // The application begins with a full refresh of its own.
  esp_rom_printf("gray check: done\n");
}

}  // namespace bn::firmware

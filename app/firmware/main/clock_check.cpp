#include "clock_check.h"

#include <driver/usb_serial_jtag.h>
#include <esp_rom_sys.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <array>
#include <cstddef>
#include <optional>
#include <span>
#include <string_view>

#include "core/date_time.h"
#include "core/wall_clock.h"
#include "hw/platform.h"

namespace bn::firmware {

namespace {

constexpr TickType_t kWait = pdMS_TO_TICKS(2000);
constexpr std::string_view kSet = "SET ";

// Reads one line into `buffer`, and returns it without its line feed. Returns
// nothing if no whole line arrives within kWait, or if the line does not fit.
std::optional<std::string_view> ReadRequest(std::span<char> buffer) noexcept {
  const TickType_t start = xTaskGetTickCount();
  for (std::size_t used = 0; used < buffer.size(); ++used) {
    const TickType_t elapsed = xTaskGetTickCount() - start;
    if (elapsed >= kWait || usb_serial_jtag_read_bytes(&buffer[used], 1, kWait - elapsed) != 1) {
      return std::nullopt;
    }
    if (buffer[used] == '\n') {
      return std::string_view(buffer.data(), used);
    }
  }
  return std::nullopt;
}

void SayTime(core::WallClock& clock) noexcept {
  const auto time = clock.Read();
  esp_rom_printf("BN-CLOCK time %s\n", time ? core::TextOfTime(*time).data() : core::WallClockStatusName(time.error()));
}

}  // namespace

void RunClockCheck() noexcept {
  core::WallClock* const clock = hw::SystemWallClock();
  if (clock == nullptr) {
    esp_rom_printf("BN-CLOCK none\n");
    return;
  }
  // SystemSerial() installs the USB driver. ROM output is still safe here, because
  // the application has not started to send frames.
  (void)hw::SystemSerial();
  if (!usb_serial_jtag_is_driver_installed()) {
    esp_rom_printf("BN-CLOCK no USB driver\n");
    return;
  }
  esp_rom_printf("BN-CLOCK ready\n");
  std::array<char, 40> line{};
  while (const std::optional<std::string_view> request = ReadRequest(line)) {
    if (*request == "READ") {
      SayTime(*clock);
    } else if (request->starts_with(kSet)) {
      std::string_view text = *request;
      text.remove_prefix(kSet.size());
      const std::optional<core::DateTime> time = core::ParseTime(text);
      esp_rom_printf("BN-CLOCK set %s\n",
                     core::WallClockStatusName(time ? clock->Set(*time) : core::WallClockStatus::kBadTime));
    } else if (*request == "END") {
      esp_rom_printf("BN-CLOCK done\n");
      return;
    } else {
      esp_rom_printf("BN-CLOCK bad request\n");
    }
  }
}

}  // namespace bn::firmware

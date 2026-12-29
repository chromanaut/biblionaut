#include "tour_command.h"

#include <driver/usb_serial_jtag.h>
#include <esp_rom_sys.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <array>
#include <cstddef>
#include <string_view>

#include "core/start.h"
#include "core/storage.h"
#include "hw/platform.h"
#ifdef BN_GLYPH_TRIAL
#include "glyph_trial.h"
#endif
#include "reader/tour_cache.h"

namespace bn::firmware {

bool RunTourCommand() noexcept {
  if (hw::WhyStarted() != core::StartCause::kHost) {
    return false;
  }
  // SystemSerial installs the USB driver. ROM output is safe here, before
  // the application starts sending frames. No receiver runs during a tour.
  (void)hw::SystemSerial();
  if (!usb_serial_jtag_is_driver_installed()) {
    return false;
  }
  constexpr std::string_view kPrefix = "BN-CACHE CLEAR ";
  std::array<char, core::Storage::kMaxPath + 32> line{};
  std::size_t used = 0;
  esp_rom_printf("BN-CACHE ready\n");
  const TickType_t start = xTaskGetTickCount();
  constexpr TickType_t kWait = pdMS_TO_TICKS(1000);
  while (used < line.size()) {
    const TickType_t elapsed = xTaskGetTickCount() - start;
    if (elapsed >= kWait || usb_serial_jtag_read_bytes(&line[used], 1, kWait - elapsed) != 1) {
      break;
    }
    if (line[used] == '\n') {
      const std::string_view request(line.data(), used);
#ifdef BN_GLYPH_TRIAL
#ifdef BN_BUILTIN_FONTS
      if (request == "BN-FACES") {
        esp_rom_printf("BN-FACES %s\n", CheckBuiltinFonts() ? "ok" : "failed");
        return true;
      }
#endif
      if (SelectGlyphTrial(request)) {
        return false;
      }
#endif
      if (!request.starts_with(kPrefix)) {
        return false;
      }
      core::Storage& storage = hw::SystemStorage();
      core::StorageStatus status = storage.Start();
      if (status == core::StorageStatus::kOk) {
        status = reader::ClearTourCache(storage, request.substr(kPrefix.size()));
      }
      esp_rom_printf("BN-CACHE result %s\n", core::StorageStatusName(status));
      return true;
    }
    ++used;
  }
  return false;
}

}  // namespace bn::firmware

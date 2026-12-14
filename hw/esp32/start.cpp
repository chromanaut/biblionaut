#include <esp_heap_caps.h>
#include <esp_rom_sys.h>
#include <esp_system.h>
#include <sdkconfig.h>
#include <soc/reset_reasons.h>

#include <array>
#include <cstddef>
#include <cstdio>

#include "esp32/loop.h"
#include "hw/platform.h"

namespace bn::hw {

namespace {

// Names the chip's own reasons for a reset, as ESP-IDF's
// soc/reset_reasons.h describes them for each chip, with the part that each
// reset: the processor, the digital core (the processor and its
// peripherals), or the core and the RTC part as well. The ESP32-C3 and the
// ESP32-S3 number their reasons alike; the ESP32-S31 numbers several
// otherwise.
const char* ChipReasonName(soc_reset_reason_t reason) noexcept {
  switch (reason) {
#if CONFIG_IDF_TARGET_ESP32C3 || CONFIG_IDF_TARGET_ESP32S3
    case RESET_REASON_CHIP_POWER_ON:
      return "power on, a brownout or the super watchdog";  // The chip gives the three one number.
    case RESET_REASON_CORE_SW:
      return "software, the core";
    case RESET_REASON_CORE_DEEP_SLEEP:
      return "deep sleep";
    case RESET_REASON_CORE_MWDT0:
      return "main watchdog 0, the core";
    case RESET_REASON_CORE_MWDT1:
      return "main watchdog 1, the core";
    case RESET_REASON_CORE_RTC_WDT:
      return "RTC watchdog, the core";
    case RESET_REASON_CPU0_MWDT0:
      return "main watchdog 0, the processor";
    case RESET_REASON_CPU0_SW:
      return "software, the processor";
    case RESET_REASON_CPU0_RTC_WDT:
      return "RTC watchdog, the processor";
    case RESET_REASON_SYS_BROWN_OUT:
      return "brownout, the core";
    case RESET_REASON_SYS_RTC_WDT:
      return "RTC watchdog, the core and the RTC";
    case RESET_REASON_CPU0_MWDT1:
      return "main watchdog 1, the processor";
    case RESET_REASON_SYS_SUPER_WDT:
      return "super watchdog, the core and the RTC";
    case RESET_REASON_SYS_CLK_GLITCH:
      return "a glitch on the clock";
    case RESET_REASON_CORE_EFUSE_CRC:
      return "an eFuse CRC error";
    case RESET_REASON_CORE_USB_UART:
      return "USB serial";
    case RESET_REASON_CORE_USB_JTAG:
      return "USB JTAG";
    case RESET_REASON_CORE_PWR_GLITCH:
      return "a glitch on the power";
#elif CONFIG_IDF_TARGET_ESP32S31
    case RESET_REASON_CHIP_POWER_ON:
      return "power on";
    case RESET_REASON_CORE_SW:
      return "software, the core";
    case RESET_REASON_CORE_DEEP_SLEEP:
      return "deep sleep, or the core powered down";  // The chip gives the two one number.
    case RESET_REASON_CPU_PMU_PWR_DOWN:
      return "the processor powered down";
    case RESET_REASON_CORE_MWDT0:
      return "main watchdog 0, the core";
    case RESET_REASON_CORE_MWDT1:
      return "main watchdog 1, the core";
    case RESET_REASON_CORE_RWDT:
      return "RTC watchdog, the core";
    case RESET_REASON_CPU_MWDT:
      return "a main watchdog, the processor";
    case RESET_REASON_CPU_SW:
      return "software, the processor";
    case RESET_REASON_CPU_RWDT:
      return "RTC watchdog, the processor";
    case RESET_REASON_SYS_BROWN_OUT:
      return "brownout, the core";
    case RESET_REASON_SYS_RWDT:
      return "RTC watchdog, the core and the RTC";
    case RESET_REASON_SYS_SUPER_WDT:
      return "super watchdog, the core and the RTC";
    case RESET_REASON_CORE_PWR_GLITCH:
      return "a glitch on the power";
    case RESET_REASON_CORE_EFUSE_CRC:
      return "an eFuse CRC error";
    case RESET_REASON_CORE_USB_JTAG:
      return "USB JTAG";
    case RESET_REASON_CORE_USB_UART:
      return "USB serial";
    case RESET_REASON_CPU_JTAG:
      return "JTAG, the processor";
    case RESET_REASON_CPU_LOCKUP:
      return "the processor locked up";
#endif
    default:
      return "no name here";
  }
}

std::array<char, 128> MakeStartDetail() noexcept {
  std::array<char, 128> text{};
  const soc_reset_reason_t reason = esp_rom_get_reset_reason(0);
  const char* sleep = "";
  switch (SleepMarkAtStart()) {
    case SleepMark::kAsleep:
      sleep = "; in light sleep";
      break;
    case SleepMark::kAwake:
      sleep = "; awake";
      break;
    case SleepMark::kNotKnown:
      break;
  }
  (void)std::snprintf(text.data(), text.size(), "chip reset 0x%02x: %s%s", static_cast<unsigned>(reason),
                      ChipReasonName(reason), sleep);
  return text;
}

}  // namespace

// The chip records why it last reset, and ESP-IDF adds what its own code
// knows: whether its panic handler or a watchdog caused the reset.
core::StartCause WhyStarted() noexcept {
  switch (esp_reset_reason()) {
    case ESP_RST_POWERON:
      return core::StartCause::kPowerOn;
    case ESP_RST_EXT:
      return core::StartCause::kResetPin;
    case ESP_RST_USB:
    case ESP_RST_JTAG:
      return core::StartCause::kHost;
    case ESP_RST_SW:
      return core::StartCause::kSoftware;
    case ESP_RST_PANIC:
    case ESP_RST_CPU_LOCKUP:
      return core::StartCause::kCrash;
    case ESP_RST_INT_WDT:
    case ESP_RST_TASK_WDT:
    case ESP_RST_WDT:
      return core::StartCause::kWatchdog;
    case ESP_RST_BROWNOUT:
    case ESP_RST_PWR_GLITCH:
      return core::StartCause::kBrownout;
    case ESP_RST_DEEPSLEEP:
      return core::StartCause::kDeepSleep;
    default:
      return core::StartCause::kUnknown;
  }
}

const char* StartDetail() noexcept {
  static const std::array<char, 128> kText = MakeStartDetail();
  return kText.data();
}

// Counts PSRAM only in a build whose heap serves `new` from PSRAM
// automatically. In a build that adds PSRAM to the heap only for requests
// that request it explicitly, an ordinary request gets none of it.
std::size_t HeapPsramBytes() noexcept {
#if CONFIG_SPIRAM_USE_MALLOC
  return heap_caps_get_total_size(MALLOC_CAP_SPIRAM);
#else
  return 0;
#endif
}

}  // namespace bn::hw

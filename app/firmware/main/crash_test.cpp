#include "crash_test.h"

#include <esp_rom_sys.h>
#include <esp_system.h>

#include <cstddef>
#include <cstdint>
#include <cstdlib>

// The build defines BN_CRASH_TEST as the number of the kind of crash, and
// BN_CRASH_TEST_NAME as its name (main/CMakeLists.txt).

namespace bn::firmware {

namespace {

// In the order of the list bn_crash_kinds in main/CMakeLists.txt.
enum class CrashTest : std::uint8_t { kFault = 0, kAbort = 1, kOutOfMemory = 2, kStackOverflow = 3, kHang = 4 };

constexpr std::uint64_t kDelayUs = 10'000'000;

// Volatile, so that the compiler cannot remove the code that crashes.
volatile std::uintptr_t testAddress = 0x10;
volatile std::size_t testSize = 0x7000'0000;
volatile bool keepRecursing = true;
volatile bool keepWaiting = true;

// NOLINTNEXTLINE(misc-no-recursion): the recursion must exhaust the stack.
std::uint32_t RecurseForever(std::uint32_t depth) noexcept {
  volatile std::uint8_t frame[64];
  frame[0] = static_cast<std::uint8_t>(depth);
  if (keepRecursing) {
    return RecurseForever(depth + 1) + frame[0];
  }
  return frame[0];
}

void CrashOnPurpose() noexcept {
  switch (static_cast<CrashTest>(BN_CRASH_TEST)) {
    case CrashTest::kFault: {
      // NOLINTNEXTLINE(performance-no-int-to-ptr): the address must have no memory behind it.
      const volatile std::uint32_t* nowhere = reinterpret_cast<const volatile std::uint32_t*>(testAddress);
      testAddress = *nowhere;
      break;
    }
    case CrashTest::kAbort:
      std::abort();
    case CrashTest::kOutOfMemory: {
      // Plain `new` cannot return a failure, so it calls the firmware's
      // OnHeapFailure() (app_main.cpp).
      const char* block = new char[testSize];
      testAddress = reinterpret_cast<std::uintptr_t>(block);
      break;
    }
    case CrashTest::kStackOverflow:
      testAddress = RecurseForever(0);
      break;
    case CrashTest::kHang:
      // The loop neither yields the processor nor reports to the watchdog, like a
      // call that never returns.
      while (keepWaiting) {
        testAddress = testAddress + 1;
      }
      break;
  }
}

// Returns whether the previous run crashed. It reads the chip's reset reason and
// not the saved crash report, so that the test does not crash in a loop even if
// the firmware fails to save the report.
bool StartedByACrash() noexcept {
  switch (esp_reset_reason()) {
    case ESP_RST_PANIC:
    case ESP_RST_INT_WDT:
    case ESP_RST_TASK_WDT:
    case ESP_RST_WDT:
      return true;
    default:
      return false;
  }
}

// Whether this run is to crash. AnnounceCrashTest() sets it.
bool armed = false;

}  // namespace

void AnnounceCrashTest() noexcept {
  armed = !StartedByACrash();
  esp_rom_printf(armed ? "Crash test build: this run will crash (%s) in ten seconds.\n"
                       : "Crash test build (%s): this run follows a crash, so it will not crash again.\n",
                 BN_CRASH_TEST_NAME);
  if (armed && static_cast<CrashTest>(BN_CRASH_TEST) == CrashTest::kHang) {
    esp_rom_printf("The firmware will then hang until the watchdog stops it %d seconds later.\n",
                   CONFIG_ESP_TASK_WDT_TIMEOUT_S);
  }
}

void RunCrashTest(const reader::App& app) noexcept {
  if (armed && app.UptimeUs() >= kDelayUs) {
    CrashOnPurpose();
  }
}

}  // namespace bn::firmware

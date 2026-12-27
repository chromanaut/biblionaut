#include <esp_app_desc.h>
#include <esp_attr.h>
#include <esp_memory_utils.h>
#include <esp_private/panic_internal.h>
#include <esp_task_wdt.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#if defined(__riscv)
#include <riscv/rvruntime-frames.h>
#elif defined(__XTENSA__)
#include <xtensa_context.h>
#endif
#include <sdkconfig.h>
#include <soc/soc.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string_view>
#include <type_traits>

#include "core/checksum.h"
#include "core/trace.h"
#include "esp32/crash_action.h"
#include "hw/late_tasks.h"
#include "hw/platform.h"

// Crash reports on the ESP32-C3, the ESP32-S3 and the ESP32-S31.
//
// Every fatal error on these chips (a processor fault, abort(), a failed
// assertion, a watchdog, a stack overflow) ends in ESP-IDF's panic handler,
// which prints what it knows on the console and restarts the chip. The
// firmware is linked so that calls to that handler come here first (the
// linker's --wrap option, set where this component is registered). This code
// first does what the board asks for in a crash (esp32/crash_action.h). It
// then copies what a report needs into RTC memory, which a restart leaves
// alone, and lets ESP-IDF's handler continue as usual.

// The handler being wrapped and its replacement. The linker's --wrap option
// fixes these names, underscores and all.
// NOLINTBEGIN(bugprone-reserved-identifier,readability-identifier-naming)
extern "C" void __real_esp_panic_handler(panic_info_t* info);
extern "C" void __wrap_esp_panic_handler(panic_info_t* info);
// NOLINTEND(bugprone-reserved-identifier,readability-identifier-naming)

namespace bn::hw {

namespace {

// Marks a complete report. The number changes whenever core::CrashReport's
// layout does, so a report left by other firmware is never misread.
constexpr std::uint32_t kMagic = 0x31434E42;  // "BNC1"

#if defined(__riscv)
// The exception frame of the C3 and the S31, which are both RISC-V. A report
// names the chip, because the two run code from different addresses.
using Frame = RvExcFrame;
#if CONFIG_IDF_TARGET_ESP32C3
constexpr core::CrashArch kArch = core::CrashArch::kEsp32C3;
#elif CONFIG_IDF_TARGET_ESP32S31
constexpr core::CrashArch kArch = core::CrashArch::kEsp32S31;
#else
#error "Name this chip in core::CrashArch, and its code's addresses in bn-trace."
#endif
// Registers of ESP-IDF's exception frame that go into a report: everything
// up to and including mtval, in the frame's own order, from the first.
constexpr std::size_t kFrameRegisters = 36;
constexpr std::size_t kFirstRegister = 0;
static_assert(offsetof(RvExcFrame, mepc) == 0);
static_assert(offsetof(RvExcFrame, mtval) == (kFrameRegisters - 1) * sizeof(std::uint32_t));
// What a frame holds when an interrupt saved it, rather than a fault: the
// program counter and the 31 registers that a task switch saves, up to t6.
// Only the entry path for a fault writes the four after them (mstatus,
// mtvec, mcause, mtval).
constexpr std::size_t kInterruptFrameRegisters = 32;
static_assert(offsetof(RvExcFrame, mstatus) == kInterruptFrameRegisters * sizeof(std::uint32_t));
// The stack pointer, as the frame keeps it.
std::uint32_t StackPointer(const Frame& frame) noexcept { return static_cast<std::uint32_t>(frame.sp); }
// The stack is saved from the stack pointer up.
constexpr std::uint32_t kStackBelowPointer = 0;
#elif defined(__XTENSA__)
// The S3's exception frame. Its first word is the handler's own return
// address, which the report leaves out. The report holds the rest, from pc
// to lcount, in the frame's order: pc, ps, a0 to a15, sar, exccause,
// excvaddr, lbeg, lend and lcount.
using Frame = XtExcFrame;
constexpr core::CrashArch kArch = core::CrashArch::kEsp32S3;
constexpr std::size_t kFrameRegisters = 24;
constexpr std::size_t kFirstRegister = 1;
static_assert(offsetof(XtExcFrame, pc) == kFirstRegister * sizeof(std::uint32_t));
static_assert(offsetof(XtExcFrame, lcount) == (kFirstRegister + kFrameRegisters - 1) * sizeof(std::uint32_t));
// An interrupt saves all of them as a fault does.
constexpr std::size_t kInterruptFrameRegisters = kFrameRegisters;
// The stack pointer, a1.
std::uint32_t StackPointer(const Frame& frame) noexcept { return static_cast<std::uint32_t>(frame.a1); }
// The stack is saved from 16 bytes below the stack pointer: a call through
// the register window keeps the caller's caller's return address and stack
// pointer there, and ESP-IDF's own backtrace starts there. (ESP-IDF's panic
// handler has written every window out to the stack before this code runs.)
constexpr std::uint32_t kStackBelowPointer = 16;
#else
#error "Crash reports are made for the ESP32-C3, the ESP32-S3 and the ESP32-S31 only."
#endif
static_assert(kFrameRegisters <= core::kCrashMaxRegisters);

struct SavedCrash {
  std::uint32_t magic;
  std::uint32_t size;      // sizeof(core::CrashReport), as a second check on the layout.
  std::uint32_t checksum;  // Of the report's bytes.
  core::CrashReport report;
};
// No code may run to initialize it: that would wipe what the last run left.
static_assert(std::is_trivially_default_constructible_v<SavedCrash>);

// RTC memory keeps its contents through a restart and through deep sleep,
// and loses them only with power. After power-on it holds noise, which the
// magic number and checksum reject.
RTC_NOINIT_ATTR SavedCrash saved;

// The firmware's name for itself, from SetVersion(). The application's task
// sets it, and the panic handler reads it, on either core.
std::atomic<const char*> firmwareVersion{nullptr};

// The tasks that the watchdog found late. Its interrupt lists them here before
// it sets the flag below, and the panic handler reads them after it finds the
// flag set.
LateTasks lateTasks;

// Set when the watchdog has found a task that did not report in time. When
// the watchdog is configured to end in the panic handler, ESP-IDF reaches
// the handler the same way abort() does, with no reason given, so this flag
// is how the report learns the real cause. The watchdog's interrupt sets it
// and the panic handler reads it. On a chip with two cores, the handler may
// run on the other core.
std::atomic<bool> watchdogTimedOut{false};

// What the board does first in a crash, from SetCrashAction().
std::atomic<void (*)() noexcept> crashAction{nullptr};

std::uint32_t ReportChecksum() noexcept {
  return core::Crc32({reinterpret_cast<const std::uint8_t*>(&saved.report), sizeof(saved.report)});
}

// Fills in the report. Runs inside the panic handler: interrupts are off,
// the heap and any lock may be in a broken state, and whatever it calls must
// not need either.
void SaveCrash(const panic_info_t& info) noexcept {
  saved.magic = 0;  // Not a report again until it is complete.
  core::CrashReport& report = saved.report;
  std::memset(&report, 0, sizeof(report));

  report.arch = kArch;
  report.timeUs = static_cast<std::uint64_t>(esp_timer_get_time());

  // abort() and failed assertions arrive as a deliberate fault with the real
  // cause in a side variable; ESP-IDF's handler makes the same substitution.
  std::string_view reason = g_panic_abort ? "abort() was called" : "unknown";
  if (const char* given = g_panic_abort ? g_panic_abort_details : info.reason) {
    reason = given;
  }
  const bool watchdog = watchdogTimedOut.load(std::memory_order_acquire);
  if (watchdog) {
    // The task, the registers and the stack below are those of whatever was
    // running when the time ran out. That is the call that did not return,
    // unless the late task was waiting for something: then it is usually the
    // idle task, and only the reason names the late one.
    reason = lateTasks.Reason();
  }
  core::SetCrashText(report.reason, reason);

  if (xTaskGetSchedulerState() != taskSCHEDULER_NOT_STARTED) {
    if (const char* name = pcTaskGetName(nullptr)) {
      core::SetCrashText(report.task, name);
    }
  }
  if (const char* version = firmwareVersion.load(std::memory_order_acquire)) {
    core::SetCrashText(report.version, version);
  }
  core::SetCrashText(report.buildId, esp_app_get_elf_sha256_str());

  if (const auto* frame = static_cast<const Frame*>(info.frame)) {
    // The watchdog passes the frame of the task that was running when its
    // interrupt fired, which on RISC-V is the shorter kind. Read to its full
    // length, its last four "registers" would be the first four words of
    // that task's stack. This code leaves them zero, because nothing is
    // known of them.
    const std::size_t held = watchdog ? kInterruptFrameRegisters : kFrameRegisters;
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): the frame's words, as the report keeps them.
    const auto* words = reinterpret_cast<const std::uint32_t*>(frame);
    std::memcpy(report.registers.data(), words + kFirstRegister, held * sizeof(std::uint32_t));
    report.registerCount = kFrameRegisters;

    // The stack, upwards from the stack pointer (on the S3, a little under
    // it): return addresses and local variables of the functions that were
    // running. The stack pointer itself may be what went wrong, so this code
    // follows it only if it points into RAM, and never past the end of RAM.
    const std::uint32_t sp = StackPointer(*frame) - kStackBelowPointer;
    // The stack pointer is a number in the saved registers; reading the
    // stack means treating it as an address.
    // NOLINTNEXTLINE(performance-no-int-to-ptr)
    const void* const stack = reinterpret_cast<const void*>(sp);
    if (esp_ptr_in_dram(stack) && (sp % 4) == 0) {
      const std::uint32_t available = SOC_DRAM_HIGH - sp;
      const std::uint32_t size = available < core::kCrashMaxStackBytes ? available : core::kCrashMaxStackBytes;
      std::memcpy(report.stack.data(), stack, size);
      report.stackAddress = sp;
      report.stackSize = static_cast<std::uint16_t>(size);
    }
  }

  if (const core::Tracer* tracer = core::ActiveTracer()) {
    report.traceCount = static_cast<std::uint8_t>(tracer->CopyLatestUnlocked(report.trace));
  }

  saved.size = sizeof(core::CrashReport);
  saved.checksum = ReportChecksum();
  saved.magic = kMagic;
}

class RtcCrashStore final : public core::CrashStore {
 public:
  RtcCrashStore() noexcept {
    if (saved.magic != kMagic || saved.size != sizeof(core::CrashReport) || saved.checksum != ReportChecksum()) {
      return;
    }
    // One more start since the crash.
    saved.report.bootsSince = saved.report.bootsSince + 1;
    saved.checksum = ReportChecksum();
    hasReport_ = true;
  }

  const core::CrashReport* Saved() noexcept override { return hasReport_ ? &saved.report : nullptr; }

  void SetVersion(const char* version) noexcept override { firmwareVersion.store(version, std::memory_order_release); }

 private:
  bool hasReport_ = false;
};

}  // namespace

core::CrashStore& SystemCrashStore() noexcept {
  static RtcCrashStore instance;
  return instance;
}

void SetCrashAction(void (*action)() noexcept) noexcept { crashAction.store(action, std::memory_order_release); }

}  // namespace bn::hw

// ESP-IDF calls this function, because the firmware defines it, from the
// interrupt that finds that a watched task has not reported in time. It has by
// then listed the late tasks on the console, with the call that this makes, and
// it enters the panic handler next.
extern "C" void esp_task_wdt_isr_user_handler(void) {
  (void)esp_task_wdt_print_triggered_tasks(
      [](void* late, const char* message) { static_cast<bn::hw::LateTasks*>(late)->Take(message); }, &bn::hw::lateTasks,
      nullptr);
  bn::hw::watchdogTimedOut.store(true, std::memory_order_release);
}

extern "C" void __wrap_esp_panic_handler(panic_info_t* info) {
  // The exchange takes the action, so that it runs once at most, on one core.
  // If it faults, the handler is entered again and goes straight on to the
  // report.
  if (const auto action = bn::hw::crashAction.exchange(nullptr, std::memory_order_acq_rel); action != nullptr) {
    action();
  }
  // Only the first entry saves a report. If saving faults, or something
  // later in the handler faults, the handler is entered again, and that
  // entry must neither loop nor replace the report of the original crash. On
  // a chip with two cores, both may panic at once, and only one of them
  // saves: the exchange sets the flag in one step, so the other core finds it
  // already set. (On the C3, which has no atomic instructions, ESP-IDF
  // performs the exchange with interrupts masked, as they already are here;
  // the two cores of the S3 and of the S31 use an atomic instruction.)
  static std::atomic<bool> entered{false};
  if (info != nullptr && !entered.exchange(true, std::memory_order_acq_rel)) {
    bn::hw::SaveCrash(*info);
  }
  __real_esp_panic_handler(info);
}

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

// Saves crash reports on the ESP32-C3, the ESP32-S3, and the ESP32-S31
// (docs/diagnostics.md, Crash reports).
//
// Every fatal error, such as a processor fault, abort(), or a watchdog, ends in
// ESP-IDF's panic handler, which prints a report on the console and restarts
// the chip. The linker's --wrap option, set where this component is registered,
// redirects calls to that handler to this file. This code first runs the
// board's crash action (esp32/crash_action.h). It then copies the report into
// RTC memory, which keeps its contents through a restart, and calls ESP-IDF's
// handler.

// ESP-IDF's panic handler and its replacement. The linker's --wrap option
// requires exactly these names, with their underscores.
// NOLINTBEGIN(bugprone-reserved-identifier,readability-identifier-naming)
extern "C" void __real_esp_panic_handler(panic_info_t* info);
extern "C" void __wrap_esp_panic_handler(panic_info_t* info);
// NOLINTEND(bugprone-reserved-identifier,readability-identifier-naming)

namespace bn::hw {

namespace {

// Marks a complete report. Change the number whenever core::CrashReport's
// layout changes, so that the firmware never misreads a report from other
// firmware.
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
// The report holds the registers of ESP-IDF's exception frame from the first up
// to and including mtval, in the frame's order.
constexpr std::size_t kFrameRegisters = 36;
constexpr std::size_t kFirstRegister = 0;
static_assert(offsetof(RvExcFrame, mepc) == 0);
static_assert(offsetof(RvExcFrame, mtval) == (kFrameRegisters - 1) * sizeof(std::uint32_t));
// A frame that an interrupt saved holds only the program counter and the 31
// registers that a task switch saves, up to t6. Only a fault also writes the
// next four (mstatus, mtvec, mcause, and mtval).
constexpr std::size_t kInterruptFrameRegisters = 32;
static_assert(offsetof(RvExcFrame, mstatus) == kInterruptFrameRegisters * sizeof(std::uint32_t));
std::uint32_t StackPointer(const Frame& frame) noexcept { return static_cast<std::uint32_t>(frame.sp); }
// The report holds the stack from the stack pointer up.
constexpr std::uint32_t kStackBelowPointer = 0;
#elif defined(__XTENSA__)
// The S3's exception frame. Its first word is the handler's own return address,
// which the report leaves out. The report holds the rest in the frame's order:
// pc, ps, a0 to a15, sar, exccause, excvaddr, lbeg, lend, and lcount.
using Frame = XtExcFrame;
constexpr core::CrashArch kArch = core::CrashArch::kEsp32S3;
constexpr std::size_t kFrameRegisters = 24;
constexpr std::size_t kFirstRegister = 1;
static_assert(offsetof(XtExcFrame, pc) == kFirstRegister * sizeof(std::uint32_t));
static_assert(offsetof(XtExcFrame, lcount) == (kFirstRegister + kFrameRegisters - 1) * sizeof(std::uint32_t));
// An interrupt saves all of these registers, as a fault does.
constexpr std::size_t kInterruptFrameRegisters = kFrameRegisters;
// The stack pointer, a1.
std::uint32_t StackPointer(const Frame& frame) noexcept { return static_cast<std::uint32_t>(frame.a1); }
// The report holds the stack from 16 bytes below the stack pointer. A call
// through the register window keeps the return address and the stack pointer of
// the caller's caller there, and ESP-IDF's own backtrace starts there.
// ESP-IDF's panic handler writes every window to the stack before this code
// runs.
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
// Initialization at start would erase the report of the last run.
static_assert(std::is_trivially_default_constructible_v<SavedCrash>);

// RTC memory keeps its contents through a restart and through deep sleep, but
// not through a loss of power. After power-on it holds noise, which the magic
// number and the checksum reject.
RTC_NOINIT_ATTR SavedCrash saved;

// The firmware's version, from SetVersion(). The application's task sets it,
// and the panic handler reads it, on either core.
std::atomic<const char*> firmwareVersion{nullptr};

// The tasks that did not report to the watchdog in time. The watchdog's
// interrupt writes them before it sets the flag below, and the panic handler
// reads them only if the flag is set.
LateTasks lateTasks;

// Whether the watchdog has timed out. ESP-IDF then enters the panic handler as
// abort() does, without a reason, so the report takes the cause from this flag.
// The watchdog's interrupt sets it, and the panic handler reads it, possibly on
// the other core.
std::atomic<bool> watchdogTimedOut{false};

// The board's action, from SetCrashAction().
std::atomic<void (*)() noexcept> crashAction{nullptr};

std::uint32_t ReportChecksum() noexcept {
  return core::Crc32({reinterpret_cast<const std::uint8_t*>(&saved.report), sizeof(saved.report)});
}

// Fills in the report. It runs inside the panic handler, with interrupts off,
// where the heap and any lock may be in an invalid state. Call nothing here
// that needs the heap or a lock.
void SaveCrash(const panic_info_t& info) noexcept {
  saved.magic = 0;  // Invalid until the report is complete.
  core::CrashReport& report = saved.report;
  std::memset(&report, 0, sizeof(report));

  report.arch = kArch;
  report.timeUs = static_cast<std::uint64_t>(esp_timer_get_time());

  // abort() and a failed assertion cause a deliberate fault, and keep the real
  // cause in g_panic_abort_details, which ESP-IDF's handler also reads.
  std::string_view reason = g_panic_abort ? "abort() was called" : "unknown";
  if (const char* given = g_panic_abort ? g_panic_abort_details : info.reason) {
    reason = given;
  }
  const bool watchdog = watchdogTimedOut.load(std::memory_order_acquire);
  if (watchdog) {
    // The task, the registers, and the stack below belong to the task that was
    // running when the time ran out. If the late task was waiting for
    // something, that is usually the idle task, and only the reason names the
    // late task.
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
    // The watchdog passes the frame that its interrupt saved, which on RISC-V
    // is the shorter kind. The words after that frame belong to the task's
    // stack, so this code leaves the last four registers zero.
    const std::size_t held = watchdog ? kInterruptFrameRegisters : kFrameRegisters;
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): the frame's words, as the report keeps them.
    const auto* words = reinterpret_cast<const std::uint32_t*>(frame);
    std::memcpy(report.registers.data(), words + kFirstRegister, held * sizeof(std::uint32_t));
    report.registerCount = kFrameRegisters;

    // The stack holds the return addresses and the local variables of the
    // functions that were running. The stack pointer itself may be wrong, so
    // this code follows it only if it points into RAM, and stops at the end of
    // RAM.
    const std::uint32_t sp = StackPointer(*frame) - kStackBelowPointer;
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

// ESP-IDF calls this function from the watchdog's interrupt, because the
// firmware defines it. ESP-IDF has already listed the late tasks on the
// console, and enters the panic handler next.
extern "C" void esp_task_wdt_isr_user_handler(void) {
  (void)esp_task_wdt_print_triggered_tasks(
      [](void* late, const char* message) { static_cast<bn::hw::LateTasks*>(late)->Take(message); }, &bn::hw::lateTasks,
      nullptr);
  bn::hw::watchdogTimedOut.store(true, std::memory_order_release);
}

extern "C" void __wrap_esp_panic_handler(panic_info_t* info) {
  // The exchange removes the action, so that it runs once at most, on one core.
  // If the action faults, this function runs again and continues with the
  // report.
  if (const auto action = bn::hw::crashAction.exchange(nullptr, std::memory_order_acq_rel); action != nullptr) {
    action();
  }
  // Only the first call saves a report. If the handler itself faults, this
  // function runs again, and must neither loop nor replace the report of the
  // original crash. On a chip with two cores, both may panic at once, and the
  // exchange lets only one of them save. (The C3 has no atomic instructions, so
  // ESP-IDF performs the exchange with interrupts masked, as they already are
  // here. The S3 and the S31 use an atomic instruction.)
  static std::atomic<bool> entered{false};
  if (info != nullptr && !entered.exchange(true, std::memory_order_acq_rel)) {
    bn::hw::SaveCrash(*info);
  }
  __real_esp_panic_handler(info);
}

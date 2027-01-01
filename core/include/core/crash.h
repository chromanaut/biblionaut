#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "core/trace.h"

// Crash reports: what the firmware saves when a fault, an abort, or a lack of
// memory stops it, so that a developer can find the cause.
//
// During the crash, the hardware port fills in a CrashReport and stores it in
// memory that survives the restart. On the next start, the application reads
// the report through CrashStore and sends it on the diagnostic stream.
// tools/bn-symbolize maps the addresses in it to source lines.
// docs/diagnostics.md (Crash reports) describes the whole path.

namespace bn::core {

// The processor that a report came from. It determines the names and the order
// of the registers, and which addresses are code.
enum class CrashArch : std::uint8_t {
  kUnknown = 0,
  // RISC-V. Registers: mepc, ra, sp, gp, tp, t0-t2, s0, s1, a0-a7, s2-s11,
  // t3-t6, mstatus, mtvec, mcause, mtval.
  kEsp32C3 = 1,
  // Xtensa. Registers: pc, ps, a0-a15, sar, exccause, excvaddr, lbeg, lend,
  // lcount.
  kEsp32S3 = 2,
  // RISC-V, with the C3's registers.
  kEsp32S31 = 3,
};

inline constexpr std::size_t kCrashMaxRegisters = 36;
inline constexpr std::size_t kCrashMaxStackBytes = 1024;
inline constexpr std::size_t kCrashMaxTraceRecords = 32;

// What the firmware saves about one crash. It is plain data without pointers,
// so that it can be in memory that survives a restart. Each text field ends
// with a zero byte. SetCrashText() truncates a text that is too long.
struct CrashReport {
  std::uint64_t timeUs;        // Time of the crash, since the start of that run.
  std::uint32_t bootsSince;    // Starts since the crash: 1 on the first start after it.
  std::uint32_t stackAddress;  // Address of stack[0]: the stack pointer at the crash, or 16 bytes below it on the S3.
  std::uint16_t stackSize;     // Bytes of `stack` in use.
  CrashArch arch;
  std::uint8_t registerCount;  // Entries of `registers` in use.
  std::uint8_t traceCount;     // Entries of `trace` in use.

  std::array<char, 96> reason;   // "Load access fault", "abort() was called at PC 0x42001234".
  std::array<char, 16> task;     // The running task, whose registers and stack these are.
  std::array<char, 40> version;  // The version of the firmware that crashed, as its hello states it.
  std::array<char, 20> buildId;  // The start of the SHA-256 of that firmware's ELF file, in hex.

  std::array<std::uint32_t, kCrashMaxRegisters> registers;  // In the order that `arch` defines.
  std::array<std::uint8_t, kCrashMaxStackBytes> stack;      // The stack, from stackAddress up.
  std::array<TraceRecord, kCrashMaxTraceRecords> trace;     // The last records before the crash, the oldest first.
};

// Copies as much of `text` as fits into a text field of a report, and fills the
// rest of the field with zeros. The crash handler can call this.
void SetCrashText(std::span<char> field, std::string_view text) noexcept;

// Returns the content of a text field.
std::string_view CrashText(std::span<const char> field) noexcept;

// The encoding of a report, for sending and storing it:
//
//   u8   format (kCrashFormat)
//   u8   arch
//   u8   register count
//   u8   trace record count
//   u16  stack size
//   u32  boots since the crash
//   u32  time, low half; u32 time, high half
//   u32  stack address
//   reason, task, version, build id: each a length byte, then that many characters
//   registers, u32 each
//   stack bytes
//   trace records, 16 bytes each, as in a trace frame
//   u32  CRC-32 of everything before it
//
// Integers are little-endian.
inline constexpr std::uint8_t kCrashFormat = 1;

// The size of the largest encoded report.
inline constexpr std::size_t kMaxEncodedCrashReportSize = 22 + (1 + 95) + (1 + 15) + (1 + 39) + (1 + 19) +
                                                          (kCrashMaxRegisters * 4) + kCrashMaxStackBytes +
                                                          (kCrashMaxTraceRecords * 16) + 4;

// Returns the size of the encoding of `report`.
std::size_t EncodedCrashReportSize(const CrashReport& report) noexcept;

// Writes the encoding of `report` from byte `offset` on, as much as fits into
// `out`, and returns the number of bytes written. Returns 0 if `offset` is at
// or past the end. A caller can therefore send a report in pieces, without a
// buffer for all of it.
std::size_t EncodeCrashReport(const CrashReport& report, std::size_t offset, std::span<std::uint8_t> out) noexcept;

// Decodes a whole encoded report. Returns false if the bytes are incomplete or
// damaged, or in an unknown format. The content of `report` is then
// unspecified.
[[nodiscard]] bool DecodeCrashReport(std::span<const std::uint8_t> bytes, CrashReport& report) noexcept;

// Keeps a crash report across restarts. Each hardware port implements it, and
// its crash handler saves the report.
class CrashStore {
 public:
  // Returns the report of the last crash, or null if there is none. The report
  // stays available on every start until the device loses power or crashes
  // again, because often nobody watches the start right after a crash.
  virtual const CrashReport* Saved() noexcept = 0;

  // Sets the firmware version that later reports record. `version` must stay
  // valid for the rest of the run, as a string literal does.
  virtual void SetVersion(const char* version) noexcept = 0;

 protected:
  ~CrashStore() = default;  // Never destroyed through the interface.
};

}  // namespace bn::core

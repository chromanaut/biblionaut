#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

namespace bn::core {

// A stretch of NOR flash that code reads in place and writes: on a device, a
// partition of its flash, mapped into the processor's address space.
//
// A write to NOR flash can only clear bits. It changes each bit that is 0 in
// the written byte to 0 and leaves every other bit as it was, so writing a
// byte over an erased byte (0xFF) stores it, and writing over anything else
// stores the two bytes' AND. Only an erase sets bits back to 1, and it erases
// a whole sector. On a device a write takes well under a millisecond and an
// erase tens of milliseconds, during which the device does nothing else.
class NorFlash {
 public:
  // The bytes that one erase sets to 0xFF.
  static constexpr std::size_t kSectorBytes = 4096;

  // The bytes, a whole number of sectors, which stay where they are. A write
  // or an erase changes them in place.
  virtual std::span<const std::uint8_t> Bytes() const noexcept = 0;

  // Writes `bytes` at `at`. False if they do not all lie inside the flash, or
  // if the device reports a failure, after which any part of them may have
  // been written.
  [[nodiscard]] virtual bool Write(std::size_t at, std::span<const std::uint8_t> bytes) noexcept = 0;

  // Erases sector `sector`. False if there is no such sector, or if the
  // device reports a failure, after which the sector may hold anything.
  [[nodiscard]] virtual bool Erase(std::size_t sector) noexcept = 0;

 protected:
  ~NorFlash() = default;  // Never destroyed through the interface.
};

// A NorFlash over memory that the caller keeps alive and in place, for the
// desktop and the tests. It is stricter than a device: it refuses, and
// counts, a write that would need a bit set back to 1, which on a device
// would silently store something other than what was written. It can also
// lose power partway through a write.
class MemoryNorFlash final : public NorFlash {
 public:
  MemoryNorFlash() noexcept = default;
  // `bytes` holds whatever the flash holds at the start. Any bytes after its
  // last whole sector are not part of the flash.
  explicit MemoryNorFlash(std::span<std::uint8_t> bytes) noexcept
      : bytes_(bytes.first(bytes.size() - bytes.size() % kSectorBytes)) {}

  std::span<const std::uint8_t> Bytes() const noexcept override { return bytes_; }
  [[nodiscard]] bool Write(std::size_t at, std::span<const std::uint8_t> bytes) noexcept override;
  [[nodiscard]] bool Erase(std::size_t sector) noexcept override;

  // The power fails after `bytes` more bytes have been written. Of the byte
  // that was being written then, the bits that are 1 in `unwritten` stay as
  // they were. Every write and erase from then on fails and changes nothing,
  // until PowerOn().
  void CutPowerAfter(std::size_t bytes, std::uint8_t unwritten = 0xFF) noexcept {
    cut_ = true;
    untilCut_ = bytes;
    unwritten_ = unwritten;
  }
  void PowerOn() noexcept {
    cut_ = false;
    off_ = false;
  }
  bool PowerIsOff() const noexcept { return off_; }

  // How many writes and erases it has carried out, how many bytes the writes
  // wrote, and how many writes it refused because they needed a bit set
  // back to 1.
  std::size_t Writes() const noexcept { return writes_; }
  std::size_t BytesWritten() const noexcept { return bytesWritten_; }
  std::size_t Erases() const noexcept { return erases_; }
  std::size_t Refused() const noexcept { return refused_; }

 private:
  std::span<std::uint8_t> bytes_;
  std::size_t writes_ = 0;
  std::size_t bytesWritten_ = 0;
  std::size_t erases_ = 0;
  std::size_t refused_ = 0;
  std::size_t untilCut_ = 0;
  std::uint8_t unwritten_ = 0xFF;
  bool cut_ = false;
  bool off_ = false;
};

}  // namespace bn::core

#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

namespace bn::core {

// NOR flash that code reads in place and writes. On a device, this is a
// partition of the flash that is mapped into the processor's address space.
//
// A write can only clear bits: writing to an erased byte (0xFF) stores the new
// byte, and writing to any other byte stores the AND of the old byte and the
// new byte. Only an erase sets bits to 1, and it erases a whole sector. On a
// device, a write takes less than a millisecond, and an erase takes tens of
// milliseconds. The device does nothing else during a write or an erase.
class NorFlash {
 public:
  // The size of a sector, which an erase sets to 0xFF.
  static constexpr std::size_t kSectorBytes = 4096;

  // Returns the contents, a whole number of sectors. The address stays the
  // same, and a write or an erase changes the bytes in place.
  virtual std::span<const std::uint8_t> Bytes() const noexcept = 0;

  // Writes `bytes` at offset `at`. Returns false if they do not fit inside the
  // flash, or if the device reports a failure. After a failure, the flash may
  // contain any part of them.
  [[nodiscard]] virtual bool Write(std::size_t at, std::span<const std::uint8_t> bytes) noexcept = 0;

  // Erases a sector. Returns false if there is no such sector, or if the device
  // reports a failure. After a failure, the contents of the sector are
  // undefined.
  [[nodiscard]] virtual bool Erase(std::size_t sector) noexcept = 0;

 protected:
  ~NorFlash() = default;  // Never destroyed through the interface.
};

// A NorFlash over memory that the caller keeps alive, for the desktop and the
// tests. It rejects and counts a write that would have to set a bit to 1. A
// device would store the wrong byte without reporting an error. It can also
// simulate a power failure during a write.
class MemoryNorFlash final : public NorFlash {
 public:
  MemoryNorFlash() noexcept = default;
  // `bytes` is the initial contents of the flash. An incomplete sector at the
  // end is not part of the flash.
  explicit MemoryNorFlash(std::span<std::uint8_t> bytes) noexcept
      : bytes_(bytes.first(bytes.size() - bytes.size() % kSectorBytes)) {}

  std::span<const std::uint8_t> Bytes() const noexcept override { return bytes_; }
  [[nodiscard]] bool Write(std::size_t at, std::span<const std::uint8_t> bytes) noexcept override;
  [[nodiscard]] bool Erase(std::size_t sector) noexcept override;

  // Makes the power fail after `bytes` more bytes are written. In the next
  // byte, the bits that are 1 in `unwritten` keep their old values. After that,
  // every write and erase fails and changes nothing, until PowerOn().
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

  // The number of writes that succeeded or that a power failure interrupted,
  // the number of bytes that they wrote, the number of erases, and the number
  // of writes that would have had to set a bit to 1.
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

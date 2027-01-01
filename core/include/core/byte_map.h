#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace bn::core {

// Bytes that the caller reads in place, one range at a time. On a device, they
// are a partition of the flash. The device maps a range into the processor's
// address space, which has room for only a limited amount at a time. So map the
// range that you need, read it, and unmap it when you have finished.
class ByteMap {
 public:
  // Returns the total number of bytes.
  virtual std::size_t Size() const noexcept = 0;

  // Returns the `length` bytes at offset `at`, which the caller can read until
  // it passes the span to Unmap(). Returns an empty span if `length` is 0, if
  // the range is not entirely inside the bytes, or if the address space has no
  // room for it. Each range uses room in whole pages, and two ranges in the
  // same page each use room for that page.
  [[nodiscard]] virtual std::span<const std::uint8_t> Map(std::size_t at, std::size_t length) noexcept = 0;

  // Releases a range that Map() returned. Ignores any other span.
  virtual void Unmap(std::span<const std::uint8_t> stretch) noexcept = 0;

  // Returns how much room the mapped ranges use, in bytes.
  virtual std::size_t MappedBytes() const noexcept = 0;

 protected:
  ~ByteMap() = default;  // Never destroyed through the interface.
};

// A ByteMap over memory that the caller keeps alive. It can count room in pages
// and limit their number, so that the desktop rejects the same requests as a
// device.
class MemoryByteMap final : public ByteMap {
 public:
  // The most ranges that can be mapped at the same time.
  static constexpr std::size_t kMostStretches = 32;

  MemoryByteMap() noexcept = default;
  // Limits only the number of ranges. Each range uses as much room as its
  // length.
  explicit MemoryByteMap(std::span<const std::uint8_t> bytes) noexcept : bytes_(bytes) {}
  // Counts room in pages of `pageBytes` bytes, and allows `pages` of them.
  // `pageBytes` must not be 0.
  MemoryByteMap(std::span<const std::uint8_t> bytes, std::size_t pageBytes, std::size_t pages) noexcept
      : bytes_(bytes), pageBytes_(pageBytes == 0 ? 1 : pageBytes), pages_(pages) {}

  std::size_t Size() const noexcept override { return bytes_.size(); }
  [[nodiscard]] std::span<const std::uint8_t> Map(std::size_t at, std::size_t length) noexcept override;
  void Unmap(std::span<const std::uint8_t> stretch) noexcept override;
  std::size_t MappedBytes() const noexcept override { return mappedPages_ * pageBytes_; }

  // The number of ranges that are mapped, the number of calls to Map() that
  // succeeded, and the most room that was ever in use, in bytes.
  std::size_t Stretches() const noexcept { return stretches_; }
  std::size_t Maps() const noexcept { return maps_; }
  std::size_t MostMappedBytes() const noexcept { return mostMappedPages_ * pageBytes_; }

 private:
  struct Stretch {
    const std::uint8_t* data = nullptr;
    std::size_t length = 0;
    std::size_t pages = 0;
  };

  std::span<const std::uint8_t> bytes_;
  std::size_t pageBytes_ = 1;
  std::size_t pages_ = SIZE_MAX;
  std::array<Stretch, kMostStretches> mapped_{};
  std::size_t stretches_ = 0;
  std::size_t mappedPages_ = 0;
  std::size_t mostMappedPages_ = 0;
  std::size_t maps_ = 0;
};

}  // namespace bn::core

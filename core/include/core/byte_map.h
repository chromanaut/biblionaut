#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace bn::core {

// Bytes that are read in place, one stretch at a time. On a device the
// bytes are a partition of its flash, and the device reads a stretch by
// mapping it into the processor's address space, which has room for only a
// limited amount at once. So a caller requests the stretch it needs, reads
// it through the returned span, and releases it when it has finished.
class ByteMap {
 public:
  // How many bytes there are.
  virtual std::size_t Size() const noexcept = 0;

  // Returns the `length` bytes starting at `at`, which the caller can read
  // until it passes the span to Unmap(). Returns an empty span if `length`
  // is 0, if the bytes are not all there, or if there is no room for them.
  // Room is used in whole pages, so two stretches that share a page each
  // use that page.
  [[nodiscard]] virtual std::span<const std::uint8_t> Map(std::size_t at, std::size_t length) noexcept = 0;

  // Releases a stretch that Map() returned. Ignores any other span.
  virtual void Unmap(std::span<const std::uint8_t> stretch) noexcept = 0;

  // The room, in bytes, that the stretches mapped now use.
  virtual std::size_t MappedBytes() const noexcept = 0;

 protected:
  ~ByteMap() = default;  // Never destroyed through the interface.
};

// A ByteMap over memory that the caller keeps alive and in place. It can
// count room in pages, as a device does, and have a limited number of them,
// so that the desktop rejects the same requests that a device would.
class MemoryByteMap final : public ByteMap {
 public:
  // The maximum number of stretches mapped at once.
  static constexpr std::size_t kMostStretches = 32;

  MemoryByteMap() noexcept = default;
  // All of `bytes` can be mapped at once, and each stretch uses room equal
  // to its own length.
  explicit MemoryByteMap(std::span<const std::uint8_t> bytes) noexcept : bytes_(bytes) {}
  // Counts room in pages of `pageBytes` bytes, which is not 0, and allows
  // `pages` of them.
  MemoryByteMap(std::span<const std::uint8_t> bytes, std::size_t pageBytes, std::size_t pages) noexcept
      : bytes_(bytes), pageBytes_(pageBytes == 0 ? 1 : pageBytes), pages_(pages) {}

  std::size_t Size() const noexcept override { return bytes_.size(); }
  [[nodiscard]] std::span<const std::uint8_t> Map(std::size_t at, std::size_t length) noexcept override;
  void Unmap(std::span<const std::uint8_t> stretch) noexcept override;
  std::size_t MappedBytes() const noexcept override { return mappedPages_ * pageBytes_; }

  // The number of stretches mapped now, the number mapped in total, and the
  // most room ever used at once, in bytes.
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

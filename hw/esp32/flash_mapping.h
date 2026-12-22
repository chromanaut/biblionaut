#pragma once

#include <cstddef>
#include <cstdint>

namespace bn::hw {

// The C3 ROM requests a list of page numbers and a mapping record. Either
// can be 20 bytes. Allow one more small request than the font map limit,
// plus a list large enough for all 128 MMU pages. The caller serializes
// access. Inline the two operations into the IRAM callbacks.
class FlashMappingPool final {
 public:
  static constexpr std::size_t kMappings = 32;
  static constexpr std::size_t kSmallBytes = 24;
  static constexpr std::size_t kListBytes = 128 * sizeof(std::uint32_t);

  struct Statistics {
    std::uint32_t live = 0;
    std::uint32_t peak = 0;
    std::uint32_t refused = 0;
    std::uint32_t largest = 0;
  };

#if defined(__GNUC__)
  [[gnu::always_inline]]
#endif
  [[nodiscard]] inline void* Allocate(std::size_t bytes) noexcept {
    if (bytes > stats_.largest) {
      stats_.largest = static_cast<std::uint32_t>(bytes);
    }
    void* result = nullptr;
    if (bytes != 0 && bytes <= kSmallBytes) {
      for (std::size_t i = 0; i < kMappings + 1; ++i) {
        if (!used_[i]) {
          used_[i] = true;
          result = slots_[i];
          break;
        }
      }
    } else if (bytes > kSmallBytes && bytes <= kListBytes && !listUsed_) {
      listUsed_ = true;
      result = list_;
    }
    if (result == nullptr) {
      ++stats_.refused;
    } else if (++stats_.live > stats_.peak) {
      stats_.peak = stats_.live;
    }
    return result;
  }

  // Only a pointer outside the pool can be a record that ESP-IDF allocated
  // on the heap before board startup. Never pass an invalid slot to free.
  enum class ReleaseResult : std::uint8_t { kReleased, kInvalid, kOutside };

#if defined(__GNUC__)
  [[gnu::always_inline]]
#endif
  [[nodiscard]] inline ReleaseResult Release(void* p) noexcept {
    if (p == nullptr) {
      return ReleaseResult::kInvalid;
    }
    const auto address = reinterpret_cast<std::uintptr_t>(p);
    if (address - reinterpret_cast<std::uintptr_t>(this) >= sizeof(*this)) {
      return ReleaseResult::kOutside;
    }
    if (p == list_) {
      if (!listUsed_) {
        return ReleaseResult::kInvalid;
      }
      listUsed_ = false;
    } else {
      const auto offset = address - reinterpret_cast<std::uintptr_t>(slots_);
      if (offset >= sizeof(slots_) || offset % kSmallBytes != 0 || !used_[offset / kSmallBytes]) {
        return ReleaseResult::kInvalid;
      }
      used_[offset / kSmallBytes] = false;
    }
    --stats_.live;
    return ReleaseResult::kReleased;
  }

  Statistics Stats() const noexcept { return stats_; }

 private:
  alignas(8) std::uint8_t slots_[kMappings + 1][kSmallBytes]{};
  bool used_[kMappings + 1]{};
  alignas(8) std::uint8_t list_[kListBytes]{};
  bool listUsed_ = false;
  Statistics stats_;
};

void InstallFlashMappingPool() noexcept;

}  // namespace bn::hw

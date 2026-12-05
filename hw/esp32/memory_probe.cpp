#include <esp_heap_caps.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include "hw/platform.h"

namespace bn::hw {

namespace {

class EspMemoryProbe final : public core::MemoryProbe {
 public:
  // The chip's own RAM. On a chip without PSRAM (the C3) this is every
  // region the C and C++ allocators draw from, so the figures are those of
  // the whole heap; on one whose allocators use PSRAM as well (the S3), it
  // leaves the PSRAM out, which Psram() reports.
  std::optional<core::HeapStats> Heap() noexcept override { return Stats(MALLOC_CAP_INTERNAL); }

  std::optional<core::HeapStats> Psram() noexcept override {
    if (heap_caps_get_total_size(MALLOC_CAP_SPIRAM) == 0) {
      return std::nullopt;
    }
    return Stats(MALLOC_CAP_SPIRAM);
  }

  // FreeRTOS records the deepest each task's stack has ever reached; on this
  // port the figure is in bytes.
  std::optional<std::uint32_t> StackHeadroom() noexcept override {
    return static_cast<std::uint32_t>(uxTaskGetStackHighWaterMark(nullptr));
  }

 private:
  static core::HeapStats Stats(std::uint32_t caps) noexcept {
    return core::HeapStats{
        .freeBytes = static_cast<std::uint32_t>(heap_caps_get_free_size(caps)),
        .largestFreeBlock = static_cast<std::uint32_t>(heap_caps_get_largest_free_block(caps)),
        .lowestFreeBytes = static_cast<std::uint32_t>(heap_caps_get_minimum_free_size(caps)),
    };
  }
};

}  // namespace

core::MemoryProbe& SystemMemoryProbe() noexcept {
  static EspMemoryProbe instance;
  return instance;
}

}  // namespace bn::hw

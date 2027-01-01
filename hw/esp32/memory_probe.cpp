#include <esp_attr.h>
#include <esp_heap_caps.h>
#include <esp_rom_caps.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <sdkconfig.h>

#include "core/metrics.h"
#include "esp32/flash_mapping.h"
#include "hw/platform.h"

#if CONFIG_IDF_TARGET_ESP32C3 && CONFIG_SPI_FLASH_ROM_IMPL && ESP_ROM_HAS_SPI_FLASH_MMAP
// A private entry point of the ROM, which ESP-IDF's spi_flash_rom_impl_init()
// also calls. The ROM uses the callbacks for every mapping, not only those of
// SystemFonts().
// NOLINTNEXTLINE(readability-identifier-naming) The ROM fixes this symbol's spelling.
extern "C" void spi_flash_mmap_os_func_set(void* (*allocate)(std::size_t), void (*release)(void*));
#endif

namespace bn::hw {

namespace {

#if CONFIG_IDF_TARGET_ESP32C3 && CONFIG_SPI_FLASH_ROM_IMPL && ESP_ROM_HAS_SPI_FLASH_MMAP
constinit FlashMappingPool mappings;
portMUX_TYPE guard = portMUX_INITIALIZER_UNLOCKED;
core::Gauge peak{"map_pool_peak"};
core::Gauge refused{"map_pool_refused"};
core::Gauge largest{"map_pool_bytes"};

void* IRAM_ATTR AllocateMapping(std::size_t bytes) {
  portENTER_CRITICAL(&guard);
  void* p = mappings.Allocate(bytes);
  portEXIT_CRITICAL(&guard);
  return p;
}

void IRAM_ATTR ReleaseMapping(void* p) {
  portENTER_CRITICAL(&guard);
  const auto result = mappings.Release(p);
  portEXIT_CRITICAL(&guard);
  if (result == FlashMappingPool::ReleaseResult::kOutside) {
    heap_caps_free(p);
  }
}

// Updates the metrics. Never do this in the ROM's callbacks.
void SampleMappings() noexcept {
  portENTER_CRITICAL(&guard);
  const auto stats = mappings.Stats();
  portEXIT_CRITICAL(&guard);
  peak.Set(stats.peak);
  refused.Set(stats.refused);
  largest.Set(stats.largest);
}
#endif

class EspMemoryProbe final : public core::MemoryProbe {
 public:
  // Reports the heap in internal RAM, which is the whole heap on a chip without
  // PSRAM. Psram() reports the PSRAM of the other chips.
  std::optional<core::HeapStats> Heap() noexcept override {
#if CONFIG_IDF_TARGET_ESP32C3 && CONFIG_SPI_FLASH_ROM_IMPL && ESP_ROM_HAS_SPI_FLASH_MMAP
    SampleMappings();
#endif
    return Stats(MALLOC_CAP_INTERNAL);
  }

  std::optional<core::HeapStats> Psram() noexcept override {
    if (heap_caps_get_total_size(MALLOC_CAP_SPIRAM) == 0) {
      return std::nullopt;
    }
    return Stats(MALLOC_CAP_SPIRAM);
  }

  // FreeRTOS records the least space that was ever left on each task's stack.
  // In ESP-IDF's port, the figure is in bytes.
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

void InstallFlashMappingPool() noexcept {
#if CONFIG_IDF_TARGET_ESP32C3 && CONFIG_SPI_FLASH_ROM_IMPL && ESP_ROM_HAS_SPI_FLASH_MMAP
  spi_flash_mmap_os_func_set(AllocateMapping, ReleaseMapping);
#endif
}

core::MemoryProbe& SystemMemoryProbe() noexcept {
  static EspMemoryProbe instance;
  return instance;
}

}  // namespace bn::hw

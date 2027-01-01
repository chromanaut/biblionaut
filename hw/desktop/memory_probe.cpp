#include "hw/platform.h"

namespace bn::hw {

namespace {

// Reports nothing, because a desktop process has neither a fixed heap nor small
// task stacks.
class DesktopMemoryProbe final : public core::MemoryProbe {
 public:
  std::optional<core::HeapStats> Heap() noexcept override { return std::nullopt; }
  std::optional<core::HeapStats> Psram() noexcept override { return std::nullopt; }
  std::optional<std::uint32_t> StackHeadroom() noexcept override { return std::nullopt; }
};

}  // namespace

core::MemoryProbe& SystemMemoryProbe() noexcept {
  static DesktopMemoryProbe instance;
  return instance;
}

}  // namespace bn::hw

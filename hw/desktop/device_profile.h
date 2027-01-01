#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "core/display.h"
#include "core/input.h"
#include "device_config.h"
#include "hw/plane_controller.h"

// The devices that the desktop can simulate: for each, its panel, the time that
// the panel needs for each operation, its orientation for reading, and its
// buttons. The desktop's panel (SimDisplay) and window (PanelView,
// DeviceLayout) read these descriptions. docs/panel-and-buttons.md (Desktop
// simulation) explains them.

namespace bn::hw {

// The rotation from the panel's own orientation into reading orientation.
using ReadingTurn = core::PanelTurn;

// An edge of the device in reading orientation.
enum class Edge : std::uint8_t { kTop, kRight, kBottom, kLeft };

// The place of a button: on `edge`, `length` long, from `start` along the edge.
// Both are in the panel's pixels. `start` is measured from the panel's top on
// the left and right edges, and from its left on the top and bottom edges.
struct ButtonSpot {
  core::Button button = core::Button::kBack;
  const char* label = "";  // Drawn on the button in 8 by 8 letters.
  Edge edge = Edge::kBottom;
  int start = 0;
  int length = 0;
};

// The time that the panel stays busy for each operation.
struct PanelTimes {
  std::uint64_t fullRefreshUs = 0;
  std::uint64_t halfRefreshUs = 0;
  std::uint64_t fastRefreshUs = 0;
  std::uint64_t grayRefreshUs = 0;  // The gray pass, on a panel of planes with grays.
  std::uint64_t powerOffUs = 0;
  std::uint64_t powerOnUs = 0;  // Added to a refresh that starts with the voltages off.
};

// The unit of a ghost's strength is 1 / kGhostWhole. A ghost of kGhostWhole
// would make any pixel black.
inline constexpr std::uint16_t kGhostWhole = 10000;

// The strength of the traces that earlier pictures leave on a panel
// (PanelGhosts), in parts of kGhostWhole of a pixel's gray as the desktop draws
// it. An image's grays are not proportional to light: a pixel that reflects 18%
// less light has a gray about 9% lower.
struct GhostStrengths {
  // The ghost that the first fast refresh leaves in a pixel that it makes
  // lighter.
  std::uint16_t first = 0;
  // The strongest ghost that any number of fast refreshes leaves in a pixel.
  std::uint16_t limit = 0;
  // The share of a white pixel's ghost that each fast refresh removes, on a
  // panel whose fast refresh drives a pixel that stays white.
  std::uint16_t fade = 0;
  // The extra darkness that a gray pass gives a pixel that was already black.
  std::uint16_t grayAfterBlack = 0;
};

struct DeviceProfile {
  const char* name = "";      // The name for BN_DEVICE.
  core::DisplaySize panel{};  // In the panel's own orientation.
  ReadingTurn turn = ReadingTurn::kNone;
  // The number of gray levels that the panel shows, 2 or 4. A panel of planes
  // shows 4 with a gray pass (hw::PlaneController::Levels()), and a panel of
  // levels shows them in a single refresh.
  std::uint32_t levels = 2;
  DeviceConfig config{};
  // How a panel of planes keeps its two planes (hw::PlaneController::PlanesKept()).
  hw::PlaneKeeping planes = hw::PlaneKeeping::kSwapping;
  PanelTimes times;
  GhostStrengths ghosts{};
  // The spots of the buttons. A button with several spots has an entry for
  // each. For example, the Metalio E-Ink 4 has Up and Down twice: as keys on
  // its case, and as keys drawn below its page.
  std::span<const ButtonSpot> buttons;
  // Whether the device has a touch panel. A click on the page, or a touch in
  // the script, is then a touch event at that place
  // (core::InputEventKind::kTouch).
  bool touch = false;
  // Whether the device has a front light that the firmware drives. The
  // desktop's light only stores its level (hw::SystemLight()).
  bool light = false;
  // Whether the device has a vibration motor that the firmware runs briefly at
  // a touch. The desktop's motor only stores whether the buzz is on
  // (hw::SystemHaptics()).
  bool haptics = false;
  // Whether the device has a clock that keeps the date and the time of day
  // (hw::SystemWallClock()).
  bool wallClock = false;
  // The most pages of kFontPageBytes of the fonts image that the device can map
  // at once. The processor's address space limits them, because it must also
  // map the firmware.
  std::size_t fontPages = 0;
  // The PSRAM from which the device's heap serves an ordinary request
  // (hw::HeapPsramBytes()).
  std::size_t heapPsramBytes = 0;
};

// The size of the pages in which a device maps its flash.
inline constexpr std::size_t kFontPageBytes = 65536;

// The most spots that the buttons of a device may have.
inline constexpr std::size_t kMaxButtonSpots = 16;

// The Xteink X4.
const DeviceProfile& X4() noexcept;

// The Xteink X3.
const DeviceProfile& X3() noexcept;

// LilyGo's T5 S3 Pro Lite.
const DeviceProfile& T5() noexcept;

// The Eegoread A4 and A4 Lite.
const DeviceProfile& A4() noexcept;
const DeviceProfile& A4Lite() noexcept;

// The Metalio E-Ink 4.
const DeviceProfile& Metalio4() noexcept;

// Returns every device that the desktop can simulate, the X4 first.
std::span<const DeviceProfile> Devices() noexcept;

// Returns the device with that name, or null if there is none.
const DeviceProfile* FindDevice(std::string_view name) noexcept;

// Returns the device that the environment variable BN_DEVICE names, or the X4
// if the variable is not set. If the desktop does not know the name, this warns
// once and returns the X4.
const DeviceProfile& ChosenDevice() noexcept;

}  // namespace bn::hw

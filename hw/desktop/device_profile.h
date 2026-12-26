#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "core/display.h"
#include "core/input.h"
#include "hw/plane_controller.h"

// The devices that the desktop can simulate, each described once: its
// panel, how long the panel takes for each operation, how the device is held
// for reading, and its buttons. The desktop's panel (SimDisplay) and window
// (PanelView, DeviceLayout) read each device's description from here.

namespace bn::hw {

// How to rotate the panel's picture from the panel's own orientation into
// reading orientation on the device. This is core's own type for it.
using ReadingTurn = core::PanelTurn;

// An edge of the device, held in reading orientation.
enum class Edge : std::uint8_t { kTop, kRight, kBottom, kLeft };

// Where a button is: on `edge`, `length` long, from `start` along the edge.
// Both are in the panel's pixels, measured from the panel's top along the
// left and right edges, and from its left along the top and bottom.
struct ButtonSpot {
  core::Button button = core::Button::kBack;
  const char* label = "";  // Drawn on it, in 8 by 8 letters.
  Edge edge = Edge::kBottom;
  int start = 0;
  int length = 0;
};

// How long the panel stays busy for each operation.
struct PanelTimes {
  std::uint64_t fullRefreshUs = 0;
  std::uint64_t halfRefreshUs = 0;
  std::uint64_t fastRefreshUs = 0;
  std::uint64_t grayRefreshUs = 0;  // The gray pass, on a panel of planes with grays.
  std::uint64_t powerOffUs = 0;
  std::uint64_t powerOnUs = 0;  // Before the first refresh with the voltages off.
};

// The whole that a ghost is measured in parts of: a ghost of kGhostWhole would
// make any pixel black.
inline constexpr std::uint16_t kGhostWhole = 10000;

// How strongly a panel shows traces of earlier pictures (PanelGhosts), each in
// parts of kGhostWhole of the pixel's gray as the desktop draws it. An image's
// grays are not proportional to light: a pixel that gives off 18% less light
// has a gray about 9% lower.
struct GhostStrengths {
  // What the first fast refresh leaves in a pixel that it makes lighter.
  std::uint16_t first = 0;
  // The most that fast refreshes leave in a pixel, however many there are.
  std::uint16_t limit = 0;
  // How much of a white pixel's trace each fast refresh removes, on a panel
  // whose fast refresh drives a pixel that stays white.
  std::uint16_t fade = 0;
  // How much darker a gray pass makes a pixel that was black already.
  std::uint16_t grayAfterBlack = 0;
};

// What kind of controller a panel has, and so which panel class sits over it.
enum class PanelKind : std::uint8_t {
  // Two planes of one bit per pixel (hw/plane_controller.h), under a
  // PlanePanel: the X4, X3, Eegoread A4 and Metalio E-Ink 4 controllers.
  kPlanes,
  // Two images of four levels (hw/level_controller.h), under a LevelPanel:
  // the T5's, whose controller is the firmware itself.
  kLevels,
};

struct DeviceProfile {
  const char* name = "";      // As BN_DEVICE names it.
  core::DisplaySize panel{};  // In the panel's own orientation.
  ReadingTurn turn = ReadingTurn::kNone;
  // The levels of gray the panel shows: 2, or 4. A panel of planes shows 4
  // through a gray pass (hw::PlaneController::Levels()), and a panel of
  // levels shows them in its single refresh.
  std::uint32_t levels = 2;
  PanelKind kind = PanelKind::kPlanes;
  // How a panel of planes keeps its two planes (hw::PlaneController::PlanesKept()).
  hw::PlaneKeeping planes = hw::PlaneKeeping::kSwapping;
  PanelTimes times;
  GhostStrengths ghosts{};
  // Every spot where a button is. A button at more than one spot, as Up and
  // Down are on the Metalio E-Ink 4, which has them as keys on its case and
  // as keys drawn below its page, is listed once for each spot, and is the
  // same button whichever spot is pressed.
  std::span<const ButtonSpot> buttons;
  // Whether Back, Confirm, Left and Right stand in a row below the page
  // (hw::HasButtonRow()).
  bool buttonRow = false;
  // Whether a touch panel lies over the panel, as on the T5. A click on the
  // page, or a touch in the script, is then a touch event where it lands
  // (core::InputEventKind::kTouch).
  bool touch = false;
  // Whether the device has a front light that the firmware drives, as the
  // T5 does. The desktop's light keeps the level it is set to and lights
  // nothing (hw::SystemLight()).
  bool light = false;
  // Whether the device has a vibration motor that the firmware buzzes at a
  // touch, as the Metalio E-Ink 4 does. The desktop's motor keeps whether
  // the buzz is on and buzzes nothing (hw::SystemHaptics()).
  bool haptics = false;
  // How many pages of kFontPageBytes of the fonts image can be mapped at
  // once: the room that the processor's address space has left beside the
  // firmware.
  std::size_t fontPages = 0;
  // The PSRAM that the device's heap serves to an ordinary request
  // (hw::HeapPsramBytes()).
  std::size_t heapPsramBytes = 0;
};

// The size of the pages a device maps its flash in.
inline constexpr std::size_t kFontPageBytes = 65536;

// The most spots a device's buttons may be at.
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

// Every device the desktop can simulate, the X4 first.
std::span<const DeviceProfile> Devices() noexcept;

// Returns the device with that name, or null if there is none.
const DeviceProfile* FindDevice(std::string_view name) noexcept;

// The device that the BN_DEVICE environment variable names. Returns the X4
// if the variable names no device, or one the desktop does not know, and
// warns once in the second case.
const DeviceProfile& ChosenDevice() noexcept;

}  // namespace bn::hw

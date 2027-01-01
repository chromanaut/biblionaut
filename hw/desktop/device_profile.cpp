#include "desktop/device_profile.h"

#include <array>
#include <cstdio>
#include <cstdlib>

#include "devices.h"
#include "hw/plane_controller.h"

namespace bn::hw {

namespace {

// In reading orientation, an X4 has four buttons in a row under its panel and
// three down its right edge, in these orders. Their positions along the edges
// are approximate.
constexpr std::array<ButtonSpot, 7> kX4Buttons = {{
    {.button = core::Button::kBack, .label = "Back", .edge = Edge::kBottom, .start = 0, .length = 114},
    {.button = core::Button::kConfirm, .label = "Confirm", .edge = Edge::kBottom, .start = 122, .length = 114},
    {.button = core::Button::kLeft, .label = "Left", .edge = Edge::kBottom, .start = 244, .length = 114},
    {.button = core::Button::kRight, .label = "Right", .edge = Edge::kBottom, .start = 366, .length = 114},
    {.button = core::Button::kPower, .label = "Power", .edge = Edge::kRight, .start = 0, .length = 72},
    {.button = core::Button::kUp, .label = "Up", .edge = Edge::kRight, .start = 266, .length = 96},
    {.button = core::Button::kDown, .label = "Down", .edge = Edge::kRight, .start = 370, .length = 96},
}};

// In reading orientation, an X3 has the X4's row of four buttons under its
// panel. Power is on the top edge at the right, Up is on the left edge, and
// Down is on the right edge. Their positions along the edges come from a
// description, not from a measurement.
constexpr std::array<ButtonSpot, 7> kX3Buttons = {{
    {.button = core::Button::kBack, .label = "Back", .edge = Edge::kBottom, .start = 0, .length = 125},
    {.button = core::Button::kConfirm, .label = "Confirm", .edge = Edge::kBottom, .start = 134, .length = 125},
    {.button = core::Button::kLeft, .label = "Left", .edge = Edge::kBottom, .start = 268, .length = 125},
    {.button = core::Button::kRight, .label = "Right", .edge = Edge::kBottom, .start = 403, .length = 125},
    {.button = core::Button::kPower, .label = "Power", .edge = Edge::kTop, .start = 430, .length = 72},
    {.button = core::Button::kUp, .label = "Up", .edge = Edge::kLeft, .start = 96, .length = 120},
    {.button = core::Button::kDown, .label = "Down", .edge = Edge::kRight, .start = 96, .length = 120},
}};

// The firmware reads two buttons on the T5: BOOT, which acts as Right, and the
// user key, which acts as Left. Touches replace the other buttons
// (hw/t5/input.cpp). In reading orientation, both are on the left edge near the
// bottom, with BOOT above the user key. Their positions along the edge come
// from a description, not from a measurement.
constexpr std::array<ButtonSpot, 2> kT5Buttons = {{
    {.button = core::Button::kRight, .label = "Right", .edge = Edge::kLeft, .start = 700, .length = 110},
    {.button = core::Button::kLeft, .label = "Left", .edge = Edge::kLeft, .start = 830, .length = 110},
}};

// Approximate positions in reading orientation.
constexpr std::array<ButtonSpot, 3> kA4Buttons = {{
    {.button = core::Button::kUp, .label = "Up", .edge = Edge::kRight, .start = 150, .length = 90},
    {.button = core::Button::kDown, .label = "Down", .edge = Edge::kRight, .start = 250, .length = 90},
    {.button = core::Button::kPower, .label = "Power", .edge = Edge::kTop, .start = 408, .length = 84},
}};

// The firmware reads three keys on the right side of the Metalio E-Ink 4's case
// as buttons. The upper volume key is Up, the lower volume key is Down, and the
// power key is below them. The firmware does not read the uppermost key, BOOT,
// as a button (hw/metalio4/input.cpp). The positions along the edge are
// approximate.
//
// The glass below the page shows three more keys, and the touch panel reports
// each as a point (hw/metalio4/touch.h): Home on the left is Back, Previous in
// the middle is Up, and Next on the right is Down. They are centered at the
// points that the touch panel reports, 80, 240, and 400 across a page of 480.
constexpr std::array<ButtonSpot, 6> kMetalio4Buttons = {{
    {.button = core::Button::kUp, .label = "Up", .edge = Edge::kRight, .start = 150, .length = 90},
    {.button = core::Button::kDown, .label = "Down", .edge = Edge::kRight, .start = 250, .length = 90},
    {.button = core::Button::kPower, .label = "Power", .edge = Edge::kRight, .start = 400, .length = 84},
    {.button = core::Button::kBack, .label = "Back", .edge = Edge::kBottom, .start = 30, .length = 100},
    {.button = core::Button::kUp, .label = "Up", .edge = Edge::kBottom, .start = 190, .length = 100},
    {.button = core::Button::kDown, .label = "Down", .edge = Edge::kBottom, .start = 350, .length = 100},
}};

// The ghosts of a panel with a gray pass. `first` and `limit` are guesses, the
// same for every panel, because nobody has measured them. So a simulated panel
// shows where ghosts appear, but not how strong they are on the device.
// `grayAfterBlack` is the mean of the two Eegoread readers' figures (below),
// for the panels that nobody has measured.
constexpr GhostStrengths kUsualGhosts{.first = 300, .limit = 1000, .fade = 0, .grayAfterBlack = 1200};

constexpr GhostStrengths WithGrayAfterBlack(std::uint16_t measured) noexcept {
  GhostStrengths ghosts = kUsualGhosts;
  ghosts.grayAfterBlack = measured;
  return ghosts;
}

// The X3's fast refresh drives a pixel that stays white toward white for 2
// frames, and a pixel that becomes white for 18 (hw/x3/waveforms.h). This
// assumes that it removes the same share of a ghost.
constexpr GhostStrengths kX3Ghosts{.first = kUsualGhosts.first,
                                   .limit = kUsualGhosts.limit,
                                   .fade = kGhostWhole * 2 / 18,
                                   .grayAfterBlack = kUsualGhosts.grayAfterBlack};

constexpr DeviceProfile Eegoread(bool light, PanelTimes times, GhostStrengths ghosts) noexcept {
  return {.name = light ? "a4" : "a4lite",
          .panel = {.width = 768, .height = 552, .cornerRadius = 64},
          .turn = ReadingTurn::kClockwise,
          .levels = 4,
          .config = light ? kA4Config : kA4LiteConfig,
          .planes = hw::PlaneKeeping::kCopying,
          .times = times,
          .ghosts = ghosts,
          .buttons = kA4Buttons,
          .touch = true,
          .light = light,
          .wallClock = true,
          // The ESP32-S3 has 512 mapping pages. The PSRAM uses 128, and the
          // reader's firmware maps 11 pages of instructions and 3 of constants.
          .fontPages = 370,
          .heapPsramBytes = 8388608};
}

constexpr std::array<DeviceProfile, 6> kDevices = {{
    {.name = "x4",
     .panel = {.width = 800, .height = 480},
     // The panel's own orientation is a quarter-turn counterclockwise from
     // reading orientation.
     .turn = ReadingTurn::kClockwise,
     // Black, two grays, and white. A gray pass draws the grays.
     .levels = 4,
     .config = kX4Config,
     // A fast refresh swaps the planes, and switching the voltages off returns
     // them to their original roles. Reading an X4's planes showed this.
     .planes = hw::PlaneKeeping::kSwapping,
     // Measured on an X4. The gray pass and the switch-off after it took 208 ms
     // together, and nobody timed the pass alone. Its time here is therefore
     // 208 ms minus the switch-off's time.
     .times = {.fullRefreshUs = 3'579'000,
               .halfRefreshUs = 1'571'000,
               .fastRefreshUs = 418'000,
               .grayRefreshUs = 69'000,
               .powerOffUs = 139'000},
     .ghosts = kUsualGhosts,
     .buttons = kX4Buttons,
     // The processor's 128 pages, minus the pages of the firmware's code and
     // constants. An X4 with a 280 KB firmware had 123 free.
     .fontPages = 120,
     // The ESP32-C3 has no PSRAM.
     .heapPsramBytes = 0},
    {.name = "x3",
     // The panel as its driver presents it. The controller's rows run in the
     // opposite direction to the X4's, and the driver sends them in reverse, so
     // the panel turns into reading orientation as the X4's does.
     .panel = {.width = 792, .height = 528},
     .turn = ReadingTurn::kClockwise,
     // Black, two grays, and white. A gray pass draws the grays.
     .levels = 4,
     .config = kX3Config,
     // Every refresh copies the new image into the old-image plane, and
     // switching off changes nothing. The pictures that an X3 drew showed this.
     .planes = hw::PlaneKeeping::kCopying,
     // Measured on an X3 with its driver, each from its BUSY period in the
     // trace. The driver makes a full refresh in two parts (hw/x3/display.cpp),
     // which took 456 and 929 ms. The trace does not include the gray pass. Its
     // time comes from a separate measurement with the same tables, and agrees
     // with the 294 ms that the gray check measures for the pass and the
     // switch-off after it.
     .times = {.fullRefreshUs = 1'385'000,
               .halfRefreshUs = 456'000,
               .fastRefreshUs = 379'000,
               .grayRefreshUs = 226'000,
               .powerOffUs = 51'000},
     .ghosts = kX3Ghosts,
     .buttons = kX3Buttons,
     .wallClock = true,
     // The X3 has the X4's chip and firmware.
     .fontPages = 120,
     .heapPsramBytes = 0},
    {.name = "t5",
     .panel = {.width = 960, .height = 540},
     // A quarter-turn clockwise, like the X4's.
     .turn = ReadingTurn::kClockwise,
     // Black, two grays, and white. A single refresh includes the grays.
     .levels = 4,
     // The firmware acts as the panel's controller, and keeps the picture shown
     // and the next picture in four levels (hw/t5/panel_controller.h).
     .config = kT5Config,
     // The time that the caller waits, measured in the book viewer on a T5. A
     // fast refresh took 303 to 315 ms, a half refresh 494 and 509 ms, and a
     // full refresh 876 ms. Each refresh raises and lowers the voltages itself,
     // so the panel has no separate switch-off. After the firmware reports a
     // refresh as finished, the voltages take another 184 ms to fall. On the
     // device, a refresh requested in that time waits. In the simulation, it
     // does not wait.
     .times = {.fullRefreshUs = 876'000,
               .halfRefreshUs = 501'000,
               .fastRefreshUs = 307'000,
               .grayRefreshUs = 0,
               .powerOffUs = 0},
     // The T5 has no gray pass.
     .ghosts = WithGrayAfterBlack(0),
     .buttons = kT5Buttons,
     .touch = true,
     .light = true,
     .wallClock = true,
     // The ESP32-S3 maps its flash and its PSRAM in 512 pages. The 8 MB of
     // PSRAM use 128, and a firmware with the book viewer uses 8. This is
     // calculated from that firmware's build, not measured. The whole fonts
     // partition fits at once.
     .fontPages = 376,
     // The 8 MB that the T5's firmware finds at start.
     .heapPsramBytes = 8388608},
    // The times are BUSY periods measured in the book viewer, with tables of 18
    // frames for a fast refresh and 6 for the gray pass. The A4's half refresh
    // is an estimate: the Lite's, scaled by the ratio of their full refreshes.
    // The grays over black come from a photograph of patches drawn over a black
    // page and a white page. Each figure is the mean of the dark gray's and the
    // light gray's (17% and 9% on the A4, 13% and 8% on the Lite).
    Eegoread(true,
             {.fullRefreshUs = 1'603'000,
              .halfRefreshUs = 883'000,
              .fastRefreshUs = 318'000,
              .grayRefreshUs = 163'000,
              .powerOffUs = 51'000,
              .powerOnUs = 43'000},
             WithGrayAfterBlack(1300)),
    Eegoread(false,
             {.fullRefreshUs = 1'478'000,
              .halfRefreshUs = 814'000,
              .fastRefreshUs = 293'000,
              .grayRefreshUs = 150'000,
              .powerOffUs = 47'000,
              .powerOnUs = 40'000},
             WithGrayAfterBlack(1100)),
    {.name = "metalio4",
     .panel = {.width = 800, .height = 480},
     // A quarter-turn clockwise, like the X4's.
     .turn = ReadingTurn::kClockwise,
     // Black, two grays, and white. A gray pass draws the grays.
     .levels = 4,
     .config = kMetalio4Config,
     // The planes swap and return as the X4's do. Reading an E-Ink 4's planes
     // showed this.
     .planes = hw::PlaneKeeping::kSwapping,
     // From the controller's BUSY periods on an E-Ink 4:
     //
     //   - From voltages off, a full refresh took 871 ms, and a fast refresh
     //     338 ms. The times here are 80 ms less. This assumes that the
     //     voltages need 80 ms to rise before any refresh.
     //   - The 80 ms is the difference between two gray passes with a shorter
     //     waveform, one from voltages off and one from voltages on.
     //   - From voltages on, the gray pass and the switch-off after it took 208
     //     ms, and a switch-off alone 138 ms. So the gray pass takes 70 ms.
     //
     // A half refresh is a full refresh, because the panel has no shorter
     // refresh that flashes (hw/metalio4/display.cpp).
     .times = {.fullRefreshUs = 791'000,
               .halfRefreshUs = 791'000,
               .fastRefreshUs = 258'000,
               .grayRefreshUs = 70'000,
               .powerOffUs = 138'000,
               .powerOnUs = 80'000},
     .ghosts = kUsualGhosts,
     .buttons = kMetalio4Buttons,
     .touch = true,
     .haptics = true,
     .wallClock = true,
     // The ESP32-S3 has 512 mapping pages. The PSRAM uses 128, and a firmware
     // with the book viewer maps 11 pages of instructions and 3 of constants.
     // This is calculated from that firmware's image, not measured.
     .fontPages = 370,
     // The 8 MB that the E-Ink 4's firmware finds at start.
     .heapPsramBytes = 8388608},
}};

const DeviceProfile& Chosen() noexcept {
  // NOLINTNEXTLINE(concurrency-mt-unsafe): read once, before any other thread exists.
  const char* name = std::getenv("BN_DEVICE");
  if (name == nullptr) {
    return kDevices[0];
  }
  for (const DeviceProfile& device : kDevices) {
    if (std::string_view(name) == device.name) {
      return device;
    }
  }
  std::fprintf(stderr, "warning: BN_DEVICE '%s' is not a device that the desktop simulates, so it simulates the %s\n",
               name, kDevices[0].name);
  return kDevices[0];
}

}  // namespace

const DeviceProfile& ChosenDevice() noexcept {
  static const DeviceProfile& chosen = Chosen();
  return chosen;
}

const DeviceProfile& X4() noexcept { return kDevices[0]; }

const DeviceProfile& X3() noexcept { return kDevices[1]; }

const DeviceProfile& T5() noexcept { return kDevices[2]; }

const DeviceProfile& A4() noexcept { return kDevices[3]; }

const DeviceProfile& A4Lite() noexcept { return kDevices[4]; }

const DeviceProfile& Metalio4() noexcept { return kDevices[5]; }

std::span<const DeviceProfile> Devices() noexcept { return kDevices; }

const DeviceProfile* FindDevice(std::string_view name) noexcept {
  for (const DeviceProfile& device : kDevices) {
    if (name == device.name) {
      return &device;
    }
  }
  return nullptr;
}

}  // namespace bn::hw

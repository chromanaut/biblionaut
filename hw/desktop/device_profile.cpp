#include "desktop/device_profile.h"

#include <array>
#include <cstdio>
#include <cstdlib>

#include "devices.h"
#include "hw/plane_controller.h"

namespace bn::hw {

namespace {

// Held for reading, an X4 has four buttons in a row under its panel and
// three down its right edge, in these orders. Their positions along the
// edges are approximate, not measured.
constexpr std::array<ButtonSpot, 7> kX4Buttons = {{
    {.button = core::Button::kBack, .label = "Back", .edge = Edge::kBottom, .start = 0, .length = 114},
    {.button = core::Button::kConfirm, .label = "Confirm", .edge = Edge::kBottom, .start = 122, .length = 114},
    {.button = core::Button::kLeft, .label = "Left", .edge = Edge::kBottom, .start = 244, .length = 114},
    {.button = core::Button::kRight, .label = "Right", .edge = Edge::kBottom, .start = 366, .length = 114},
    {.button = core::Button::kPower, .label = "Power", .edge = Edge::kRight, .start = 0, .length = 72},
    {.button = core::Button::kUp, .label = "Up", .edge = Edge::kRight, .start = 266, .length = 96},
    {.button = core::Button::kDown, .label = "Down", .edge = Edge::kRight, .start = 370, .length = 96},
}};

// Held for reading, an X3 has the X4's four buttons in a row under its
// panel; Power on the top edge, at its right; and one button on each side,
// toward the top: Up on the left edge, Down on the right. Their positions
// along the edges come from a description, not from measurement.
constexpr std::array<ButtonSpot, 7> kX3Buttons = {{
    {.button = core::Button::kBack, .label = "Back", .edge = Edge::kBottom, .start = 0, .length = 125},
    {.button = core::Button::kConfirm, .label = "Confirm", .edge = Edge::kBottom, .start = 134, .length = 125},
    {.button = core::Button::kLeft, .label = "Left", .edge = Edge::kBottom, .start = 268, .length = 125},
    {.button = core::Button::kRight, .label = "Right", .edge = Edge::kBottom, .start = 403, .length = 125},
    {.button = core::Button::kPower, .label = "Power", .edge = Edge::kTop, .start = 430, .length = 72},
    {.button = core::Button::kUp, .label = "Up", .edge = Edge::kLeft, .start = 96, .length = 120},
    {.button = core::Button::kDown, .label = "Down", .edge = Edge::kRight, .start = 96, .length = 120},
}};

// The T5 has two buttons that the firmware reads: BOOT, which stands for
// Right, and the user key, which stands for Left. Touch stands for the rest
// (hw/t5/input.cpp). Held for reading, the T5 has both on its left edge
// toward the bottom, BOOT above the key. Their positions along the edge come
// from that description, not from measurement.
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

// The Metalio E-Ink 4 has three keys on its case that the firmware reads as
// buttons: the two volume keys, of which the upper is Up and the lower Down,
// and the power key. They are on its right side, as the E-Ink 4 Plus's are:
// the volume keys below BOOT, the uppermost key, which is no button
// (hw/metalio4/input.cpp), and the power key below them. Their positions
// along the edge are approximate, not measured. Below its page, three keys
// are drawn on the glass, which its touch panel reports as points of their
// own (hw/metalio4/touch.h): Home on the left is Back, Previous in the
// middle is Up, and Next on the right is Down. The drawn keys are centered
// where the touch panel reports them, 80, 240 and 400 across a page of 480.
constexpr std::array<ButtonSpot, 6> kMetalio4Buttons = {{
    {.button = core::Button::kUp, .label = "Up", .edge = Edge::kRight, .start = 150, .length = 90},
    {.button = core::Button::kDown, .label = "Down", .edge = Edge::kRight, .start = 250, .length = 90},
    {.button = core::Button::kPower, .label = "Power", .edge = Edge::kRight, .start = 400, .length = 84},
    {.button = core::Button::kBack, .label = "Back", .edge = Edge::kBottom, .start = 30, .length = 100},
    {.button = core::Button::kUp, .label = "Up", .edge = Edge::kBottom, .start = 190, .length = 100},
    {.button = core::Button::kDown, .label = "Down", .edge = Edge::kBottom, .start = 350, .length = 100},
}};

// How strong the ghosts of a panel with a gray pass are. `first` and `limit`
// are guesses, the same for every panel: nobody has measured one yet. So a
// simulated panel shows where ghosts fall, and not how strong they are.
// `grayAfterBlack` is the mean of the two Eegoread readers' figures (below), for
// the panels whose own figure nobody has measured.
constexpr GhostStrengths kUsualGhosts{.first = 300, .limit = 1000, .fade = 0, .grayAfterBlack = 1200};

constexpr GhostStrengths WithGrayAfterBlack(std::uint16_t measured) noexcept {
  GhostStrengths ghosts = kUsualGhosts;
  ghosts.grayAfterBlack = measured;
  return ghosts;
}

// The X3's fast refresh drives a pixel that stays white toward white for 2
// frames, where one that turns white gets 18 (hw/x3/waveforms.h). That it
// removes the same share of a trace is a guess.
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
          // The S3 has 512 mapping pages. PSRAM takes 128 and the reader
          // maps 11 pages of instructions and 3 of constants.
          .fontPages = 370,
          .heapPsramBytes = 8388608};
}

constexpr std::array<DeviceProfile, 6> kDevices = {{
    {.name = "x4",
     .panel = {.width = 800, .height = 480},
     // The panel's rows run across the device when it is turned a
     // quarter-turn counterclockwise from reading orientation.
     .turn = ReadingTurn::kClockwise,
     // Black, two grays and white, the grays from a gray pass.
     .levels = 4,
     .config = kX4Config,
     // A fast refresh swaps the planes, and switching off puts them back:
     // found by reading an X4's planes back.
     .planes = hw::PlaneKeeping::kSwapping,
     // As measured on an X4. The gray pass was timed only together with the
     // switch-off after it, at 208 ms; this figure is that time minus the
     // switch-off.
     .times = {.fullRefreshUs = 3'579'000,
               .halfRefreshUs = 1'571'000,
               .fastRefreshUs = 418'000,
               .grayRefreshUs = 69'000,
               .powerOffUs = 139'000},
     .ghosts = kUsualGhosts,
     .buttons = kX4Buttons,
     // The processor's 128 pages, minus those that the firmware's own code
     // and constants occupy. An X4 with a 280 KB firmware had 123 free.
     .fontPages = 120,
     // An ESP32-C3, which has none.
     .heapPsramBytes = 0},
    {.name = "x3",
     // The panel as its driver presents it: the controller's rows run across
     // in the opposite direction to the X4's, and the driver sends them in
     // reverse order, so that the panel turns into reading orientation as the
     // X4's does.
     .panel = {.width = 792, .height = 528},
     .turn = ReadingTurn::kClockwise,
     // Black, two grays and white, the grays from a gray pass.
     .levels = 4,
     .config = kX3Config,
     // Every refresh copies the new image into the old-image plane, and
     // switching off changes nothing: determined from what an X3 drew.
     .planes = hw::PlaneKeeping::kCopying,
     // As measured on an X3 with its driver, each from its own BUSY period in
     // the trace. The driver performs a full refresh in two parts, first with
     // the half table and then with the full table (hw/x3/display.cpp): 456
     // and 929 ms. The gray check's pass is not in the trace. This figure is
     // the pass's own BUSY period, timed with the same tables outside the
     // driver, and it agrees with the check's 294 ms, which includes the
     // switch-off after the pass.
     .times = {.fullRefreshUs = 1'385'000,
               .halfRefreshUs = 456'000,
               .fastRefreshUs = 379'000,
               .grayRefreshUs = 226'000,
               .powerOffUs = 51'000},
     .ghosts = kX3Ghosts,
     .buttons = kX3Buttons,
     .wallClock = true,
     // The same chip, and the same firmware, as the X4.
     .fontPages = 120,
     .heapPsramBytes = 0},
    {.name = "t5",
     .panel = {.width = 960, .height = 540},
     // Turned a quarter clockwise as the T5 is held, like the X4's.
     .turn = ReadingTurn::kClockwise,
     // Black, two grays and white, the grays from the single refresh.
     .levels = 4,
     // The firmware acts as the panel's controller, and keeps the picture
     // shown and the next one in four levels (hw/t5/panel_controller.h).
     .config = kT5Config,
     // How long the caller waits, calculated: one capture of the book viewer
     // on a T5 measured each refresh until the voltages were down (a fast
     // refresh took 477 to 504 ms, a half refresh 743 to 751, a full refresh
     // 1,122), and the last 180 ms or so of that, while the voltages fall,
     // comes after the refresh is reported finished. Each refresh raises and
     // lowers the voltages itself, so nothing is left to switch off, and the
     // panel has no gray pass. The simulation does not make a refresh that is
     // requested while the voltages fall wait for them.
     .times = {.fullRefreshUs = 942'000,
               .halfRefreshUs = 567'000,
               .fastRefreshUs = 310'000,
               .grayRefreshUs = 0,
               .powerOffUs = 0},
     // It has no gray pass.
     .ghosts = WithGrayAfterBlack(0),
     .buttons = kT5Buttons,
     .touch = true,
     .light = true,
     .wallClock = true,
     // The 512 pages in which an ESP32-S3 maps its flash and its PSRAM
     // together, minus the 128 that its 8 MB of PSRAM occupies and the 8
     // that a firmware with the book viewer occupies. Computed from that
     // firmware's build, not measured. The whole fonts partition, 224 pages,
     // fits at once.
     .fontPages = 376,
     // As the T5's firmware finds it at start: 8 MB.
     .heapPsramBytes = 8388608},
    // BUSY spans in the book viewer with the 18 + 6 frame tables. The
    // A4's half refresh is scaled from the Lite by their full refresh times.
    // Their grays over black are from a photograph of patches drawn over a black
    // and a white page: each figure is the mean of the dark and the light gray's
    // (17% and 9% on the A4, 13% and 8% on the Lite).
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
     // The panel's rows run across the device when it is turned a
     // quarter-turn counterclockwise from reading orientation, as the X4's
     // do.
     .turn = ReadingTurn::kClockwise,
     // Black, two grays and white, the grays from a gray pass.
     .levels = 4,
     .config = kMetalio4Config,
     // A fast refresh swaps the planes, and switching off puts them back, as
     // on the X4: found by reading an E-Ink 4's planes back.
     .planes = hw::PlaneKeeping::kSwapping,
     // From the controller's BUSY periods on an E-Ink 4. With the voltages
     // off at the start, a full refresh took 871 ms and a fast refresh 338.
     // The gray pass with the switch-off after it took 208 ms from voltages
     // on, and a switch-off alone 138, so the gray pass itself takes 70 ms.
     // The same pass with a shorter waveform took 80 ms longer from voltages
     // off than from voltages on, the time they take to come on. The refresh
     // times here are the measured ones minus those 80 ms, on the
     // assumption that the voltages take as long to come on before any
     // refresh. The panel has no shorter refresh that flashes: a half
     // refresh is a full one (hw/metalio4/display.cpp).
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
     // The S3 has 512 mapping pages. PSRAM takes 128, and a firmware with
     // the book viewer maps 11 pages of instructions and 3 of constants:
     // computed from that firmware's image, not measured.
     .fontPages = 370,
     // 8 MB, as the E-Ink 4's firmware finds it at start.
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

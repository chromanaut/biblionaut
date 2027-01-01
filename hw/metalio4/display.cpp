#include "core/display.h"

#include <driver/gpio.h>
#include <driver/spi_master.h>
#include <esp_err.h>

#include <array>
#include <cstddef>
#include <cstdint>

#include "esp32/loop.h"
#include "esp32/start_press.h"
#include "hw/plane_controller.h"
#include "metalio4/board.h"
#include "metalio4/power.h"
#include "parts/ssd1677.h"

// The Metalio E-Ink 4's panel, Good Display's GDEM0397T81, on an SSD1677
// controller. The driver in hw/parts/ssd1677.h drives it, and this file
// supplies this panel's values and waveforms, and its SPI bus
// (docs/metalio4.md, The panel).
//
// The pins and the set-up values come from the maker's firmware for the board
// (CloudZao/Metalio-E-INK4, THIRD_PARTY.md). The maker's list of pins swaps
// data-or-command and reset compared with its code. This file uses the code's
// pins, as FreeInk's notes do.

namespace bn::hw {

namespace {

constexpr spi_host_device_t kHost = SPI3_HOST;
constexpr gpio_num_t kPinClock = GPIO_NUM_14;
constexpr gpio_num_t kPinDataOut = GPIO_NUM_8;
// The longest transfer: ten rows of the panel.
constexpr std::size_t kMostTransferBytes = 1000;

// Sets up the panel's bus on the first call. Returns whether this is an E-Ink 4
// and the bus is set up. kMetalio4Board.Found() switches the panel's power on.
bool Ready() noexcept {
  // Called from one task, as the panel starts.
  static bool attempted = false;
  static bool ready = false;
  if (attempted) {
    return ready;
  }
  attempted = true;
  if (!kMetalio4Board.Found()) {
    return false;
  }
  // The controller answers on the wire that carries data to it.
  spi_bus_config_t bus = {};
  bus.mosi_io_num = kPinDataOut;
  bus.miso_io_num = -1;
  bus.sclk_io_num = kPinClock;
  bus.quadwp_io_num = -1;
  bus.quadhd_io_num = -1;
  bus.max_transfer_sz = static_cast<int>(kMostTransferBytes);
  ready = spi_bus_initialize(kHost, &bus, SPI_DMA_CH_AUTO) == ESP_OK;
  // The controller still has power and reads its lines while the chip sleeps
  // lightly, so none of them may float. SpiPanelLink keeps the others.
  KeepPinThroughSleep(kPinClock);
  KeepPinThroughSleep(kPinDataOut);
  return ready;
}

// The controller's display options (command 37h), as the maker's firmware sends
// them. The bit in the sixth byte makes the controller swap the roles of its
// two memories after every fast refresh ("RAM ping-pong" in its datasheet). The
// X4's panel has this option stored.
constexpr std::array<std::uint8_t, 10> kDisplayOptions = {0x00, 0x00, 0x00, 0x00, 0x00, 0x40, 0x00, 0x00, 0x00, 0x00};

// The waveform of a full refresh: the maker's table for a full update
// (main/display/LUT/epd_lut_fastupdate.h in its firmware). It drives every
// pixel to the opposite of its new color for 20 frames, and then to its new
// color for 20, at 50 frames a second. It does not depend on the old image.
constexpr std::array<std::uint8_t, 105> kFullTable = {
    // The voltage for each phase. The first and third groups end at black, and
    // the second and fourth at white. The last is the common electrode's.
    0x90,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,  //
    0x60,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,  //
    0x90,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,  //
    0x60,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,  //
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,  //
    // The number of frames of each phase, in ten groups of four phases and a
    // repeat count.
    0x14,
    0x14,
    0x00,
    0x00,
    0x00,  //
    0x00,
    0x00,
    0x00,
    0x00,
    0x02,  //
    0x00,
    0x00,
    0x00,
    0x00,
    0x01,  //
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,  //
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,  //
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,  //
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,  //
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,  //
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,  //
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,  //
    // The frame rate, for each pair of groups.
    0x22,
    0x22,
    0x22,
    0x22,
    0x22,  //
};

// The number of frames, at 50 a second, for which a fast refresh drives a pixel
// that changes. The maker's table for a partial update uses the same number
// (main/display/LUT/epd_lut_partial.h in its firmware).
constexpr std::uint8_t kFastFrames = 13;
// The number of those frames, at the end, for which a fast refresh drives a
// pixel that stays black toward black, at the full voltage. Such a pixel may be
// a gray of the previous page, because the planes hold a gray pixel as black
// (hw/plane_panel.h). Without these frames, it would stay gray inside a letter
// of the next page. The gray pass drove it toward white for at most 70 ms at
// the same voltage (kLightGrayFrames), and four frames are 80 ms.
constexpr std::uint8_t kFastBlackFrames = 4;

// The waveform of a fast refresh. It drives a pixel that changes toward its new
// color in both phases, and a pixel that stays black toward black in the second
// phase. It does not drive a pixel that stays white. The maker's table drives a
// pixel that stays black for 4 frames after the others, at the lower of the two
// positive voltages. On a device, the maker's table left light spots in
// letters, and this table does not.
constexpr std::array<std::uint8_t, 105> kFastTable = {
    // The voltage for each phase: black staying black, black to white, white
    // to black, white staying white, and the common electrode.
    0x10,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,  //
    0xA0,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,  //
    0x50,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,  //
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,  //
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,  //
    // The number of frames of each phase, in ten groups of four phases and a
    // repeat count.
    kFastFrames - kFastBlackFrames,
    kFastBlackFrames,
    0x00,
    0x00,
    0x00,  //
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,  //
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,  //
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,  //
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,  //
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,  //
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,  //
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,  //
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,  //
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,  //
    // The frame rate, for each pair of groups.
    0x22,
    0x22,
    0x22,
    0x22,
    0x22,  //
};

// The numbers of frames, of 5 ms each, for which the gray pass drives a black
// pixel toward white. They come from a photograph of patches, and match the
// grays of the E-Ink 4 Plus (docs/metalio4.md, The grays).
constexpr std::uint8_t kDarkGrayFrames = 8;
constexpr std::uint8_t kLightGrayFrames = 14;

// The waveform of the gray pass (PlaneController::StartGrayRefresh()), in two
// phases at 200 frames a second. The first phase drives both grays toward
// white, and the second only light gray. The pass does not drive a pixel that
// neither plane marks.
constexpr std::array<std::uint8_t, 105> kGrayTable = {
    // The voltage for each phase. The groups are for a pixel marked in neither
    // plane, in the new plane alone (which the gray pass does not use), in the
    // old plane alone (light gray), and in both (dark gray). The last is the
    // common electrode's.
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,  //
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,  //
    0xA0,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,  //
    0x80,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,  //
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,  //
    // The number of frames of each phase, in ten groups of four phases and a
    // repeat count.
    kDarkGrayFrames,
    kLightGrayFrames - kDarkGrayFrames,
    0x00,
    0x00,
    0x00,  //
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,  //
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,  //
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,  //
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,  //
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,  //
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,  //
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,  //
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,  //
    0x00,
    0x00,
    0x00,
    0x00,
    0x00,  //
    // The frame rate, for each pair of groups.
    0x88,
    0x88,
    0x88,
    0x88,
    0x88,  //
};

// Makes the border follow the common electrode, as the maker's firmware does for
// a partial update. If the border followed the waveform, the refresh would
// drive it like a pixel.
constexpr int kBorderAtVcom = 0x80;

constexpr Ssd1677Waveform kFull = {
    .table = kFullTable,
    .gateVoltage = 0x17,
    .sourceVoltages = {0x41, 0xBA, 0x32},
    .vcom = 0x50,
    // The border follows the waveform, as a pixel that ends at white.
    .border = 0x01,
};

constexpr Ssd1677Waveform kFast = {
    .table = kFastTable,
    .gateVoltage = 0x17,
    .sourceVoltages = {0x41, 0xBA, 0x32},
    .vcom = 0x00,
    .border = kBorderAtVcom,
};

constexpr Ssd1677Panel kPanel = {
    .wiring = {.host = kHost,
               .select = GPIO_NUM_45,
               .dataNotCommand = GPIO_NUM_13,
               .reset = GPIO_NUM_18,
               .busy = GPIO_NUM_9,
               // The fastest rate for writing in the controller's datasheet.
               .clockHz = 20'000'000,
               .mostTransferBytes = kMostTransferBytes},
    .ready = &Ready,
    // Switches the device off if a bump of the power key started it, before the
    // panel changes (esp32/start_press.h).
    .beforeRefresh = []() noexcept { Metalio4StartPress().Confirm(Metalio4PowerPort()); },
    .size = {.width = 800, .height = 480},
    // The panel's rows are turned a quarter-turn counterclockwise from the
    // reading orientation, as the X4's are.
    .turn = core::PanelTurn::kClockwise,
    .planesKept = PlaneKeeping::kSwapping,
    .boosterSoftStart = {0xAE, 0xC7, 0xC3, 0xC0, 0x80},
    .displayOptions = kDisplayOptions,
    // Not used, because every refresh has a waveform from this file.
    .border = 0x01,
    .halfTemperature = 0,
    .deepSleepMode = 0x01,
    .full = &kFull,
    .fast = &kFast,
    .gray = {.table = kGrayTable,
             .gateVoltage = 0x17,
             .sourceVoltages = {0x41, 0xA8, 0x32},
             .vcom = 0x30,
             .border = kBorderAtVcom},
};

}  // namespace

PlaneController& Metalio4Panel() noexcept {
  static Ssd1677 instance(kPanel);
  return instance;
}

}  // namespace bn::hw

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

// The Metalio E-Ink 4's panel, Good Display's GDEM0397T81: 800 x 480 pixels
// at 235 to the inch, black and white, with two grays between them after a
// gray pass, on an SSD1677 controller, which the driver in
// hw/parts/ssd1677.h drives. This file states what that driver needs to know
// about this panel, and sets up the SPI bus that the panel has to itself.
//
// The pins and the values sent while setting up the panel are those of the
// maker's firmware for the board (CloudZao/Metalio-E-INK4, see
// THIRD_PARTY.md). The maker's list of pins gives data-or-command and reset
// the other way round from its code; these are the code's, as FreeInk's notes
// on the board also have them.
//
// The panel's maker stored no waveforms in the controller: measured on a
// device, a refresh that loads the controller's own waveform ends in 84 ms
// and drives nothing, and the options the controller reads from its own
// storage are all zero. So the driver sends the waveform of every refresh,
// as the maker's firmware does. A full refresh uses the maker's table. The
// maker's firmware has no shorter refresh that flashes, so a half refresh is
// a full refresh. A fast refresh and the gray pass use tables of this file's
// own (kFastTable and kGrayTable), the gray pass at the maker's voltages.

namespace bn::hw {

namespace {

constexpr spi_host_device_t kHost = SPI3_HOST;
constexpr gpio_num_t kPinClock = GPIO_NUM_14;
constexpr gpio_num_t kPinDataOut = GPIO_NUM_8;
// The most that one transfer carries: ten rows of the panel.
constexpr std::size_t kMostTransferBytes = 1000;

// Whether this is an E-Ink 4 and the panel's bus is set up. Detecting the
// board switches the panel's power on (metalio4/board.h).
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
  // The controller answers on the wire that carries data to it, so the bus
  // has no wire for data in.
  spi_bus_config_t bus = {};
  bus.mosi_io_num = kPinDataOut;
  bus.miso_io_num = -1;
  bus.sclk_io_num = kPinClock;
  bus.quadwp_io_num = -1;
  bus.quadhd_io_num = -1;
  bus.max_transfer_sz = static_cast<int>(kMostTransferBytes);
  ready = spi_bus_initialize(kHost, &bus, SPI_DMA_CH_AUTO) == ESP_OK;
  // The panel's controller has power and is still listening while the chip
  // sleeps lightly. The panel's driver keeps the lines that it drives.
  KeepPinThroughSleep(kPinClock);
  KeepPinThroughSleep(kPinDataOut);
  return ready;
}

// The controller's display options (command 37h) as the maker's firmware
// sends them: the bit set in the sixth byte makes the controller swap the
// roles of its two memories after every fast refresh ("RAM ping-pong" in its
// datasheet), as the X4's panel is set to do by itself.
constexpr std::array<std::uint8_t, 10> kDisplayOptions = {0x00, 0x00, 0x00, 0x00, 0x00, 0x40, 0x00, 0x00, 0x00, 0x00};

// The waveform of a full refresh, which is the maker's table for a full
// update (main/display/LUT/epd_lut_fastupdate.h in its firmware). It drives
// every pixel to the opposite of its new value for 20 frames and then to its
// new value for 20, at 50 frames a second, whatever the pixel showed before.
constexpr std::array<std::uint8_t, 105> kFullTable = {
    // The voltage for each phase: the first and third groups end at black,
    // the second and fourth at white; the last is the common electrode's.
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
    // How long each phase lasts, ten groups of four phases and a repeat
    // count.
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

// How many frames a fast refresh drives a pixel that changes, at 50 frames a
// second: as many as the maker's table for a partial update drives one
// (main/display/LUT/epd_lut_partial.h in its firmware).
constexpr std::uint8_t kFastFrames = 13;
// For how many of them, the last, it drives a pixel that stays black, toward
// black at the full voltage. Such a pixel may be one that the gray pass
// after the last picture moved toward white, for 70 ms at the most at the
// same voltage (kLightGrayFrames): the planes hold a gray pixel as black
// (hw/include/hw/plane_panel.h), and a pixel that is not driven back stays
// gray inside a letter of the next page. Four frames are 80 ms.
constexpr std::uint8_t kFastBlackFrames = 4;

// The waveform of a fast refresh. A pixel that changes is driven toward its
// new value for kFastFrames frames, in two phases. A pixel that stays black
// is driven toward black during the second phase, and a pixel that stays
// white is not driven. The maker's table drives a pixel that stays black for
// 4 frames after the others, at the lower of the two positive voltages. Seen
// on a device, pages shown with that table had light spots in their letters,
// and pages shown with this one have none.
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
    // How long each phase lasts, ten groups of four phases and a repeat
    // count.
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

// How many frames of 5 ms the gray pass drives a black pixel toward white, to
// make it dark gray and to make it light gray. They were chosen from a
// photograph of patches driven for 9 to 62 such frames, to match the grays of
// the E-Ink 4 Plus (docs/metalio4.md, The grays).
constexpr std::uint8_t kDarkGrayFrames = 8;
constexpr std::uint8_t kLightGrayFrames = 14;

// The waveform of the gray pass (PlaneController::StartGrayRefresh()), in two
// phases at 200 frames a second. Both grays are driven toward white in the
// first, and light gray alone in the second. A pixel that neither plane
// marks is not driven.
constexpr std::array<std::uint8_t, 105> kGrayTable = {
    // The voltage for each phase: neither plane marked; the new plane alone
    // (not used by the gray pass); the old plane alone, for light gray; both,
    // for dark gray; and the common electrode.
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
    // How long each phase lasts, ten groups of four phases and a repeat
    // count.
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

// The border follows the common electrode (80h) during a refresh with a
// waveform that the driver sends, as the maker's firmware sets it for a
// partial update: following the waveform would drive it like a pixel of one
// kind.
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
               // The fastest that the controller takes what is written to it, by
               // its datasheet, and twice the rate of the maker's firmware.
               .clockHz = 20'000'000,
               .mostTransferBytes = kMostTransferBytes},
    .ready = &Ready,
    // A bump of the power key must not change what the panel shows.
    .beforeRefresh = []() noexcept { Metalio4StartPress().Confirm(Metalio4PowerPort()); },
    .size = {.width = 800, .height = 480},
    // The panel's rows run across the device, turned a quarter-turn
    // counterclockwise from the way a book is read on it, as the X4's do.
    .turn = core::PanelTurn::kClockwise,
    .planesKept = PlaneKeeping::kSwapping,
    .boosterSoftStart = {0xAE, 0xC7, 0xC3, 0xC0, 0x80},
    .displayOptions = kDisplayOptions,
    // Not used: every refresh uses a waveform that states its own.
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

#include "papers3/panel.h"

#include <driver/gpio.h>
#include <esp_rom_sys.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <cstdint>

#include "core/display.h"
#include "papers3/board.h"
#include "s3panel/panel_supply.h"

namespace bn::hw {

namespace {

// The pins come from M5Stack's schematic and M5GFX, except for the
// data-or-command line, which the bus needs and the panel does not have. GPIO
// 43, UART0's transmit line, reaches only a test point. Do not use GPIO 46 for
// this line, as M5GFX does: that pin switches on the panel's high voltages.
constexpr S3PanelPins kPins{
    .data = {GPIO_NUM_6, GPIO_NUM_14, GPIO_NUM_7, GPIO_NUM_12, GPIO_NUM_9, GPIO_NUM_11, GPIO_NUM_8, GPIO_NUM_10},
    .sourceClock = GPIO_NUM_16,
    .sourceStart = GPIO_NUM_13,
    .dataOrCommand = GPIO_NUM_43,
    .latch = GPIO_NUM_15,
    .gateClock = GPIO_NUM_18,
    .gateStart = GPIO_NUM_17,
};

// The time for the panel's logic to come up before the bus drives its lines.
// M5GFX waits for the same time on this board before it switches on the high
// voltages.
constexpr std::uint32_t kLogicUpUs = 100;
// The time for the high voltages to come up before the first frame. It delays
// every page turn. It is longer than the 1 ms or so of M5GFX, because the board
// has no power-good signal. A frame that the firmware sent while the voltages
// were rising would drive its pixels too weakly.
constexpr std::uint32_t kHighVoltagesUpMs = 10;

// The panel's power pins (docs/papers3.md, The panel's voltages).
// kPaperS3Board.Found() makes them outputs.
//
// GPIO45 also enables the panel's drivers, so the lines must not float while it
// is high and the high voltages are up. Drive() therefore raises GPIO46 only
// once the bus drives the lines, and StopDriving() lowers both pins while the
// bus still drives them.
class PaperS3PanelSupply final : public PanelSupply {
 public:
  [[nodiscard]] bool Up() noexcept override {
    gpio_set_level(kPaperS3PanelLogic, 1);
    esp_rom_delay_us(kLogicUpUs);
    return true;
  }
  [[nodiscard]] bool Drive() noexcept override {
    gpio_set_level(kPaperS3PanelHighVoltages, 1);
    const std::int64_t untilUs = esp_timer_get_time() + std::int64_t{kHighVoltagesUpMs} * 1000;
    // A delay of n ticks lets other tasks run, but can end up to one tick
    // early. Wait for the rest of the time with the timer.
    vTaskDelay(pdMS_TO_TICKS(kHighVoltagesUpMs));
    while (esp_timer_get_time() < untilUs) {
    }
    return true;
  }
  void StopDriving() noexcept override {
    gpio_set_level(kPaperS3PanelHighVoltages, 0);
    esp_rom_delay_us(kPaperS3HighVoltagesDownUs);
    gpio_set_level(kPaperS3PanelLogic, 0);
  }
  // Never fails, because the processor's own pins always change.
  [[nodiscard]] bool Down() noexcept override {
    gpio_set_level(kPaperS3PanelHighVoltages, 0);
    gpio_set_level(kPaperS3PanelLogic, 0);
    return true;
  }
};

}  // namespace

S3PanelController& PaperS3Panel() noexcept {
  static PaperS3PanelSupply supply;
  // As the reader holds the PaperS3, with the USB socket at the bottom, the
  // panel's first row is the right edge and its first column is the top.
  static S3PanelController instance(supply, kPins, kEd047tc1,
                                    {.found = []() noexcept { return kPaperS3Board.Found(); },
                                     .turn = core::PanelTurn::kClockwise,
                                     .taskName = "bn_papers3_panel"});
  return instance;
}

}  // namespace bn::hw

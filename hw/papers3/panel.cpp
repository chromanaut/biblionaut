#include "papers3/panel.h"

#include <driver/gpio.h>
#include <esp_rom_sys.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <cstdint>

#include "core/display.h"
#include "papers3/board.h"
#include "s3panel/panel_supply.h"

namespace bn::hw {

namespace {

constexpr S3PanelPins kPins{
    .data = {GPIO_NUM_6, GPIO_NUM_14, GPIO_NUM_7, GPIO_NUM_12, GPIO_NUM_9, GPIO_NUM_11, GPIO_NUM_8, GPIO_NUM_10},
    .sourceClock = GPIO_NUM_16,
    .sourceStart = GPIO_NUM_13,
    .dataOrCommand = GPIO_NUM_43,
    .latch = GPIO_NUM_15,
    .gateClock = GPIO_NUM_18,
    .gateStart = GPIO_NUM_17,
};

// The panel's power pins (papers3/board.h), which kPaperS3Board.Found() makes outputs.
constexpr gpio_num_t kPinLogic = GPIO_NUM_45;         // EPD_PWR: logic, XOE and MODE1.
constexpr gpio_num_t kPinHighVoltages = GPIO_NUM_46;  // BST_EN.

// The time the panel's logic has to come up before its lines are driven, as
// M5GFX waits on this board before it switches on the high voltages.
constexpr std::uint32_t kLogicUpUs = 100;
// The time the high voltages have to come up before the first frame. M5GFX
// waits about 1 ms on this board; this is ten times as long, because the
// board has no power-good signal to show that the voltages have arrived,
// and a frame sent while they rise drives its pixels too weakly.
constexpr std::uint32_t kHighVoltagesUpMs = 10;
// The time between switching off the high voltages and the logic, as M5GFX
// waits on this board.
constexpr std::uint32_t kHighVoltagesDownUs = 10;

// The panel's power as a refresh uses it (papers3/panel.h).
class PaperS3PanelSupply final : public PanelSupply {
 public:
  [[nodiscard]] bool Up() noexcept override {
    gpio_set_level(kPinLogic, 1);
    esp_rom_delay_us(kLogicUpUs);
    return true;
  }
  [[nodiscard]] bool Drive() noexcept override {
    gpio_set_level(kPinHighVoltages, 1);
    vTaskDelay(pdMS_TO_TICKS(kHighVoltagesUpMs));
    return true;
  }
  void StopDriving() noexcept override {
    gpio_set_level(kPinHighVoltages, 0);
    esp_rom_delay_us(kHighVoltagesDownUs);
    gpio_set_level(kPinLogic, 0);
  }
  // Two pins of the processor's own, which nothing can keep from falling.
  [[nodiscard]] bool Down() noexcept override {
    gpio_set_level(kPinHighVoltages, 0);
    gpio_set_level(kPinLogic, 0);
    return true;
  }
};

}  // namespace

S3PanelController& PaperS3Panel() noexcept {
  static PaperS3PanelSupply supply;
  // The panel lies as in the T5: held to read, with the USB socket at the
  // bottom, the panel's first row is the right edge and its first column
  // the top.
  static S3PanelController instance(supply, kPins, kEd047tc1,
                                    {.found = []() noexcept { return kPaperS3Board.Found(); },
                                     .turn = core::PanelTurn::kClockwise,
                                     .taskName = "bn_papers3_panel"});
  return instance;
}

}  // namespace bn::hw

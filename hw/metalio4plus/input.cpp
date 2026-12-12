#include "core/input.h"

#include <driver/gpio.h>
#include <driver/i2c_master.h>
#include <esp_err.h>
#include <esp_rom_sys.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <utility>

#include "core/metrics.h"
#include "core/trace.h"
#include "esp32/loop.h"
#include "hw/platform.h"
#include "hw/touch_turns.h"
#include "hw/trace_ids.h"
#include "metalio4plus/board.h"

// The E-Ink 4 Plus's input: its keys and its touch panel.
//
// The keys: the two volume keys turn the page, the upper one back (Up) and
// the lower one forward (Down); the power key is Power; BOOT (GPIO61), which
// is not one of the keys on the case, is Confirm, which opens the book
// viewer's menu. The volume and power keys are on the expander's port 1
// (metalio4plus/board.h), and each reads low while it is pressed, as BOOT
// does.
//
// The touch panel, an FT6336U, reports in the page's reading orientation,
// as the maker's firmware reads it: x runs across the page to 684 and y down
// it to 1216, with the board held with the keys drawn on the glass below
// the page. A finger on the page acts as on the T5 and the PaperS3
// (hw/touch_turns.h): on the left third it holds Up, anywhere else Down, and
// on the band across the bottom it holds Confirm. The band across the top
// turns no page: it is meant for the front light, which the firmware does
// not drive yet. The keys drawn below the page come as points far below it,
// at y 1600, at x 100 (Home), 200 (Previous) and 300 (Next), as the maker's
// firmware reads them: Home is Back, Previous is Up and Next is Down. A
// finger holds the key or the button where it lands until it lifts.
//
// A timer reads the keys and the touch panel every few milliseconds, as on
// the T5 and the PaperS3, and queues what the readings show as events.

namespace bn::hw {

namespace {

// How often the timer reads: two readings must agree.
constexpr std::uint64_t kReadPeriodUs = 5'000;

// The number of events that can wait to be collected. A press and its
// release are two events.
constexpr UBaseType_t kQueueLength = 16;

// Events lost because nothing collected them in time.
core::Counter inputDropped{"input_dropped"};

constexpr gpio_num_t kPinBoot = GPIO_NUM_61;

// The touch panel: FocalTech's FT6336U, whose chip ID (0x64) is in register
// 0xA3. Its report begins at register 0x02: the number of points in the low
// four bits, then the first point's event and x (its high four bits) and
// x's low byte, and its ID and y (its high four bits) and y's low byte.
constexpr std::uint8_t kTouchAddress = 0x38;
constexpr std::uint8_t kTouchChipId = 0xA3;
constexpr std::uint8_t kFt6336uId = 0x64;
constexpr std::uint8_t kTouchReport = 0x02;
constexpr std::size_t kTouchReportBytes = 5;
constexpr std::uint32_t kTouchClockHz = 400'000;
constexpr int kTouchTimeoutMs = 20;
// A point's event: 1 is a lift.
constexpr unsigned kTouchLifted = 1;
constexpr TouchFrame kTouchFrame{.xMax = 684, .yMax = 1216, .swap = false, .flipAcross = false, .flipDown = false};
// A touch with no report for this long counts as lifted.
constexpr std::uint64_t kTouchLostUs = 100'000;

// The keys drawn below the page, as the maker's firmware finds them: within
// 30 of a key's point.
constexpr std::uint16_t kDrawnKeysY = 1600;
constexpr std::uint16_t kDrawnKeyReach = 30;
struct DrawnKey {
  std::uint16_t x;
  core::Button button;
};
constexpr std::array<DrawnKey, 3> kDrawnKeys = {{
    {.x = 100, .button = core::Button::kBack},  // Home.
    {.x = 200, .button = core::Button::kUp},    // Previous.
    {.x = 300, .button = core::Button::kDown},  // Next.
}};

bool Near(std::uint16_t value, std::uint16_t point) noexcept {
  return value + kDrawnKeyReach >= point && value <= point + kDrawnKeyReach;
}

// The drawn key at (x, y), if there is one.
std::optional<core::Button> DrawnKeyAt(std::uint16_t x, std::uint16_t y) noexcept {
  if (!Near(y, kDrawnKeysY)) {
    return std::nullopt;
  }
  for (const DrawnKey& key : kDrawnKeys) {
    if (Near(x, key.x)) {
      return key.button;
    }
  }
  return std::nullopt;
}

class Metalio4PlusInput final : public core::Input {
 public:
  [[nodiscard]] bool Start() noexcept override {
    if (started_) {
      return true;
    }
    if (!IsMetalio4Plus()) {
      return false;  // On another board, the I2C pins serve other purposes.
    }
    if (queue_ == nullptr) {
      queue_ = xQueueCreateStatic(kQueueLength, sizeof(core::InputEvent), queueStorage_.data(), &queueControl_);
    }
    gpio_config_t boot = {};
    boot.pin_bit_mask = 1ULL << unsigned{std::to_underlying(kPinBoot)};
    boot.mode = GPIO_MODE_INPUT;
    // The board has no pull-up of its own on BOOT: without the chip's, the
    // pin floats, and reads low within a second (seen on the device).
    boot.pull_up_en = GPIO_PULLUP_ENABLE;
    (void)gpio_config(&boot);
    FindTouch();
    esp_timer_create_args_t timer = {};
    timer.callback = &OnTimer;
    timer.arg = this;
    timer.dispatch_method = ESP_TIMER_TASK;
    timer.name = "input";
    timer.skip_unhandled_events = true;
    if (queue_ == nullptr || (timer_ == nullptr && esp_timer_create(&timer, &timer_) != ESP_OK) ||
        esp_timer_start_periodic(timer_, kReadPeriodUs) != ESP_OK) {
      return false;
    }
    started_ = true;
    return true;
  }

  [[nodiscard]] bool Next(core::InputEvent& event) noexcept override {
    return queue_ != nullptr && xQueueReceive(queue_, &event, 0) == pdTRUE;
  }

  [[nodiscard]] core::InputStats Stats() noexcept override {
    return {.readings = readings_.load(std::memory_order_relaxed),
            .unsettled = unsettled_.load(std::memory_order_relaxed),
            .longestGapUs = longestGapUs_.exchange(0, std::memory_order_relaxed)};
  }

 private:
  static void OnTimer(void* self) noexcept { static_cast<Metalio4PlusInput*>(self)->Read(); }

  bool ReadTouch(std::uint8_t reg, std::uint8_t* bytes, std::size_t count) noexcept {
    return i2c_master_transmit_receive(touch_, &reg, 1, bytes, count, kTouchTimeoutMs) == ESP_OK;
  }

  void FindTouch() noexcept {
    i2c_master_bus_handle_t bus = Metalio4PlusBus();
    if (touch_ != nullptr || bus == nullptr) {
      return;
    }
    i2c_device_config_t config = {};
    config.dev_addr_length = I2C_ADDR_BIT_LEN_7;
    config.device_address = kTouchAddress;
    config.scl_speed_hz = kTouchClockHz;
    if (i2c_master_bus_add_device(bus, &config, &touch_) != ESP_OK) {
      touch_ = nullptr;
      esp_rom_printf("Metalio 4 Plus: the touch panel cannot be added to the bus\n");
      return;
    }
    std::uint8_t id = 0;
    if (!ReadTouch(kTouchChipId, &id, 1) || id != kFt6336uId) {
      esp_rom_printf("Metalio 4 Plus: no FT6336U answers at 0x38 (chip ID %02X)\n", id);
      i2c_master_bus_rm_device(touch_);
      touch_ = nullptr;
    }
  }

  // Reads the touch panel. A finger that is down holds the button where it
  // first landed, until a report shows that it lifted, or no report has come
  // for a while.
  void ReadTouchPanel(std::uint64_t now) noexcept {
    if (touch_ == nullptr) {
      return;
    }
    std::array<std::uint8_t, kTouchReportBytes> report{};
    if (!ReadTouch(kTouchReport, report.data(), report.size())) {
      if (now - lastTouchUs_ > kTouchLostUs) {
        Lift();
      }
      return;
    }
    lastTouchUs_ = now;
    const unsigned points = unsigned{report[0]} & 0x0FU;
    const unsigned event = unsigned{report[1]} >> 6U;
    if (points == 0 || points > 2 || event == kTouchLifted) {
      Lift();
      return;
    }
    const auto x = static_cast<std::uint16_t>(((unsigned{report[1]} & 0x0FU) << 8U) | unsigned{report[2]});
    const auto y = static_cast<std::uint16_t>(((unsigned{report[3]} & 0x0FU) << 8U) | unsigned{report[4]});
    if (!down_) {
      down_ = true;
      drawnKey_ = DrawnKeyAt(x, y);
    }
    if (!drawnKey_) {
      // A slide along the top band would set the front light, which the
      // firmware does not drive yet.
      static_cast<void>(finger_.Down(PlaceOnPage(x, y, kTouchFrame)));
    }
  }

  void Lift() noexcept {
    down_ = false;
    drawnKey_.reset();
    finger_.Lift();
  }

  core::ButtonSet ReadKeys() noexcept {
    core::ButtonSet reading = 0;
    std::uint8_t keys = 0;
    if (ReadMetalio4PlusKeys(keys)) {
      const unsigned pressed = ~unsigned{keys};
      if ((pressed & kKeyVolumeUp) != 0) {
        reading |= core::ButtonBit(core::Button::kUp);
      }
      if ((pressed & kKeyVolumeDown) != 0) {
        reading |= core::ButtonBit(core::Button::kDown);
      }
      if ((pressed & kKeyPower) != 0) {
        reading |= core::ButtonBit(core::Button::kPower);
      }
    }
    if (gpio_get_level(kPinBoot) == 0) {
      reading |= core::ButtonBit(core::Button::kConfirm);
    }
    return reading;
  }

  // Runs in the timer's task, every kReadPeriodUs.
  void Read() noexcept {
    const auto now = static_cast<std::uint64_t>(esp_timer_get_time());
    if (lastReadUs_ != 0) {
      const auto gap = static_cast<std::uint32_t>(now - lastReadUs_);
      if (gap > longestGapUs_.load(std::memory_order_relaxed)) {
        longestGapUs_.store(gap, std::memory_order_relaxed);
      }
    }
    lastReadUs_ = now;
    readings_.fetch_add(1, std::memory_order_relaxed);

    core::ButtonSet reading = ReadKeys();
    ReadTouchPanel(now);
    if (drawnKey_) {
      reading |= core::ButtonBit(*drawnKey_);
    } else if (const std::optional<core::Button> held = finger_.Held()) {
      reading |= core::ButtonBit(*held);
    }

    const bool wasSettled = sampler_.Settled();
    const core::InputSampler::Events events = sampler_.Sample(reading, now);
    bool changed = false;
    for (const core::InputEvent& event : events) {
      changed = changed || event.kind != core::InputEventKind::kHold;
      if (event.kind == core::InputEventKind::kPress) {
        BN_TRACE_TOP_SPAN_SINCE(kSpanButtonPress, static_cast<std::uint32_t>(event.timeUs),
                                std::uint32_t{std::to_underlying(event.button)});
      } else if (event.kind == core::InputEventKind::kRelease) {
        BN_TRACE_TOP_SPAN_SINCE(kSpanButtonRelease, static_cast<std::uint32_t>(event.timeUs),
                                std::uint32_t{std::to_underlying(event.button)});
      }
      if (xQueueSend(queue_, &event, 0) != pdTRUE) {
        inputDropped.Add();
      }
    }
    if (events.count != 0) {
      WakeLoop();  // The loop has events to act on.
    }
    if (!wasSettled && sampler_.Settled() && !changed) {
      unsettled_.fetch_add(1, std::memory_order_relaxed);
    }
  }

  esp_timer_handle_t timer_ = nullptr;
  QueueHandle_t queue_ = nullptr;
  StaticQueue_t queueControl_ = {};
  std::array<std::uint8_t, kQueueLength * sizeof(core::InputEvent)> queueStorage_{};
  core::InputSampler sampler_;
  // The touch panel, which Start() finds and only the timer's task reads.
  i2c_master_dev_handle_t touch_ = nullptr;
  TouchFinger finger_;
  bool down_ = false;
  std::optional<core::Button> drawnKey_;
  std::uint64_t lastTouchUs_ = 0;
  // Written by the timer's task, and read from the application's.
  std::uint64_t lastReadUs_ = 0;
  std::atomic<std::uint32_t> readings_{0};
  std::atomic<std::uint32_t> unsettled_{0};
  std::atomic<std::uint32_t> longestGapUs_{0};
  bool started_ = false;
};

}  // namespace

core::Input& SystemInput() noexcept {
  static Metalio4PlusInput instance;
  return instance;
}

}  // namespace bn::hw

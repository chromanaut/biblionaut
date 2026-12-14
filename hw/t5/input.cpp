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
#include <span>
#include <utility>

#include "core/metrics.h"
#include "core/trace.h"
#include "esp32/loop.h"
#include "hw/platform.h"
#include "hw/touch_turns.h"
#include "hw/trace_ids.h"
#include "t5/board.h"
#include "t5/light.h"

// The T5's two buttons that the firmware can read: BOOT, on GPIO0, and the
// user key, on the expander's IO1_2, each low while it is down. Touch turns
// the pages (below), so BOOT acts as Right, the next chapter, and the key
// as Left, the previous chapter. The firmware cannot read the T5's reset
// button or its power key.
//
// Its touch panel, a GT911 (hw/touch_turns.h): a finger on the page queues
// a touch event where it lands, move events as it slides, and a lift event
// where it lifts, each with where it is on the page in reading orientation
// (core::InputEventKind::kTouch, TouchTrail). The screen decides what they
// do (reader/actions.h). The
// panel's own key, below it, turns the front light off and on again
// (t5/light.h).
//
// None of these can raise an interrupt the way the firmware reads them, so
// a timer reads them all every few milliseconds, as on the X4
// (xteink/input.cpp): BOOT from its pin, the key over I2C, which takes
// about a tenth of a millisecond, and then the touch panel's report over
// I2C. The timer queues what the readings show as events.

namespace bn::hw {

namespace {

constexpr gpio_num_t kPinBoot = GPIO_NUM_0;
constexpr std::uint8_t kKeyBit = 0x04;  // In the expander's input port 1.

constexpr core::Button kBootButton = core::Button::kRight;
constexpr core::Button kKeyButton = core::Button::kLeft;

// How often the timer reads the buttons: two readings must agree.
constexpr std::uint64_t kReadPeriodUs = 5'000;

// The number of events that can wait to be collected. A press and its
// release are two events.
constexpr UBaseType_t kQueueLength = 16;
// A finger's moves leave this many places in the queue free (QueueFinger()).
constexpr UBaseType_t kRoomForMoves = 4;

// Events lost because nothing collected them in time.
core::Counter inputDropped{"input_dropped"};

// The touch panel: Goodix's GT911, at either address (t5/board.h); its
// product's name, "911", at 0x8140; and its largest x and y, two bytes each,
// low byte first, at 0x8048. Its registers have addresses of two bytes, the
// high byte first.
constexpr std::array<std::uint8_t, 2> kTouchAddresses = {0x5D, 0x14};
constexpr std::uint16_t kTouchProduct = 0x8140;
constexpr std::uint16_t kTouchResolution = 0x8048;
constexpr std::uint32_t kTouchClockHz = 400'000;
constexpr int kTouchTimeoutMs = 20;
// How the T5's touch panel lies against the page in reading orientation,
// found by tapping its corners (docs/t5.md, The buttons and touch).
constexpr bool kTouchSwap = false;
constexpr bool kTouchFlipAcross = false;
constexpr bool kTouchFlipDown = false;
// A touch with no report for this long counts as lifted.
constexpr std::uint64_t kTouchLostUs = 100'000;
// The front key turns the light off or on at most this often, so that one
// press makes one change.
constexpr std::uint64_t kLightStepUs = 300'000;

class T5Input final : public core::Input {
 public:
  [[nodiscard]] bool Start() noexcept override {
    if (started_) {
      return true;
    }
    if (!IsT5()) {
      return false;  // On another board, GPIO0 and the expander serve other purposes.
    }
    gpio_config_t boot = {};
    boot.pin_bit_mask = 1ULL << unsigned{std::to_underlying(kPinBoot)};
    boot.mode = GPIO_MODE_INPUT;
    boot.pull_up_en = GPIO_PULLUP_ENABLE;
    gpio_config(&boot);

    if (queue_ == nullptr) {
      queue_ = xQueueCreateStatic(kQueueLength, sizeof(core::InputEvent), queueStorage_.data(), &queueControl_);
    }
    FindTouch();
    esp_timer_create_args_t timer = {};
    timer.callback = &OnTimer;
    timer.arg = this;
    timer.dispatch_method = ESP_TIMER_TASK;
    timer.name = "buttons";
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
  static void OnTimer(void* self) noexcept { static_cast<T5Input*>(self)->Read(); }

  bool ReadTouch(std::uint16_t reg, std::span<std::uint8_t> bytes) noexcept {
    const std::array<std::uint8_t, 2> address = {static_cast<std::uint8_t>(reg >> 8U),
                                                 static_cast<std::uint8_t>(reg & 0xFFU)};
    return i2c_master_transmit_receive(touch_, address.data(), address.size(), bytes.data(), bytes.size(),
                                       kTouchTimeoutMs) == ESP_OK;
  }

  // Finds the touch panel, at whichever address answers with its name, and
  // reads its largest x and y. Without a touch panel, the timer reads only
  // the buttons.
  void FindTouch() noexcept {
    i2c_master_bus_handle_t bus = T5Bus();
    if (touch_ != nullptr || bus == nullptr) {
      return;
    }
    for (const std::uint8_t address : kTouchAddresses) {
      i2c_device_config_t config = {};
      config.dev_addr_length = I2C_ADDR_BIT_LEN_7;
      config.device_address = address;
      config.scl_speed_hz = kTouchClockHz;
      if (i2c_master_bus_add_device(bus, &config, &touch_) != ESP_OK) {
        touch_ = nullptr;
        continue;
      }
      std::array<std::uint8_t, 4> name{};
      std::array<std::uint8_t, 4> most{};
      if (ReadTouch(kTouchProduct, name) && name[0] == '9' && name[1] == '1' && name[2] == '1' &&
          ReadTouch(kTouchResolution, most)) {
        touchFrame_ = {.xMax = static_cast<std::uint16_t>(unsigned{most[0]} | (unsigned{most[1]} << 8U)),
                       .yMax = static_cast<std::uint16_t>(unsigned{most[2]} | (unsigned{most[3]} << 8U)),
                       .swap = kTouchSwap,
                       .flipAcross = kTouchFlipAcross,
                       .flipDown = kTouchFlipDown};
        esp_rom_printf("T5: touch panel at 0x%02X, x up to %u and y up to %u\n", static_cast<unsigned>(address),
                       static_cast<unsigned>(touchFrame_.xMax), static_cast<unsigned>(touchFrame_.yMax));
        return;
      }
      i2c_master_bus_rm_device(touch_);
      touch_ = nullptr;
    }
  }

  // Reads the touch panel's report, if it has one, and tracks the finger
  // from where it lands until a report shows that it lifted, or no report
  // has come for a while.
  void ReadTouchPanel(std::uint64_t now) noexcept {
    if (touch_ == nullptr) {
      return;
    }
    std::array<std::uint8_t, kTouchReportBytes> bytes{};
    const TouchReport report = ReadTouch(kTouchReportRegister, bytes) ? ParseTouchReport(bytes) : TouchReport{};
    if (!report.fresh) {
      if (now - lastTouchUs_ > kTouchLostUs) {
        QueueFinger(finger_.Lift(now));
        frontKeyDown_ = false;
      }
      return;
    }
    // The report was read: clear the panel's flag, as its guide requires.
    const std::array<std::uint8_t, 3> clear = {static_cast<std::uint8_t>(kTouchReportRegister >> 8U),
                                               static_cast<std::uint8_t>(kTouchReportRegister & 0xFFU), 0};
    (void)i2c_master_transmit(touch_, clear.data(), clear.size(), kTouchTimeoutMs);
    lastTouchUs_ = now;
    if (report.key && !frontKeyDown_ && now - lastLightUs_ > kLightStepUs) {
      lastLightUs_ = now;
      esp_rom_printf("light: %u thousandths\n", static_cast<unsigned>(ToggleT5Light()));
    }
    frontKeyDown_ = report.key;
    if (report.points == 0) {
      QueueFinger(finger_.Lift(now));
      return;
    }
    const PagePlace place = PlaceOnPage(report.x, report.y, touchFrame_);
    if (!finger_.IsDown()) {
      esp_rom_printf("touch: x %u, y %u; on the page %u across and %u down, in thousandths\n",
                     static_cast<unsigned>(report.x), static_cast<unsigned>(report.y),
                     static_cast<unsigned>(place.across), static_cast<unsigned>(place.down));
    }
    QueueFinger(finger_.Down(place, now));
  }

  // Queues one of the finger's events (TouchTrail), if there is one. A move
  // is left out while fewer than kRoomForMoves places in the queue are free,
  // so that the lift and the touches after it still fit; the next move says
  // where the finger is.
  void QueueFinger(const std::optional<core::InputEvent>& event) noexcept {
    if (!event) {
      return;
    }
    if (event->kind == core::InputEventKind::kTouchMove && uxQueueSpacesAvailable(queue_) < kRoomForMoves) {
      return;
    }
    if (xQueueSend(queue_, &*event, 0) != pdTRUE) {
      inputDropped.Add();
    }
    WakeLoop();  // The loop has an event to act on.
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

    core::ButtonSet reading = 0;
    if (gpio_get_level(kPinBoot) == 0) {
      reading |= core::ButtonBit(kBootButton);
    }
    // A failed reading of the key counts as up; one such reading alone
    // changes nothing, since two must agree.
    std::uint8_t keys = 0xFF;
    if (ReadT5Keys(keys) && (keys & kKeyBit) == 0) {
      reading |= core::ButtonBit(kKeyButton);
    }
    ReadTouchPanel(now);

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
  TouchFrame touchFrame_;
  TouchTrail finger_;  // The finger on the touch panel.
  std::uint64_t lastTouchUs_ = 0;
  bool frontKeyDown_ = false;
  std::uint64_t lastLightUs_ = 0;
  // Written by the timer's task, and read from the application's.
  std::uint64_t lastReadUs_ = 0;
  std::atomic<std::uint32_t> readings_{0};
  std::atomic<std::uint32_t> unsettled_{0};
  std::atomic<std::uint32_t> longestGapUs_{0};
  bool started_ = false;
};

}  // namespace

core::Input& SystemInput() noexcept {
  static T5Input instance;
  return instance;
}

}  // namespace bn::hw

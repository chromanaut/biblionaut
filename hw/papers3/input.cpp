#include "core/input.h"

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

#include "core/metrics.h"
#include "esp32/loop.h"
#include "hw/platform.h"
#include "hw/touch_turns.h"
#include "papers3/board.h"

// The PaperS3's input: its touch panel, a GT911, and nothing else. Its one
// button belongs to the board's power microcontroller, which the processor
// cannot read.
//
// A finger on the panel queues a touch event where it lands, move events
// as it slides, and a lift event where it lifts, each with where it is on
// the page in reading orientation (core::InputEventKind::kTouch,
// hw/touch_turns.h, TouchTrail): the screen decides what they do
// (reader/actions.h). A finger counts as lifted when a report shows no
// finger, or when no report has come for a while.
//
// The panel raises its interrupt line (GPIO48) when it has a report, but a
// timer reads it every few milliseconds instead, as the T5's input does
// (t5/input.cpp), and queues what the readings show as events.
//
// The page's reading orientation on the PaperS3 is portrait, with the USB
// socket on the bottom edge. The touch panel reports in that orientation:
// x runs across the page from the left edge, to 540, and y runs down from
// the top, to 960. So the panel's axes are the page's, unswapped and
// unflipped.

namespace bn::hw {

namespace {

// How often the timer reads the panel: two readings must agree.
constexpr std::uint64_t kReadPeriodUs = 5'000;

// The number of events that can wait to be collected. A press and its
// release are two events.
constexpr UBaseType_t kQueueLength = 16;
// A finger's moves leave this many places in the queue free (QueueFinger()).
constexpr UBaseType_t kRoomForMoves = 4;

// Events lost because nothing collected them in time.
core::Counter inputDropped{"input_dropped"};

// The touch panel: Goodix's GT911, at either address (papers3/board.h); its
// product's name, "911", at 0x8140; and its largest x and y, two bytes each,
// low byte first, at 0x8048. Its registers have addresses of two bytes, the
// high byte first.
constexpr std::array<std::uint8_t, 2> kTouchAddresses = {0x14, 0x5D};
constexpr std::uint16_t kTouchProduct = 0x8140;
constexpr std::uint16_t kTouchResolution = 0x8048;
constexpr std::uint32_t kTouchClockHz = 400'000;
constexpr int kTouchTimeoutMs = 20;
constexpr bool kTouchSwap = false;
constexpr bool kTouchFlipAcross = false;
constexpr bool kTouchFlipDown = false;
// A touch with no report for this long counts as lifted.
constexpr std::uint64_t kTouchLostUs = 100'000;

class PaperS3Input final : public core::Input {
 public:
  [[nodiscard]] bool Start() noexcept override {
    if (started_) {
      return true;
    }
    if (!IsPaperS3()) {
      return false;  // On another board, the I2C pins serve other purposes.
    }
    if (queue_ == nullptr) {
      queue_ = xQueueCreateStatic(kQueueLength, sizeof(core::InputEvent), queueStorage_.data(), &queueControl_);
    }
    FindTouch();
    esp_timer_create_args_t timer = {};
    timer.callback = &OnTimer;
    timer.arg = this;
    timer.dispatch_method = ESP_TIMER_TASK;
    timer.name = "touch";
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
            .longestGapUs = longestGapUs_.exchange(0, std::memory_order_relaxed)};
  }

 private:
  static void OnTimer(void* self) noexcept { static_cast<PaperS3Input*>(self)->Read(); }

  bool ReadTouch(std::uint16_t reg, std::span<std::uint8_t> bytes) noexcept {
    const std::array<std::uint8_t, 2> address = {static_cast<std::uint8_t>(reg >> 8U),
                                                 static_cast<std::uint8_t>(reg & 0xFFU)};
    return i2c_master_transmit_receive(touch_, address.data(), address.size(), bytes.data(), bytes.size(),
                                       kTouchTimeoutMs) == ESP_OK;
  }

  // Finds the touch panel, at whichever address answers with its name, and
  // reads its largest x and y.
  void FindTouch() noexcept {
    i2c_master_bus_handle_t bus = PaperS3Bus();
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
        esp_rom_printf("PaperS3: touch panel at 0x%02X, x up to %u and y up to %u\n", static_cast<unsigned>(address),
                       static_cast<unsigned>(touchFrame_.xMax), static_cast<unsigned>(touchFrame_.yMax));
        return;
      }
      i2c_master_bus_rm_device(touch_);
      touch_ = nullptr;
    }
    esp_rom_printf("PaperS3: no touch panel answers\n");
  }

  // Reads the touch panel's report, if it has one. Queues a touch where a
  // finger lands, and notes when it lifts, at a report that shows no finger,
  // or when no report has come for a while.
  void ReadTouchPanel(std::uint64_t now) noexcept {
    if (touch_ == nullptr) {
      return;
    }
    std::array<std::uint8_t, kTouchReportBytes> bytes{};
    const TouchReport report = ReadTouch(kTouchReportRegister, bytes) ? ParseTouchReport(bytes) : TouchReport{};
    if (!report.fresh) {
      if (now - lastTouchUs_ > kTouchLostUs) {
        QueueFinger(finger_.Lift(now));
      }
      return;
    }
    // The report was read: clear the panel's flag, as its guide requires.
    const std::array<std::uint8_t, 3> clear = {static_cast<std::uint8_t>(kTouchReportRegister >> 8U),
                                               static_cast<std::uint8_t>(kTouchReportRegister & 0xFFU), 0};
    (void)i2c_master_transmit(touch_, clear.data(), clear.size(), kTouchTimeoutMs);
    lastTouchUs_ = now;
    if (report.points == 0) {
      QueueFinger(finger_.Lift(now));
      return;
    }
    QueueFinger(finger_.Down(PlaceOnPage(report.x, report.y, touchFrame_), now));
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

    ReadTouchPanel(now);
  }

  esp_timer_handle_t timer_ = nullptr;
  QueueHandle_t queue_ = nullptr;
  StaticQueue_t queueControl_ = {};
  std::array<std::uint8_t, kQueueLength * sizeof(core::InputEvent)> queueStorage_{};
  // The touch panel, which Start() finds and only the timer's task reads,
  // and whether a finger is down on it.
  i2c_master_dev_handle_t touch_ = nullptr;
  TouchFrame touchFrame_;
  TouchTrail finger_;
  std::uint64_t lastTouchUs_ = 0;
  // Written by the timer's task, and read from the application's.
  std::uint64_t lastReadUs_ = 0;
  std::atomic<std::uint32_t> readings_{0};
  std::atomic<std::uint32_t> longestGapUs_{0};
  bool started_ = false;
};

}  // namespace

core::Input& SystemInput() noexcept {
  static PaperS3Input instance;
  return instance;
}

}  // namespace bn::hw

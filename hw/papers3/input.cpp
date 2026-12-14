#include "core/input.h"

#include <esp_rom_sys.h>

#include <array>
#include <cstdint>

#include "esp32/polled_input.h"
#include "hw/platform.h"
#include "hw/touch_turns.h"
#include "papers3/board.h"
#include "parts/gt911.h"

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

// The touch panel: Goodix's GT911 (parts/gt911.h), at either address, in
// the order the firmware tries them (papers3/board.h).
constexpr std::array<std::uint8_t, 2> kTouchAddresses = {0x14, 0x5D};
constexpr bool kTouchSwap = false;
constexpr bool kTouchFlipAcross = false;
constexpr bool kTouchFlipDown = false;
// A touch with no report for this long counts as lifted.
constexpr std::uint64_t kTouchLostUs = 100'000;

class PaperS3Input final : public PolledInput {
 public:
  [[nodiscard]] bool Start() noexcept override {
    if (Started()) {
      return true;
    }
    if (!IsPaperS3()) {
      return false;  // On another board, the I2C pins serve other purposes.
    }
    FindTouch();
    return StartReading("touch");
  }

 private:
  // Finds the touch panel and reads its largest x and y.
  void FindTouch() noexcept {
    i2c_master_bus_handle_t bus = PaperS3Bus();
    if (touch_.Found() || bus == nullptr) {
      return;
    }
    if (!touch_.Find(bus, kTouchAddresses)) {
      esp_rom_printf("PaperS3: no touch panel answers\n");
      return;
    }
    touchFrame_ = {.xMax = touch_.XMax(),
                   .yMax = touch_.YMax(),
                   .swap = kTouchSwap,
                   .flipAcross = kTouchFlipAcross,
                   .flipDown = kTouchFlipDown};
    esp_rom_printf("PaperS3: touch panel at 0x%02X, x up to %u and y up to %u\n",
                   static_cast<unsigned>(touch_.Address()), static_cast<unsigned>(touchFrame_.xMax),
                   static_cast<unsigned>(touchFrame_.yMax));
  }

  // Reads the touch panel's report, if it has one. Queues a touch where a
  // finger lands, and notes when it lifts, at a report that shows no finger,
  // or when no report has come for a while.
  void ReadTouchPanel(std::uint64_t now) noexcept {
    if (!touch_.Found()) {
      return;
    }
    const TouchReport report = touch_.Read();
    if (!report.fresh) {
      if (now - lastTouchUs_ > kTouchLostUs) {
        QueueFinger(finger_.Lift(now));
      }
      return;
    }
    lastTouchUs_ = now;
    if (report.points == 0) {
      QueueFinger(finger_.Lift(now));
      return;
    }
    QueueFinger(finger_.Down(PlaceOnPage(report.x, report.y, touchFrame_), now));
  }

  void Read(std::uint64_t now) noexcept override { ReadTouchPanel(now); }

  // The touch panel, which Start() finds and only the timer's task reads,
  // and whether a finger is down on it.
  Gt911 touch_;
  TouchFrame touchFrame_;
  TouchTrail finger_;
  std::uint64_t lastTouchUs_ = 0;
};

}  // namespace

core::Input& SystemInput() noexcept {
  static PaperS3Input instance;
  return instance;
}

}  // namespace bn::hw

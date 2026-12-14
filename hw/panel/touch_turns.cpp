#include "hw/touch_turns.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>

namespace bn::hw {

namespace {

constexpr unsigned kFresh = 0x80U;
constexpr unsigned kKey = 0x10U;
constexpr unsigned kPointCount = 0x0FU;
constexpr std::uint32_t kWhole = 1000;
// A touch on the left third of the page, in reading orientation, turns back.
constexpr std::uint16_t kBackUnder = 333;
// The band across the top of the page that sets the light, and the one
// across the bottom that stands for Confirm.
constexpr std::uint16_t kLightBandUnder = 80;
constexpr std::uint16_t kConfirmBandFrom = 920;

// `value` in thousandths of `max`, clamped to the edge for anything beyond it.
std::uint16_t Thousandths(std::uint16_t value, std::uint16_t max) noexcept {
  if (max == 0) {
    return 0;
  }
  const std::uint32_t at = std::min<std::uint32_t>(value, max);
  return static_cast<std::uint16_t>((at * kWhole) / max);
}

std::uint16_t Word(std::span<const std::uint8_t> bytes, std::size_t at) noexcept {
  return static_cast<std::uint16_t>(static_cast<unsigned>(bytes[at]) | (static_cast<unsigned>(bytes[at + 1]) << 8U));
}

}  // namespace

TouchReport ParseTouchReport(std::span<const std::uint8_t> bytes) noexcept {
  TouchReport report;
  if (bytes.size() < kTouchReportBytes) {
    return report;
  }
  const unsigned status = bytes[0];
  report.fresh = (status & kFresh) != 0;
  report.points = static_cast<std::uint8_t>(status & kPointCount);
  report.key = report.fresh && (status & kKey) != 0;
  if (report.fresh && report.points > 0) {
    // bytes[1] is the point's track; x and y follow it.
    report.x = Word(bytes, 2);
    report.y = Word(bytes, 4);
  }
  return report;
}

PagePlace PlaceOnPage(std::uint16_t x, std::uint16_t y, const TouchFrame& frame) noexcept {
  const std::uint16_t alongX = Thousandths(x, frame.xMax);
  const std::uint16_t alongY = Thousandths(y, frame.yMax);
  PagePlace place{.across = frame.swap ? alongY : alongX, .down = frame.swap ? alongX : alongY};
  if (frame.flipAcross) {
    place.across = static_cast<std::uint16_t>(kWhole - place.across);
  }
  if (frame.flipDown) {
    place.down = static_cast<std::uint16_t>(kWhole - place.down);
  }
  return place;
}

core::Button TouchTurn(PagePlace place) noexcept {
  return place.across < kBackUnder ? core::Button::kUp : core::Button::kDown;
}

bool OnLightBand(PagePlace place) noexcept { return place.down < kLightBandUnder; }

bool OnConfirmBand(PagePlace place) noexcept { return place.down >= kConfirmBandFrom; }

std::uint16_t LightAcross(std::uint16_t across) noexcept {
  const std::uint32_t at = std::min<std::uint32_t>(across, kWhole);
  return static_cast<std::uint16_t>((at * at) / kWhole);
}

std::optional<std::uint16_t> TouchFinger::Down(PagePlace place) noexcept {
  if (kind_ == Kind::kUp) {
    // Where the finger lands decides its role for as long as it is down.
    if (OnLightBand(place)) {
      kind_ = Kind::kLight;
      light_ = LightAcross(place.across);
      return light_;
    }
    kind_ = Kind::kButton;
    button_ = OnConfirmBand(place) ? core::Button::kConfirm : TouchTurn(place);
    return std::nullopt;
  }
  if (kind_ == Kind::kLight) {
    const std::uint16_t light = LightAcross(place.across);
    if (light != light_) {
      light_ = light;
      return light_;
    }
  }
  return std::nullopt;
}

std::optional<core::Button> TouchFinger::Held() const noexcept {
  if (kind_ == Kind::kButton) {
    return button_;
  }
  return std::nullopt;
}

std::optional<core::InputEvent> TouchTrail::Down(PagePlace place, std::uint64_t timeUs) noexcept {
  seen_ = place;
  core::InputEvent event{.timeUs = timeUs,
                         .button = core::Button::kConfirm,
                         .kind = core::InputEventKind::kTouch,
                         .across = place.across,
                         .down = place.down};
  if (!down_) {
    down_ = true;
    told_ = place;
    return event;
  }
  const auto apart = [](std::uint16_t a, std::uint16_t b) { return a > b ? a - b : b - a; };
  if (apart(place.across, told_.across) < kLeastMove && apart(place.down, told_.down) < kLeastMove) {
    return std::nullopt;
  }
  told_ = place;
  event.kind = core::InputEventKind::kTouchMove;
  return event;
}

std::optional<core::InputEvent> TouchTrail::Lift(std::uint64_t timeUs) noexcept {
  if (!down_) {
    return std::nullopt;
  }
  down_ = false;
  return core::InputEvent{.timeUs = timeUs,
                          .button = core::Button::kConfirm,
                          .kind = core::InputEventKind::kTouchLift,
                          .across = seen_.across,
                          .down = seen_.down};
}

}  // namespace bn::hw

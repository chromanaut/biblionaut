#include "desktop/scripted_input.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstdint>
#include <optional>
#include <string_view>
#include <utility>

#include "hw/touch_turns.h"

namespace bn::hw {

namespace {

constexpr std::array<std::pair<std::string_view, core::Button>, core::kButtonCount> kButtonNames = {{
    {"back", core::Button::kBack},
    {"confirm", core::Button::kConfirm},
    {"left", core::Button::kLeft},
    {"right", core::Button::kRight},
    {"up", core::Button::kUp},
    {"down", core::Button::kDown},
    {"power", core::Button::kPower},
}};

std::optional<std::uint64_t> ParseMilliseconds(std::string_view text) {
  std::uint64_t value = 0;
  const auto result = std::from_chars(text.data(), text.data() + text.size(), value);
  if (text.empty() || result.ec != std::errc() || result.ptr != text.data() + text.size()) {
    return std::nullopt;
  }
  return value * 1'000;
}

std::optional<core::Button> ParseButton(std::string_view text) {
  for (const auto& [name, button] : kButtonNames) {
    if (text == name) {
      return button;
    }
  }
  return std::nullopt;
}

// Returns the next field of `rest`, up to `separator`, and removes the field
// and the separator from `rest`.
std::string_view TakeField(std::string_view& rest, char separator) {
  const std::size_t end = rest.find(separator);
  const std::string_view field = rest.substr(0, end);
  rest = end == std::string_view::npos ? std::string_view() : rest.substr(end + 1);
  return field;
}

std::optional<std::uint16_t> ParseThousandths(std::string_view text) {
  constexpr std::uint16_t kWhole = 1000;
  std::uint16_t value = 0;
  const auto result = std::from_chars(text.data(), text.data() + text.size(), value);
  if (text.empty() || result.ec != std::errc() || result.ptr != text.data() + text.size() || value > kWhole) {
    return std::nullopt;
  }
  return value;
}

// A touch, "touch/ACROSS/DOWN": where on the page, in thousandths.
std::optional<PagePlace> ParseTouch(std::string_view text) {
  constexpr std::string_view kTouch = "touch/";
  if (!text.starts_with(kTouch)) {
    return std::nullopt;
  }
  std::string_view rest = text.substr(kTouch.size());
  const std::optional<std::uint16_t> across = ParseThousandths(TakeField(rest, '/'));
  const std::optional<std::uint16_t> down = ParseThousandths(rest);
  if (!across || !down) {
    return std::nullopt;
  }
  return PagePlace{.across = *across, .down = *down};
}

}  // namespace

ScriptedInput::ScriptedInput(core::Clock& clock, std::string_view script, bool touch) : clock_(clock) {
  while (!script.empty()) {
    const std::string_view entry = TakeField(script, ',');
    if (entry.empty()) {
      continue;
    }
    std::string_view fields = entry;
    const std::optional<std::uint64_t> at = ParseMilliseconds(TakeField(fields, ':'));
    const std::string_view what = TakeField(fields, ':');
    const std::optional<core::Button> button = ParseButton(what);
    const std::optional<PagePlace> place = touch && !button ? ParseTouch(what) : std::nullopt;
    const std::optional<std::uint64_t> held =
        fields.empty() ? std::optional<std::uint64_t>(kDefaultPressUs) : ParseMilliseconds(fields);
    if (!at || (!button && !place) || !held) {
      problems_.emplace_back(entry);
      continue;
    }
    if (place) {
      events_.push_back({.timeUs = *at,
                         .button = core::Button::kConfirm,
                         .kind = core::InputEventKind::kTouch,
                         .across = place->across,
                         .down = place->down});
      continue;
    }
    events_.push_back({.timeUs = *at, .button = *button, .kind = core::InputEventKind::kPress});
    if (*held >= kHoldUs) {
      events_.push_back({.timeUs = *at + kHoldUs, .button = *button, .kind = core::InputEventKind::kHold});
    }
    events_.push_back({.timeUs = *at + *held, .button = *button, .kind = core::InputEventKind::kRelease});
  }
  std::stable_sort(events_.begin(), events_.end(),
                   [](const core::InputEvent& a, const core::InputEvent& b) { return a.timeUs < b.timeUs; });
}

bool ScriptedInput::Start() noexcept {
  if (!started_) {
    started_ = true;
    // The script's times count from now.
    const std::uint64_t now = clock_.NowUs();
    for (core::InputEvent& event : events_) {
      event.timeUs += now;
    }
  }
  return true;
}

bool ScriptedInput::Next(core::InputEvent& event) noexcept {
  if (!started_ || next_ >= events_.size() || events_[next_].timeUs > clock_.NowUs()) {
    return false;
  }
  event = events_[next_++];
  return true;
}

}  // namespace bn::hw

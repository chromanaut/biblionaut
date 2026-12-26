#include "desktop/scripted_input.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstddef>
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

// The places that follow `prefix` in `text`, each ACROSS/DOWN in
// thousandths of the page: "touch/800/500" holds one, "drag/100/500/900/500"
// two.
template <std::size_t Count>
std::optional<std::array<PagePlace, Count>> ParsePlaces(std::string_view text, std::string_view prefix) {
  if (!text.starts_with(prefix)) {
    return std::nullopt;
  }
  std::string_view rest = text.substr(prefix.size());
  std::array<PagePlace, Count> places{};
  for (PagePlace& place : places) {
    const std::optional<std::uint16_t> across = ParseThousandths(TakeField(rest, '/'));
    const std::optional<std::uint16_t> down = ParseThousandths(TakeField(rest, '/'));
    if (!across || !down) {
      return std::nullopt;
    }
    place = PagePlace{.across = *across, .down = *down};
  }
  if (!rest.empty() || text.ends_with('/')) {
    return std::nullopt;
  }
  return places;
}

core::InputEvent FingerAt(core::InputEventKind kind, PagePlace place, std::uint64_t timeUs) {
  return {.timeUs = timeUs, .button = core::Button::kConfirm, .kind = kind, .across = place.across, .down = place.down};
}

// The point `step` of `steps` along the way from `from` to `to`.
PagePlace Between(PagePlace from, PagePlace to, std::uint64_t step, std::uint64_t steps) {
  const auto along = [&](std::uint16_t a, std::uint16_t b) {
    const auto at =
        static_cast<std::int64_t>(a) +
        (((static_cast<std::int64_t>(b) - a) * static_cast<std::int64_t>(step)) / static_cast<std::int64_t>(steps));
    return static_cast<std::uint16_t>(at);
  };
  return {.across = along(from.across, to.across), .down = along(from.down, to.down)};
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
    const std::optional<std::array<PagePlace, 1>> place =
        touch && !button ? ParsePlaces<1>(what, "touch/") : std::nullopt;
    const std::optional<std::array<PagePlace, 2>> drag =
        touch && !button && !place ? ParsePlaces<2>(what, "drag/") : std::nullopt;
    const std::optional<std::uint64_t> held =
        fields.empty() ? std::optional<std::uint64_t>(drag ? kDefaultDragUs : kDefaultPressUs)
                       : ParseMilliseconds(fields);
    if (!at || (!button && !place && !drag) || !held) {
      problems_.emplace_back(entry);
      continue;
    }
    if (place) {
      events_.push_back(FingerAt(core::InputEventKind::kTouch, (*place)[0], *at));
      events_.push_back(FingerAt(core::InputEventKind::kTouchLift, (*place)[0], *at + *held));
      continue;
    }
    if (drag) {
      const auto [from, to] = *drag;
      const std::uint64_t steps = std::max<std::uint64_t>(*held / kDragStepUs, 1);
      events_.push_back(FingerAt(core::InputEventKind::kTouch, from, *at));
      for (std::uint64_t step = 1; step <= steps; ++step) {
        const std::uint64_t when = step == steps ? *at + *held : *at + (step * kDragStepUs);
        events_.push_back(FingerAt(core::InputEventKind::kTouchMove, Between(from, to, step, steps), when));
      }
      events_.push_back(FingerAt(core::InputEventKind::kTouchLift, to, *at + *held));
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
  gate_.Close();  // Each call begins a new run of the application.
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
  while (started_ && next_ < events_.size() && events_[next_].timeUs <= clock_.NowUs()) {
    const core::InputEvent& due = events_[next_++];
    if (!core::IsFinger(due.kind) || gate_.Takes(core::IsFingerDown(due.kind))) {
      event = due;
      return true;
    }
  }
  return false;
}

}  // namespace bn::hw

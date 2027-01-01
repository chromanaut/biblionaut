#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <utility>

// Buttons and touches, as events.
//
// Most buttons of the X4 and the X3 share two analog pins and cannot trigger an
// interrupt. So the port reads the hardware every few milliseconds, and
// InputSampler turns the readings into events. Each event carries the time at
// which the port first saw the change, so that the trace can measure the
// response time from there.
//
// A device with a touch screen also reports a finger that lands on the page,
// moves, and lifts, each with its position. Keys drawn below the page produce
// button events. The port ignores the glass until the application calls
// Input::TakeTouches(). docs/panel-and-buttons.md describes the buttons of each
// device.

namespace bn::core {

enum class Button : std::uint8_t {
  kBack = 0,
  kConfirm = 1,
  kLeft = 2,
  kRight = 3,
  kUp = 4,    // The upper of the two side buttons.
  kDown = 5,  // The lower of the two side buttons.
  kPower = 6,
};

inline constexpr std::size_t kButtonCount = 7;

// The buttons that are down, one bit for each.
using ButtonSet = std::uint8_t;

constexpr ButtonSet ButtonBit(Button button) noexcept {
  return static_cast<ButtonSet>(1U << unsigned{std::to_underlying(button)});
}

// How long a button must be down before it counts as held
// (InputEventKind::kHold). On devices whose Power button must be held, this is
// also the time for Power.
inline constexpr std::uint64_t kHoldUs = 600000;

enum class InputEventKind : std::uint8_t {
  kPress = 0,
  kRelease = 1,
  kHold = 2,  // Still down kHoldUs after the press. Sent once for each press.
  // The events of a finger on the page, at `across` and `down`. They leave
  // `button` unused.
  kTouch = 3,        // A finger landed on the page.
  kTouchMove = 4,    // The finger moved. Sent only between kTouch and kTouchLift or kTouchCancel.
  kTouchLift = 5,    // The finger lifted. The position is the last one seen.
  kTouchCancel = 6,  // The port stops following the finger. This does not complete a tap.
  kBezelTap = 7,     // A short tap of the bezel or Menu key.
  kBezelHold = 8,    // The Menu or light key held for kHoldUs. Its release produces no tap.
};

// Returns whether `kind` is an event of a button, which sets
// InputEvent::button.
constexpr bool IsButton(InputEventKind kind) noexcept {
  return kind == InputEventKind::kPress || kind == InputEventKind::kRelease || kind == InputEventKind::kHold;
}

// Returns whether `kind` is an event of a finger on the page.
constexpr bool IsFinger(InputEventKind kind) noexcept {
  return kind == InputEventKind::kTouch || kind == InputEventKind::kTouchMove || kind == InputEventKind::kTouchLift ||
         kind == InputEventKind::kTouchCancel;
}

// Returns whether the finger is on the page after an event of `kind`.
constexpr bool IsFingerDown(InputEventKind kind) noexcept {
  return kind == InputEventKind::kTouch || kind == InputEventKind::kTouchMove;
}

struct InputEvent {
  // The time on core::Clock. For a press or a release, this is when the port
  // first saw the change. For a hold, it is when the press became a hold. For a
  // finger, it is when the port saw the finger or saw that it had lifted.
  std::uint64_t timeUs = 0;
  Button button = Button::kBack;
  InputEventKind kind = InputEventKind::kPress;
  // The position of a finger on the page, in reading orientation. `across` is
  // in thousandths of the page's width from the left edge, and `down` is in
  // thousandths of its height from the top.
  std::uint16_t across = 0;
  std::uint16_t down = 0;
};

// Turns readings of the buttons into events. It accepts a change only after
// several equal readings in a row. A bouncing contact, or a pin that is still
// settling, therefore does not count as a press.
class InputSampler {
 public:
  // The events of one reading. Every button can change at once, and every
  // button that is down can become a hold.
  struct Events {
    std::array<InputEvent, 2 * kButtonCount> items{};
    std::size_t count = 0;

    // The names that a range-based for loop requires.
    // NOLINTBEGIN(readability-identifier-naming)
    const InputEvent* begin() const noexcept { return items.data(); }
    const InputEvent* end() const noexcept { return items.data() + count; }
    // NOLINTEND(readability-identifier-naming)
  };

  // `debounceReadings` is how many readings in a row must agree, at least 1.
  // `holdUs` is how long a button must be down before it counts as held.
  constexpr explicit InputSampler(std::uint8_t debounceReadings = 2, std::uint64_t holdUs = kHoldUs) noexcept
      : debounceReadings_(debounceReadings < 1 ? std::uint8_t{1} : debounceReadings), holdUs_(holdUs) {}

  // Processes one reading, taken at `timeUs`, and returns its events. Call this
  // at a steady rate.
  //
  // A button that is already down when the first readings settle sends no
  // event, not even for its release. An example is the Power button that
  // started or woke the device.
  Events Sample(ButtonSet reading, std::uint64_t timeUs) noexcept;

  // Returns the buttons that the sampler has accepted as down.
  ButtonSet Down() const noexcept { return down_; }

  // Returns whether the latest reading matches the accepted state. If it does
  // not, the next readings decide whether a button has changed.
  bool Settled() const noexcept { return candidate_ == down_; }

 private:
  std::uint8_t debounceReadings_;
  std::uint64_t holdUs_;
  ButtonSet down_ = 0;                  // The accepted state.
  ButtonSet candidate_ = 0;             // The latest reading.
  std::uint8_t agreeing_ = 0;           // How many readings in a row have shown candidate_.
  std::uint64_t candidateSinceUs_ = 0;  // When the first of those readings was taken.
  std::array<std::uint64_t, kButtonCount> pressedAtUs_{};
  ButtonSet holdSent_ = 0;
  bool settled_ = false;  // Whether the first readings have settled.
  ButtonSet before_ = 0;  // The buttons down since before the sampler started.
};

// Statistics about the port's readings of the buttons, for the diagnostics.
struct InputStats {
  std::uint32_t readings = 0;      // The number of readings since the start.
  std::uint32_t unsettled = 0;     // Changes in one reading that the next readings did not confirm.
  std::uint32_t longestGapUs = 0;  // The longest time between two readings since the last call to Stats().
};

// The source of the device's events. Each hardware port implements it, and
// reads the buttons independently of the caller.
class Input {
 public:
  // Starts reading the buttons. Returns false if the port cannot read them.
  [[nodiscard]] virtual bool Start() noexcept = 0;

  // Moves the oldest waiting event into `event`. Returns false if no event is
  // waiting.
  [[nodiscard]] virtual bool Next(InputEvent& event) noexcept = 0;

  // Returns whether an event is waiting, as a hint for the application to end
  // its current work early. An implementation must not read hardware, dequeue,
  // or dispatch here. A port whose queue fills only during Next() may always
  // return false.
  [[nodiscard]] virtual bool Pending() const noexcept { return false; }

  // Starts to report fingers on the page and keys drawn on the glass. The
  // application calls this once the screen shows something to touch. Until
  // then, the port ignores the glass, because the hand that starts or wakes the
  // device often rests on it. A finger that is already down stays ignored until
  // it lifts. Keys on the case work from Start() on.
  virtual void TakeTouches() noexcept {}

  // Returns zeros from a port that keeps no statistics.
  [[nodiscard]] virtual InputStats Stats() noexcept { return {}; }

 protected:
  ~Input() = default;  // Never destroyed through the interface.
};

}  // namespace bn::core

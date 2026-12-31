#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <utility>

// Buttons, and touches.
//
// The X4 and the X3 have seven buttons and no touch screen. Most of the buttons
// cannot trigger an interrupt (they share two analog pins), so the port reads
// the hardware every few milliseconds, and the code here turns the readings
// into events: a button went down, came up, or has been held. Every event
// carries the time the change was first seen, which is where the measurement
// of how long the device takes to respond to a press begins.
//
// Devices with touch input queue a touch when a finger
// lands on the page, a move each time it slides a little way from the last
// report, and a lift when it leaves, each with its place on the page.
// Keys drawn below the page still produce button events.
// The port reports nothing from the glass until the application asks it to
// (Input::TakeTouches()).

namespace bn::core {

enum class Button : std::uint8_t {
  kBack = 0,
  kConfirm = 1,
  kLeft = 2,
  kRight = 3,
  kUp = 4,    // The upper of the two buttons on the side.
  kDown = 5,  // The lower of them.
  kPower = 6,
};

inline constexpr std::size_t kButtonCount = 7;

// Which buttons are down: one bit each.
using ButtonSet = std::uint8_t;

constexpr ButtonSet ButtonBit(Button button) noexcept {
  return static_cast<ButtonSet>(1U << unsigned{std::to_underlying(button)});
}

// How long a button is down before it counts as held (InputEventKind::kHold).
// This is also the time for Power on devices that require a hold.
inline constexpr std::uint64_t kHoldUs = 600000;

enum class InputEventKind : std::uint8_t {
  kPress = 0,
  kRelease = 1,
  kHold = 2,  // Still down a while after being pressed. Sent once for each press.
  // The events of a finger on a touch panel, at `across` and `down`. Their
  // `button` means nothing.
  kTouch = 3,        // A finger landed on the page.
  kTouchMove = 4,    // It slid there: sent only while it is down, after kTouch.
  kTouchLift = 5,    // It lifted, last seen there.
  kTouchCancel = 6,  // Stop following the finger without completing a tap.
  kBezelTap = 7,     // A short tap of the bezel or Menu key.
  kBezelHold = 8,    // Menu/light key held for kHoldUs. Its release produces no tap.
};

// Only physical button events identify a Button.
constexpr bool IsButton(InputEventKind kind) noexcept {
  return kind == InputEventKind::kPress || kind == InputEventKind::kRelease || kind == InputEventKind::kHold;
}

// Whether `kind` is one of a finger's events.
constexpr bool IsFinger(InputEventKind kind) noexcept {
  return kind == InputEventKind::kTouch || kind == InputEventKind::kTouchMove || kind == InputEventKind::kTouchLift ||
         kind == InputEventKind::kTouchCancel;
}

// Whether a finger is on the page after its event `kind`.
constexpr bool IsFingerDown(InputEventKind kind) noexcept {
  return kind == InputEventKind::kTouch || kind == InputEventKind::kTouchMove;
}

struct InputEvent {
  // On the same clock as core::Clock. For a press or a release, when the
  // change was first seen; for a hold, when the press became a hold; for a
  // finger's event, when the finger was seen down there, or seen lifted.
  std::uint64_t timeUs = 0;
  Button button = Button::kBack;
  InputEventKind kind = InputEventKind::kPress;
  // For a finger's event: where the finger is on the page in reading
  // orientation, in thousandths of the way across from the left edge and
  // down from the top.
  std::uint16_t across = 0;
  std::uint16_t down = 0;
};

// Turns readings of the buttons into events. The sampler accepts a change
// once a number of readings in a row agree, so that a bouncing contact, or a
// reading taken while a pin is still settling, does not register as a press.
class InputSampler {
 public:
  // The events one reading can produce: every button could change at once,
  // and every button already down could become a hold.
  struct Events {
    std::array<InputEvent, 2 * kButtonCount> items{};
    std::size_t count = 0;

    // These let a range-based for loop iterate over the events. The loop
    // looks for exactly these names.
    // NOLINTBEGIN(readability-identifier-naming)
    const InputEvent* begin() const noexcept { return items.data(); }
    const InputEvent* end() const noexcept { return items.data() + count; }
    // NOLINTEND(readability-identifier-naming)
  };

  // `debounceReadings`: how many readings in a row must agree; at least 1.
  // `holdUs`: how long a button is down before it counts as held.
  constexpr explicit InputSampler(std::uint8_t debounceReadings = 2, std::uint64_t holdUs = kHoldUs) noexcept
      : debounceReadings_(debounceReadings < 1 ? std::uint8_t{1} : debounceReadings), holdUs_(holdUs) {}

  // Processes one reading, taken at `timeUs`, and returns the events it
  // shows. Call at a steady rate. A button that is already down when the
  // first readings settle was pressed before the sampler started, as the
  // Power button that started or woke the device still is: it sends no
  // event, not even its release, until it has been released.
  Events Sample(ButtonSet reading, std::uint64_t timeUs) noexcept;

  // The buttons that the sampler has accepted as down.
  ButtonSet Down() const noexcept { return down_; }

  // Whether the latest reading matches the accepted state. If not, a change
  // may be pending, and the next readings decide it.
  bool Settled() const noexcept { return candidate_ == down_; }

 private:
  std::uint8_t debounceReadings_;
  std::uint64_t holdUs_;
  ButtonSet down_ = 0;                  // The accepted state.
  ButtonSet candidate_ = 0;             // The latest reading,
  std::uint8_t agreeing_ = 0;           // how many readings in a row have shown it,
  std::uint64_t candidateSinceUs_ = 0;  // and when the first of them was taken.
  std::array<std::uint64_t, kButtonCount> pressedAtUs_{};
  ButtonSet holdSent_ = 0;
  bool settled_ = false;  // The first readings have settled.
  ButtonSet before_ = 0;  // Down since before the sampler started, and not yet released.
};

// Statistics a port reports about how it reads the buttons, for studying how
// a device behaves.
struct InputStats {
  std::uint32_t readings = 0;      // Readings taken since the start.
  std::uint32_t unsettled = 0;     // Changes that one reading showed and the readings after it did not confirm.
  std::uint32_t longestGapUs = 0;  // The longest time between two readings since the last call to Stats().
};

// The device's buttons, as events. Each hardware port implements it and
// reads the buttons on its own schedule, so that the reading never waits on
// whatever the caller is busy with.
class Input {
 public:
  // Starts watching the buttons. Returns false if they cannot be read.
  [[nodiscard]] virtual bool Start() noexcept = 0;

  // Stores in `event` the oldest event not yet returned. Returns false if
  // no event is waiting.
  [[nodiscard]] virtual bool Next(InputEvent& event) noexcept = 0;

  // The application task can yield between steps if input has arrived.
  // A hint only. Never read hardware, dequeue, or dispatch from here.
  // Ports without an independently filled queue can leave this false.
  [[nodiscard]] virtual bool Pending() const noexcept { return false; }

  // Begins to report what touches the glass: a finger on the page, and a key
  // drawn on the glass. The application calls this once the screen shows
  // something to touch. Until then the port ignores the glass, because the
  // hand that starts or wakes the device often rests on it, and a finger
  // already down at this call stays ignored until it lifts. The keys on the
  // case count from Start().
  virtual void TakeTouches() noexcept {}

  // All zero from a port that keeps no count.
  [[nodiscard]] virtual InputStats Stats() noexcept { return {}; }

 protected:
  ~Input() = default;  // Never destroyed through the interface.
};

}  // namespace bn::core

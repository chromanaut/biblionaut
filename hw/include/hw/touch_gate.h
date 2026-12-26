#pragma once

#include <atomic>

// Keeps the application from the touches made while the device starts.
//
// A device wakes in the hand that holds it, and its input begins seconds
// before the panel shows a page. A finger on the glass in that time would
// turn a page that nobody has seen yet. So the gate starts closed, and the
// application opens it once the screen has shown something to touch
// (core::Input::TakeTouches()). A finger that is already down as the gate
// opens stays unseen until it lifts, as a button held through the start does
// (core::InputSampler).
//
// The task that follows the finger calls Takes(), while the application's
// task calls Open(), which writes only an atomic. The gate's tests do both at
// once under ThreadSanitizer (docs/checks.md).

namespace bn::hw {

class TouchGate {
 public:
  // From now on, takes a finger that lands. Any task may call this.
  void Open() noexcept { open_.store(true, std::memory_order_relaxed); }

  // Closes the gate for a new run of the application, as a restart does on a
  // device. Only for a port whose input stays in memory between runs, as the
  // desktop's does, and only while no other task uses the gate.
  void Close() noexcept {
    open_.store(false, std::memory_order_relaxed);
    taking_ = false;
    wasDown_ = false;
  }

  // Whether the port should act on what the panel shows now: `down` is whether
  // a finger is on the glass. Call it for every reading or event that says so
  // while the gate may still be closed, with a contact that flickers already
  // made steady (hw/touch_contact.h).
  [[nodiscard]] bool Takes(bool down) noexcept {
    // Whatever is on the glass now landed after the gate opened, if the last
    // call found nothing there.
    taking_ = taking_ || (!wasDown_ && open_.load(std::memory_order_relaxed));
    wasDown_ = down;
    return taking_;
  }

 private:
  std::atomic<bool> open_{false};
  // Only the task that calls Takes() reads and writes these.
  bool taking_ = false;
  bool wasDown_ = false;
};

}  // namespace bn::hw

#pragma once

#include <atomic>

// Hides touches from the application until the screen shows something to touch
// (docs/panel-and-buttons.md, Touches as the device starts). The gate starts
// closed, and Open() opens it when the application calls
// core::Input::TakeTouches(). A finger that is down at that moment stays hidden
// until it lifts.
//
// The task that reads the touch panel calls Takes(), and the application's task
// calls Open(), which writes only an atomic. thread_tests runs both at once
// (docs/checks.md).

namespace bn::hw {

class TouchGate {
 public:
  // Accepts every finger that lands after this call. Any task may call it.
  void Open() noexcept { open_.store(true, std::memory_order_relaxed); }

  // Closes the gate for a new run of the application, as a device's restart
  // does. Call it only in a port whose input outlasts a run, such as the
  // desktop's, and only while no other task uses the gate.
  void Close() noexcept {
    open_.store(false, std::memory_order_relaxed);
    taking_ = false;
    wasDown_ = false;
  }

  // Returns whether the port should act on a reading. `down` is whether a
  // finger is on the glass. If the contact can flicker, steady it first
  // (hw/touch_contact.h). Call this for every reading while the gate may be
  // closed.
  [[nodiscard]] bool Takes(bool down) noexcept {
    // If the previous reading had no finger, this finger landed after that
    // reading. So accept the finger if the gate is open.
    taking_ = taking_ || (!wasDown_ && open_.load(std::memory_order_relaxed));
    wasDown_ = down;
    return taking_;
  }

 private:
  std::atomic<bool> open_{false};
  // Only the task that calls Takes() uses these.
  bool taking_ = false;
  bool wasDown_ = false;
};

}  // namespace bn::hw

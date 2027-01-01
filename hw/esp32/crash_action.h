#pragma once

namespace bn::hw {

// Sets an action that the crash handler (esp32/crash.cpp) runs before it saves
// its report. A board uses it to switch off panel voltages that would stay on
// while the processor restarts (docs/panel-and-buttons.md, Crashes during a
// refresh). Each board sets one action at most, after it has detected itself.
//
// The action runs inside ESP-IDF's panic handler, on the core that crashed,
// with interrupts off. The other core may have stopped anywhere, even inside a
// driver. The action must therefore take no lock, allocate nothing, use no
// driver, read only atomics and constants, and end within a few tens of
// milliseconds. It runs once at most. If it faults, the handler continues with
// the report.
void SetCrashAction(void (*action)() noexcept) noexcept;

}  // namespace bn::hw

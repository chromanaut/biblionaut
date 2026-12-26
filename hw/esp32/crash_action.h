#pragma once

namespace bn::hw {

// Gives the crash handler (esp32/crash.cpp) something to do first when the
// firmware crashes, before it saves the report: a board whose panel's
// voltages outlast a restart of the processor takes them down here. A board
// gives one action, once it has detected itself.
//
// The action runs inside ESP-IDF's panic handler, on whichever core crashed,
// with interrupts off and the other core stopped anywhere, even inside a
// driver. So it takes no lock, allocates nothing, uses no driver, reads only
// atomics and constants, and ends within a few tens of milliseconds. It runs
// once at most: if it faults itself, the handler goes on to the report
// without it.
void SetCrashAction(void (*action)() noexcept) noexcept;

}  // namespace bn::hw

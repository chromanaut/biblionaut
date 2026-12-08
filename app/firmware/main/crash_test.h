#pragma once

#include "reader/app.h"

// The crash test: a firmware built to crash on purpose, for checking crash
// reports on a device. Select it when configuring the build,
//
//   tools/idf -DBN_CRASH_TEST=fault build flash     (or abort, oom, stack, hang)
//
// and it crashes in the named way ten seconds after starting. `hang` does
// not crash by itself: it keeps the loop from starting another turn, and the
// watchdog ends the firmware some seconds later. The firmware does not crash
// again on the start that follows a crash, so that the report can be read
// and the firmware cannot crash in a loop.
//
// In a normal build these functions do nothing and crash_test.cpp is not
// compiled, so the entry point calls them unconditionally.

namespace bn::firmware {

#ifdef BN_CRASH_TEST

// Logs to the console what this run is going to do. Call once, at start.
void AnnounceCrashTest() noexcept;

// Crashes once `app` has been running for ten seconds, if this run is meant
// to crash. Call from the main loop.
void RunCrashTest(const reader::App& app) noexcept;

#else

inline void AnnounceCrashTest() noexcept {}
inline void RunCrashTest(const reader::App& /*app*/) noexcept {}

#endif

}  // namespace bn::firmware

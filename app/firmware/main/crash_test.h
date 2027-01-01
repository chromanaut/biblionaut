#pragma once

#include "app/app.h"

// The crash test: a firmware that crashes on purpose, to check crash reports on a
// device (docs/diagnostics.md, Crash reports).
//
//   tools/idf -DBN_CRASH_TEST=fault build flash     (or abort, oom, stack, hang)
//
// The firmware crashes in the named way ten seconds after it starts. With `hang`,
// a turn of the loop never returns, and the watchdog stops the firmware. The run
// after a crash does not crash again, so a computer can read the report.
//
// A build without BN_CRASH_TEST does not compile crash_test.cpp, and these
// functions do nothing.

namespace bn::firmware {

#ifdef BN_CRASH_TEST

// Decides whether this run crashes, and logs the decision to the console. Call it
// once, at start.
void AnnounceCrashTest() noexcept;

// Crashes if this run is to crash and `app` has run for ten seconds. Call it in
// each turn of the loop.
void RunCrashTest(const reader::App& app) noexcept;

#else

inline void AnnounceCrashTest() noexcept {}
inline void RunCrashTest(const reader::App& /*app*/) noexcept {}

#endif

}  // namespace bn::firmware

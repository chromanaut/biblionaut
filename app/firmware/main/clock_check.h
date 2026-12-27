#pragma once

// The clock check: a firmware that lets a computer read and set the device's
// clock (core/wall_clock.h) over USB, to find out whether the clock runs,
// how exactly, and whether it keeps the time while the device is off.
//
//   tools/idf -DBN_CLOCK_CHECK=ON build flash    (back to normal: -DBN_CLOCK_CHECK=OFF)
//   python tools/clock-check.py PORT --set
//
// At start, before the application, it logs `BN-CLOCK ready` to the console
// and waits two seconds for a request, and two more after each. A request is
// one line, and so is the answer:
//
//   READ                       BN-CLOCK time 2026-12-24 13:45:10
//                              BN-CLOCK time not set
//   SET 2026-12-24 13:45:10    BN-CLOCK set ok
//   END                        BN-CLOCK done
//
// In place of a time, or of `ok`, comes the status's name
// (core::WallClockStatusName()). A request that is none of these gets
// `BN-CLOCK bad request`. After END, or when no request comes in time, the
// application starts as usual, with whatever else the build has. A device
// without a clock logs `BN-CLOCK none` and does not wait.
//
// In a normal build this does nothing and clock_check.cpp is not compiled,
// so the entry point calls it unconditionally.

namespace bn::firmware {

#ifdef BN_CLOCK_CHECK

void RunClockCheck() noexcept;

#else

inline void RunClockCheck() noexcept {}

#endif

}  // namespace bn::firmware

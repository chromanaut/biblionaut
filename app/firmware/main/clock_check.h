#pragma once

// The clock check: a firmware that lets a computer read and set the device's
// clock (core/wall_clock.h) over USB. Use it to find out whether the clock runs,
// how accurate it is, and whether it keeps the time while the device is off
// (docs/wall-clock.md, The clock check).
//
//   tools/idf -DBN_CLOCK_CHECK=ON build flash    (back to normal: -DBN_CLOCK_CHECK=OFF)
//   python tools/clock-check.py PORT --set
//
// At start, before the application, the check logs `BN-CLOCK ready` to the console
// and waits two seconds for a request. After each request, it waits two seconds
// for another. A request and its answer are one line each:
//
//   READ                       BN-CLOCK time 2026-12-24 13:45:10
//                              BN-CLOCK time not set
//   SET 2026-12-24 13:45:10    BN-CLOCK set ok
//   END                        BN-CLOCK done
//
// If a READ or a SET fails, the answer has the status's name instead of the time
// or `ok` (core::WallClockStatusName()). The answer to any other request is
// `BN-CLOCK bad request`. After END, or if no request comes in time, the
// application starts as usual. On a device without a clock, the check logs
// `BN-CLOCK none` and does not wait.
//
// A build without BN_CLOCK_CHECK does not compile clock_check.cpp, and
// RunClockCheck() does nothing.

namespace bn::firmware {

#ifdef BN_CLOCK_CHECK

void RunClockCheck() noexcept;

#else

inline void RunClockCheck() noexcept {}

#endif

}  // namespace bn::firmware

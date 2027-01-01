#pragma once

// The gray check: a firmware that shows a picture in the panel's four levels at
// start, for a person to inspect, and times the gray pass
// (hw::PlaneController::StartGrayRefresh(); docs/panel-and-buttons.md, Grays).
//
//   tools/idf -DBN_GRAY_CHECK=ON build flash    (back to normal: -DBN_GRAY_CHECK=OFF)
//
// The picture follows the panel's rows, so it appears turned a quarter on the X4.
// It has three parts: patches in black, dark gray, light gray, and white; a ramp
// from black to white, dithered to the four levels; and the same ramp dithered to
// black and white, for comparison.
//
// The check logs each stage to the console:
//
//   1. A half refresh shows the picture with every gray as black.
//   2. The gray pass adds the grays. The four patches must differ, and the
//      four-level ramp must look smoother than the other.
//   3. A half refresh shows large squares. No trace of the picture may remain.
//   4. Stages 1 and 2 run again, with the drive voltages on from the half refresh
//      to the gray pass, as when the firmware shows a page quickly. The result
//      must look like stage 2.
//
// The application then starts as usual, with a full refresh.
//
// A build without BN_GRAY_CHECK does not compile gray_check.cpp, and
// RunGrayCheck() does nothing.

namespace bn::firmware {

#ifdef BN_GRAY_CHECK

void RunGrayCheck() noexcept;

#else

inline void RunGrayCheck() noexcept {}

#endif

}  // namespace bn::firmware

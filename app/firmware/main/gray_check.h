#pragma once

// The gray check: a firmware that shows, at start, a picture in the
// panel's four levels through the gray pass (hw::PlaneController::
// StartGrayRefresh()), times it, and leaves each stage on the panel long
// enough to be looked at.
//
//   tools/idf -DBN_GRAY_CHECK=ON build flash    (back to normal: -DBN_GRAY_CHECK=OFF)
//
// The picture follows the panel's rows, so on the X4 it appears turned a
// quarter. One third of it holds four patches: black, dark gray, light gray
// and white. Another third holds a ramp from black to white, dithered to the
// four levels. The last third holds the same ramp dithered to black and
// white, for comparison. The check logs each stage to the console as the
// stage begins:
//
//   1. The picture in black and white, every gray black (a half refresh).
//   2. The gray pass over it: the four patches should be four levels, and
//      the upper ramp smoother than the lower. Held 30 seconds.
//   3. Another picture, large squares, in black and white (a half
//      refresh): no trace of the patches or the ramps should remain.
//   4. Stages 1 and 2 again, but with the drive voltages kept on from the
//      half refresh through the gray pass, as showing a page quickly would
//      keep them: the result should look the same as stage 2.
//   5. The application starts as usual, with a full refresh.
//
// The check also logs how long each write and refresh took. In a normal
// build this does nothing and gray_check.cpp is not compiled, so the entry
// point calls it unconditionally.

namespace bn::firmware {

#ifdef BN_GRAY_CHECK

void RunGrayCheck() noexcept;

#else

inline void RunGrayCheck() noexcept {}

#endif

}  // namespace bn::firmware

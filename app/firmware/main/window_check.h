#pragma once

// The window check: a firmware that checks at start that the panel's controller
// accepts windows narrower than whole rows, and times them
// (docs/panel-and-buttons.md, Windows of a plane).
//
//   tools/idf -DBN_WINDOW_CHECK=ON build flash    (back to normal: -DBN_WINDOW_CHECK=OFF)
//
// The firmware uses such windows for pictures. The X4's panel is turned a quarter,
// so eight rows of a picture are a window one byte wide and as tall as the panel.
// The firmware can write each such window as soon as it has the rows, without a
// buffer for the whole panel.
//
// Before the application starts, the check fills each plane with a pattern in
// these ways, and reads the plane back:
//
//   - in whole rows, for comparison;
//   - in windows one byte wide and as tall as the panel;
//   - in windows of eight rows, as wide as the panel;
//   - in a few windows of other sizes over a filled plane, which must change only
//     their own bytes.
//
// For each way, the check logs the time to the console. If the plane is wrong, the
// check also logs the number of wrong bytes and the first one.
//
// A build without BN_WINDOW_CHECK does not compile window_check.cpp, and
// RunWindowCheck() does nothing.

namespace bn::firmware {

#ifdef BN_WINDOW_CHECK

void RunWindowCheck() noexcept;

#else

inline void RunWindowCheck() noexcept {}

#endif

}  // namespace bn::firmware

#pragma once

#include <array>
#include <cstdint>

// The waveforms that drive the panel of the Eegoread A4 and A4 Lite. Its
// controller, a UC8279C, has no waveforms of its own: the driver sends one with
// each refresh, as a bank of five tables. One table is for the common electrode,
// and each of the other four is for the pixels with one combination of bits in
// the old and the new image (eegoreada4/display.cpp).
//
// A table is seven groups of seven bytes. The second to fifth bytes of a group
// are its four phases. A phase's top two bits are the voltage that drives the
// pixel, 00 none, 01 toward black and 10 toward white, and its other six bits
// are the number of frames it lasts. In every table below, the other three bytes
// of a group in use are 1, as the maker's are. A group that is all zeros does
// nothing.
//
// The tables of the half and the fast refresh are the maker's. FreeInk took
// them from the maker's firmware V1.0.3 (THIRD_PARTY.md), and a script extracted
// the values from its source. V1.1.7, as read from an A4 Lite, holds each of
// them byte for byte. The full refresh's tables add a group of this project's
// own to the maker's, and the gray pass's tables are this project's own. Each
// was chosen from photographs of an A4 Lite's panel.

namespace bn::hw::eegoreada4 {

using Table = std::array<std::uint8_t, 49>;

// The half refresh, of 62 frames, each about 12 ms. It drives every pixel for
// 24 frames away from its new value and then for 24 toward it. The maker's bank
// has two more tables, for the pixels that change, which drive them toward the
// new value only. Where a page of text was before, a black area drawn this way
// shows the text faintly, as the maker's own tables do not.
// For the common electrode.
inline constexpr Table kFlashCommon = {
    {0x01, 0x18, 0x04, 0x0E, 0x0A, 0x01, 0x01, 0x01, 0x0A, 0x00, 0x00, 0x00, 0x01, 0x01, 0x01}};
// The maker's table for old white, new white.
inline constexpr Table kFlashToWhite = {
    {0x01, 0x58, 0x04, 0x8E, 0x8A, 0x01, 0x01, 0x01, 0x0A, 0x00, 0x00, 0x00, 0x01, 0x01, 0x01}};
// The maker's table for old black, new black.
inline constexpr Table kFlashToBlack = {
    {0x01, 0x98, 0x04, 0x4E, 0x0A, 0x01, 0x01, 0x01, 0x4A, 0x00, 0x00, 0x00, 0x01, 0x01, 0x01}};

// The full refresh, of 118 frames: the half refresh's, after a group that drives
// the pixel the other way and back first, 24 frames each way. A black area drawn
// this way shows nothing of a page of text before it.
// For the common electrode.
inline constexpr Table kCleanCommon = {{0x01, 0x18, 0x04, 0x18, 0x04, 0x01, 0x01, 0x01, 0x18, 0x04, 0x0E,
                                        0x0A, 0x01, 0x01, 0x01, 0x0A, 0x00, 0x00, 0x00, 0x01, 0x01}};
// For a pixel that ends white.
inline constexpr Table kCleanToWhite = {{0x01, 0x58, 0x04, 0x98, 0x04, 0x01, 0x01, 0x01, 0x58, 0x04, 0x8E,
                                         0x8A, 0x01, 0x01, 0x01, 0x0A, 0x00, 0x00, 0x00, 0x01, 0x01}};
// For a pixel that ends black.
inline constexpr Table kCleanToBlack = {{0x01, 0x98, 0x04, 0x58, 0x04, 0x01, 0x01, 0x01, 0x98, 0x04, 0x4E,
                                         0x0A, 0x01, 0x01, 0x01, 0x4A, 0x00, 0x00, 0x00, 0x01, 0x01}};

// The fast refresh, of 38 frames. It drives a pixel that changes for 36 of them
// toward its new value, drives a pixel that stays black toward black again, and
// leaves a pixel that stays white alone.
// For the common electrode. The maker's table lasts 50 frames, and for the last
// 14 of them nothing is driven. On an A4 Lite, blacks and whites drawn with 38
// frames looked the same as those drawn with 50.
inline constexpr Table kFastCommon = {{0x01, 0x26, 0x00, 0x00, 0x00, 0x01, 0x01}};
// For old white, new white.
inline constexpr Table kFastHold = {{0x01, 0x24, 0x00, 0x00, 0x00, 0x01, 0x01}};
// For old black, new white.
inline constexpr Table kFastToWhite = {{0x01, 0xA4, 0x00, 0x00, 0x00, 0x01, 0x01}};
// For new black, whatever the old image holds: the maker has two equal tables.
inline constexpr Table kFastToBlack = {{0x01, 0x64, 0x00, 0x00, 0x00, 0x01, 0x01}};

// The gray pass, of 25 frames. It drives a black pixel toward white for 12
// frames, lets it rest, and drives it back toward black for one or two. Grays
// drawn this way are smoother than those lightened from black, and show nothing
// of the page before. Each is the closest of twelve variants to a third and two
// thirds of the way from black to white, as dithered patches beside them showed
// those levels: the dark gray measured 0.32 to 0.39, and the light gray 0.68.
// For the common electrode, and for a pixel that the pass leaves alone.
inline constexpr Table kGrayCommon = {{0x01, 0x19, 0x00, 0x00, 0x00, 0x01, 0x01}};
// For a dark gray: 12 frames toward white, 4 at rest, and 2 toward black.
inline constexpr Table kGrayDark = {{0x01, 0x8C, 0x04, 0x42, 0x07, 0x01, 0x01}};
// For a light gray: 12 frames toward white, 10 at rest, and 1 toward black.
inline constexpr Table kGrayLight = {{0x01, 0x8C, 0x0A, 0x41, 0x02, 0x01, 0x01}};

}  // namespace bn::hw::eegoreada4

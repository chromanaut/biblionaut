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
// The half and fast refreshes started with the maker's tables, extracted
// from FreeInk (THIRD_PARTY.md). The full refresh adds a group to the half
// refresh. The fast refresh shortens the drive and the trailing rest. The
// gray pass's tables are this project's own.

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

// Fast refresh. Drive changed pixels toward the new color for 16 frames,
// reinforce black and leave white alone. Rest for the last two frames.
inline constexpr std::uint8_t kFastDrive = 16;
inline constexpr std::uint8_t kFastFrames = kFastDrive + 2;
static_assert(kFastDrive > 0 && kFastFrames <= 0x3F);
inline constexpr Table kFastCommon = {{0x01, kFastFrames, 0x00, 0x00, 0x00, 0x01, 0x01}};
inline constexpr Table kFastHold = {{0x01, kFastDrive, 0x00, 0x00, 0x00, 0x01, 0x01}};
inline constexpr Table kFastToWhite = {{0x01, 0x80U | kFastDrive, 0x00, 0x00, 0x00, 0x01, 0x01}};
inline constexpr Table kFastToBlack = {{0x01, 0x40U | kFastDrive, 0x00, 0x00, 0x00, 0x01, 0x01}};

// Gray pass. Both grays start black and move toward white from the first frame,
// dark gray for fewer frames than light gray. The pass leaves black and white
// alone, and ends with light gray's last frame.
//
// The counts come from photographs of an A4 and an A4 Lite, whose patches were
// each drawn as a page turn draws them (docs/eegoreada4.md, The grays). They
// hold for a pass that begins as soon as its planes are written: one that begins
// a second or two after the black was drawn makes lighter grays. A faster frame
// rate would set a gray more finely, but draws lines along the panel's rows.
inline constexpr std::uint8_t kDarkFrames = 3;
inline constexpr std::uint8_t kLightFrames = 6;
static_assert(kDarkFrames > 0 && kDarkFrames < kLightFrames && kLightFrames <= 0x3F);
inline constexpr Table kGrayCommon = {{0x01, kLightFrames, 0x00, 0x00, 0x00, 0x01, 0x01}};
inline constexpr Table kGrayDark = {{0x01, 0x80U | kDarkFrames, kLightFrames - kDarkFrames, 0x00, 0x00, 0x01, 0x01}};
inline constexpr Table kGrayLight = {{0x01, 0x80U | kLightFrames, 0x00, 0x00, 0x00, 0x01, 0x01}};

}  // namespace bn::hw::eegoreada4

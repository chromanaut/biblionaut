#pragma once

#include <array>
#include <cstdint>

// The waveforms for the panel of the Eegoread A4 and A4 Lite. The controller, a
// UC8279C, stores none, so the driver sends one before each refresh
// (eegoreada4/display.cpp). A waveform is a bank of five tables: one for the
// common electrode, and one for each combination of a pixel's bits in the old
// and the new image.
//
// A table is seven groups of seven bytes. Bytes 2 to 5 of a group are its four
// phases. The top two bits of a phase are the voltage that drives the pixel: 00
// none, 01 toward black, and 10 toward white. The other six bits are the number
// of frames. In every table below, the other three bytes of a group in use are
// 1, as in the maker's tables. A group of zeros does nothing.
//
// The half refresh's tables are the maker's, from FreeInk (THIRD_PARTY.md). The
// full refresh adds a group to them. The fast refresh is the maker's with a
// shorter drive and a shorter rest. The gray pass's tables are this project's.

namespace bn::hw::eegoreada4 {

using Table = std::array<std::uint8_t, 49>;

// The half refresh: 62 frames of about 12 ms. It drives every pixel for 24
// frames away from its new color, and then for 24 frames toward it. The maker's
// bank has two more tables, which drive a changed pixel only toward its new
// color. Unlike the maker's bank, this one leaves faint text from the previous
// page in a large black area.
// For the common electrode.
inline constexpr Table kFlashCommon = {
    {0x01, 0x18, 0x04, 0x0E, 0x0A, 0x01, 0x01, 0x01, 0x0A, 0x00, 0x00, 0x00, 0x01, 0x01, 0x01}};
// The maker's table for old white, new white.
inline constexpr Table kFlashToWhite = {
    {0x01, 0x58, 0x04, 0x8E, 0x8A, 0x01, 0x01, 0x01, 0x0A, 0x00, 0x00, 0x00, 0x01, 0x01, 0x01}};
// The maker's table for old black, new black.
inline constexpr Table kFlashToBlack = {
    {0x01, 0x98, 0x04, 0x4E, 0x0A, 0x01, 0x01, 0x01, 0x4A, 0x00, 0x00, 0x00, 0x01, 0x01, 0x01}};

// The full refresh: 118 frames. The first group drives every pixel to the other
// color and back, for 24 frames each way. The half refresh's groups follow.
// A full refresh leaves no text from the previous page in a black area.
// For the common electrode.
inline constexpr Table kCleanCommon = {{0x01, 0x18, 0x04, 0x18, 0x04, 0x01, 0x01, 0x01, 0x18, 0x04, 0x0E,
                                        0x0A, 0x01, 0x01, 0x01, 0x0A, 0x00, 0x00, 0x00, 0x01, 0x01}};
// For a pixel that ends white.
inline constexpr Table kCleanToWhite = {{0x01, 0x58, 0x04, 0x98, 0x04, 0x01, 0x01, 0x01, 0x58, 0x04, 0x8E,
                                         0x8A, 0x01, 0x01, 0x01, 0x0A, 0x00, 0x00, 0x00, 0x01, 0x01}};
// For a pixel that ends black.
inline constexpr Table kCleanToBlack = {{0x01, 0x98, 0x04, 0x58, 0x04, 0x01, 0x01, 0x01, 0x98, 0x04, 0x4E,
                                         0x0A, 0x01, 0x01, 0x01, 0x4A, 0x00, 0x00, 0x00, 0x01, 0x01}};

// The fast refresh. It drives changed pixels toward their new color, and pixels
// that stay black toward black. It does not drive pixels that stay white. The
// last two frames are a rest.
inline constexpr std::uint8_t kFastDrive = 16;
inline constexpr std::uint8_t kFastFrames = kFastDrive + 2;
static_assert(kFastDrive > 0 && kFastFrames <= 0x3F);
inline constexpr Table kFastCommon = {{0x01, kFastFrames, 0x00, 0x00, 0x00, 0x01, 0x01}};
inline constexpr Table kFastHold = {{0x01, kFastDrive, 0x00, 0x00, 0x00, 0x01, 0x01}};
inline constexpr Table kFastToWhite = {{0x01, 0x80U | kFastDrive, 0x00, 0x00, 0x00, 0x01, 0x01}};
inline constexpr Table kFastToBlack = {{0x01, 0x40U | kFastDrive, 0x00, 0x00, 0x00, 0x01, 0x01}};

// The gray pass. Both grays start as black, and the pass drives them toward
// white from the first frame, dark gray for fewer frames than light gray. It
// does not drive black and white pixels.
//
// The counts come from photographs of both models (docs/eegoreada4.md, The
// grays). They are correct only if the pass begins as soon as its planes are
// written. A second or two later, the same counts make lighter grays.
inline constexpr std::uint8_t kDarkFrames = 3;
inline constexpr std::uint8_t kLightFrames = 6;
static_assert(kDarkFrames > 0 && kDarkFrames < kLightFrames && kLightFrames <= 0x3F);
inline constexpr Table kGrayCommon = {{0x01, kLightFrames, 0x00, 0x00, 0x00, 0x01, 0x01}};
inline constexpr Table kGrayDark = {{0x01, 0x80U | kDarkFrames, kLightFrames - kDarkFrames, 0x00, 0x00, 0x01, 0x01}};
inline constexpr Table kGrayLight = {{0x01, 0x80U | kLightFrames, 0x00, 0x00, 0x00, 0x01, 0x01}};

}  // namespace bn::hw::eegoreada4

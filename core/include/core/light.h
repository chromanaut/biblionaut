#pragma once

#include <cstdint>

// The device's front light, and the curve from a slider's position to the
// light's current.
//
// A port sets its light in thousandths of the light's full current. A screen
// uses a position from 0 to kLightMost, and LightAt() maps it to thousandths by
// its square: position 10 gives 10 thousandths (1%), and position 50 gives 250
// (25%). The eye distinguishes more levels when the light is dim, so the curve
// gives the dim end more of the slider. Every screen uses this curve.
//
// A light with two colors, warm and cool, also has a warmth, from 0 (coolest)
// to kWarmthMost (warmest), which sets how the port mixes them.

namespace bn::core {

// The highest position of a slider.
inline constexpr std::uint8_t kLightMost = 100;
// The full current, in thousandths.
inline constexpr std::uint16_t kLightWhole = 1000;
// The level at which Toggle() turns the light on until the reader sets one: 2%
// of the full current.
inline constexpr std::uint16_t kFirstLightLevel = 20;
// The warmest mix of a light with two colors.
inline constexpr std::uint8_t kWarmthMost = 100;

// Returns the light at `position` on the curve, in thousandths of its full
// current: 0 at 0, and kLightWhole at kLightMost and above. It is at least 1 at
// any position above 0, so that only position 0 turns the light off.
std::uint16_t LightAt(std::uint8_t position) noexcept;

// Returns the position whose light (LightAt()) is nearest to `thousandths`, or
// the lowest such position if several are equally near.
std::uint8_t LightPosition(std::uint16_t thousandths) noexcept;

// The front light. The port serializes the changes, so that a slider and a
// toggle on different tasks agree on the last level above 0.
class Light {
 public:
  // Returns the light's level, in thousandths of its full current. 0 is off.
  // Another task may change the level at any time.
  [[nodiscard]] virtual std::uint16_t Level() noexcept = 0;

  // Sets the light to `thousandths` of its full current, at most kLightWhole. 0
  // turns it off.
  virtual void Set(std::uint16_t thousandths) noexcept = 0;

  // Turns the light off, or on at its last level above 0 (kFirstLightLevel at
  // first). Returns the new level. Does not change the warmth.
  virtual std::uint16_t Toggle() noexcept = 0;

  // Sets the level at which Toggle() turns the light on, at most kLightWhole,
  // without changing the light. Ignores 0. A screen calls this if the reader
  // left the light off, so that the light later returns to its saved level.
  virtual void SetToggleLevel(std::uint16_t thousandths) noexcept = 0;

  // Returns whether the light has two colors, which SetWarmth() mixes.
  [[nodiscard]] virtual bool HasWarmth() noexcept = 0;

  // Returns the light's warmth, from 0 (coolest) to kWarmthMost (warmest), or 0
  // for a light with one color.
  [[nodiscard]] virtual std::uint8_t Warmth() noexcept = 0;

  // Sets the light's warmth, at most kWarmthMost, without changing its level. A
  // light with one color ignores this.
  virtual void SetWarmth(std::uint8_t warmth) noexcept = 0;

 protected:
  ~Light() = default;  // Never destroyed through the interface.
};

}  // namespace bn::core

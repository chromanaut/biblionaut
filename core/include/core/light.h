#pragma once

#include <cstdint>

// The device's front light, and the curve from a slider's position to the
// light's current.
//
// A port sets its light in thousandths of the light's full current. A screen
// sets it by a position from 0 to kLightMost, which LightAt() maps to
// thousandths by the square of the position: position 10 gives 10
// thousandths (1%), and position 50 gives 250 (25%). The eye tells more
// levels apart where the light is dim, so the dim end takes up more of a
// slider. The curve belongs to the light, so every screen that sets the
// light sets it the same way.
//
// A light of two colors, warm and cool, also has a warmth, from 0 (coolest)
// to kWarmthMost (warmest), which sets how the port mixes the two. A light
// of one color has none.

namespace bn::core {

// The most a light's position can be.
inline constexpr std::uint8_t kLightMost = 100;
// The thousandths of a light's full current.
inline constexpr std::uint16_t kLightWhole = 1000;
// The first toggle from off uses 2% of full current until the reader sets
// a nonzero level.
inline constexpr std::uint16_t kFirstLightLevel = 20;
// The warmest mix a light supports.
inline constexpr std::uint8_t kWarmthMost = 100;

// The thousandths of the light's full current at `position`, on the curve
// above: 0 at 0, kLightWhole at kLightMost or beyond, and at least 1 at any
// position above 0, so that a position above 0 never leaves the light off.
std::uint16_t LightAt(std::uint8_t position) noexcept;

// The position whose light (LightAt()) is nearest `thousandths`, the lowest
// such position where several are equally near.
std::uint8_t LightPosition(std::uint16_t thousandths) noexcept;

// A port serializes changes to the front light so a toggle and a slider
// adjustment always agree on the last nonzero level.
class Light {
 public:
  // The light's level, in thousandths of its full current; 0 is off. Another
  // task may have changed it since the last call.
  [[nodiscard]] virtual std::uint16_t Level() noexcept = 0;

  // Sets the light to `thousandths` of its full current, at most
  // kLightWhole; 0 is off.
  virtual void Set(std::uint16_t thousandths) noexcept = 0;

  // Turns the light off or restores its last nonzero level (initially
  // kFirstLightLevel). Returns the resulting level. Leaves warmth alone.
  virtual std::uint16_t Toggle() noexcept = 0;

  // Sets the level that Toggle() turns the light on at, at most kLightWhole,
  // and leaves the light as it is. Ignores 0. A screen calls this where the
  // reader left the light switched off, so that it comes on again at the
  // level it had.
  virtual void SetToggleLevel(std::uint16_t thousandths) noexcept = 0;

  // Whether the light has two colors, whose mix SetWarmth() sets.
  [[nodiscard]] virtual bool HasWarmth() noexcept = 0;

  // The light's warmth, from 0 (coolest) to kWarmthMost (warmest); 0 for a
  // light of one color.
  [[nodiscard]] virtual std::uint8_t Warmth() noexcept = 0;

  // Sets the light's warmth, at most kWarmthMost, at the level the light is
  // at. A light of one color ignores it.
  virtual void SetWarmth(std::uint8_t warmth) noexcept = 0;

 protected:
  ~Light() = default;  // Never destroyed through the interface.
};

}  // namespace bn::core

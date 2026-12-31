#pragma once

#include <cstdint>
#include <span>
#include <string_view>

#include "draw/font.h"
#include "layout/file_capital.h"

namespace bn::layout {

// The reader owns the font bytes, work area and page pictures. The
// typesetter sees only whole-pixel advances and baseline-relative ink.
struct ShapedGlyph {
  draw::Glyph glyph;
  std::int32_t x = 0;
  std::int32_t y = 0;
  std::uint16_t cluster = 0;
  std::int32_t advance = 0;  // Rounded cumulative advance through this glyph.
};

struct ShapedWord {
  std::uint16_t pixels = 0;
  std::span<const ShapedGlyph> ink;
  bool ready = false;
};

class BookShaper {
 public:
  // An empty path cancels an open and releases all file and scratch
  // storage. StepOpen returns true while more work remains.
  virtual void OpenBook(std::string_view path) noexcept = 0;
  virtual bool Opening() const noexcept = 0;
  virtual bool StepOpen() noexcept = 0;
  // External faces are specific to the current book. The optional
  // built-in script faces are also available in the library.
  virtual bool Active() const noexcept = 0;
  virtual std::uint32_t ScriptChecksum() const noexcept = 0;
  bool Available() const noexcept { return Active() || ScriptChecksum() != 0; }
  // Use the same file for both passes, even if other faces are opened meanwhile.
  virtual bool CapitalWork(CapitalJob& job, std::uint32_t family) noexcept = 0;
  // A zero selection can still use script fallback. The shaper decides
  // how to identify a named face that only applies to these scripts.
  virtual std::uint32_t Select(std::uint32_t key, bool body) const noexcept = 0;
  // A declined word uses the ordinary face and its fallback. The returned
  // ink descriptors are borrowed until the next request. The picture bytes
  // themselves must survive until the panel releases the page.
  virtual ShapedWord Shape(std::string_view text, std::uint32_t family, draw::FaceId face, std::uint16_t pixels,
                           bool draw) noexcept = 0;

  // Buffer only ordinary text lines, never pictures. Emit words in visual
  // order with the bytes inside each word still in logical order.
  struct Fragment {
    std::string_view text;
    std::uint16_t style;
    std::uint8_t marks;
  };
  // Visual order for a screen label. Empty means use the normal UI
  // face throughout. Only fragments with nonzero style need shaping.
  virtual std::span<const Fragment> InterfaceLine(std::string_view text) noexcept = 0;
  virtual void BeginLine(bool rightToLeft) noexcept = 0;
  virtual bool Append(Fragment fragment) noexcept = 0;
  virtual std::span<const Fragment> FinishLine(bool reorder) noexcept = 0;

 protected:
  ~BookShaper() = default;
};
}  // namespace bn::layout

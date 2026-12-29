#pragma once

#include <cstdint>
#include <string>

#include "core/fixed_text.h"

namespace bn::reader {

// A reference in the lines that reached the panel. The chapter reader's
// buffer will have been reused by the time the reader opens the menu.
struct Footnote {
  std::uint16_t chapter = 0;
  std::string id;
  core::FixedText<32> marker;

  std::string Title() const { return marker.Empty() ? "Footnote" : "Footnote " + std::string(marker.View()); }
};

}  // namespace bn::reader

#pragma once

#include <cstdint>
#include <string>
#include <string_view>

#include "core/fixed_text.h"

namespace bn::reader {

// A reference in the lines that reached the panel. The chapter reader's
// buffer will have been reused by the time the reader opens the menu.
struct Footnote {
  std::uint16_t chapter = 0;
  std::string id;
  core::FixedText<32> marker;

  // Some books raise both ends of the link and name the return target.
  static bool Backlink(std::string_view id) noexcept {
    return id.ends_with("-backlink") || id.starts_with("footnote_reference_") ||
           id.starts_with("footnote-reference_") || id.starts_with("endnote_reference_");
  }

  std::string Title() const { return marker.Empty() ? "Footnote" : "Footnote " + std::string(marker.View()); }
};

}  // namespace bn::reader

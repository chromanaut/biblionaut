#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

#include "core/fixed_text.h"

namespace bn::reader {

// A reference in the lines that reached the panel. The chapter reader's
// buffer will have been reused by the time the reader opens the menu.
struct Footnote {
  std::uint16_t chapter = 0;
  bool startsNote = false;
  bool inferred = false;
  std::string id;
  core::FixedText<32> marker;

  // Some books raise both ends of the link and name the return target.
  static bool Backlink(std::string_view id) noexcept {
    return id.ends_with("-backlink") || id.starts_with("footnote_reference_") ||
           id.starts_with("footnote-reference_") || id.starts_with("endnote_reference_");
  }

  // Some editions mark both directions as noteref. The return link
  // repeats the opening marker, sometimes padded with nonbreaking spaces.
  bool ReturnsTo(std::size_t source, const Footnote& current) const noexcept {
    if (!startsNote || chapter != source || chapter == current.chapter || current.marker.Empty()) {
      return false;
    }
    constexpr std::string_view kPadding = "\u00a0";
    auto label = marker.View();
    while (label.starts_with(kPadding)) {
      label.remove_prefix(kPadding.size());
    }
    return label == current.marker.View();
  }

  std::string Title() const { return marker.Empty() ? "Footnote" : "Footnote " + std::string(marker.View()); }
};

}  // namespace bn::reader

#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

#include "core/fixed_text.h"

namespace bn::reader {

// A reference to a footnote, from the page or the note that the panel shows
// (docs/footnotes.md). It has copies of its texts, because the segment reader
// reuses its buffer before the reader opens the menu.
struct Footnote {
  std::uint16_t chapter = 0;  // The chapter of the note.
  bool startsNote = false;    // Whether the link is at the start of a marked note, and so may lead back.
  bool inferred = false;      // Whether the importer inferred that the link leads to a note.
  std::string id;             // The id of the note in `chapter`.
  core::FixedText<32> marker;

  // Returns whether `id` has a form that books give to the reference that opens
  // a note. Some books print the link back to it as a superscript, which makes
  // that link look like a reference.
  static bool Backlink(std::string_view id) noexcept {
    return id.ends_with("-backlink") || id.starts_with("footnote_reference_") ||
           id.starts_with("footnote-reference_") || id.starts_with("endnote_reference_");
  }

  // Returns whether this link leads from `current`, an open note, back to
  // chapter `source`, from which the reader opened the note. Some books mark
  // the link back as a reference too. The link repeats the marker of the note,
  // sometimes after no-break spaces.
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

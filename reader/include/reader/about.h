#pragma once

#include <cstddef>
#include <span>
#include <string_view>

#include "draw/font.h"
#include "ui/menu.h"

// The menu's read-only About list: the version and the commit (reader/version.h),
// the device, its serial number and its fonts, then credits for other projects,
// under two headings: those that Biblionaut includes, and those that we learned
// from. A screen with this list in its menu forwards each question about it
// (ui::MenuSource).

namespace bn::reader {

// A project whose code or tables ship in a firmware, or that taught us a method or
// a value.
struct Acknowledgement {
  // Part of the heading of its entry in THIRD_PARTY.md. A test compares the two.
  std::string_view name;
  std::string_view use;  // Its purpose here, or what we learned from it.
  // Empty for a project that we only learned from: naming a license would imply
  // that the firmware contains its code.
  std::string_view license;
  std::string_view holder;  // The copyright holder or the authors.
};

// The licensed projects in THIRD_PARTY.md that ship in a firmware, included ones
// first. The list leaves out the fonts, because the firmware cannot identify the
// fonts in its image.
std::span<const Acknowledgement> Acknowledgements() noexcept;

// What the list shows about the device. An empty value, or a fonts image that is
// null or not open, has no row. The strings and the image must outlive the menu.
struct AboutDevice {
  std::string_view name;          // Services::deviceName
  std::string_view serialNumber;  // Services::serialNumber
  const draw::FontImage* fonts = nullptr;
};

std::size_t AboutCount(const AboutDevice& device) noexcept;
ui::MenuItem AboutItemAt(const AboutDevice& device, std::size_t index) noexcept;
ui::MenuText AboutTextAt(const AboutDevice& device, std::size_t index);
ui::MenuHeading AboutHeadingAt(const AboutDevice& device, std::size_t index);

}  // namespace bn::reader

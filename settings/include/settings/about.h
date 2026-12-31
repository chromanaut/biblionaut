#pragma once

#include <array>
#include <cstddef>
#include <optional>
#include <span>
#include <string_view>

#include "draw/font.h"
#include "layout/reading_choices.h"
#include "settings/license_texts.h"
#include "ui/menu.h"

// The menu's About list: the version and the commit (settings/version.h), the
// device, its serial number and its fonts, then credits for other projects,
// under two headings: those that Biblionaut includes, and those that we learned
// from. A screen with this list in its menu forwards each question about it
// (ui::MenuSource). Its rows are plain text. A screen that also shows the
// license text of an included project (AboutLicense) makes that project's row
// open it (settings/license_page.h).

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
  // The two members below have an initializer that they do not need: without
  // one, GCC warns about each credit that leaves the member out.
  // NOLINTBEGIN(readability-redundant-member-init)
  // The names of its license texts (settings/license_texts.h), separated by spaces,
  // in the order that its page shows them. Empty for a project that we only
  // learned from. A test compares them with the table of
  // tools/firmware-notices.py.
  std::string_view texts = {};
  // What its page says after the texts, where they are only part of the
  // project's terms.
  std::string_view after = {};
  // NOLINTEND(readability-redundant-member-init)
};

// The license text of a credit, as the paragraphs of its page: each of its texts,
// with an empty paragraph between two of them, and then what the credit says
// after them. Reading it allocates nothing.
class AboutLicense final {
 public:
  // The most texts of one credit.
  static constexpr std::size_t kMostTexts = 3;

  // A text with no paragraphs.
  AboutLicense() noexcept = default;
  // The text of `work`, which is one of Acknowledgements().
  explicit AboutLicense(const Acknowledgement& work) noexcept;

  std::string_view Title() const noexcept { return title_; }
  std::size_t Paragraphs() const noexcept;
  // The paragraph at `index`, or an empty one past the last.
  std::string_view ParagraphAt(std::size_t index) const noexcept;

 private:
  std::string_view title_;
  std::array<LicenseText, kMostTexts> texts_{};
  std::size_t count_ = 0;
  std::string_view after_;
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
  layout::BodyRange bodySizes = {};  // Empty when the raster image supplies the reading sizes.
};

std::size_t AboutCount(const AboutDevice& device) noexcept;
// The credit that the row at `index` shows and that has a license text, as its
// place in Acknowledgements(); or none, for any other row.
std::optional<std::size_t> AboutLicenseAt(const AboutDevice& device, std::size_t index) noexcept;
ui::MenuItem AboutItemAt(const AboutDevice& device, std::size_t index) noexcept;
ui::MenuText AboutTextAt(const AboutDevice& device, std::size_t index);
ui::MenuHeading AboutHeadingAt(const AboutDevice& device, std::size_t index);

}  // namespace bn::reader

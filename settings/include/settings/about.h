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

// The About list of the library's settings (docs/about.md): the version and the
// commit (settings/version.h), the device, its serial number, and its fonts, and
// then credits for other projects. One heading is for the projects whose code or
// tables Biblionaut includes, and another for the projects from which it uses
// only a method or a value.
//
// A screen with this list in its menu forwards each ui::MenuSource call about
// it to the functions below. All rows are plain text. LicensePage
// (settings/license_page.h) adds the license texts that a row can open.

namespace bn::reader {

// A project whose code or tables ship in a firmware, or from which Biblionaut
// uses a method or a value.
struct Acknowledgement {
  // Part of the heading of its entry in THIRD_PARTY.md. A test compares the
  // two.
  std::string_view name;
  std::string_view use;  // Its purpose in Biblionaut.
  // Empty if a firmware contains none of the project's code or tables, because a
  // license would imply that it does.
  std::string_view license;
  std::string_view holder;  // The copyright holder or the authors.
  // The next two members have a redundant initializer. Without it, GCC warns
  // about each credit that omits the member.
  // NOLINTBEGIN(readability-redundant-member-init)
  // The names of its license texts (settings/license_texts.h), separated by
  // spaces, in the order that its page shows them. Empty if `license` is empty. A
  // test compares them with the table of tools/firmware-notices.py.
  std::string_view texts = {};
  // A paragraph for its page after the texts, if they are only a part of the
  // project's terms.
  std::string_view after = {};
  // NOLINTEND(readability-redundant-member-init)
};

// The license text of a credit, as the paragraphs of its page: its texts and
// then its `after`, with an empty paragraph between two parts. Nothing here
// allocates memory.
class AboutLicense final {
 public:
  // The most texts that a credit can have.
  static constexpr std::size_t kMostTexts = 3;

  // Creates a text with no paragraphs.
  AboutLicense() noexcept = default;
  // Creates the text of `work`, which must be one of Acknowledgements().
  explicit AboutLicense(const Acknowledgement& work) noexcept;

  std::string_view Title() const noexcept { return title_; }
  std::size_t Paragraphs() const noexcept;
  // Returns an empty paragraph if `index` is past the last.
  std::string_view ParagraphAt(std::size_t index) const noexcept;

 private:
  std::string_view title_;
  std::array<LicenseText, kMostTexts> texts_{};
  std::size_t count_ = 0;
  std::string_view after_;
};

// Returns the licensed projects in THIRD_PARTY.md that ship in a firmware, and
// then the projects from which Biblionaut uses only a method or a value. The list
// omits the fonts, because the firmware cannot identify those in its image.
std::span<const Acknowledgement> Acknowledgements() noexcept;

// The facts about the device in the list. An empty value, or a fonts image that
// is null or not open, has no row. The strings and the image must outlive the
// menu.
struct AboutDevice {
  std::string_view name;          // Services::deviceName
  std::string_view serialNumber;  // Services::serialNumber
  const draw::FontImage* fonts = nullptr;
  layout::BodyRange bodySizes = {};  // Empty when the raster image supplies the reading sizes.
};

std::size_t AboutCount(const AboutDevice& device) noexcept;
// Returns the position in Acknowledgements() of the credit in row `index`, or
// none if the row has no credit, or a credit without a license text.
std::optional<std::size_t> AboutLicenseAt(const AboutDevice& device, std::size_t index) noexcept;
ui::MenuItem AboutItemAt(const AboutDevice& device, std::size_t index) noexcept;
ui::MenuText AboutTextAt(const AboutDevice& device, std::size_t index);
ui::MenuHeading AboutHeadingAt(const AboutDevice& device, std::size_t index);

}  // namespace bn::reader

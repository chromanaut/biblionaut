#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

// The license texts that the About list shows (settings/about.h). The build
// compiles them from third_party/licenses/about, which has a file for each
// text, such as apache-2.0.txt, with one paragraph on each line.
// tools/firmware-notices.py writes these files.
//
// A text is a list of paragraphs. A paragraph has no line break, and an empty
// paragraph is an empty line between two parts of the text. The build stores
// each different paragraph once, because several texts are the MIT License.
//
// The texts are constants in flash, and nothing here allocates memory.

namespace bn::reader {

class LicenseText final {
 public:
  // Creates a text with no paragraphs.
  LicenseText() noexcept = default;

  // Returns the text with this name, or a text with no paragraphs if the build
  // does not have it.
  static LicenseText Named(std::string_view name) noexcept;

  // Return the number of texts in the build, and their names in alphabetical
  // order.
  static std::size_t Count() noexcept;
  static std::string_view NameAt(std::size_t index) noexcept;

  std::size_t Paragraphs() const noexcept { return numbers_.size(); }
  // Returns an empty paragraph if `index` is past the last.
  std::string_view ParagraphAt(std::size_t index) const noexcept;

 private:
  explicit LicenseText(std::span<const std::uint16_t> numbers) noexcept : numbers_(numbers) {}

  // The text's paragraphs, as indexes into the table of all paragraphs.
  std::span<const std::uint16_t> numbers_;
};

}  // namespace bn::reader

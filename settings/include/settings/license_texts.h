#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

// The license texts that the About list shows (settings/about.h). The build
// compiles them in from third_party/licenses/about, where each text is a file
// named after it, such as apache-2.0.txt, in the form that a device shows:
// one paragraph to a line (tools/firmware-notices.py writes them).
//
// A text is a row of paragraphs. A paragraph has no line break, and an empty
// one stands for an empty line between two parts of the text. Texts that share
// a paragraph, as the copies of the MIT License do, share its bytes.
//
// The texts are constants in flash. Reading one allocates nothing.

namespace bn::reader {

class LicenseText final {
 public:
  // A text with no paragraphs.
  LicenseText() noexcept = default;

  // The text named `name`, or a text with no paragraphs if the build has none
  // of that name.
  static LicenseText Named(std::string_view name) noexcept;

  // The names of every text that the build has, in alphabetical order.
  static std::size_t Count() noexcept;
  static std::string_view NameAt(std::size_t index) noexcept;

  std::size_t Paragraphs() const noexcept { return numbers_.size(); }
  // The paragraph at `index`, or an empty one past the last.
  std::string_view ParagraphAt(std::size_t index) const noexcept;

 private:
  explicit LicenseText(std::span<const std::uint16_t> numbers) noexcept : numbers_(numbers) {}

  // Each paragraph's number among the paragraphs that the build has.
  std::span<const std::uint16_t> numbers_;
};

}  // namespace bn::reader

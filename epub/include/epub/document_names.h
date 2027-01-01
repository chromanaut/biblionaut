#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "epub/css.h"
#include "epub/xml.h"

namespace bn::epub {

// Records the names of the elements, ids, and classes in a document. Pass it to
// the XmlParser that reads the document. MayMatch() then returns whether a
// selector could match anything in the document. DocumentSheets uses it to
// leave out rules that the document cannot use, if the rules table has too
// little room for all of them (docs/document-sheets.md).
//
// It stores the names in a Bloom filter, which needs the same memory for any
// document. It never misses a name that the document has, but it can report a
// name that the document does not have. The table then keeps a rule that
// matches nothing.
//
// Used by one task.
class DocumentNames final : public XmlHandler {
 public:
  static constexpr std::size_t kBytes = 8192;

  // `memory` must have kBytes, and must stay valid and unchanged from Clear() to
  // the last MayMatch(). With less memory, MayMatch() returns true for every
  // selector.
  explicit DocumentNames(std::span<std::uint8_t> memory) noexcept;

  // Forgets every name. Call this before the parser reads a document.
  void Clear() noexcept;

  // Returns whether the document has every element, id, and class that
  // `selector` names. It ignores the selector's attributes, and the positions
  // of the elements. It compares names as CssCascade does: an element's name
  // with its prefix, ignoring the case of ASCII letters, and an id or a class
  // byte for byte.
  bool MayMatch(const CssSelector& selector) const noexcept;

  void OnStartElement(std::string_view name, const XmlAttributes& attributes) noexcept override;
  void OnEndElement(std::string_view name) noexcept override;
  void OnText(std::string_view text) noexcept override;
  void OnEntity(std::string_view name) noexcept override;

 private:
  // The filter distinguishes these, so an element `note` does not add a class
  // `note`.
  enum class Kind : std::uint8_t { kElement, kId, kClass };

  void Add(Kind kind, std::uint64_t hash) noexcept;
  bool Has(Kind kind, std::uint64_t hash) const noexcept;

  std::span<std::uint8_t> bits_;
};

}  // namespace bn::epub

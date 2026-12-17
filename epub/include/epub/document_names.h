#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "epub/css.h"
#include "epub/xml.h"

// Which names a document uses, so that a table with no room for all of a
// book's rules can keep the ones that the document could use.
//
// A selector names elements, ids and classes ("div.note > p#first"). It can
// style something in a document only if the document has every one of them, so
// a rule whose selectors each name something else is of no use to the
// document, and leaving it out changes nothing.
//
// DocumentNames is the handler of a parser that reads the document, and
// records the name of each element, its id and its classes. MayMatch() then
// tells whether the document has every name that a selector asks for.
//
// It records them in a Bloom filter: a block of bits, of which each name sets
// three, whose places come from the name's hash. So it needs the same memory
// for any document, and never misses a name that the document has. It can take
// a name for one of the document's when it is not, where other names set the
// same three bits. The table then keeps a rule that is of no use, which costs
// room and changes nothing. For a document of 1,000 different names, that
// happens to about one name in 11,000, and for one of 10,000, to one in 20.
//
// It tests nothing else that a selector asks for: neither its attributes, nor
// where in the document its elements are.
//
// Used by one task.

namespace bn::epub {

class DocumentNames final : public XmlHandler {
 public:
  static constexpr std::size_t kBytes = 8192;

  // `memory` is the caller's, kBytes long, and must stay alive and untouched
  // from Clear() until the last MayMatch(). With less memory, MayMatch()
  // returns true for every selector.
  explicit DocumentNames(std::span<std::uint8_t> memory) noexcept;

  // Forgets every name, before a document is read.
  void Clear() noexcept;

  // Whether the document has the element, the id and the classes that each
  // part of `selector` names. CssCascade matches them in the same way: an
  // element's name in any case of its ASCII letters, with its prefix as the
  // document writes it, and an id or a class byte for byte.
  bool MayMatch(const CssSelector& selector) const noexcept;

  void OnStartElement(std::string_view name, const XmlAttributes& attributes) noexcept override;
  void OnEndElement(std::string_view name) noexcept override;
  void OnText(std::string_view text) noexcept override;
  void OnEntity(std::string_view name) noexcept override;

 private:
  // A name counts apart for each of the three: an element `note` does not make
  // a class `note` one of the document's.
  enum class Kind : std::uint8_t { kElement, kId, kClass };

  void Add(Kind kind, std::uint64_t hash) noexcept;
  bool Has(Kind kind, std::uint64_t hash) const noexcept;

  std::span<std::uint8_t> bits_;
};

}  // namespace bn::epub

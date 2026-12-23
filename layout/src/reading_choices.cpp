#include "layout/reading_choices.h"

#include <cstdint>
#include <utility>

#include "epub/bundle.h"
#include "epub/css.h"

namespace bn::layout {

using epub::CssFamilyClass;

static_assert(epub::kBundleClasses == epub::kCssFamilyClasses);

const char* JustificationName(Justification justification) noexcept {
  switch (justification) {
    case Justification::kRagged:
      return "ragged";
    case Justification::kAsTheBook:
      return "as in the book";
    case Justification::kJustified:
      return "justified";
  }
  return "as in the book";
}

const char* BodyClassName(BodyClass body) noexcept {
  switch (body) {
    case BodyClass::kUndetermined:
      return "undetermined";
    case BodyClass::kSerif:
      return "serif";
    case BodyClass::kSans:
      return "sans";
  }
  return "undetermined";
}

BodyClass BodyClassOf(const epub::BundleTotals& totals, std::uint64_t enough) noexcept {
  const std::uint64_t unset = totals.classCharacters[std::to_underlying(CssFamilyClass::kUnset)];
  const std::uint64_t serif = totals.classCharacters[std::to_underlying(CssFamilyClass::kSerif)];
  const std::uint64_t sans = totals.classCharacters[std::to_underlying(CssFamilyClass::kSans)];
  // Each count is a count of a book's characters, so the sum of the three does
  // not overflow 64 bits.
  if (totals.notImported != 0 && unset + serif + sans < enough) {
    return BodyClass::kUndetermined;
  }
  return sans > unset + serif ? BodyClass::kSans : BodyClass::kSerif;
}

}  // namespace bn::layout

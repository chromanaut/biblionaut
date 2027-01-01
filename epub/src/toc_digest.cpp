#include "epub/toc_digest.h"

#include <algorithm>
#include <cstddef>
#include <string_view>

#include "core/checksum.h"
#include "core/number_text.h"
#include "core/text.h"

namespace bn::epub {

namespace {

// Returns `checksum` continued with `text`.
std::uint32_t Add(std::uint32_t checksum, std::string_view text) noexcept {
  return core::Crc32(core::BytesOf(text), checksum);
}

// Returns `checksum` continued with a number in decimal.
std::uint32_t AddNumber(std::uint32_t checksum, std::size_t value) noexcept {
  return Add(checksum, core::DecimalText(value).View());
}

}  // namespace

bool TocDigest::OnEntry(const TocEntry& entry) noexcept {
  ++entries_;
  levels_ = std::max(levels_, std::uint32_t{entry.depth} + 1);
  checksum_ = Add(AddNumber(checksum_, entry.depth), "\t");
  if (entry.document == Package::kNotInSpine) {
    ++withoutDocument_;
    checksum_ = Add(checksum_, "-");
  } else {
    checksum_ = AddNumber(checksum_, entry.document);
  }
  checksum_ = Add(checksum_, "\t");
  checksum_ = Add(checksum_, entry.fragment.empty() ? std::string_view("-") : entry.fragment);
  checksum_ = Add(checksum_, "\t");
  checksum_ = Add(checksum_, entry.label);
  checksum_ = Add(checksum_, "\n");
  return true;
}

void TocDigest::Reset() noexcept {
  checksum_ = 0;
  entries_ = 0;
  levels_ = 0;
  withoutDocument_ = 0;
}

}  // namespace bn::epub

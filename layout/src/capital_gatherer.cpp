#include "layout/capital_gatherer.h"

#include <cstdint>
#include <string_view>

#include "core/utf8.h"
#include "epub/segment.h"

namespace bn::layout {

void CapitalGatherer::Begin(const epub::SegmentBlock& head) noexcept {
  *this = CapitalGatherer{};
  wanted_ = static_cast<std::uint8_t>((std::uint32_t{head.style.breaking} & std::uint32_t{epub::kBreakDropped}) >>
                                      epub::kBreakDroppedShift);
  gathering_ = wanted_ != 0;
}

void CapitalGatherer::Take(std::string_view& text) noexcept {
  while (gathering_ && !text.empty()) {
    if (goesOn_ != 0 && core::ContinuesCharacter(text.front())) {
      --goesOn_;
    } else if (wanted_ == 0) {
      gathering_ = false;  // The last character had fewer bytes than its first byte indicated.
      return;
    } else {
      // A character begins; its first byte shows how many more bytes it has.
      --wanted_;
      goesOn_ = static_cast<std::uint8_t>(core::CharacterBytes(text.front()) - 1);
    }
    bytes_[size_] = text.front();
    ++size_;
    text.remove_prefix(1);
    gathering_ = wanted_ != 0 || goesOn_ != 0;
  }
}

}  // namespace bn::layout

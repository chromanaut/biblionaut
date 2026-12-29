#include "reader/cover_search.h"

#include <expected>

#include "epub/book_bundle.h"

namespace bn::reader {

void CoverSearch::Begin() noexcept {
  next_ = 0;
  found_.reset();
}

bool CoverSearch::Step(epub::Bundle& bundle) noexcept {
  const std::size_t pictures = bundle.Book().pictures;
  for (std::size_t read = 0; !found_ && read < kRecordsPerStep && next_ < pictures; ++read, ++next_) {
    if (const std::expected<epub::BundleFile, epub::BundleStatus> file = bundle.ReadPicture(next_);
        file && (file->flags & epub::kBundleFileCover) != 0) {
      found_ = Cover{.number = static_cast<std::uint16_t>(next_), .file = *file};
    }
  }
  return !found_ && next_ < pictures;
}

}  // namespace bn::reader

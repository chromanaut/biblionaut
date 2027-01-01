#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <string>

#include "core/clock.h"
#include "core/trace_stream.h"
#include "epub/bundle.h"
#include "epub/contents_index.h"

namespace bn::reader {

// Reads the open book's table of contents for the book viewer's menu: the label
// and the depth of each entry, and the place in the book that it points to.
// Call Begin(), and then ReadUntil() until Reading() returns false. See
// docs/menu-contents.md.
//
// Used by one task.
class MenuContents final {
 public:
  // The most entries that Find() examines under a heading that points to no
  // chapter.
  static constexpr std::size_t kMostUnderHeading = 16;
  // The most bytes of a label that Label() returns.
  static constexpr std::size_t kMostLabelBytes = 161;

  // The place that an entry points to.
  struct Destination {
    // The entry that points there: the chosen entry, or one under it.
    std::size_t entry = 0;
    std::size_t chapter = 0;
    std::string id;  // The id in the chapter. Empty for the chapter's start.
  };

  // The clock and the stream must outlive this object.
  MenuContents(core::Clock& clock, core::TraceStream& stream) noexcept : clock_(clock), stream_(stream) {}

  // Begins reading the entries of `bundle`, which must be open. Until Forget(),
  // keep it open and do no other work in it. `chapter` is the chapter for
  // Nearest().
  void Begin(epub::Bundle& bundle, std::size_t chapter) noexcept;
  // Reads entries until the time `until`, and always does at least one step.
  // Logs the reason if it cannot read all entries.
  void ReadUntil(std::uint64_t until) noexcept;
  // Forgets the bundle and all entries.
  void Forget() noexcept;

  // Returns whether there are entries left to read. While there are, only
  // Count() is valid.
  bool Reading() const noexcept { return index_.Reading(); }
  // Returns the number of entries. If the card fails a read, the number becomes
  // smaller when Reading() returns false: it then includes only the entries
  // before the failure.
  std::size_t Count() const noexcept { return Reading() ? entries_ : index_.Count(); }
  // Returns the entry nearest to the start of the chapter passed to Begin().
  std::size_t Nearest() const noexcept { return index_.Nearest(); }

  // Return the label of an entry, and how many levels deep it is nested. Return
  // an empty text and 0 if the card fails.
  std::string Label(std::size_t index) noexcept;
  std::size_t Depth(std::size_t index) noexcept;
  // Finds the place that an entry points to, and logs it. For a heading that
  // points to no chapter, returns the place of the first entry under it that
  // does. Returns nothing if there is no such entry, or if the card fails.
  std::optional<Destination> Find(std::size_t index) noexcept;

 private:
  struct Entry {
    std::size_t index = 0;
    epub::ContentsEntry read;
  };
  // Reads the entry at `index` or, if it points to no chapter, the first entry
  // under it that does. Returns the entry at `index` if there is none.
  std::expected<Entry, epub::BundleStatus> ReadLeading(std::size_t index) noexcept;

  core::Clock& clock_;
  core::TraceStream& stream_;
  epub::ContentsIndex index_;
  // The numbers of entries and chapters in the bundle's header.
  std::uint16_t entries_ = 0;
  std::uint16_t chapters_ = 0;
};

}  // namespace bn::reader

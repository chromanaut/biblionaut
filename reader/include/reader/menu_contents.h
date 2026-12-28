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

// The open book's table of contents, for the book viewer's menu: the label
// and the depth of each entry, and the place in the book that it leads to.
// The viewer decides when to read the entries and when to go to a place. See
// docs/menu-contents.md.
//
// Used by one task.
class MenuContents final {
 public:
  // How many entries after a heading that leads to no chapter Find() looks at,
  // for one under it that does.
  static constexpr std::size_t kMostUnderHeading = 16;
  // The most bytes of a label that Label() returns.
  static constexpr std::size_t kMostLabelBytes = 161;

  // The place that an entry leads to.
  struct Destination {
    // The entry that begins there: the one chosen, or one under it.
    std::size_t entry = 0;
    std::size_t chapter = 0;
    std::string id;  // The id in the chapter. Empty for the chapter's start.
  };

  // The clock and the stream must outlast it.
  MenuContents(core::Clock& clock, core::TraceStream& stream) noexcept : clock_(clock), stream_(stream) {}

  // Begins reading the entries of `bundle`, which is open, and must stay open,
  // with nothing else in progress in it, until Forget(). `chapter` is the one
  // that Nearest() is for.
  void Begin(epub::Bundle& bundle, std::size_t chapter) noexcept;
  // Reads entries until `until`, but always at least one step of the index,
  // and logs why if it could not read them all.
  void ReadUntil(std::uint64_t until) noexcept;
  // Leaves it with no entries.
  void Forget() noexcept;

  // Whether there are entries still to read. While there are, only Count() is
  // known.
  bool Reading() const noexcept { return index_.Reading(); }
  // How many entries the book has. If the card fails a read, only those before
  // it count, so the number can become smaller once Reading() returns false.
  std::size_t Count() const noexcept { return Reading() ? entries_ : index_.Count(); }
  // The entry nearest to the start of Begin()'s chapter.
  std::size_t Nearest() const noexcept { return index_.Nearest(); }

  // The label of the entry at `index`, and how many levels it is nested under
  // other entries. Empty, and 0, where the card fails to read the entry.
  std::string Label(std::size_t index) noexcept;
  std::size_t Depth(std::size_t index) noexcept;
  // Finds the place that the entry at `index` leads to, and logs it. A heading
  // that leads to no chapter leads where the first entry under it does. Returns
  // nothing if there is no such place, or if the card fails to read it.
  std::optional<Destination> Find(std::size_t index) noexcept;

 private:
  struct Entry {
    std::size_t index = 0;
    epub::ContentsEntry read;
  };
  // The entry at `index` or, for a heading that leads to no chapter, the first
  // under it that leads to one, if there is one.
  std::expected<Entry, epub::BundleStatus> ReadLeading(std::size_t index) noexcept;

  core::Clock& clock_;
  core::TraceStream& stream_;
  epub::ContentsIndex index_;
  // How many entries and chapters the book has, as its bundle states.
  std::uint16_t entries_ = 0;
  std::uint16_t chapters_ = 0;
};

}  // namespace bn::reader

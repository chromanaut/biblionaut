#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <string_view>

#include "epub/book_bundle.h"
#include "epub/bundle.h"

namespace bn::epub {

// An entry of a bundle's table of contents. The id and the label are positions
// in the bundle's table. ContentsIndex::ReadId() and ReadLabel() read their
// text.
struct ContentsEntry {
  std::uint8_t depth = 0;  // 0 for an entry of the outermost list.
  // The spine index of the document that the entry points into. An entry that
  // points into no document of the spine, such as a heading for the entries
  // under it, has kBundleNoChapter.
  std::uint16_t document = kBundleNoChapter;
  std::uint32_t idAt = 0;
  std::uint8_t idBytes = 0;  // 0 if the entry points to the document's start.
  std::uint32_t labelAt = 0;
  std::uint16_t labelBytes = 0;

  bool operator==(const ContentsEntry& other) const noexcept = default;
};

// Reads any entry of a bundle's table of contents by its number, without a read
// of all the entries before it. docs/contents-index.md explains how.
//
// Call Begin(), and then Step() until it returns false. A step reads the starts
// of at most kEntriesPerStep entries. If storage fails, or the table is
// damaged, the index has only the entries before the fault, and Status()
// returns the reason.
//
// The object holds the position of at most kPositions entries, and so has the
// same size for a table of any length.
//
// Used by one task.
class ContentsIndex {
 public:
  static constexpr std::size_t kPositions = 128;
  static constexpr std::size_t kEntriesPerStep = 16;

  // Begins reading the table of contents of `bundle`, which must be open. The
  // bundle must stay open while the index is in use, and must have no other
  // work in progress when the caller calls the index. `document` is the
  // document for which Nearest() returns the entry.
  void Begin(Bundle& bundle, std::size_t document) noexcept;
  // Does the next step. Returns true if there is more to do.
  bool Step() noexcept;
  // Empties the index, which then does not use the bundle until Begin().
  void Forget() noexcept;

  // Returns whether there are more steps to do. The index has no entries
  // until the last step is done.
  bool Reading() const noexcept { return reading_; }
  // Returns kOk, or the reason that the index does not have all of the table's
  // entries.
  BundleStatus Status() const noexcept { return status_; }
  // Returns how many entries the index has.
  std::size_t Count() const noexcept { return reading_ ? 0 : count_; }
  // Returns the entry nearest to the start of the document that Begin() was
  // given: the first entry that points into it. If there is none, returns the
  // last entry of the closest earlier document that has an entry, or else 0.
  std::size_t Nearest() const noexcept { return nearest_; }

  // Returns the most entries whose starts one call to Read() reads, in a table
  // of `entries` entries.
  static constexpr std::size_t MostEntriesFor(std::size_t entries) noexcept { return Apart(entries); }
  // Reads entry `index`. Returns kMisused if the index does not have that
  // entry. A second read of the same entry does not read storage.
  [[nodiscard]] std::expected<ContentsEntry, BundleStatus> Read(std::size_t index) noexcept;
  // Read the label of `entry`, or the id that it points to, into `room`, and
  // return a view of it there. Each reads only as much of the text as fits.
  [[nodiscard]] std::expected<std::string_view, BundleStatus> ReadLabel(const ContentsEntry& entry,
                                                                        std::span<char> room) noexcept;
  [[nodiscard]] std::expected<std::string_view, BundleStatus> ReadId(const ContentsEntry& entry,
                                                                     std::span<char> room) noexcept;

 private:
  // Returns how many entries apart the positions are.
  static constexpr std::size_t Apart(std::size_t entries) noexcept {
    return entries <= kPositions ? 1 : (entries + kPositions - 1) / kPositions;
  }
  // Reads the entry that begins at `at` in the table.
  std::expected<ContentsEntry, BundleStatus> ReadAt(std::uint32_t at) noexcept;
  std::expected<std::string_view, BundleStatus> ReadText(std::uint32_t at, std::size_t bytes,
                                                         std::span<char> room) noexcept;
  void Finish(BundleStatus status) noexcept;

  Bundle* bundle_ = nullptr;
  std::size_t document_ = 0;
  std::size_t count_ = 0;  // How many entries Step() has read.
  std::size_t apart_ = 1;
  std::size_t nearest_ = 0;
  // The document that entry `nearest_` points into, or kBundleNoChapter until
  // Step() has found such an entry.
  std::uint16_t nearestDocument_ = kBundleNoChapter;
  // The entry to read next, and where it begins.
  std::size_t next_ = 0;
  std::uint32_t nextAt_ = 0;
  ContentsEntry last_;    // The entry before entry `next_`.
  bool hasLast_ = false;  // Whether `last_` holds an entry.
  BundleStatus status_ = BundleStatus::kOk;
  bool reading_ = false;
  // The offset of every `apart_`-th entry.
  std::array<std::uint32_t, kPositions> positions_{};
};

}  // namespace bn::epub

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

// An entry of the table of contents that a bundle holds (epub/book_bundle.h):
// how deep it is, the document it points into, and where in the table the id
// that it points to there and its label are.
struct ContentsEntry {
  std::uint8_t depth = 0;  // 0 for an entry of the outermost list.
  // The document's index in the spine, or kBundleNoChapter for an entry that
  // points into none, such as a heading for the entries under it.
  std::uint16_t document = kBundleNoChapter;
  std::uint32_t idAt = 0;
  std::uint8_t idBytes = 0;  // 0 for the document's start.
  std::uint32_t labelAt = 0;
  std::uint16_t labelBytes = 0;

  bool operator==(const ContentsEntry& other) const noexcept = default;
};

// Reads any entry of a bundle's table of contents by its number, for a list
// of them that shows a few at a time.
//
// The entries differ in length and follow one another with nothing to say
// where each begins, so finding one means reading the entries before it. The
// index reads them all once, and keeps where some of them begin: at most
// kPositions, evenly apart, so it uses the same memory for a table of any
// length. Read() then starts from the nearest one kept before the entry, or
// from the entry after the last one read, where that is nearer, and so reads
// the starts of at most MostEntriesFor() entries. It keeps the last entry read,
// so reading that entry again reads nothing, and reading entries in order reads
// each of them once.
//
// Begin(), and then Step() until it returns false. A step reads the starts of
// at most kEntriesPerStep entries. Where the table ends early, because storage
// fails or its lengths do not fit in it, the index has the entries before
// that, and Status() returns why.
//
// Used by one task.
class ContentsIndex {
 public:
  static constexpr std::size_t kPositions = 128;
  static constexpr std::size_t kEntriesPerStep = 16;

  // Begins reading the table of contents of `bundle`, which is open, and must
  // stay open, with nothing else in progress in it, for as long as the index
  // is in use. Finds the entry of `document` as it goes (Nearest()).
  void Begin(Bundle& bundle, std::size_t document) noexcept;
  // Does one step of it. Returns false once the index is complete.
  bool Step() noexcept;
  // Leaves the index with no entries.
  void Forget() noexcept;

  // Whether there is more to read. Until it is complete, the index has no
  // entries.
  bool Reading() const noexcept { return reading_; }
  // kOk, or why the index does not have all of the table's entries.
  BundleStatus Status() const noexcept { return status_; }
  // How many entries it has.
  std::size_t Count() const noexcept { return reading_ ? 0 : count_; }
  // The entry nearest to the start of Begin()'s document: the first that
  // points into it, and, where none does, the last of those that point into
  // the latest document before it. 0 where there is neither.
  std::size_t Nearest() const noexcept { return nearest_; }

  // The most entries whose starts Read() reads, in a table of `entries`.
  static constexpr std::size_t MostEntriesFor(std::size_t entries) noexcept { return Apart(entries); }
  // Reads entry `index`. Returns kMisused for one that the index does not
  // have.
  [[nodiscard]] std::expected<ContentsEntry, BundleStatus> Read(std::size_t index) noexcept;
  // Reads the label of `entry`, or the id that it points to, into `room`, as
  // much of it as `room` holds.
  [[nodiscard]] std::expected<std::string_view, BundleStatus> ReadLabel(const ContentsEntry& entry,
                                                                        std::span<char> room) noexcept;
  [[nodiscard]] std::expected<std::string_view, BundleStatus> ReadId(const ContentsEntry& entry,
                                                                     std::span<char> room) noexcept;

 private:
  // How many entries apart the positions kept are.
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
  std::size_t count_ = 0;  // The entries read.
  std::size_t apart_ = 1;
  std::size_t nearest_ = 0;
  // The document that nearest_ points into, once there is one.
  std::uint16_t nearestDocument_ = kBundleNoChapter;
  // The entry to read next, and where it begins.
  std::size_t next_ = 0;
  std::uint32_t nextAt_ = 0;
  ContentsEntry last_;    // The entry before that one,
  bool hasLast_ = false;  // where Read() has read it.
  BundleStatus status_ = BundleStatus::kOk;
  bool reading_ = false;
  // Where every apart_-th entry begins.
  std::array<std::uint32_t, kPositions> positions_{};
};

}  // namespace bn::epub

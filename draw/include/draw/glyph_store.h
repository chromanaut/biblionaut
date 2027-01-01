#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "core/nor_flash.h"

// The glyph store caches drawn glyphs in NOR flash, so that a device draws each
// glyph once and then reads its bitmap in place.
//
// The store keeps one value, a run of bytes, for each key. It never changes a
// value: to draw glyphs differently, change the key's rules or font. Only
// EraseStep() removes values, and the owner decides when to call it, because an
// erase stops a device for tens of milliseconds. Put() never erases.
//
// A loss of power during a write leaves every stored value readable. The store
// does not trust the flash: for any contents, Find() returns either nothing or
// bytes inside the flash.
//
// Use a store from one task at a time, and use only one store on a flash,
// because a store remembers where each group's records end.
//
// docs/glyph-store.md describes the groups, the searches, and the layout.

namespace bn::draw {

struct GlyphKey {
  std::uint32_t font = 0;   // Identifies the font, for example by its file's checksum.
  std::uint32_t glyph = 0;  // The glyph's number in the font.
  std::uint16_t size = 0;   // Pixels per em.
  std::uint16_t rules = 0;  // The version of the drawing rules.

  bool operator==(const GlyphKey&) const = default;
};

// How the store divides its flash. A larger group needs an erase less often,
// but each erase takes longer.
struct GlyphStoreShape {
  // Sectors per group, from 1 to kMostGroupSectors.
  std::uint8_t groupSectors = 8;
  // Slots per group, from 1 to kMostSlots. Each value uses one slot, and the
  // table of slots must leave room for a record.
  std::uint16_t slots = 508;
};

enum class GlyphStoreStatus : std::uint8_t {
  kOk,
  kNotOpen,
  kBadShape,  // Open(): the shape is invalid, or the flash is smaller than a group.
  kAside,     // Put(): stored in the next group, because the key's own group had no room.
  kPresent,   // Put(): the key already has a value, which the store keeps.
  kFull,      // Put(): neither group has room. To make room, erase the group GroupOf(key).
  kBadValue,  // Put(): the value is empty, or too long for kMostValueBytes or for a group.
  kFailed,    // The flash failed a write or an erase, or does not hold the written bytes.
  kMore,      // EraseStep(): the group has more sectors to erase.
};

// Returns a status's name for diagnostics, such as "not open".
const char* GlyphStoreStatusName(GlyphStoreStatus status) noexcept;

// The state and the contents of a group, for diagnostics and tests.
struct GlyphStoreGroup {
  enum class State : std::uint8_t {
    kErased,    // Every byte is erased. The first value also writes the header.
    kOpen,      // The group has the store's header.
    kUnusable,  // Anything else. The group is unusable until the owner erases it.
  };
  State state = State::kUnusable;
  std::uint16_t slotsWritten = 0;  // Slots that are not erased.
  std::uint16_t values = 0;        // Slots that point to a valid record.
  std::uint32_t bytesUsed = 0;     // From the group's start to the end of its last record.
  std::uint32_t bytesFree = 0;     // The rest of the group.
};

class GlyphStore {
 public:
  static constexpr std::size_t kMostGroupSectors = 64;
  // The header and this many slots fit in a group's first sector, which
  // EraseStep() erases first.
  static constexpr std::size_t kMostSlots = 510;
  // The store ignores the rest of a flash that holds more groups.
  static constexpr std::size_t kMostGroups = 128;
  // The metrics and the largest bitmap of a glyph, 255 pixels square.
  static constexpr std::size_t kMostValueBytes = 16265;
  // The most slots that a search examines in one group. If none of them is
  // erased, the group has no room for the key.
  static constexpr std::uint32_t kMostProbes = 32;
  // The most bytes in one call to NorFlash::Write().
  static constexpr std::size_t kWriteBytes = 256;

  GlyphStore() noexcept = default;
  ~GlyphStore() = default;
  GlyphStore(const GlyphStore&) = delete;
  GlyphStore& operator=(const GlyphStore&) = delete;

  // Divides `flash` as `shape` states. The flash must outlast the store or the
  // call to Close(). Open() reads nothing from it.
  [[nodiscard]] GlyphStoreStatus Open(core::NorFlash& flash, GlyphStoreShape shape = {}) noexcept;
  void Close() noexcept;
  bool IsOpen() const noexcept { return flash_ != nullptr; }

  std::size_t Groups() const noexcept { return groups_; }
  std::size_t GroupBytes() const noexcept { return groupBytes_; }
  // Returns the key's own group. If that group has no room, Put() tries the
  // next group; the first group follows the last.
  std::size_t GroupOf(const GlyphKey& key) const noexcept;

  // Returns the value of `key`, or an empty span. The bytes stay valid until
  // the owner erases their group. Examines at most kMostProbes slots in each of
  // two groups, and reads the record of each slot that has the key's tag.
  std::span<const std::uint8_t> Find(const GlyphKey& key) noexcept;

  // Stores `head` followed by `body` as the value of `key`, unless the key has
  // a value. After the same search as Find(), writes at most a header, a record
  // in pieces of kWriteBytes, and a slot. The first write to a group, and the
  // first after a failed write, also scan the group for the end of its records.
  [[nodiscard]] GlyphStoreStatus Put(const GlyphKey& key, std::span<const std::uint8_t> head,
                                     std::span<const std::uint8_t> body = {}) noexcept;

  // Erases the first sector of `group` that is not erased. Returns kMore if
  // another sector remains to erase, and kOk once the group is erased. Erases
  // at most one sector per call, and reads at most the whole group.
  [[nodiscard]] GlyphStoreStatus EraseStep(std::size_t group) noexcept;

  // Reads the whole group and returns what it holds.
  GlyphStoreGroup Describe(std::size_t group) const noexcept;

  // Returns how many slots the last Find() or Put() examined.
  std::uint32_t LastSteps() const noexcept { return steps_; }
  // Returns the group in which the last successful Find() or Put() found or
  // stored its value.
  std::size_t LastGroup() const noexcept { return lastGroup_; }

 private:
  struct Probe {
    std::span<const std::uint8_t> value;  // Not empty if the key has a value in the group.
    std::size_t freeSlot = 0;             // The first erased slot in the search, if `hasFree`.
    bool hasFree = false;
    bool open = false;  // The group has the store's header.
  };

  std::span<const std::uint8_t> Group(std::size_t group) const noexcept;
  bool HasHeader(std::span<const std::uint8_t> bytes) const noexcept;
  // Returns the value that `slot` of the group `bytes` points to, or an empty
  // span if the slot or its record is invalid. If `key` is not null, the record
  // must also have that key.
  std::span<const std::uint8_t> ValueAt(std::span<const std::uint8_t> bytes, std::size_t slot,
                                        const GlyphKey* key) const noexcept;
  Probe Search(std::size_t group, const GlyphKey& key, std::uint32_t mixed) noexcept;
  // Returns the offset in `group` for its next record, the group's size if the
  // group is full, or 0 if the group is unusable.
  std::size_t AppendPoint(std::size_t group, bool open) noexcept;
  GlyphStoreStatus Store(std::size_t group, const Probe& probe, std::uint32_t mixed, const GlyphKey& key,
                         std::span<const std::uint8_t> head, std::span<const std::uint8_t> body) noexcept;
  bool WriteChecked(std::size_t at, std::span<const std::uint8_t> bytes) noexcept;

  core::NorFlash* flash_ = nullptr;
  std::size_t groups_ = 0;
  std::size_t groupBytes_ = 0;
  std::size_t slots_ = 0;
  std::size_t tableEnd_ = 0;
  std::size_t lastGroup_ = 0;
  std::uint32_t steps_ = 0;
  std::array<std::uint8_t, 8> header_{};
  // The offset of each group's next record, in units of 4 bytes. 0 means that
  // the store must scan the group, and 0xFFFF that it cannot append to it.
  std::array<std::uint16_t, kMostGroups> ends_{};
};

// The value that the store keeps for a glyph: eight bytes of metrics, with the
// same meaning as in draw::Glyph (draw/font.h), and then the bitmap.
struct StoredGlyph {
  static constexpr std::size_t kHeadBytes = 8;

  std::uint16_t advance = 0;  // Quarters of a pixel.
  std::uint8_t width = 0;     // The bitmap's size in pixels.
  std::uint8_t height = 0;
  std::int8_t left = 0;       // Pixels from the pen to the bitmap's left edge,
  std::int8_t top = 0;        // and from the baseline up to its top row.
  std::int8_t leftMoved = 0;  // How far LineUpStems() moved its sides, in 64ths of a pixel.
  std::int8_t rightMoved = 0;
  std::span<const std::uint8_t> picture;

  // Returns the eight bytes of metrics, to store before the bitmap.
  std::array<std::uint8_t, kHeadBytes> Head() const noexcept;
  // Reads a stored value. Returns false if its length does not match the width
  // and height in its metrics.
  [[nodiscard]] static bool Read(std::span<const std::uint8_t> value, StoredGlyph& glyph) noexcept;
};

}  // namespace bn::draw

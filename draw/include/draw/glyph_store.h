#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "core/nor_flash.h"

// The glyph store: glyphs that a device has drawn, kept in NOR flash so that
// it draws each of them once. The code reads a stored glyph in place, as it
// reads a glyph of the fonts image (draw/font.h).
//
// The store keeps a value, a run of bytes, for a key: a font, a size, a
// glyph of the font, and the version of the rules that drew it. It never
// changes a value. A key whose font or rules have changed finds nothing, so
// whoever draws glyphs differently changes the key and leaves the store
// alone.
//
// Flash sets what the store can do (core/nor_flash.h): a write only clears
// bits, and only an erase, of a whole sector and for tens of milliseconds,
// sets them again. So the store only ever writes into erased room, and
// nothing it does needs an erase at that moment:
//
//   - The flash is divided into groups of sectors, all the same size. A
//     key's checksum selects its group, and the group after that one takes
//     the key when its own group has no room.
//   - A group begins with a header and a table of slots, and its records
//     follow, each appended after the last.
//   - Storing a value writes its record, and then a slot that says where the
//     record is. Finding a value examines a few slots of one group, or of
//     two.
//   - A group that has no room left keeps what it has. Its owner erases it,
//     a sector at a time and when it chooses to, and the glyphs that were
//     in it are drawn again when a page next needs them.
//
// A loss of power during any write leaves the store correct. A header and a
// slot each hold their own complement, which a write that was cut short
// cannot have completed. A record has no slot until all of it is written.
// Erasing the first sector removes the header and slots. If that erase
// stops early, a record's CRC checks its contents even when the header
// and slot survive.
//
// The flash is not trusted. Whatever it holds, a search examines at most
// kMostProbes slots in each of two groups, reads nothing outside the flash,
// and returns either nothing or bytes that lie wholly inside the flash. A
// group whose header is not the header of this layout holds nothing, and
// takes nothing until its owner has erased it.
//
// The layout of a group, whose numbers are little-endian:
//
//   header, 16 bytes:
//     "BNGS"
//     format          2
//     sectors         how many sectors a group has
//     slots     (2)   how many slots its table has
//     and the complement of each of those 8 bytes
//   a slot, 8 bytes, all 0xFF until it is written:
//     tag       (2)   16 bits of the key's checksum
//     at        (2)   where the record begins, in units of 4 bytes from the
//                     group's start
//     and the complement of each of those 4 bytes
//   a record, at a multiple of 4 bytes:
//     font      (4)   the key
//     glyph     (4)
//     size      (2)
//     rules     (2)
//     length    (2)   how many bytes the value has
//     the value
//     CRC-32    (4)   of the key, length and value
//     0               so that a record never ends in an erased byte
//
// A key's group, slot and tag come from two checksums. The first is the
// CRC-32 (core/checksum.h) of the key's 12 bytes as a record holds them, and
// its remainder on division by the number of groups is the key's group. The
// second is the first carried on over one more byte, 0x5A. Its low 16 bits
// are the key's tag, and the remainder of its high 16 bits on division by
// the number of slots is the slot at which a search for the key begins. A
// search goes from each slot to the next, and from the last to the first.
//
// The store is used by one task at a time, and one store uses a flash at a
// time: a store remembers where each group's records end.

namespace bn::draw {

struct GlyphKey {
  std::uint32_t font = 0;   // Which font: a checksum of its file, for example.
  std::uint32_t glyph = 0;  // Which of the font's glyphs.
  std::uint16_t size = 0;   // The size it was drawn at, in pixels per em.
  std::uint16_t rules = 0;  // The version of the rules that drew it.

  bool operator==(const GlyphKey&) const = default;
};

// How the flash is divided. A larger group holds more before it needs an
// erase, and takes longer to erase.
struct GlyphStoreShape {
  // The sectors of a group: 1 to kMostGroupSectors.
  std::uint8_t groupSectors = 8;
  // The slots of a group, and so the most values it holds: 1 to
  // kMostSlots, and few enough to leave room for a record.
  std::uint16_t slots = 508;
};

enum class GlyphStoreStatus : std::uint8_t {
  kOk,
  kNotOpen,
  kBadShape,  // Open(): the shape is not one a store can have, or the flash is smaller than a group.
  kAside,     // Put(): stored, in the group after the key's own, which had no room.
  kPresent,   // Put(): the store already has a value for the key, and keeps it.
  kFull,      // Put(): neither of the key's groups has room. Erase the key's own group.
  kBadValue,  // Put(): the value is empty, or longer than kMostValueBytes or than a group can hold.
  kFailed,    // The flash failed a write or an erase, or did not hold what was written.
  kMore,      // EraseStep(): the group has more sectors to erase.
};

// The name of a status, for diagnostics: "ok", "not open", ...
const char* GlyphStoreStatusName(GlyphStoreStatus status) noexcept;

// What a group holds, for diagnostics and tests.
struct GlyphStoreGroup {
  enum class State : std::uint8_t {
    kErased,    // Every byte is erased: it takes its header with its first value.
    kOpen,      // It has this layout's header.
    kUnusable,  // Anything else: it holds nothing, and takes nothing until it is erased.
  };
  State state = State::kUnusable;
  std::uint16_t slotsWritten = 0;  // Slots that are not erased.
  std::uint16_t values = 0;        // Slots that lead to a whole record.
  std::uint32_t bytesUsed = 0;     // From the group's start to the end of its last record.
  std::uint32_t bytesFree = 0;     // From there to the group's end.
};

class GlyphStore {
 public:
  static constexpr std::size_t kMostGroupSectors = 64;
  // A group's header and slots fit in its first sector, which an erase of
  // the group erases first.
  static constexpr std::size_t kMostSlots = 510;
  // The most groups a store uses. It leaves the rest of a larger flash alone.
  static constexpr std::size_t kMostGroups = 128;
  // The longest value: a glyph's eight bytes of metrics and the largest
  // picture that a glyph of the fonts image can have, 255 pixels square.
  static constexpr std::size_t kMostValueBytes = 16265;
  // The most slots that a search examines in one group. A group in which a
  // key meets this many slots without an erased one has no room for it.
  static constexpr std::uint32_t kMostProbes = 32;
  // The most bytes that one call to NorFlash::Write() carries.
  static constexpr std::size_t kWriteBytes = 256;

  GlyphStore() noexcept = default;
  ~GlyphStore() = default;
  GlyphStore(const GlyphStore&) = delete;
  GlyphStore& operator=(const GlyphStore&) = delete;

  // Uses `flash`, which must outlast the store, divided as `shape` says. It
  // reads nothing: a store learns what a group holds when it first writes to
  // the group.
  [[nodiscard]] GlyphStoreStatus Open(core::NorFlash& flash, GlyphStoreShape shape = {}) noexcept;
  void Close() noexcept;
  bool IsOpen() const noexcept { return flash_ != nullptr; }

  std::size_t Groups() const noexcept { return groups_; }
  std::size_t GroupBytes() const noexcept { return groupBytes_; }
  // The group that takes `key` first. The group after it, or the first group
  // after the last, takes the key when that one has no room.
  std::size_t GroupOf(const GlyphKey& key) const noexcept;

  // The value stored for `key`, which stays readable and unchanged until its
  // group is erased; empty if the store has none. It examines at most
  // kMostProbes slots in each of the key's two groups, and reads one record
  // for each slot whose tag is the key's.
  std::span<const std::uint8_t> Find(const GlyphKey& key) noexcept;

  // Stores `head` followed by `body` as the value of `key`, unless the store
  // has one. It searches as Find() does, and then writes at most a header, a
  // record in pieces of kWriteBytes, and a slot. The first write to a group
  // since Open(), or since a write to it failed, also reads the group's
  // bytes once to find where its records end.
  [[nodiscard]] GlyphStoreStatus Put(const GlyphKey& key, std::span<const std::uint8_t> head,
                                     std::span<const std::uint8_t> body = {}) noexcept;

  // Erases the first sector of `group` that is not erased: at most one erase
  // for each call, after reading at most the group's bytes. kMore if another
  // sector then remains to erase, and kOk if the group is wholly erased.
  [[nodiscard]] GlyphStoreStatus EraseStep(std::size_t group) noexcept;

  // What `group` holds. It reads the whole group.
  GlyphStoreGroup Describe(std::size_t group) const noexcept;

  // How many slots the last Find() or Put() examined.
  std::uint32_t LastSteps() const noexcept { return steps_; }
  // The group in which the last Find() found its value, or the last Put()
  // stored or found one.
  std::size_t LastGroup() const noexcept { return lastGroup_; }

 private:
  struct Probe {
    std::span<const std::uint8_t> value;  // Not empty if the key has a value in the group.
    std::size_t freeSlot = 0;             // The first erased slot that the search met, if `hasFree`.
    bool hasFree = false;
    bool open = false;  // The group has this layout's header.
  };

  std::span<const std::uint8_t> Group(std::size_t group) const noexcept;
  bool HasHeader(std::span<const std::uint8_t> bytes) const noexcept;
  // The value of the record that `slot` of `bytes` leads to, if the slot is
  // whole and the record is. With a key, only if the record is the key's.
  std::span<const std::uint8_t> ValueAt(std::span<const std::uint8_t> bytes, std::size_t slot,
                                        const GlyphKey* key) const noexcept;
  Probe Search(std::size_t group, const GlyphKey& key, std::uint32_t mixed) noexcept;
  // Where the next record of `group` goes, from the group's start; 0 if the
  // group can take none until it is erased.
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
  // Where each group's records end, in units of 4 bytes; 0 while the store
  // has not found out, and 0xFFFF for a group that takes nothing more.
  std::array<std::uint16_t, kMostGroups> ends_{};
};

// What the store keeps for a glyph: its metrics as a glyph of the fonts
// image has them (draw/font.h), in eight bytes, and then its picture.
struct StoredGlyph {
  static constexpr std::size_t kHeadBytes = 8;

  std::uint16_t advance = 0;  // Quarters of a pixel.
  std::uint8_t width = 0;     // Its picture's size in pixels.
  std::uint8_t height = 0;
  std::int8_t left = 0;       // Pixels from the pen to the picture's left edge,
  std::int8_t top = 0;        // and from the baseline up to its top row.
  std::int8_t leftMoved = 0;  // How far its sides moved, in 64ths of a pixel.
  std::int8_t rightMoved = 0;
  std::span<const std::uint8_t> picture;

  // The eight bytes, to store before the picture.
  std::array<std::uint8_t, kHeadBytes> Head() const noexcept;
  // Reads a stored value. False unless it is eight bytes and exactly the
  // picture that its width and height call for.
  [[nodiscard]] static bool Read(std::span<const std::uint8_t> value, StoredGlyph& glyph) noexcept;
};

}  // namespace bn::draw

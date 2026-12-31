#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <string_view>

#include "core/block_file.h"
#include "core/storage.h"

// A file of two slots, in which code saves a small record that changes
// from time to time, such as where a book was left (epub/place_file.h) or
// the reader's settings (settings/settings_file.h), so that a power loss
// while the record is being saved loses that change and no other.
//
// Each slot is 512 bytes:
//
//   0     4  the kind of file: four bytes that mark it, such as "BNPL"
//   4     2  the version of the kind's format
//   6     2  the record's
//   8     4  a sequence number, one more with every save
//   12  496  the record's
//   508   4  a CRC-32 of the 508 bytes before (core/checksum.h)
//
// Numbers are little-endian. Each slot occupies its own sector, so that
// writing one cannot touch the other: a card rewrites whole sectors, and a
// sector whose write is cut short may be left holding anything. Saving
// writes the record over the slot that is not the newer whole one, with the
// next sequence number, and syncs. Reading uses the whole slot with the
// later number, or the first slot where neither number is later. Sequence
// numbers wrap around from the largest value to 0, and one number is later
// than another if it is less than half the range of numbers ahead of it,
// so they never run out. A slot is whole if it holds the kind's four bytes
// and version, and its checksum matches. So the file never has to be
// replaced by a new file, which on a card takes several steps
// (core/file_replacement.h), and saving changes one sector of it.
//
// Whatever bytes a file holds, reading it ends in a status.

namespace bn::core {

inline constexpr std::size_t kSlotBytes = 512;
using Slot = std::span<std::uint8_t, kSlotBytes>;
using ConstSlot = std::span<const std::uint8_t, kSlotBytes>;

// Where in a slot the parts that SlotFile fills in are; the record has
// the rest.
inline constexpr std::size_t kSlotAtVersion = 4;
inline constexpr std::size_t kSlotAtSequence = 8;
inline constexpr std::size_t kSlotAtChecksum = kSlotBytes - 4;

// What marks the slots of one kind of file: its four bytes and the version
// of its format. A slot of another kind, or of another version, is not
// whole.
struct SlotKind {
  std::array<std::uint8_t, 4> magic{};
  std::uint16_t version = 0;
};

// Fills in a slot's kind, version, sequence number and checksum, around the
// record that is already in it.
void SealSlot(const SlotKind& kind, std::uint32_t sequence, Slot slot) noexcept;
// Whether a slot is whole and of the kind: its four bytes, its version and
// its checksum match. If it is, `sequence` receives its sequence number.
[[nodiscard]] bool SlotIsWhole(const SlotKind& kind, ConstSlot slot, std::uint32_t& sequence) noexcept;

// How reading or saving a record ended.
enum class SlotStatus : std::uint8_t {
  kOk = 0,
  kNone,         // Nothing is saved: there is no file, or neither of its slots is whole.
  kStoreFailed,  // A storage operation failed: StoreStatus() returns how.
};

// The name of a status, for diagnostics: "ok", "none", "store failed".
const char* SlotStatusName(SlotStatus status) noexcept;

// The file of one kind of record.
//
// Each call does all its work at once, with few operations on storage.
// Reading opens the file, reads each slot that the file holds, one sector
// each, and closes the file. Saving does the same, then writes one sector,
// syncs once and closes the file. Its memory is inside the object: a slot
// to read the file's slots into, and a small buffer for the file.
//
// Used by one task at a time.
class SlotFile {
 public:
  SlotFile(Storage& storage, const SlotKind& kind) noexcept : storage_(storage), kind_(kind) {}

  SlotFile(const SlotFile&) = delete;
  SlotFile& operator=(const SlotFile&) = delete;
  ~SlotFile() = default;

  // Copies the newer whole slot of the file at `path` into `slot`, and
  // returns kOk; or returns kNone or kStoreFailed, after which `slot` may
  // hold anything.
  [[nodiscard]] SlotStatus Read(std::string_view path, Slot slot) noexcept;
  // Saves the record in `slot` at `path`, which need not exist yet, though
  // its directory must. It seals `slot` with the next sequence number
  // (SealSlot()), writes it over the slot that is not the newer whole one,
  // and syncs. Returns kOk once the record is safely on the card.
  [[nodiscard]] SlotStatus Write(std::string_view path, Slot slot) noexcept;

  // How storage failed, after kStoreFailed.
  StorageStatus StoreStatus() const noexcept { return storeStatus_; }

 private:
  // The newer of the whole slots: which slot it is, and its sequence
  // number.
  struct Newer {
    std::size_t slot = 0;
    std::uint32_t sequence = 0;
  };

  // Reads the slots of the open file: the first into `first`, the second
  // into read_. Returns the newer whole slot, or kNone where neither is
  // whole, or kStoreFailed.
  std::expected<Newer, SlotStatus> ReadSlots(Slot first) noexcept;
  SlotStatus Failed(StorageStatus status) noexcept;

  Storage& storage_;
  SlotKind kind_;
  std::array<std::uint8_t, kSlotBytes> read_{};
  // The file's own buffer: SlotFile reads a slot whole, straight into
  // read_, so the buffer serves no purpose and can be small.
  std::array<std::uint8_t, 64> buffer_{};
  BlockFile file_{buffer_};
  StorageStatus storeStatus_ = StorageStatus::kOk;
};

}  // namespace bn::core

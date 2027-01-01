#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <string_view>

#include "core/block_file.h"
#include "core/storage.h"

// A file of two slots, in which code saves a small record, such as the reader's
// settings (settings/settings_file.h). If the power fails during a save, at
// most that save is lost. docs/storage.md (Slot files) explains the design.
//
// Each slot is 512 bytes, with little-endian numbers:
//
//    0     4  the kind of the file: four bytes, such as "BNPL"
//    4     2  the version of the kind's format
//    6     2  part of the record
//    8     4  the sequence number, which each save increases by one
//   12   496  part of the record
//  508     4  the CRC-32 of the 508 bytes before it (core/checksum.h)
//
// A slot is *whole* if it has the expected kind and version, and its checksum
// matches. Read() returns a status for any contents of the file.

namespace bn::core {

inline constexpr std::size_t kSlotBytes = 512;
using Slot = std::span<std::uint8_t, kSlotBytes>;
using ConstSlot = std::span<const std::uint8_t, kSlotBytes>;

// The offsets of the fields that SlotFile fills in. The other bytes are the
// record.
inline constexpr std::size_t kSlotAtVersion = 4;
inline constexpr std::size_t kSlotAtSequence = 8;
inline constexpr std::size_t kSlotAtChecksum = kSlotBytes - 4;

// The kind of a file, and the version of its format. A slot with another kind
// or version is not whole.
struct SlotKind {
  std::array<std::uint8_t, 4> magic{};
  std::uint16_t version = 0;
};

// Writes the kind, the version, the sequence number, and the checksum into a
// slot that already contains the record.
void SealSlot(const SlotKind& kind, std::uint32_t sequence, Slot slot) noexcept;
// Returns whether a slot is whole. If it is, sets `sequence` to its sequence
// number.
[[nodiscard]] bool SlotIsWhole(const SlotKind& kind, ConstSlot slot, std::uint32_t& sequence) noexcept;

// The result of reading or saving a record.
enum class SlotStatus : std::uint8_t {
  kOk = 0,
  kNone,         // There is no saved record: no file, or no whole slot in it.
  kStoreFailed,  // A storage operation failed (StoreStatus()).
};

// Returns the name of a status for diagnostics, such as "store failed".
const char* SlotStatusName(SlotStatus status) noexcept;

// Reads and saves one kind of record. Each call opens the file, does all of its
// work, and closes the file. Read() reads at most two sectors. Write() also
// writes one sector, and syncs once.
//
// Used by one task at a time.
class SlotFile {
 public:
  SlotFile(Storage& storage, const SlotKind& kind) noexcept : storage_(storage), kind_(kind) {}

  SlotFile(const SlotFile&) = delete;
  SlotFile& operator=(const SlotFile&) = delete;
  ~SlotFile() = default;

  // Copies the newer whole slot of the file at `path` into `slot`. After kNone
  // or kStoreFailed, the contents of `slot` are undefined.
  [[nodiscard]] SlotStatus Read(std::string_view path, Slot slot) noexcept;
  // Saves the record in `slot` at `path`, and creates the file if necessary,
  // but not its directory. Write() seals `slot` with the next sequence number
  // (SealSlot()), and overwrites the slot that is not the newer whole one.
  // Returns kOk once the record is safely on the card.
  [[nodiscard]] SlotStatus Write(std::string_view path, Slot slot) noexcept;

  // Returns how storage failed, after kStoreFailed.
  StorageStatus StoreStatus() const noexcept { return storeStatus_; }

 private:
  // The newer whole slot.
  struct Newer {
    std::size_t slot = 0;
    std::uint32_t sequence = 0;
  };

  // Reads the first slot of the open file into `first`, and the second into
  // read_. Returns the newer whole slot, kNone if neither is whole, or
  // kStoreFailed.
  std::expected<Newer, SlotStatus> ReadSlots(Slot first) noexcept;
  SlotStatus Failed(StorageStatus status) noexcept;

  Storage& storage_;
  SlotKind kind_;
  std::array<std::uint8_t, kSlotBytes> read_{};
  // BlockFile reads each slot directly into the caller's memory, because the
  // slot's offset and size are multiples of this buffer's size. So nothing uses
  // the buffer, and it can be small.
  std::array<std::uint8_t, 64> buffer_{};
  BlockFile file_{buffer_};
  StorageStatus storeStatus_ = StorageStatus::kOk;
};

}  // namespace bn::core

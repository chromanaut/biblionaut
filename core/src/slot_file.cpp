#include "core/slot_file.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <string_view>

#include "core/block_file.h"
#include "core/checksum.h"
#include "core/endian.h"

namespace bn::core {

void SealSlot(const SlotKind& kind, std::uint32_t sequence, Slot slot) noexcept {
  std::copy(kind.magic.begin(), kind.magic.end(), slot.begin());
  StoreLe16(slot.subspan<kSlotAtVersion, 2>(), kind.version);
  StoreLe32(slot.subspan<kSlotAtSequence, 4>(), sequence);
  StoreLe32(slot.subspan<kSlotAtChecksum, 4>(), Crc32(slot.first<kSlotAtChecksum>()));
}

bool SlotIsWhole(const SlotKind& kind, ConstSlot slot, std::uint32_t& sequence) noexcept {
  if (!std::equal(kind.magic.begin(), kind.magic.end(), slot.begin()) ||
      LoadLe16(slot.subspan<kSlotAtVersion, 2>()) != kind.version ||
      LoadLe32(slot.subspan<kSlotAtChecksum, 4>()) != Crc32(slot.first<kSlotAtChecksum>())) {
    return false;
  }
  sequence = LoadLe32(slot.subspan<kSlotAtSequence, 4>());
  return true;
}

const char* SlotStatusName(SlotStatus status) noexcept {
  switch (status) {
    case SlotStatus::kOk:
      return "ok";
    case SlotStatus::kNone:
      return "none";
    case SlotStatus::kStoreFailed:
      return "store failed";
  }
  return "?";
}

SlotStatus SlotFile::Failed(StorageStatus status) noexcept {
  storeStatus_ = status == StorageStatus::kOk ? StorageStatus::kFailed : status;
  file_.Close();
  return SlotStatus::kStoreFailed;
}

std::expected<SlotFile::Newer, SlotStatus> SlotFile::ReadSlots(Slot first) noexcept {
  Newer newer;
  bool any = false;
  for (std::size_t at = 0; at < 2; ++at) {
    // A slot the file is too short to hold whole was never written whole.
    if (file_.Size() < (at + 1) * kSlotBytes) {
      break;
    }
    const Slot into = at == 0 ? first : Slot(read_);
    if (!file_.ReadAt(static_cast<std::uint32_t>(at * kSlotBytes), into)) {
      return std::unexpected(Failed(file_.LastStatus()));
    }
    std::uint32_t number = 0;
    // Keep the slot with the later number. Numbers wrap around from the
    // largest value to 0, so that they never run out.
    if (SlotIsWhole(kind_, into, number) && (!any || static_cast<std::int32_t>(number - newer.sequence) > 0)) {
      any = true;
      newer = {.slot = at, .sequence = number};
    }
  }
  if (!any) {
    return std::unexpected(SlotStatus::kNone);
  }
  return newer;
}

SlotStatus SlotFile::Read(std::string_view path, Slot slot) noexcept {
  storeStatus_ = StorageStatus::kOk;
  const StorageStatus opened = file_.Open(storage_, path, OpenMode::kRead);
  if (opened == StorageStatus::kNotFound) {
    return SlotStatus::kNone;
  }
  if (opened != StorageStatus::kOk) {
    return Failed(opened);
  }
  const std::expected<Newer, SlotStatus> newer = ReadSlots(slot);
  file_.Close();
  if (!newer) {
    return newer.error();
  }
  if (newer->slot == 1) {
    std::copy(read_.begin(), read_.end(), slot.begin());
  }
  return SlotStatus::kOk;
}

SlotStatus SlotFile::Write(std::string_view path, Slot slot) noexcept {
  storeStatus_ = StorageStatus::kOk;
  StorageStatus opened = file_.Open(storage_, path, OpenMode::kUpdate);
  if (opened == StorageStatus::kNotFound) {
    opened = file_.Open(storage_, path, OpenMode::kCreate);
  }
  if (opened != StorageStatus::kOk) {
    return Failed(opened);
  }
  // Write over the slot that is not the newer whole one, or over the first
  // slot where neither is whole.
  const std::expected<Newer, SlotStatus> newer = ReadSlots(read_);
  if (!newer && newer.error() == SlotStatus::kStoreFailed) {
    return newer.error();
  }
  // SlotFile writes the second slot only after the first is whole, so the
  // file is long enough for the second slot to begin at its offset.
  const std::size_t at = newer ? 1 - newer->slot : 0;
  SealSlot(kind_, newer ? newer->sequence + 1 : 1, slot);
  if (!file_.Seek(static_cast<std::uint32_t>(at * kSlotBytes)) || !file_.Write(slot) || !file_.Sync()) {
    return Failed(file_.LastStatus());
  }
  file_.Close();
  return SlotStatus::kOk;
}

}  // namespace bn::core

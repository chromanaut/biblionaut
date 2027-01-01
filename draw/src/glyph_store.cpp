#include "draw/glyph_store.h"

#include <algorithm>

#include "core/checksum.h"
#include "core/endian.h"
#include "draw/font.h"

namespace bn::draw {

namespace {

constexpr std::size_t kSectorBytes = core::NorFlash::kSectorBytes;
constexpr std::size_t kHeaderBytes = 16;
constexpr std::size_t kSlotBytes = 8;
constexpr std::size_t kKeyBytes = 12;
// A record's key and the length of its value.
constexpr std::size_t kRecordHeadBytes = kKeyBytes + 2;
// The CRC-32 of the key, the length, and the value, and then a zero byte.
constexpr std::size_t kRecordTailBytes = 5;
constexpr std::size_t kRecordOverhead = kRecordHeadBytes + kRecordTailBytes;
constexpr std::size_t kUnit = 4;  // Records begin at multiples of this.
constexpr std::uint8_t kFormat = 2;
constexpr std::uint8_t kErased = 0xFF;
constexpr std::uint8_t kEndMark = 0;
// The value of ends_ for a group without room. No record of even the largest
// group begins at this offset.
constexpr std::uint16_t kNoRoom = 0xFFFF;

std::array<std::uint8_t, kKeyBytes> KeyBytes(const GlyphKey& key) noexcept {
  std::array<std::uint8_t, kKeyBytes> bytes{};
  core::StoreLe32(bytes, 0, key.font);
  core::StoreLe32(bytes, 4, key.glyph);
  core::StoreLe16(bytes, 8, key.size);
  core::StoreLe16(bytes, 10, key.rules);
  return bytes;
}

// Derives the key's second checksum from its first. It holds the slot at which
// a search begins, and the key's tag.
std::uint32_t Mixed(std::uint32_t checksum) noexcept {
  constexpr std::array<std::uint8_t, 1> kMore = {0x5A};
  return core::Crc32(kMore, checksum);
}

bool IsErased(std::span<const std::uint8_t> bytes) noexcept {
  return std::ranges::all_of(bytes, [](std::uint8_t byte) { return byte == kErased; });
}

// Returns whether the second half of `bytes` is the complement of the first,
// which an interrupted write cannot produce.
bool IsWhole(std::span<const std::uint8_t> bytes) noexcept {
  const std::size_t half = bytes.size() / 2;
  for (std::size_t i = 0; i < half; ++i) {
    if (bytes[half + i] != static_cast<std::uint8_t>(~bytes[i])) {
      return false;
    }
  }
  return true;
}

// Returns the length of `bytes` without its erased end.
std::size_t WrittenBytes(std::span<const std::uint8_t> bytes) noexcept {
  std::size_t end = bytes.size();
  while (end > 0 && bytes[end - 1] == kErased) {
    --end;
  }
  return end;
}

constexpr std::size_t RoundUp(std::size_t bytes) noexcept { return (bytes + kUnit - 1) / kUnit * kUnit; }

}  // namespace

const char* GlyphStoreStatusName(GlyphStoreStatus status) noexcept {
  switch (status) {
    case GlyphStoreStatus::kOk:
      return "ok";
    case GlyphStoreStatus::kNotOpen:
      return "not open";
    case GlyphStoreStatus::kBadShape:
      return "bad shape";
    case GlyphStoreStatus::kAside:
      return "stored in the next group";
    case GlyphStoreStatus::kPresent:
      return "present";
    case GlyphStoreStatus::kFull:
      return "full";
    case GlyphStoreStatus::kBadValue:
      return "bad value";
    case GlyphStoreStatus::kFailed:
      return "flash failed";
    case GlyphStoreStatus::kMore:
      return "more to erase";
  }
  return "unknown";
}

GlyphStoreStatus GlyphStore::Open(core::NorFlash& flash, GlyphStoreShape shape) noexcept {
  Close();
  const std::size_t groupBytes = std::size_t{shape.groupSectors} * kSectorBytes;
  const std::size_t tableEnd = kHeaderBytes + std::size_t{shape.slots} * kSlotBytes;
  if (shape.groupSectors == 0 || shape.groupSectors > kMostGroupSectors || shape.slots == 0 ||
      shape.slots > kMostSlots || tableEnd + RoundUp(kRecordOverhead + 1) > groupBytes ||
      flash.Bytes().size() < groupBytes) {
    return GlyphStoreStatus::kBadShape;
  }
  flash_ = &flash;
  groupBytes_ = groupBytes;
  groups_ = std::min(flash.Bytes().size() / groupBytes, kMostGroups);
  slots_ = shape.slots;
  tableEnd_ = tableEnd;
  header_ = {'B', 'N', 'G', 'S', kFormat, shape.groupSectors, 0, 0};
  core::StoreLe16(header_, 6, shape.slots);
  return GlyphStoreStatus::kOk;
}

void GlyphStore::Close() noexcept {
  flash_ = nullptr;
  groups_ = 0;
  groupBytes_ = 0;
  slots_ = 0;
  tableEnd_ = 0;
  lastGroup_ = 0;
  steps_ = 0;
  ends_.fill(0);
}

std::span<const std::uint8_t> GlyphStore::Group(std::size_t group) const noexcept {
  return flash_->Bytes().subspan(group * groupBytes_, groupBytes_);
}

bool GlyphStore::HasHeader(std::span<const std::uint8_t> bytes) const noexcept {
  const std::span<const std::uint8_t> header = bytes.first(kHeaderBytes);
  return std::ranges::equal(header.first(header_.size()), header_) && IsWhole(header);
}

std::size_t GlyphStore::GroupOf(const GlyphKey& key) const noexcept {
  return groups_ == 0 ? 0 : core::Crc32(KeyBytes(key)) % groups_;
}

std::span<const std::uint8_t> GlyphStore::ValueAt(std::span<const std::uint8_t> bytes, std::size_t slot,
                                                  const GlyphKey* key) const noexcept {
  const std::span<const std::uint8_t> entry = bytes.subspan(kHeaderBytes + slot * kSlotBytes, kSlotBytes);
  if (!IsWhole(entry)) {
    return {};
  }
  const std::size_t at = std::size_t{core::LoadLe16(entry, 2)} * kUnit;
  if (at < tableEnd_ || at > bytes.size() - kRecordOverhead) {
    return {};
  }
  const std::span<const std::uint8_t> record = bytes.subspan(at);
  if (key != nullptr && !std::ranges::equal(record.first(kKeyBytes), KeyBytes(*key))) {
    return {};
  }
  const std::size_t length = core::LoadLe16(record, kKeyBytes);
  // An interrupted erase of a group's first sector can leave the header and a
  // slot whole but damage the record. In the default shape, that sector also
  // holds the start of the first record, up to the glyph's advance.
  if (length == 0 || length > kMostValueBytes || length > record.size() - kRecordOverhead) {
    return {};
  }
  const std::size_t tail = kRecordHeadBytes + length;
  if (record[tail + kRecordTailBytes - 1] != kEndMark ||
      core::LoadLe32(record, tail) != core::Crc32(record.first(tail))) {
    return {};
  }
  return record.subspan(kRecordHeadBytes, length);
}

GlyphStore::Probe GlyphStore::Search(std::size_t group, const GlyphKey& key, std::uint32_t mixed) noexcept {
  Probe probe;
  const std::span<const std::uint8_t> bytes = Group(group);
  probe.open = HasHeader(bytes);
  if (!probe.open) {
    return probe;
  }
  const auto tag = static_cast<std::uint16_t>(mixed & 0xFFFFU);
  std::size_t slot = (mixed >> 16U) % slots_;
  const std::uint32_t most = std::min<std::uint32_t>(kMostProbes, static_cast<std::uint32_t>(slots_));
  for (std::uint32_t probes = 0; probes < most; ++probes) {
    ++steps_;
    const std::span<const std::uint8_t> entry = bytes.subspan(kHeaderBytes + slot * kSlotBytes, kSlotBytes);
    if (IsErased(entry)) {
      // Put() uses the first erased slot that the search meets, so no later
      // slot holds the key.
      probe.freeSlot = slot;
      probe.hasFree = true;
      return probe;
    }
    if (core::LoadLe16(entry, 0) == tag) {
      probe.value = ValueAt(bytes, slot, &key);
      if (!probe.value.empty()) {
        return probe;
      }
    }
    slot = slot + 1 == slots_ ? 0 : slot + 1;
  }
  return probe;
}

std::span<const std::uint8_t> GlyphStore::Find(const GlyphKey& key) noexcept {
  steps_ = 0;
  if (!IsOpen()) {
    return {};
  }
  const std::uint32_t checksum = core::Crc32(KeyBytes(key));
  const std::uint32_t mixed = Mixed(checksum);
  const std::size_t own = checksum % groups_;
  const std::size_t next = own + 1 == groups_ ? 0 : own + 1;
  for (const std::size_t group : {own, next}) {
    const Probe probe = Search(group, key, mixed);
    if (!probe.value.empty()) {
      lastGroup_ = group;
      return probe.value;
    }
    if (next == own) {
      break;
    }
  }
  return {};
}

std::size_t GlyphStore::AppendPoint(std::size_t group, bool open) noexcept {
  const std::span<const std::uint8_t> bytes = Group(group);
  if (ends_[group] != 0) {
    return ends_[group] == kNoRoom ? (open ? bytes.size() : 0) : std::size_t{ends_[group]} * kUnit;
  }
  // In an open group, the next record follows the last written byte, even if
  // that byte belongs to an interrupted write. A complete record ends in
  // kEndMark, which differs from an erased byte. The store writes a header only
  // into a group that is completely erased.
  const std::size_t written = open ? std::max(WrittenBytes(bytes), tableEnd_) : WrittenBytes(bytes);
  if (!open && written != 0) {
    ends_[group] = kNoRoom;
    return 0;
  }
  const std::size_t at = open ? RoundUp(written) : tableEnd_;
  if (at >= bytes.size()) {
    ends_[group] = kNoRoom;
    return bytes.size();
  }
  ends_[group] = static_cast<std::uint16_t>(at / kUnit);
  return at;
}

bool GlyphStore::WriteChecked(std::size_t at, std::span<const std::uint8_t> bytes) noexcept {
  return flash_->Write(at, bytes) && std::ranges::equal(flash_->Bytes().subspan(at, bytes.size()), bytes);
}

GlyphStoreStatus GlyphStore::Store(std::size_t group, const Probe& probe, std::uint32_t mixed, const GlyphKey& key,
                                   std::span<const std::uint8_t> head, std::span<const std::uint8_t> body) noexcept {
  const std::size_t length = head.size() + body.size();
  const std::size_t recordBytes = kRecordOverhead + length;
  const std::size_t base = group * groupBytes_;
  const std::size_t at = AppendPoint(group, probe.open);
  if (at == 0 || recordBytes > groupBytes_ - std::min(at, groupBytes_)) {
    return GlyphStoreStatus::kFull;
  }
  // If a write below fails, the next Put() must scan the group again.
  ends_[group] = 0;
  std::size_t slot = probe.freeSlot;
  if (!probe.open) {
    std::array<std::uint8_t, kHeaderBytes> header{};
    for (std::size_t i = 0; i < header_.size(); ++i) {
      header[i] = header_[i];
      header[header_.size() + i] = static_cast<std::uint8_t>(~header_[i]);
    }
    if (!WriteChecked(base, header)) {
      return GlyphStoreStatus::kFailed;
    }
    slot = (mixed >> 16U) % slots_;
  }
  // The buffer combines the parts of a short record into one write.
  std::array<std::uint8_t, kWriteBytes> buffer{};
  std::size_t held = 0;
  std::size_t written = 0;
  const auto flush = [this, &buffer, &held, &written, base, at]() noexcept {
    const bool ok = WriteChecked(base + at + written, std::span<const std::uint8_t>(buffer).first(held));
    written += held;
    held = 0;
    return ok;
  };
  const auto add = [&buffer, &held, &flush](std::span<const std::uint8_t> bytes) noexcept {
    while (!bytes.empty()) {
      const std::size_t part = std::min(bytes.size(), buffer.size() - held);
      std::ranges::copy(bytes.first(part), buffer.begin() + static_cast<std::ptrdiff_t>(held));
      held += part;
      bytes = bytes.subspan(part);
      if (held == buffer.size() && !flush()) {
        return false;
      }
    }
    return true;
  };
  std::array<std::uint8_t, kRecordHeadBytes> recordHead{};
  std::ranges::copy(KeyBytes(key), recordHead.begin());
  core::StoreLe16(recordHead, kKeyBytes, static_cast<std::uint16_t>(length));
  std::array<std::uint8_t, kRecordTailBytes> tail{};
  const std::uint32_t crc = core::Crc32(head, core::Crc32(recordHead));
  core::StoreLe32(tail, 0, core::Crc32(body, crc));
  tail.back() = kEndMark;
  if (!add(recordHead) || !add(head) || !add(body) || !add(tail) || (held != 0 && !flush())) {
    return GlyphStoreStatus::kFailed;
  }
  // Write the slot last, because it makes the record findable.
  std::array<std::uint8_t, kSlotBytes> entry{};
  core::StoreLe16(entry, 0, static_cast<std::uint16_t>(mixed & 0xFFFFU));
  core::StoreLe16(entry, 2, static_cast<std::uint16_t>(at / kUnit));
  for (std::size_t i = 0; i < kSlotBytes / 2; ++i) {
    entry[kSlotBytes / 2 + i] = static_cast<std::uint8_t>(~entry[i]);
  }
  if (!WriteChecked(base + kHeaderBytes + slot * kSlotBytes, entry)) {
    return GlyphStoreStatus::kFailed;
  }
  const std::size_t end = RoundUp(at + recordBytes);
  ends_[group] = end < groupBytes_ ? static_cast<std::uint16_t>(end / kUnit) : kNoRoom;
  lastGroup_ = group;
  return GlyphStoreStatus::kOk;
}

GlyphStoreStatus GlyphStore::Put(const GlyphKey& key, std::span<const std::uint8_t> head,
                                 std::span<const std::uint8_t> body) noexcept {
  steps_ = 0;
  if (!IsOpen()) {
    return GlyphStoreStatus::kNotOpen;
  }
  const std::size_t length = head.size() + body.size();
  if (length == 0 || length > kMostValueBytes || kRecordOverhead + length > groupBytes_ - tableEnd_) {
    return GlyphStoreStatus::kBadValue;
  }
  const std::uint32_t checksum = core::Crc32(KeyBytes(key));
  const std::uint32_t mixed = Mixed(checksum);
  const std::size_t own = checksum % groups_;
  const std::size_t next = own + 1 == groups_ ? 0 : own + 1;
  const Probe first = Search(own, key, mixed);
  const Probe second = next == own ? Probe{} : Search(next, key, mixed);
  if (!first.value.empty() || !second.value.empty()) {
    lastGroup_ = first.value.empty() ? next : own;
    return GlyphStoreStatus::kPresent;
  }
  // A group can store the value if it has the store's header and a free slot,
  // or if the whole group is erased, which AppendPoint() checks.
  if (first.hasFree || !first.open) {
    const GlyphStoreStatus status = Store(own, first, mixed, key, head, body);
    if (status != GlyphStoreStatus::kFull) {
      return status;
    }
  }
  if (next != own && (second.hasFree || !second.open)) {
    const GlyphStoreStatus status = Store(next, second, mixed, key, head, body);
    return status == GlyphStoreStatus::kOk ? GlyphStoreStatus::kAside : status;
  }
  return GlyphStoreStatus::kFull;
}

GlyphStoreStatus GlyphStore::EraseStep(std::size_t group) noexcept {
  if (!IsOpen()) {
    return GlyphStoreStatus::kNotOpen;
  }
  if (group >= groups_) {
    return GlyphStoreStatus::kBadShape;
  }
  ends_[group] = 0;
  const std::span<const std::uint8_t> bytes = Group(group);
  const std::size_t sectors = groupBytes_ / kSectorBytes;
  bool erased = false;
  for (std::size_t sector = 0; sector < sectors; ++sector) {
    if (IsErased(bytes.subspan(sector * kSectorBytes, kSectorBytes))) {
      continue;
    }
    if (erased) {
      return GlyphStoreStatus::kMore;
    }
    if (!flash_->Erase(group * sectors + sector)) {
      return GlyphStoreStatus::kFailed;
    }
    erased = true;
  }
  return GlyphStoreStatus::kOk;
}

GlyphStoreGroup GlyphStore::Describe(std::size_t group) const noexcept {
  GlyphStoreGroup described;
  if (!IsOpen() || group >= groups_) {
    return described;
  }
  const std::span<const std::uint8_t> bytes = Group(group);
  const std::size_t written = WrittenBytes(bytes);
  if (written == 0) {
    described.state = GlyphStoreGroup::State::kErased;
    described.bytesFree = static_cast<std::uint32_t>(bytes.size());
    return described;
  }
  if (!HasHeader(bytes)) {
    return described;
  }
  described.state = GlyphStoreGroup::State::kOpen;
  for (std::size_t slot = 0; slot < slots_; ++slot) {
    if (!IsErased(bytes.subspan(kHeaderBytes + slot * kSlotBytes, kSlotBytes))) {
      ++described.slotsWritten;
      if (!ValueAt(bytes, slot, nullptr).empty()) {
        ++described.values;
      }
    }
  }
  const std::size_t used = std::min(RoundUp(std::max(written, tableEnd_)), bytes.size());
  described.bytesUsed = static_cast<std::uint32_t>(used);
  described.bytesFree = static_cast<std::uint32_t>(bytes.size() - used);
  return described;
}

std::array<std::uint8_t, StoredGlyph::kHeadBytes> StoredGlyph::Head() const noexcept {
  std::array<std::uint8_t, kHeadBytes> head{};
  core::StoreLe16(head, 0, advance);
  head[2] = width;
  head[3] = height;
  head[4] = static_cast<std::uint8_t>(left);
  head[5] = static_cast<std::uint8_t>(top);
  head[6] = static_cast<std::uint8_t>(leftMoved);
  head[7] = static_cast<std::uint8_t>(rightMoved);
  return head;
}

bool StoredGlyph::Read(std::span<const std::uint8_t> value, StoredGlyph& glyph) noexcept {
  if (value.size() < kHeadBytes || value.size() - kHeadBytes != PictureBytes(value[2], value[3])) {
    return false;
  }
  glyph.advance = core::LoadLe16(value, 0);
  glyph.width = value[2];
  glyph.height = value[3];
  glyph.left = static_cast<std::int8_t>(value[4]);
  glyph.top = static_cast<std::int8_t>(value[5]);
  glyph.leftMoved = static_cast<std::int8_t>(value[6]);
  glyph.rightMoved = static_cast<std::int8_t>(value[7]);
  glyph.picture = value.subspan(kHeadBytes);
  return true;
}

}  // namespace bn::draw

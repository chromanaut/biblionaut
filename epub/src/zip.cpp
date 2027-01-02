#include "epub/zip.h"

#include <algorithm>
#include <array>
#include <expected>

#include "core/checksum.h"
#include "core/endian.h"
#include "core/metrics.h"
#include "core/text.h"

namespace bn::epub {

namespace {

using core::LoadLe16;
using core::LoadLe32;

// The signatures of the three kinds of record, and the length of each record
// before its variable-length fields.
constexpr std::uint32_t kEndRecordSignature = 0x06054B50;
constexpr std::uint32_t kDirectorySignature = 0x02014B50;
constexpr std::uint32_t kLocalSignature = 0x04034B50;
constexpr std::size_t kEndRecordBytes = 22;
constexpr std::size_t kDirectoryRecordBytes = 46;
constexpr std::size_t kNameLengthOffset = 28;
constexpr std::size_t kLocalHeaderBytes = 30;

// The longest comment that can follow the end record.
constexpr std::uint32_t kMaxCommentBytes = 65535;

// The values that ZIP64 puts in a field whose real value is too big for it. The
// file then stores the real value elsewhere.
constexpr std::uint32_t kZip64Count = 0xFFFF;
constexpr std::uint32_t kZip64Value = 0xFFFFFFFF;

// The flag bits of an entry that has encrypted data, or a file that has an
// encrypted directory.
constexpr std::uint32_t kEncryptedFlags = 0x0001U | 0x0040U | 0x2000U;

core::Counter zipFinds{"zip_finds"};      // Searches for an entry by name.
core::Counter zipRecords{"zip_records"};  // Directory records read from the file.

// Returns whether `record`, at `offset` in a file of `fileSize` bytes, can be
// the end record: it has the signature, and its comment fits in the file.
bool IsEndRecord(std::span<const std::uint8_t> record, std::uint64_t offset, std::uint32_t fileSize) noexcept {
  return LoadLe32(record, 0) == kEndRecordSignature && offset + kEndRecordBytes + LoadLe16(record, 20) <= fileSize;
}

ZipStatus FromInflater(core::Inflater::Status status) noexcept {
  switch (status) {
    case core::Inflater::Status::kSourceFailed:
      return ZipStatus::kStorageFailed;
    case core::Inflater::Status::kNoWindow:
      return ZipStatus::kNoWindow;
    default:
      return ZipStatus::kDamaged;
  }
}

}  // namespace

// zip.h states this limit.
static_assert(sizeof(ZipEntryReader) < 3072);

const char* ZipStatusName(ZipStatus status) noexcept {
  switch (status) {
    case ZipStatus::kOk:
      return "ok";
    case ZipStatus::kEnd:
      return "end";
    case ZipStatus::kNotFound:
      return "not found";
    case ZipStatus::kNotOpen:
      return "not open";
    case ZipStatus::kNotZip:
      return "not a zip file";
    case ZipStatus::kDamaged:
      return "damaged";
    case ZipStatus::kBadChecksum:
      return "bad checksum";
    case ZipStatus::kUnsupported:
      return "unsupported";
    case ZipStatus::kStorageFailed:
      return "storage failed";
    case ZipStatus::kNoWindow:
      return "no window";
    case ZipStatus::kMore:
      return "more";
  }
  return "unknown";
}

// ---- The directory ----

// One record of the directory.
struct ZipArchive::Record {
  ZipEntry entry;
  std::uint32_t next = 0;   // The offset of the next record.
  bool needsZip64 = false;  // Whether the record stores its sizes or its offset elsewhere, as ZIP64 does.
};

ZipStatus ZipArchive::Open(core::BlockFile& file) noexcept {
  Close();
  ZipStatus status = ZipStatus::kMore;
  while (status == ZipStatus::kMore) {
    status = OpenStep(file);
  }
  return status;
}

ZipStatus ZipArchive::OpenStep(core::BlockFile& file) noexcept {
  const std::uint32_t resume = IsOpen() ? 0 : searchOffset_;
  Close();
  if (!file.IsOpen()) {
    return ZipStatus::kNotOpen;
  }
  // Search backwards so the first match wins, even if a comment contains
  // another signature. Each step considers one aligned group of starts.
  constexpr std::uint32_t kStarts = 256;
  constexpr std::uint32_t kOverlap = kEndRecordBytes - 1;
  const auto size = file.Size();
  if (size < kEndRecordBytes) {
    return ZipStatus::kNotZip;
  }
  constexpr std::uint32_t kReach = kMaxCommentBytes + kEndRecordBytes;
  const auto first = size > kReach ? size - kReach : 0;
  const auto end = resume == 0 ? size - kOverlap : resume;
  if (end <= first || end > size - kOverlap) {
    return ZipStatus::kNotZip;
  }
  const auto begin = std::max(first, ((end - 1) / kStarts) * kStarts);
  const auto count = end - begin;
  std::array<std::uint8_t, kStarts + kOverlap> chunk{};
  const auto bytes = std::span(chunk).first(count + kOverlap);
  // On subsequent steps take the overlap from the block still in the
  // file buffer before moving back to the preceding block.
  const bool read = resume == 0 ? file.ReadAt(begin, bytes)
                                : file.ReadAt(end, bytes.last(kOverlap)) && file.ReadAt(begin, bytes.first(count));
  if (!read) {
    return ZipStatus::kStorageFailed;
  }
  std::uint32_t recordOffset = end;
  do {
    --recordOffset;
    if (IsEndRecord(bytes.subspan(recordOffset - begin), recordOffset, size)) {
      return OpenDirectory(file, bytes.subspan(recordOffset - begin, kEndRecordBytes), recordOffset);
    }
  } while (recordOffset > begin);
  if (begin == first) {
    return ZipStatus::kNotZip;
  }
  searchOffset_ = begin;
  return ZipStatus::kMore;
}

ZipStatus ZipArchive::OpenDirectory(core::BlockFile& file, std::span<const std::uint8_t> record,
                                    std::uint32_t recordOffset) noexcept {
  const std::uint32_t disk = LoadLe16(record, 4);
  const std::uint32_t directoryDisk = LoadLe16(record, 6);
  const std::uint32_t entriesHere = LoadLe16(record, 8);
  const std::uint32_t entries = LoadLe16(record, 10);
  const std::uint32_t directorySize = LoadLe32(record, 12);
  const std::uint32_t directoryOffset = LoadLe32(record, 16);
  if (entries == kZip64Count || entriesHere == kZip64Count || directorySize == kZip64Value ||
      directoryOffset == kZip64Value) {
    return ZipStatus::kUnsupported;
  }
  // The file is one of several parts.
  if (disk != 0 || directoryDisk != 0 || entriesHere != entries) {
    return ZipStatus::kUnsupported;
  }
  // The directory must end before the end record, and have room for the number
  // of records that the end record states.
  if (std::uint64_t{directoryOffset} + directorySize > recordOffset ||
      std::uint64_t{entries} * kDirectoryRecordBytes > directorySize) {
    return ZipStatus::kDamaged;
  }
  file_ = &file;
  directoryOffset_ = directoryOffset;
  directoryEnd_ = directoryOffset + directorySize;
  entryCount_ = entries;
  searchOffset_ = directoryOffset;
  searchIndex_ = 0;
  return ZipStatus::kOk;
}

void ZipArchive::Close() noexcept {
  file_ = nullptr;
  directoryOffset_ = 0;
  directoryEnd_ = 0;
  entryCount_ = 0;
  searchOffset_ = 0;
  searchIndex_ = 0;
}

std::expected<ZipArchive::Record, ZipStatus> ZipArchive::ReadRecord(std::uint32_t offset) noexcept {
  if (offset < directoryOffset_ || std::uint64_t{offset} + kDirectoryRecordBytes > directoryEnd_) {
    return std::unexpected(ZipStatus::kDamaged);
  }
  std::array<std::uint8_t, kDirectoryRecordBytes> bytes{};
  if (!file_->ReadAt(offset, bytes)) {
    return std::unexpected(ZipStatus::kStorageFailed);
  }
  zipRecords.Add();
  if (LoadLe32(bytes, 0) != kDirectorySignature) {
    return std::unexpected(ZipStatus::kDamaged);
  }
  Record record;
  ZipEntry& entry = record.entry;
  entry.flags = LoadLe16(bytes, 8);
  entry.method = LoadLe16(bytes, 10);
  entry.crc32 = LoadLe32(bytes, 16);
  entry.compressedSize = LoadLe32(bytes, 20);
  entry.size = LoadLe32(bytes, 24);
  entry.nameLength = LoadLe16(bytes, kNameLengthOffset);
  entry.headerOffset = LoadLe32(bytes, 42);
  // The record has two more variable-length fields after the name, which this
  // code ignores.
  const std::uint64_t next =
      std::uint64_t{offset} + kDirectoryRecordBytes + entry.nameLength + LoadLe16(bytes, 30) + LoadLe16(bytes, 32);
  if (next > directoryEnd_) {
    return std::unexpected(ZipStatus::kDamaged);
  }
  record.next = static_cast<std::uint32_t>(next);
  record.needsZip64 =
      entry.compressedSize == kZip64Value || entry.size == kZip64Value || entry.headerOffset == kZip64Value;
  return record;
}

ZipStatus ZipArchive::NameIs(std::uint32_t offset, std::string_view name) noexcept {
  std::array<std::uint8_t, 64> piece{};
  std::size_t done = 0;
  while (done < name.size()) {
    const std::size_t count = std::min(piece.size(), name.size() - done);
    const auto at = static_cast<std::uint32_t>(offset + kDirectoryRecordBytes + done);
    if (!file_->ReadAt(at, std::span(piece).first(count))) {
      return ZipStatus::kStorageFailed;
    }
    const auto same = [](std::uint8_t byte, char ch) {
      return core::AsciiLower(static_cast<char>(byte)) == core::AsciiLower(ch);
    };
    if (!std::equal(piece.begin(), piece.begin() + static_cast<std::ptrdiff_t>(count),
                    name.begin() + static_cast<std::ptrdiff_t>(done), same)) {
      return ZipStatus::kNotFound;
    }
    done += count;
  }
  return ZipStatus::kOk;
}

std::expected<ZipEntry, ZipStatus> ZipArchive::Find(std::string_view name) noexcept {
  Search search;
  ZipEntry entry;
  for (;;) {
    const ZipStatus status = FindStep(name, search, entry);
    if (status == ZipStatus::kOk) {
      return entry;
    }
    if (status != ZipStatus::kMore) {
      return std::unexpected(status);
    }
  }
}

ZipStatus ZipArchive::FindStep(std::string_view name, Search& search, ZipEntry& entry) noexcept {
  if (!IsOpen()) {
    return ZipStatus::kNotOpen;
  }
  if (search.examined == 0) {
    zipFinds.Add();
    search.offset = searchOffset_;
    search.index = searchIndex_;
  }
  for (std::uint32_t records = 0; records < kRecordsPerFindStep; ++records) {
    if (search.examined >= entryCount_) {
      return ZipStatus::kNotFound;
    }
    if (search.index >= entryCount_) {
      // Wrap around to the first entry. If the step has already read a record,
      // it ends here, because the next read is elsewhere in the file.
      search.offset = directoryOffset_;
      search.index = 0;
      if (records > 0) {
        return ZipStatus::kMore;
      }
    }
    const std::expected<Record, ZipStatus> record = ReadRecord(search.offset);
    if (!record) {
      return record.error();
    }
    ++search.examined;
    if (record->entry.nameLength == name.size()) {
      const ZipStatus same = NameIs(search.offset, name);
      if (same == ZipStatus::kOk) {
        searchOffset_ = record->next;
        searchIndex_ = search.index + 1;
        if (record->needsZip64) {
          return ZipStatus::kUnsupported;
        }
        entry = record->entry;
        return ZipStatus::kOk;
      }
      if (same != ZipStatus::kNotFound) {
        return same;
      }
    }
    // Leave the next record for another step if its header or a matching
    // name could cross the block boundary. Always finish the first record,
    // even when it straddles two blocks, so every step makes progress.
    const auto left = kDirectoryBytesPerFindStep - search.offset % kDirectoryBytesPerFindStep;
    const auto nextHeaderEnd = (record->next - search.offset) + kDirectoryRecordBytes;
    search.offset = record->next;
    ++search.index;
    if (nextHeaderEnd > left || name.size() > left - nextHeaderEnd) {
      break;
    }
  }
  return search.examined >= entryCount_ ? ZipStatus::kNotFound : ZipStatus::kMore;
}

bool ZipArchive::CanReadInStep(const Cursor& first, const Cursor& next, std::size_t nameBytes) const noexcept {
  if (first.index == next.index || next.index >= entryCount_) {
    return true;  // Always make progress, even if the first record spans two blocks.
  }
  if (next.index - first.index >= kRecordsPerFindStep) {
    return false;
  }
  // The header gives the actual length. Reserving room for the longest
  // name would leave several short records at the end of each block to
  // take a step each.
  const auto bytes = file_->BufferedAt(next.offset);
  return bytes.size() >= kDirectoryRecordBytes &&
         std::min<std::size_t>(nameBytes, LoadLe16(bytes, kNameLengthOffset)) <= bytes.size() - kDirectoryRecordBytes;
}

ZipStatus ZipArchive::Next(Cursor& cursor, ZipEntry& entry, std::span<char> name) noexcept {
  if (!IsOpen()) {
    return ZipStatus::kNotOpen;
  }
  if (cursor.index >= entryCount_) {
    return ZipStatus::kEnd;
  }
  const std::uint32_t offset = RecordOffset(cursor);
  const std::expected<Record, ZipStatus> record = ReadRecord(offset);
  if (!record) {
    return record.error();
  }
  const std::size_t count = std::min<std::size_t>(name.size(), record->entry.nameLength);
  if (count > 0) {
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): characters, read as the bytes they are.
    const std::span<std::uint8_t> bytes(reinterpret_cast<std::uint8_t*>(name.data()), count);
    if (!file_->ReadAt(offset + static_cast<std::uint32_t>(kDirectoryRecordBytes), bytes)) {
      return ZipStatus::kStorageFailed;
    }
  }
  cursor.offset = record->next;
  ++cursor.index;
  entry = record->entry;
  return record->needsZip64 ? ZipStatus::kUnsupported : ZipStatus::kOk;
}

bool ZipArchive::EntryIsBuffered(std::uint32_t record) const noexcept {
  return IsOpen() && file_->BufferedAt(record).size() >= kDirectoryRecordBytes;
}

std::expected<ZipEntry, ZipStatus> ZipArchive::ReadEntry(std::uint32_t record) noexcept {
  if (!IsOpen()) {
    return std::unexpected(ZipStatus::kNotOpen);
  }
  const std::expected<Record, ZipStatus> read = ReadRecord(record);
  if (!read) {
    return std::unexpected(read.error());
  }
  if (read->needsZip64) {
    return std::unexpected(ZipStatus::kUnsupported);
  }
  return read->entry;
}

// ---- One entry ----

void ZipEntryReader::Raw::Start(core::BlockFile& file, std::uint32_t offset, std::uint32_t length) noexcept {
  file_ = &file;
  position_ = offset;
  left_ = length;
}

std::ptrdiff_t ZipEntryReader::Raw::Read(std::span<std::uint8_t> dst) noexcept {
  const std::size_t count = std::min<std::size_t>(dst.size(), left_);
  if (count == 0) {
    return 0;
  }
  // The caller may have used the file since the last call.
  if (file_ == nullptr || !file_->Seek(position_)) {
    return kError;
  }
  const std::ptrdiff_t read = file_->Read(dst.first(count));
  if (read <= 0) {
    return kError;  // The file has changed: it ends before the size that it had.
  }
  position_ += static_cast<std::uint32_t>(read);
  left_ -= static_cast<std::uint32_t>(read);
  return read;
}

ZipEntryReader::ZipEntryReader(std::span<std::uint8_t> window) noexcept
    : inflater_(raw_, window), hasWindow_(window.size() >= core::Inflater::kWindowBytes) {}

void ZipDirectorySum::Begin(const ZipArchive& archive, core::BlockFile& file, std::span<std::uint8_t> page) noexcept {
  file_ = &file;
  page_ = page;
  at_ = archive.DirectoryOffset();
  end_ = at_ + archive.DirectoryBytes();
  checksum_ = 0;
  running_ = archive.IsOpen() && file.IsOpen() && !page.empty();
  status_ = running_ ? ZipStatus::kOk : ZipStatus::kNotOpen;
}

bool ZipDirectorySum::Step() noexcept {
  if (!running_) {
    return false;
  }
  if (at_ < end_) {
    // Read only to the end of the file's current block, so that a step makes
    // one read of storage.
    const auto block = static_cast<std::uint32_t>(page_.size());
    const std::uint32_t count = std::min<std::uint32_t>(end_ - at_, block - (at_ % block));
    if (!file_->ReadAt(at_, page_.first(count))) {
      status_ = ZipStatus::kStorageFailed;
      running_ = false;
      return false;
    }
    checksum_ = core::Crc32(page_.first(count), checksum_);
    at_ += count;
  }
  running_ = at_ < end_;
  return running_;
}

namespace {

struct LocalHeader {
  std::uint16_t nameLength;
  std::uint16_t extraLength;

  std::uint64_t DataOffset(const ZipEntry& entry) const noexcept {
    return std::uint64_t{entry.headerOffset} + kLocalHeaderBytes + nameLength + extraLength;
  }
};

// A header can span two blocks. Copy the name before leaving the header
// so opening an entry by its position never has to fetch either block again.
std::expected<LocalHeader, ZipStatus> ReadLocalHeader(core::BlockFile& file, const ZipEntry& entry,
                                                      std::span<char> name) noexcept {
  if (!file.IsOpen()) {
    return std::unexpected(ZipStatus::kNotOpen);
  }
  const std::uint32_t fileSize = file.Size();
  if (std::uint64_t{entry.headerOffset} + kLocalHeaderBytes > fileSize) {
    return std::unexpected(ZipStatus::kDamaged);
  }
  std::array<std::uint8_t, kLocalHeaderBytes> header{};
  if (!file.ReadAt(entry.headerOffset, header)) {
    return std::unexpected(ZipStatus::kStorageFailed);
  }
  if (LoadLe32(header, 0) != kLocalSignature) {
    return std::unexpected(ZipStatus::kDamaged);
  }
  const std::uint16_t nameLength = LoadLe16(header, 26);
  if (std::uint64_t{entry.headerOffset} + kLocalHeaderBytes + nameLength > fileSize) {
    return std::unexpected(ZipStatus::kDamaged);
  }
  const std::size_t wanted = std::min<std::size_t>(nameLength, name.size());
  // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): characters as the bytes they are.
  const std::span<std::uint8_t> bytes(reinterpret_cast<std::uint8_t*>(name.data()), wanted);
  if (wanted != 0 && !file.ReadAt(entry.headerOffset + static_cast<std::uint32_t>(kLocalHeaderBytes), bytes)) {
    return std::unexpected(ZipStatus::kStorageFailed);
  }
  return LocalHeader{.nameLength = nameLength, .extraLength = LoadLe16(header, 28)};
}

ZipStatus CheckEntry(const ZipEntry& entry, bool hasWindow) noexcept {
  if ((std::uint32_t{entry.flags} & kEncryptedFlags) != 0 ||
      (entry.method != kZipStored && entry.method != kZipDeflated)) {
    return ZipStatus::kUnsupported;
  }
  if (entry.method == kZipStored && entry.compressedSize != entry.size) {
    return ZipStatus::kDamaged;
  }
  if (entry.method == kZipDeflated && !hasWindow) {
    return ZipStatus::kNoWindow;
  }
  return ZipStatus::kOk;
}

}  // namespace

std::expected<std::size_t, ZipStatus> ReadZipEntryName(core::BlockFile& file, const ZipEntry& entry,
                                                       std::span<char> name) noexcept {
  const auto header = ReadLocalHeader(file, entry, name);
  if (!header) {
    return std::unexpected(header.error());
  }
  return header->nameLength;
}

ZipStatus ZipEntryReader::Open(core::BlockFile& file, const ZipEntry& entry) noexcept {
  finished_ = false;
  remaining_ = 0;
  status_ = file.IsOpen() ? CheckEntry(entry, hasWindow_) : ZipStatus::kNotOpen;
  if (status_ != ZipStatus::kOk) {
    return status_;
  }
  const auto header = ReadLocalHeader(file, entry, {});
  status_ = header ? Start(file, entry, header->DataOffset(entry)) : header.error();
  return status_;
}

ZipStatus ZipEntryReader::OpenWithName(core::BlockFile& file, const ZipEntry& entry, std::span<char> name,
                                       std::size_t& length) noexcept {
  finished_ = false;
  remaining_ = 0;
  length = 0;
  const auto header = ReadLocalHeader(file, entry, name);
  if (!header) {
    status_ = header.error();
    return status_;
  }
  length = std::min<std::size_t>(header->nameLength, name.size());
  status_ = length < header->nameLength ? ZipStatus::kUnsupported : CheckEntry(entry, hasWindow_);
  if (status_ == ZipStatus::kOk) {
    status_ = Start(file, entry, header->DataOffset(entry));
  }
  return status_;
}

ZipStatus ZipEntryReader::Start(core::BlockFile& file, const ZipEntry& entry, std::uint64_t dataOffset) noexcept {
  if (dataOffset + entry.compressedSize > file.Size()) {
    return ZipStatus::kDamaged;
  }
  raw_.Start(file, static_cast<std::uint32_t>(dataOffset), entry.compressedSize);
  deflated_ = entry.method == kZipDeflated;
  if (deflated_) {
    inflater_.Reset(raw_);
  }
  remaining_ = entry.size;
  crc_ = 0;
  expectedCrc_ = entry.crc32;
  return ZipStatus::kOk;
}

std::ptrdiff_t ZipEntryReader::Fail(ZipStatus status) noexcept {
  if (status_ == ZipStatus::kOk) {
    status_ = status;
  }
  return kError;
}

// Checks the end of the entry, after Read() has returned every byte that the
// directory records: the data must end there, and have the recorded checksum.
void ZipEntryReader::Finish() noexcept {
  finished_ = true;
  if (deflated_) {
    std::array<std::uint8_t, 1> more{};
    const std::ptrdiff_t read = inflater_.Read(more);
    if (read > 0) {
      status_ = ZipStatus::kDamaged;  // The data holds more than the directory records.
      return;
    }
    if (read < 0) {
      status_ = FromInflater(inflater_.CurrentStatus());
      return;
    }
  }
  if (crc_ != expectedCrc_) {
    status_ = ZipStatus::kBadChecksum;
  }
}

std::ptrdiff_t ZipEntryReader::Read(std::span<std::uint8_t> dst) noexcept {
  if (status_ != ZipStatus::kOk) {
    return kError;
  }
  if (!finished_ && remaining_ == 0) {
    Finish();  // An empty entry.
    if (status_ != ZipStatus::kOk) {
      return kError;
    }
  }
  if (finished_ || dst.empty()) {
    return 0;
  }

  const std::span<std::uint8_t> wanted = dst.first(std::min<std::size_t>(dst.size(), remaining_));
  const std::ptrdiff_t read = deflated_ ? inflater_.Read(wanted) : raw_.Read(wanted);
  if (read < 0) {
    return Fail(deflated_ ? FromInflater(inflater_.CurrentStatus()) : ZipStatus::kStorageFailed);
  }
  if (read == 0) {
    return Fail(ZipStatus::kDamaged);  // The data holds less than the directory records.
  }
  const std::span<const std::uint8_t> got = wanted.first(static_cast<std::size_t>(read));
  crc_ = core::Crc32(got, crc_);
  remaining_ -= static_cast<std::uint32_t>(read);
  if (remaining_ == 0) {
    // Check now, so that Status() is correct as soon as Read() returns the last
    // byte. If the check fails, the next call returns kError.
    Finish();
  }
  return read;
}

}  // namespace bn::epub

#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <string_view>

#include "core/block_file.h"
#include "core/byte_source.h"
#include "core/inflate.h"

// Reads a ZIP file, such as an EPUB: finds its entries through the directory at
// the end of the file, and reads their data. docs/zip.md explains the design
// and the cost of a search.
//
// A damaged or malicious file is safe: every call returns a status, reads only
// within the file, and writes only within the caller's memory.
//
// The calls return kUnsupported for ZIP64, a file split into several parts, an
// encrypted entry, and a compression method other than DEFLATE.

namespace bn::epub {

// The result of an operation on a ZIP file.
enum class ZipStatus : std::uint8_t {
  kOk = 0,
  kEnd,            // Next(): the directory has no more entries.
  kNotFound,       // No entry has that name.
  kNotOpen,        // No file or entry is open for the operation.
  kNotZip,         // The file has no end record, so it is not a ZIP file.
  kDamaged,        // The file contradicts itself, or an entry's data does not inflate.
  kBadChecksum,    // An entry's bytes do not have the checksum that the directory records.
  kUnsupported,    // This code does not read this kind of ZIP file or entry (listed above).
  kStorageFailed,  // Storage failed to read the file.
  kNoWindow,       // The entry is compressed, and the caller provided no window.
  kMore,           // Call OpenStep() or FindStep() again to continue the search.
};

// Returns the name of a status, for diagnostics: "ok", "not found", "damaged",
// ...
const char* ZipStatusName(ZipStatus status) noexcept;

// The methods of storing an entry's data that this code reads.
inline constexpr std::uint16_t kZipStored = 0;    // Uncompressed.
inline constexpr std::uint16_t kZipDeflated = 8;  // Compressed with DEFLATE.

// The directory's record of one entry. It has no pointers, so a caller can keep
// it in memory or in a file, and read the entry later without finding it again.
// It stays valid until the ZIP file changes.
struct ZipEntry {
  std::uint32_t headerOffset = 0;    // The entry's offset in the file.
  std::uint32_t compressedSize = 0;  // The length of its data in the file.
  std::uint32_t size = 0;            // The length of its data once inflated.
  std::uint32_t crc32 = 0;           // The checksum of the inflated data.
  std::uint16_t method = 0;          // kZipStored, kZipDeflated, or a method that this code does not read.
  std::uint16_t flags = 0;           // The entry's general purpose bits, as the file has them.
  std::uint16_t nameLength = 0;      // The length of its name, in bytes.
};

// Finds the entries of a ZIP file. It keeps only the position of the directory,
// and reads the records from the file as a caller needs them.
//
// ZipArchive reads through a BlockFile that the caller has opened. Between
// calls, the caller may use that BlockFile for anything else, but every switch
// between the directory and an entry's data then reads a block of the file
// again. To alternate between them, open the file twice, with a separate
// BlockFile for the entries.
//
// Used by one task at a time.
class ZipArchive {
 public:
  // The position of Next() in the directory. A new Cursor is at the first
  // entry.
  struct Cursor {
    std::uint32_t offset = 0;
    std::uint32_t index = 0;
  };

  ZipArchive() noexcept = default;

  ZipArchive(const ZipArchive&) = delete;
  ZipArchive& operator=(const ZipArchive&) = delete;
  ~ZipArchive() = default;

  // Finds the ZIP directory. Keep `file` open while the archive uses it.
  // With a 4 KB buffer, Open() reads one or two blocks for a file without
  // a comment and makes at most 19 reads for any file.
  [[nodiscard]] ZipStatus Open(core::BlockFile& file) noexcept;
  // Checks up to 256 end record positions per call. A 4 KB buffer limits
  // each call to two storage reads. On kMore, pass the same file again
  // or call Close() to cancel the search.
  [[nodiscard]] ZipStatus OpenStep(core::BlockFile& file) noexcept;
  void Close() noexcept;
  bool IsOpen() const noexcept { return file_ != nullptr; }

  // The position of the directory in the file, and its length.
  std::uint32_t DirectoryOffset() const noexcept { return directoryOffset_; }
  std::uint32_t DirectoryBytes() const noexcept { return directoryEnd_ - directoryOffset_; }

  // The number of entries that the file records. It includes any folders that
  // the file lists, which are empty entries with names that end in '/'.
  std::uint32_t EntryCount() const noexcept { return entryCount_; }

  // Finds the entry with the name `name`. The names match if their bytes are
  // equal except for the case of ASCII letters, as in PathHash()
  // (epub/book_path.h).
  //
  // The search begins after the last entry found, and wraps around. A request
  // in the directory's order costs almost nothing. Any other request, or one
  // for a name that does not exist, can read the whole directory, which can
  // have tens of thousands of entries. Code that works in steps must call
  // FindStep() instead.
  //
  // If two names are equal, or differ only in case, the entry that Find()
  // returns depends on where the search began. The counters zip_finds and
  // zip_records count the searches and the records read.
  [[nodiscard]] std::expected<ZipEntry, ZipStatus> Find(std::string_view name) noexcept;

  // The progress of a search for one name. A new Search begins a search.
  struct Search {
    std::uint32_t offset = 0;    // The offset of the next record to examine.
    std::uint32_t index = 0;     // The number of that record in the directory.
    std::uint32_t examined = 0;  // How many records the search has examined.
  };
  // The record limit and the block size that FindStep() uses.
  static constexpr std::uint32_t kRecordsPerFindStep = 16;
  static constexpr std::uint32_t kDirectoryBytesPerFindStep = 4096;

  // Does one step of the search that Find() makes. Returns kMore if the search
  // has not ended: call FindStep() again with the same `name` and `search`. Any
  // other status is the result of the search, as from Find().
  //
  // A step stops before another record's 46-byte header and a possible
  // match for `name` would exceed the current block. It always examines
  // the first record even if it crosses the boundary. With 4 KB blocks
  // and names up to 512 bytes a step makes at most two storage reads.
  [[nodiscard]] ZipStatus FindStep(std::string_view name, Search& search, ZipEntry& entry) noexcept;

  // Save the initial cursor as `first`. While this returns true, call
  // Next() with a name buffer of `nameBytes` bytes. Stop on kEnd or error.
  // Each step reads up to kRecordsPerFindStep records. Only the first
  // record can require storage reads.
  bool CanReadInStep(const Cursor& first, const Cursor& next, std::size_t nameBytes) const noexcept;

  // Returns the entry at `cursor`, and advances the cursor, or returns kEnd.
  // Next() copies as much of the entry's name as fits into `name`, without a
  // terminator. entry.nameLength is the full length.
  //
  // If the entry needs ZIP64, Next() returns kUnsupported and still advances
  // the cursor.
  [[nodiscard]] ZipStatus Next(Cursor& cursor, ZipEntry& entry, std::span<char> name) noexcept;

  // Returns where the record that Next() would read at `cursor` begins in the
  // file. A caller can keep this position instead of the entry, and pass it to
  // ReadEntry().
  std::uint32_t RecordOffset(const Cursor& cursor) const noexcept {
    return cursor.index == 0 ? directoryOffset_ : cursor.offset;
  }

  // Returns true if the buffer holds the entire header for ReadEntry().
  bool EntryIsBuffered(std::uint32_t record) const noexcept;

  // Reads the entry whose record begins at `record`, a position from
  // RecordOffset(). Returns kUnsupported if the entry needs ZIP64. ReadEntry()
  // makes at most two reads of storage, and none if the BlockFile still holds
  // the record. Any other `record` is safe: ReadEntry() returns kDamaged, or
  // the entry that the bytes there describe.
  [[nodiscard]] std::expected<ZipEntry, ZipStatus> ReadEntry(std::uint32_t record) noexcept;

 private:
  struct Record;
  ZipStatus OpenDirectory(core::BlockFile& file, std::span<const std::uint8_t> record,
                          std::uint32_t recordOffset) noexcept;

  std::expected<Record, ZipStatus> ReadRecord(std::uint32_t offset) noexcept;
  // Returns kOk if the record at `offset` has the name `name`, except for the
  // case of ASCII letters, and kNotFound if not. The caller has compared the
  // lengths.
  ZipStatus NameIs(std::uint32_t offset, std::string_view name) noexcept;

  core::BlockFile* file_ = nullptr;
  std::uint32_t directoryOffset_ = 0;  // The directory's offset in the file.
  std::uint32_t directoryEnd_ = 0;     // The offset of the directory's end.
  std::uint32_t entryCount_ = 0;
  // During OpenStep(), excludes end record offsets at or above this value.
  // After opening, points to the entry after the last match.
  std::uint32_t searchOffset_ = 0;
  std::uint32_t searchIndex_ = 0;
};

// Computes the checksum of a ZIP file's directory: a CRC-32 (core/checksum.h)
// over its bytes in the file. The directory holds every entry's name, size, and
// checksum, so two files with the same directory checksum almost certainly hold
// the same entries.
//
// Call Begin(), and then Step() until it returns false. A step makes one read
// of storage, of at most page.size() bytes.
class ZipDirectorySum {
 public:
  // `archive` is an open ZIP file, and `file` is open on the same file. `file`
  // may be the BlockFile that the archive reads through. `page` is memory to
  // read into. `file` and `page` must stay valid until Step() returns false.
  void Begin(const ZipArchive& archive, core::BlockFile& file, std::span<std::uint8_t> page) noexcept;
  // Returns whether there is more to do.
  [[nodiscard]] bool Step() noexcept;
  // Returns kOk unless something failed: kStorageFailed if storage failed or
  // the file ends before its directory does, and kNotOpen if Begin() was not
  // called, or received a closed archive, a closed file, or an empty `page`.
  ZipStatus Status() const noexcept { return status_; }
  // The checksum, once Step() has returned false and Status() is kOk.
  std::uint32_t Checksum() const noexcept { return checksum_; }

 private:
  core::BlockFile* file_ = nullptr;
  std::span<std::uint8_t> page_;
  std::uint32_t at_ = 0;
  std::uint32_t end_ = 0;
  std::uint32_t checksum_ = 0;
  bool running_ = false;
  ZipStatus status_ = ZipStatus::kNotOpen;
};

// Reads the name of `entry` into `name`, from the header in front of the
// entry's data, because a ZipEntry does not hold its name. Returns the name's
// full length. If that is more than name.size(), `name` holds only the start of
// the name.
[[nodiscard]] std::expected<std::size_t, ZipStatus> ReadZipEntryName(core::BlockFile& file, const ZipEntry& entry,
                                                                     std::span<char> name) noexcept;

// Reads the data of one entry, and inflates it as the caller requests bytes. It
// never returns more bytes than the directory records for the entry. After the
// last byte, it checks that the data ends there, and that it has the checksum
// that the directory records. So the caller knows that an entry is sound only
// after it has read the entry to its end (Finished()).
//
// One ZipEntryReader can read any number of entries, one after another. It is
// almost 3 KB, and needs a window of core::Inflater::kWindowBytes: keep neither
// on a stack.
//
// Used by one task at a time. Between calls, the caller may use the BlockFile
// for anything else, at the cost of reading again what its buffer held.
class ZipEntryReader final : public core::ByteSource {
 public:
  // `window` may be empty if the caller reads only uncompressed entries. Open()
  // then rejects a compressed entry with kNoWindow.
  explicit ZipEntryReader(std::span<std::uint8_t> window) noexcept;

  ZipEntryReader(const ZipEntryReader&) = delete;
  ZipEntryReader& operator=(const ZipEntryReader&) = delete;
  ~ZipEntryReader() = default;

  // Begins to read `entry` from `file`, which must stay open while the caller
  // reads the entry. `file` may be a different BlockFile from the one that
  // found the entry, if it is open on the same ZIP file. Open() makes one or
  // two reads of storage, to find where the entry's data begins.
  [[nodiscard]] ZipStatus Open(core::BlockFile& file, const ZipEntry& entry) noexcept;

  // Opens the entry and copies its local name in one pass over the header.
  // Even for an unsupported entry, length gives the number of bytes copied.
  // Returns kUnsupported if the name did not fit and kStorageFailed if a
  // read failed. With 4 KB blocks and up to 512 bytes of room for the
  // name, this costs at most two storage reads.
  [[nodiscard]] ZipStatus OpenWithName(core::BlockFile& file, const ZipEntry& entry, std::span<char> name,
                                       std::size_t& length) noexcept;

  // Reads the next bytes of the entry into `dst`. It may return fewer than fit,
  // and returns 0 at the end of a sound entry. If the entry is damaged or
  // storage fails, Read() first returns the bytes before the fault, and then
  // kError. Status() returns the reason.
  [[nodiscard]] std::ptrdiff_t Read(std::span<std::uint8_t> dst) noexcept override;

  // Returns kOk until something fails, and then the reason.
  ZipStatus Status() const noexcept { return status_; }

  // Returns whether the caller has read the whole entry, and it is sound.
  bool Finished() const noexcept { return finished_ && status_ == ZipStatus::kOk; }

  // How many bytes of the entry are left to read.
  std::uint32_t Remaining() const noexcept { return remaining_; }

  // Makes the reader read the entry's compressed bytes from `staged` instead of
  // from the file. Returns a source that reads those bytes from the file. The
  // caller refills `staged` from that source between reads, so that Read()
  // itself does not use storage. Call it after Open(), before the first Read().
  // For an uncompressed entry, returns null and changes nothing.
  [[nodiscard]] core::ByteSource* StageInput(core::ByteSource& staged) noexcept {
    if (!deflated_) {
      return nullptr;
    }
    inflater_.Reset(staged);
    return &raw_;
  }

 private:
  // The entry's data as it is in the file. This source ends where the data
  // ends.
  class Raw final : public core::ByteSource {
   public:
    void Start(core::BlockFile& file, std::uint32_t offset, std::uint32_t length) noexcept;
    [[nodiscard]] std::ptrdiff_t Read(std::span<std::uint8_t> dst) noexcept override;

   private:
    core::BlockFile* file_ = nullptr;
    std::uint32_t position_ = 0;
    std::uint32_t left_ = 0;
  };

  ZipStatus Start(core::BlockFile& file, const ZipEntry& entry, std::uint64_t dataOffset) noexcept;
  void Finish() noexcept;
  std::ptrdiff_t Fail(ZipStatus status) noexcept;

  Raw raw_;
  core::Inflater inflater_;
  bool hasWindow_;
  bool deflated_ = false;
  bool finished_ = false;
  ZipStatus status_ = ZipStatus::kNotOpen;
  std::uint32_t remaining_ = 0;
  std::uint32_t crc_ = 0;
  std::uint32_t expectedCrc_ = 0;
};

}  // namespace bn::epub

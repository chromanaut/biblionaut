#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <string_view>

#include "core/block_file.h"
#include "core/byte_source.h"
#include "core/inflate.h"

// Reads a ZIP file, which is what an EPUB is: finds the entries in it, and
// reads what each one holds.
//
// A ZIP file ends with a directory: one record for each entry, which holds
// the entry's name, its sizes, its checksum and its position in the file.
// The code here relies on that directory alone, as ZIP readers do, and
// ignores the copy of those facts that precedes each entry's data.
//
// The code keeps no list of the entries in memory, however many there are:
// it finds an entry by reading through the directory in the file. See
// Find() for what that costs and how to keep the cost small.
//
// The code does not trust the file. Whatever bytes the file holds, every
// call here returns an answer, and no call reads from outside the file or
// writes outside the caller's memory.
//
// The code does not read the following, and reports each as kUnsupported:
// ZIP64 (a file with 65,535 entries or more, or with anything of 4 GB or
// more), a file split into several parts, an encrypted entry, and an entry
// compressed by any method other than DEFLATE. The EPUB standard forbids
// all of these except ZIP64, which it allows for a book that needs it.

namespace bn::epub {

// How an operation on a ZIP file ended.
enum class ZipStatus : std::uint8_t {
  kOk = 0,
  kEnd,            // Next(): there are no more entries.
  kNotFound,       // No entry has that name.
  kNotOpen,        // Nothing is open to perform the operation on.
  kNotZip,         // The file is not a ZIP file: it has no end record.
  kDamaged,        // The file is a ZIP file, but it contradicts itself, or an entry's data does not inflate.
  kBadChecksum,    // An entry's bytes do not have the checksum the directory records for them.
  kUnsupported,    // A ZIP file or an entry of a kind that this code does not read (listed above).
  kStorageFailed,  // Storage failed to read the file.
  kNoWindow,       // The entry is compressed, and the caller gave no window to inflate it with.
  kMore,           // FindStep(): the search has more of the directory to examine.
};

// The name of a status, for diagnostics: "ok", "not found", "damaged", ...
const char* ZipStatusName(ZipStatus status) noexcept;

// The methods of storing an entry's data that this code reads.
inline constexpr std::uint16_t kZipStored = 0;    // Uncompressed.
inline constexpr std::uint16_t kZipDeflated = 8;  // Compressed with DEFLATE.

// What the directory records about one entry. It is small and holds no
// pointers, so a caller can keep it, in memory or in a file, and use it
// later to read the entry without finding it again. It stays valid for as
// long as the ZIP file does not change.
struct ZipEntry {
  std::uint32_t headerOffset = 0;    // Where in the file the entry starts.
  std::uint32_t compressedSize = 0;  // The bytes it occupies in the file.
  std::uint32_t size = 0;            // The bytes it holds once read.
  std::uint32_t crc32 = 0;           // The checksum of those bytes.
  std::uint16_t method = 0;          // kZipStored, kZipDeflated, or a method that this code does not read.
  std::uint16_t flags = 0;           // The entry's "general purpose" bits, as they are in the file.
  std::uint16_t nameLength = 0;      // The bytes in its name.
};

// A ZIP file's directory.
//
// ZipArchive reads through a BlockFile that the caller has opened, and
// keeps only where the directory is. It is used by one task at a time, and
// that task must not be in the middle of another call on the same
// BlockFile.
//
// Between calls, the caller may use the BlockFile for anything, including
// reading an entry, but then each switch from an entry back to the
// directory reads a block of the file again. Where finding and reading
// alternate, open the file twice and use a separate BlockFile for the entries.
class ZipArchive {
 public:
  // The position that Next() has reached. A new Cursor is at the first entry.
  struct Cursor {
    std::uint32_t offset = 0;
    std::uint32_t index = 0;
  };

  ZipArchive() noexcept = default;

  ZipArchive(const ZipArchive&) = delete;
  ZipArchive& operator=(const ZipArchive&) = delete;
  ~ZipArchive() = default;

  // Finds the directory of the ZIP file open as `file`. The file must stay
  // open, and alive, while the ZipArchive is in use. Where the file is read
  // 4 KB at a time, Open() costs one or two reads of storage, or up to twenty
  // if the file does not end with the record that ends a directory, as when a
  // comment follows it.
  [[nodiscard]] ZipStatus Open(core::BlockFile& file) noexcept;
  void Close() noexcept;
  bool IsOpen() const noexcept { return file_ != nullptr; }

  // Where the directory is in the file, and how long it is.
  std::uint32_t DirectoryOffset() const noexcept { return directoryOffset_; }
  std::uint32_t DirectoryBytes() const noexcept { return directoryEnd_ - directoryOffset_; }

  // The number of entries that the file records. Directories count where
  // the file lists them: they are empty entries whose names end in '/'.
  std::uint32_t EntryCount() const noexcept { return entryCount_; }

  // Finds the entry whose name is `name`, byte for byte but for the case of
  // ASCII letters: "Text/Chapter.xhtml" finds "text/chapter.xhtml", as a
  // book's path names a file (epub/book_path.h, PathHash()). Letters beyond
  // ASCII must be in the same case, and two ways of writing the same
  // accented letter differ.
  //
  // The search reads the directory from the entry after the last one
  // found, and wraps around to where it started. So a request for entries
  // in the file's own order costs almost nothing each time, and code that
  // works through a book mostly makes such requests. A request in any other
  // order, or for a name that does not exist, costs up to a read of the
  // whole directory (about 80 bytes an entry: 20 reads of storage for a
  // thousand entries). The counter zip_finds counts the searches, and
  // zip_records counts every directory record that ZipArchive reads.
  //
  // If two entries have the same name, or the same name in two cases, which
  // of them Find() returns depends on where the search started.
  //
  // The file decides how long Find() takes, and a file can be built to make
  // it long: a directory of tens of thousands of entries. Code that works in
  // steps calls FindStep().
  [[nodiscard]] std::expected<ZipEntry, ZipStatus> Find(std::string_view name) noexcept;

  // How far a search for one name has gone. A new Search begins a search.
  struct Search {
    std::uint32_t offset = 0;    // Where the next record to examine is,
    std::uint32_t index = 0;     // and which entry it describes.
    std::uint32_t examined = 0;  // The records examined so far.
  };
  // The most that one FindStep() examines: kRecordsPerFindStep records of the
  // directory, or as many as begin within kDirectoryBytesPerFindStep bytes of
  // it.
  static constexpr std::uint32_t kRecordsPerFindStep = 16;
  static constexpr std::uint32_t kDirectoryBytesPerFindStep = 4096;

  // Does one step of the search that Find() does whole. Returns kMore if the
  // search has more of the directory to examine: call FindStep() again with
  // the same name and the same `search`. Any other status ends the search,
  // and means what it means from Find().
  //
  // The file does not decide how long a step takes. A step reads the fixed
  // 46 bytes of each record that it examines, and the name of each record
  // whose name is as long as `name`. Everything it reads lies within
  // kDirectoryBytesPerFindStep + 46 + name.size() bytes of the directory, in
  // ascending order. Where the file is read 4 KB at a time and `name` is no
  // longer than 512 bytes, that is at most three reads of storage.
  [[nodiscard]] ZipStatus FindStep(std::string_view name, Search& search, ZipEntry& entry) noexcept;

  // Walks the entries in the directory's order: returns the entry at
  // `cursor` and advances the cursor, or returns kEnd. Next() copies as
  // much of the entry's name as fits into `name` (entry.nameLength holds
  // its full length). The name has no terminator, so use the length.
  //
  // Next() reports an entry whose sizes need ZIP64 as kUnsupported, and
  // moves the cursor past it.
  [[nodiscard]] ZipStatus Next(Cursor& cursor, ZipEntry& entry, std::span<char> name) noexcept;

  // Where in the file the record begins that Next() would read at `cursor`.
  // Code that has to come back to many entries can keep these four bytes for
  // each, in place of the entry, and read the entry again with ReadEntry().
  std::uint32_t RecordOffset(const Cursor& cursor) const noexcept {
    return cursor.index == 0 ? directoryOffset_ : cursor.offset;
  }
  // Reads again the entry whose record begins at `record`, which is what
  // RecordOffset() returned for it. Returns the entry, or kUnsupported where
  // Next() returned that. Costs at most two reads of storage, and none where
  // the BlockFile still holds the record. Any other `record` is safe: the
  // call returns kDamaged, or the entry that the bytes there describe.
  [[nodiscard]] std::expected<ZipEntry, ZipStatus> ReadEntry(std::uint32_t record) noexcept;

 private:
  struct Record;

  std::expected<Record, ZipStatus> ReadRecord(std::uint32_t offset) noexcept;
  // Whether the name of the record at `offset` is `name`, but for the case
  // of ASCII letters: kOk or kNotFound.
  ZipStatus NameIs(std::uint32_t offset, std::string_view name) noexcept;

  core::BlockFile* file_ = nullptr;
  std::uint32_t directoryOffset_ = 0;  // Where the directory starts in the file,
  std::uint32_t directoryEnd_ = 0;     // and where it ends.
  std::uint32_t entryCount_ = 0;
  // Where the next search starts: the entry after the last one found.
  std::uint32_t searchOffset_ = 0;
  std::uint32_t searchIndex_ = 0;
};

// The checksum of a ZIP file's directory, over its bytes as they are in
// the file: a CRC-32 (core/checksum.h). The directory holds every entry's
// name, size and checksum, so two files whose directories have the same
// checksum almost certainly hold the same entries.
//
// ZipDirectorySum computes the checksum a piece at a time: call Begin(),
// then Step() until it returns false. A step is one read of storage, of as
// much of the directory as lies in one block of the file, where a block is
// the size of `page`.
class ZipDirectorySum {
 public:
  // `archive` is an open ZIP file, and `file` is the same file, open (it
  // may be the BlockFile that the archive reads through, if no other call
  // on it is in progress). `page` is the caller's memory to read into. All
  // three stay in use until the checksum is complete.
  void Begin(const ZipArchive& archive, core::BlockFile& file, std::span<std::uint8_t> page) noexcept;
  // Returns true if there is more to do, and false once it has finished.
  [[nodiscard]] bool Step() noexcept;
  // kOk while all is well, and at the end if all went well. kStorageFailed if
  // storage failed or the file is shorter than its directory. kNotOpen if
  // Begin() was not called, or was given no open archive or no memory.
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

// Reads into `name` the entry's name, as the entry's own header in the file
// records it. This leads back from a ZipEntry, which does not hold its
// name, to the path of the file that the entry is. Returns the name's full
// length; if that is more than `name` has room for, only the start of the
// name was read.
[[nodiscard]] std::expected<std::size_t, ZipStatus> ReadZipEntryName(core::BlockFile& file, const ZipEntry& entry,
                                                                     std::span<char> name) noexcept;

// The bytes of one entry, as they were before they went into the ZIP file.
//
// It is a ByteSource: it returns the bytes in pieces of whatever size the
// caller requests, and reads and inflates them from the file on demand. It
// never returns more bytes than the directory records for the entry. Once
// it has returned all of them, it checks that the data ends there and has
// the checksum that the directory records. So an entry has been checked
// only once it has been read to its end.
//
// It is about 2.7 KB, for the inflater inside it, and needs the inflater's
// window from its caller (core::Inflater::kWindowBytes): keep neither on a
// stack. One ZipEntryReader can read any number of entries, one after
// another.
//
// Used by one task at a time. The caller may use the BlockFile for other
// things between calls, at the cost of reading again what its buffer held.
class ZipEntryReader final : public core::ByteSource {
 public:
  // `window` may be empty if the caller reads only uncompressed entries.
  // Open() then rejects a compressed entry with kNoWindow.
  explicit ZipEntryReader(std::span<std::uint8_t> window) noexcept;

  ZipEntryReader(const ZipEntryReader&) = delete;
  ZipEntryReader& operator=(const ZipEntryReader&) = delete;
  ~ZipEntryReader() = default;

  // Starts reading `entry` of the ZIP file open as `file`, which must stay
  // open while the entry is read. It need not be the BlockFile through
  // which the entry was found, only one open on the same file. Costs one
  // read of storage, to find where the entry's data begins, or two where
  // the entry's header spans two of the file's blocks.
  [[nodiscard]] ZipStatus Open(core::BlockFile& file, const ZipEntry& entry) noexcept;

  // Reads the next bytes of the entry: as many as `dst` holds, or fewer, as
  // any ByteSource may (a compressed entry returns what one call of the
  // inflater produces). Returns the number of bytes read, 0 at the end of
  // an entry that proved sound, and kError if the entry proved unsound or
  // could not be read (Status() reports which). Read() returns the bytes that
  // preceded a fault first, and returns the error from the next call.
  [[nodiscard]] std::ptrdiff_t Read(std::span<std::uint8_t> dst) noexcept override;

  // kOk while all is well, and what went wrong once something has.
  ZipStatus Status() const noexcept { return status_; }

  // Whether the whole entry has been read and found sound.
  bool Finished() const noexcept { return finished_ && status_ == ZipStatus::kOk; }

  // Bytes of the entry not yet read.
  std::uint32_t Remaining() const noexcept { return remaining_; }

  // On a freshly opened deflated entry, take the compressed bytes from
  // `staged` instead. The caller copies them there from the returned
  // source before each Read, keeping storage on the caller's task.
  // Returns null for a stored entry, leaving it unchanged.
  [[nodiscard]] core::ByteSource* StageInput(core::ByteSource& staged) noexcept {
    if (!deflated_) {
      return nullptr;
    }
    inflater_.Reset(staged);
    return &raw_;
  }

 private:
  // The entry's bytes as they are in the file: a source that ends where
  // they do.
  class Raw final : public core::ByteSource {
   public:
    void Start(core::BlockFile& file, std::uint32_t offset, std::uint32_t length) noexcept;
    [[nodiscard]] std::ptrdiff_t Read(std::span<std::uint8_t> dst) noexcept override;

   private:
    core::BlockFile* file_ = nullptr;
    std::uint32_t position_ = 0;
    std::uint32_t left_ = 0;
  };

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

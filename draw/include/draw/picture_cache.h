#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

#include "core/storage.h"

namespace bn::draw {

// The size of a picture in pixels, or zeros if the size is not known.
struct PictureSize {
  std::uint32_t width = 0;
  std::uint32_t height = 0;

  bool Known() const noexcept { return width != 0 && height != 0; }
  bool operator==(const PictureSize&) const noexcept = default;

  // Returns the size of this picture when it is scaled, up or down, to the
  // largest size that fits in `box`. Keeps its proportions, rounds down, and
  // makes each side at least 1. Both sizes must be known.
  PictureSize FittedTo(PictureSize box) const noexcept;
};

// Identifies a picture in the cache. The cache finds a picture only if all the
// fields match.
struct PictureKey {
  // These three identify the source, and must change if the source changes.
  // They are a hash of the file's path (core::TextHash()), its size, and its
  // last-modified time (core::FileInfo::modified), or other numbers that serve
  // the same purpose.
  std::uint64_t source = 0;
  std::uint32_t sourceSize = 0;
  std::uint32_t sourceModified = 0;
  std::uint16_t width = 0;   // In pixels, as stored.
  std::uint16_t height = 0;  // In rows, as stored.
  std::uint16_t levels = 0;  // The number of gray levels, from 2 to 256.
  // The orientation of the stored rows on the panel. The caller chooses the
  // values.
  std::uint8_t turn = 0;
  // The list that holds the picture, such as the picture's number in the book.
  // Use the same number for all the sizes of a picture. A search takes longer
  // if several pictures share a list.
  std::uint16_t list = 0;

  bool operator==(const PictureKey& other) const noexcept = default;
};

// The result of a call to the cache.
enum class PictureCacheStatus : std::uint8_t {
  kOk,
  kMissing,      // There is no file, or the picture's list is empty.
  kOther,        // The list has only other pictures, or the file has another owner or number of lists.
  kDamaged,      // The file or the picture is damaged or incomplete, or the picture is unlisted.
  kStoreFailed,  // A storage call failed.
  // The call is invalid, for one of these reasons. The key has no pixels, has
  // levels out of range, or is for a picture larger than the longest file. The
  // rows are incomplete, or more than the picture has. No picture is in
  // progress. The path is missing or too long. The buffer is smaller than a
  // sector.
  kMisused,
};

// Returns the name of a status, for diagnostics: "ok", "missing", "other",
// "damaged", "store failed", "misused".
const char* PictureCacheStatusName(PictureCacheStatus status) noexcept;

// Stores finished pictures in a file, so that the caller does not have to
// decode or draw them again. docs/picture-cache.md explains the design and the
// format of the file.
//
// First call Use() for the file and GatherIn() for the buffer. To store a
// picture, call BeginWrite(), then WriteRows() for all the rows, and then
// FinishWrite(). To read a picture, call BeginRead() or BeginReadFitted(), and
// then ReadRows(). The cache handles one picture at a time: each call that
// begins a picture ends the previous one. To read several pictures a few rows
// at a time, leave a read with Where(), and continue it with Resume().
//
// A row has RowBytesFor() bytes. Each pixel has BitsFor() bits, with 0 for
// black, and the leftmost pixel is in the top bits of the first byte.
//
// Any bytes in the file result in a status. If ReadRows() finds damage, it may
// already have returned some wrong rows, because one checksum covers all of
// them. After a storage failure, the cache closes the file, and the next call
// opens it again.
//
// Used by one task.
class PictureCache {
 public:
  // The most pictures of a list that a search examines, from the newest.
  static constexpr std::size_t kLooks = 8;
  static constexpr std::size_t kSectorBytes = 512;
  // The space for a picture's header. The header uses only the start of it.
  static constexpr std::size_t kHeaderBytes = kSectorBytes;
  // The longest path for Use().
  static constexpr std::size_t kLongestPath = 96;
  // The limits on the number of lists in a file. The lower limit fills a
  // sector. The upper limit keeps the creation of a file short.
  static constexpr std::uint32_t kLeastLists = kSectorBytes / 4;
  static constexpr std::uint32_t kMostLists = 4096;
  // The default limit on the length of a file. A file on a FAT card can have up
  // to 4 GB, but the card takes longer to empty a larger file.
  static constexpr std::uint32_t kMostFileBytes = 0x80000000;

  // Returns the number of bits for each pixel, or 0 if the cache cannot store
  // that number of levels.
  static constexpr unsigned BitsFor(std::uint32_t levels) noexcept {
    return levels < 2 ? 0 : levels <= 2 ? 1 : levels <= 4 ? 2 : levels <= 16 ? 4 : levels <= 256 ? 8 : 0;
  }
  // Returns the number of bytes in each row of the picture.
  static constexpr std::size_t RowBytesFor(const PictureKey& key) noexcept {
    return ((std::size_t{key.width} * BitsFor(key.levels)) + 7) / 8;
  }
  // Returns the number of lists in a file for `pictures` pictures. The lists
  // fill whole sectors.
  static constexpr std::uint32_t ListsFor(std::uint32_t pictures) noexcept {
    const std::uint32_t wanted = pictures < kLeastLists ? kLeastLists : pictures > kMostLists ? kMostLists : pictures;
    return ((wanted + kLeastLists - 1) / kLeastLists) * kLeastLists;
  }

  explicit PictureCache(core::Storage& storage, std::uint32_t mostBytes = kMostFileBytes) noexcept
      : storage_(storage), mostBytes_(mostBytes) {}
  ~PictureCache() { Close(); }
  PictureCache(const PictureCache&) = delete;
  PictureCache& operator=(const PictureCache&) = delete;

  // Sets the file at `path`, for about `pictures` pictures that belong to
  // `owner`. Ends the picture in progress, and closes the previous file if the
  // path, the number of lists (ListsFor()), or the owner differs. Reads
  // nothing.
  //
  // The cache creates the file, and the folders above it, when it first stores
  // a picture. If the file on the card has another owner or number of lists,
  // the cache then discards all the pictures in it.
  void Use(std::string_view path, std::uint32_t pictures, std::uint64_t owner) noexcept;
  // Sets the buffer for reads and writes, and closes the file. The cache uses
  // as many whole sectors as fit in `buffer`, and needs at least one. With a
  // few KB, it needs few storage calls for a picture. Align the buffer to four
  // bytes, so that the card's driver can use it directly. It must last until
  // the next call to GatherIn() or the end of the cache.
  //
  // The cache keeps nothing in the buffer while no picture is in progress, or
  // between BeginWrite() and the first WriteRows(). The caller may use the
  // buffer during that time.
  void GatherIn(std::span<std::uint8_t> buffer) noexcept;

  // Begins to store the picture of `key`. Searches the list, as BeginRead()
  // does. If the search finds a copy of the picture, listed or not, WriteRows()
  // writes over it, unless `keep` contains its position (Mark::at). Pass in
  // `keep` the positions of the pictures that you still have to read.
  // `original` is the size of the original, which BeginReadFitted() needs.
  // Writes nothing, except the header and the lists of a new file.
  [[nodiscard]] PictureCacheStatus BeginWrite(const PictureKey& key, std::span<const std::uint32_t> keep = {},
                                              PictureSize original = {}) noexcept;
  // Stores the picture's next rows. `rows` must contain complete rows. A
  // failure of storage may show only in a later call, because the cache
  // collects rows in the buffer.
  [[nodiscard]] PictureCacheStatus WriteRows(std::span<const std::uint8_t> rows) noexcept;
  // Completes the picture after its last row, and syncs the file. If `listed`
  // is false, a search does not find the picture, and the caller can read it
  // only with the mark from Stored().
  [[nodiscard]] PictureCacheStatus FinishWrite(bool listed = true) noexcept;

  // Searches for the picture of `key`, and begins to read it. Reads the list's
  // entry and at most kLooks headers. If the search fails, returns the worst
  // status that it found, in this order: kStoreFailed, kDamaged, kOther,
  // kMissing.
  [[nodiscard]] PictureCacheStatus BeginRead(const PictureKey& key) noexcept;
  // Does the same as BeginRead(), for a picture that fits in a box. Pass the
  // size of the box in `key`. Finds the picture if BeginWrite() received the
  // size of its original, and its own size is PictureSize::FittedTo() the box.
  // On kOk, sets the size in `key` to the picture's.
  [[nodiscard]] PictureCacheStatus BeginReadFitted(PictureKey& key) noexcept;
  // Reads the picture's next rows. The length of `rows` must be a whole number
  // of rows. Returns kDamaged if the file ends too early, or if the checksum is
  // wrong at the last row. In the second case, `rows` is filled, and the cache
  // marks the picture in the file as unlisted.
  [[nodiscard]] PictureCacheStatus ReadRows(std::span<std::uint8_t> rows) noexcept;

  // How many rows of the current picture the cache has written or read.
  std::uint32_t Rows() const noexcept { return rows_; }

  // The position of a read, to continue it later with Resume().
  struct Mark {
    std::uint32_t at = 0;      // The position of the picture in the file.
    std::uint32_t rows = 0;    // The number of rows read.
    std::uint32_t crc = 0;     // The checksum of those rows.
    std::uint32_t kept = 0;    // The checksum of all the rows, from the picture's header.
    std::uint32_t opened = 0;  // How often the cache had opened a file when it made the mark.
  };
  // Returns the position of the current read, or nothing if no read is in
  // progress or it has reached the last row.
  std::optional<Mark> Where() const noexcept;
  // Returns a mark for the first row of the picture just stored. Call this only
  // after FinishWrite() has returned kOk, and before another picture begins.
  Mark Stored() const noexcept { return {.at = at_, .rows = 0, .crc = 0, .kept = crc_, .opened = opened_}; }
  // Continues to read the picture of `key` at `mark`, listed or not. If the
  // cache has opened the file again since it made the mark, this checks the
  // picture's header, and returns kOther or kDamaged if the file does not hold
  // the same picture there. Otherwise it reads nothing, and only the checksum
  // at the last row shows whether the rows have changed.
  //
  // `nextRows` is how many rows you will read before you leave this picture
  // again. The first read then covers only the sectors that contain them. With
  // 0, it fills the buffer.
  [[nodiscard]] PictureCacheStatus Resume(const PictureKey& key, const Mark& mark, std::uint32_t nextRows) noexcept;

  // Ends the picture in progress, and keeps the file open. A search does not
  // find an unfinished picture.
  void End() noexcept { mode_ = Mode::kNone; }
  // Ends the picture in progress, and closes the file if it is open for
  // writing.
  void Settle() noexcept;
  // Ends the picture in progress, and closes the file.
  void Close() noexcept;

 private:
  enum class Mode : std::uint8_t { kNone, kWriting, kReading };

  // The contents of a picture's header.
  struct Held {
    PictureCacheStatus status =
        PictureCacheStatus::kMissing;  // kOk if the header is valid and the picture fits in the file.
    PictureKey key;
    PictureSize original;
    std::uint32_t before = 0;  // The position of the previous picture in the list, or 0.
    std::uint32_t rowsCrc = 0;
    bool unlisted = false;
  };
  // The result of a search.
  struct Found {
    // kOk if the search found a listed picture. `key`, `at`, and `rowsCrc` then
    // describe it.
    PictureCacheStatus status = PictureCacheStatus::kMissing;
    PictureKey key;
    std::uint32_t at = 0;
    std::uint32_t rowsCrc = 0;
    std::uint32_t newest = 0;  // The list's newest picture, or 0 if it is missing or damaged.
    // The position of the newest copy, listed or not, that a new picture can
    // replace, or 0, and of the previous picture in the list.
    std::uint32_t copyAt = 0;
    std::uint32_t copyBefore = 0;
  };

  // Returns whether the path, the buffer, and `key` are valid, and the picture
  // fits in a file.
  bool Ready(const PictureKey& key) const noexcept;
  // Returns the position of the list's entry in the file.
  std::uint32_t EntryAt(const PictureKey& key) const noexcept;
  // Returns the size of the picture in the file, with its header.
  static std::uint64_t BytesOf(const PictureKey& key) noexcept;
  // Opens the file and checks its header, unless it is already open and allows
  // writing if `writing`. Closes the file if this fails.
  PictureCacheStatus OpenFile(bool writing) noexcept;
  // Creates an empty file, or empties the existing one, and opens it for
  // writing.
  PictureCacheStatus MakeFile() noexcept;
  void CloseFile() noexcept;
  // These return false if storage fails, and then close the file.
  bool ReadSector(std::uint32_t at, std::span<std::uint8_t> sector) noexcept;
  bool Write(std::uint32_t at, std::span<const std::uint8_t> bytes) noexcept;
  bool Sync() noexcept;
  // Reads the header of the picture at `at`, into the buffer. Returns kDamaged
  // if the picture does not end at or before `end`.
  Held Look(std::uint32_t at, std::uint32_t end) noexcept;
  // Whether the size in a key is the picture's, or that of a box that the
  // picture fits in.
  enum class Wanted : std::uint8_t { kExact, kFitted };
  // Returns whether `held` is the picture of `key`.
  static bool Is(const Held& held, const PictureKey& key, Wanted wanted) noexcept;
  // Searches the list of `key`, and opens the file for that if necessary.
  // `Found::copyAt` is never in `keep`.
  Found Search(const PictureKey& key, Wanted wanted, bool writing, std::span<const std::uint32_t> keep) noexcept;
  // Searches for the picture, and begins to read it.
  Found BeginFound(const PictureKey& key, Wanted wanted) noexcept;
  // Writes the bytes collected in the buffer.
  bool Flush() noexcept;
  // Fills the first sector of the buffer with the header of the current
  // picture, whose rows have the checksum `crc`.
  void FillHeader(std::uint32_t crc, bool unlisted) noexcept;
  // Begins to read the picture of `key` at `mark`.
  void BeginRows(const PictureKey& key, const Mark& mark) noexcept;
  // Marks the picture just read as unlisted in the file.
  void Unlist() noexcept;

  core::Storage& storage_;
  std::uint32_t mostBytes_;
  std::array<char, kLongestPath> path_{};
  std::size_t pathBytes_ = 0;  // 0 if there is no path, or if it is too long.
  std::uint32_t lists_ = 0;
  std::uint64_t owner_ = 0;
  std::span<std::uint8_t> buffer_;  // As many whole sectors as the caller provided.
  std::size_t gathered_ = 0;        // The number of bytes in the buffer, to write or to return.
  std::size_t given_ = 0;           // How many of them ReadRows() has returned.
  std::uint32_t position_ = 0;      // The position of the next write or read in the file.
  core::FileHandle file_ = core::kNoFile;
  bool writable_ = false;     // Whether the file is open for writing.
  std::uint32_t opened_ = 0;  // How many times the cache has opened a file.
  std::uint32_t size_ = 0;    // The size of the file, in bytes of whole sectors.
  // The position for the next new picture, after the last finished one.
  std::uint32_t end_ = 0;
  Mode mode_ = Mode::kNone;
  // The current picture. Only a write uses `added_`, and only writing a header
  // (also in Unlist(), after a read) uses `original_` and `before_`.
  PictureKey key_;
  PictureSize original_;
  std::uint32_t at_ = 0;      // The picture's position in the file.
  std::uint32_t before_ = 0;  // The position of the previous picture in the list, or 0.
  bool added_ = false;        // Whether the picture is new, and does not replace a copy.
  std::uint32_t rows_ = 0;    // How many rows the cache has written or read.
  std::uint32_t crc_ = 0;     // The checksum of those rows.
  std::uint32_t kept_ = 0;    // When reading, the checksum of all the rows, from the header.
  std::size_t skip_ = 0;      // How many bytes of the next read are before the next row.
  std::size_t ahead_ = 0;     // The limit on the next read, or 0 for none (Resume()).
};

}  // namespace bn::draw

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

#include "core/storage.h"

namespace bn::draw {

// Identifies a picture stored in the cache: the drawing or picture file it
// was made from, and the size and the panel's levels it was made at. Two
// keys are equal only if every field is.
struct PictureKey {
  std::uint64_t source = 0;          // The path of the file it was made from (PathHash()),
  std::uint32_t sourceSize = 0;      // its size,
  std::uint32_t sourceModified = 0;  // and its last-modified time (core::FileInfo::modified).
  std::uint16_t width = 0;           // Width in pixels, as stored,
  std::uint16_t height = 0;          // and height in rows.
  std::uint16_t levels = 0;          // The panel's levels: from 2 to 256.
  // The picture's orientation on the panel, in whatever encoding the caller
  // uses: when the panel is rotated, a picture stored in the panel's
  // orientation rotates with it.
  std::uint8_t turn = 0;

  bool operator==(const PictureKey& other) const noexcept = default;

  // Hashes a path into a number for `source`: 64-bit FNV-1a.
  static std::uint64_t PathHash(std::string_view path) noexcept;
};

// The result of a call to the cache.
enum class PictureCacheStatus : std::uint8_t {
  kOk,
  kMissing,      // No picture is stored where that picture would be.
  kOther,        // Something else is stored there: another picture, or this one before its file changed.
  kDamaged,      // What is stored there is incomplete, differs from what the cache wrote, or is unlisted.
  kStoreFailed,  // A storage call failed.
  // The caller requested something impossible: a key with no pixels or with
  // levels out of range, rows that are incomplete or more than the picture
  // has, rows when no picture has been begun, a folder path that is too
  // long, or a buffer smaller than a sector.
  kMisused,
};

// The name of a status, for diagnostics: "ok", "missing", "other",
// "damaged", "store failed", "misused".
const char* PictureCacheStatusName(PictureCacheStatus status) noexcept;

// Stores pictures on storage once they are made, so that a caller can show
// them again without making them again: a drawing that has been drawn, or a
// picture file that has been read and scaled, at the size at which it is
// shown and in the panel's levels.
//
// The cache is a folder of kSlots files, each holding one picture, so the
// cache never holds more than kSlots pictures. A picture's key chooses its
// home file, and the cache may store the picture in any of the kPlaces files
// starting from there (the last file is followed by the first). Among those,
// the cache stores the picture in the file that already holds a copy of
// that picture, else in the first file that holds no complete picture or an
// unlisted one (below), else in the file whose picture it stored longest ago.
// So the cache keeps all pictures whose keys choose the same home, or nearby
// homes, until there are more of them than places. Each file is a header of
// kHeaderBytes, which records what the picture is and when the cache stored
// it, and carries a checksum of itself and a checksum of the rows; then come
// the rows, RowBytesFor() bytes each. Each pixel is its level, 0 for black,
// packed into BitsFor() bits, with the leftmost pixel in the top bits of the
// first byte.
//
// A header records when the cache stored its picture as a count, which each
// picture stored raises by one. The count continues from the latest in any
// file, so that a picture stored after a restart is later than every picture
// stored before it. The cache finds the latest by reading the header of every
// file, once, before it first stores a picture.
//
// Storage reads and writes in sectors, and a write that begins or ends
// partway through a sector costs a read of that sector and a write of all of
// it. So the header fills a sector, and the cache gathers the rows in memory
// that the caller provides. It writes them to storage as many whole sectors
// at a time as that memory holds, and starts each write at a sector
// boundary; only the last write of a picture ends partway through a sector.
// It reads them back the same way.
//
// The cache writes a picture row after row, and the header last, so a file
// that a button press or a power loss leaves half written has no header, and
// the cache finds it damaged. The cache does not sync the file, so it also
// finds a picture damaged if the card had not written all of it when the
// power failed: at the latest when it reads the last row, and the rows'
// checksum does not match the header's. A caller that finds a picture damaged
// remakes it.
//
// A picture can be unlisted: its header says so, and no search for its key
// (BeginRead()) finds it, so that the picture is made again the next time it is
// needed. A caller stores a picture unlisted (FinishWrite()) to show it once,
// because a later making of it would be better. The cache also unlists a
// picture whose rows it finds damaged, in the call that reads the last of them
// (ReadRows()). Only a caller that has a mark for the picture (Stored(),
// Where()) can still read it (Resume()), until the cache stores another picture
// in its file. So a caller that has already used some of a picture's rows can
// read the same rows again, though they are damaged.
//
// The cache does not trust what it reads: whatever a file holds, reading it
// ends in a status, and the cache never returns a row that is not complete.
// One file is open at a time, between BeginWrite(), BeginRead() or Resume()
// and Close(), FinishWrite() or the reading of the last row.
//
// A caller that reads several pictures a few rows at a time, as the glyph
// panel reads pictures that stand side by side on a page, can leave a read
// and continue it later from where it stood (Where(), Resume()), rather than
// read the picture again from its first row. Each resumed read costs an open
// of the file and a read of its header, which is about as much as looking
// for a picture in one of its places.
class PictureCache {
 public:
  static constexpr std::size_t kSlots = 64;
  static constexpr std::size_t kPlaces = 8;  // The number of files a picture may be stored in.
  // The unit in which storage reads and writes.
  static constexpr std::size_t kSectorBytes = 512;
  // A sector, of which the header uses the first 44 bytes.
  static constexpr std::size_t kHeaderBytes = kSectorBytes;
  // The longest folder path that the cache can store pictures in: given a
  // longer one, the cache rejects every call.
  static constexpr std::size_t kLongestFolder = 64;

  // The bits that a pixel uses at `levels` levels: 1, 2, 4 or 8. 0 for a
  // number of levels that the cache cannot store.
  static constexpr unsigned BitsFor(std::uint32_t levels) noexcept {
    return levels < 2 ? 0 : levels <= 2 ? 1 : levels <= 4 ? 2 : levels <= 16 ? 4 : levels <= 256 ? 8 : 0;
  }
  // The bytes of each row of a picture with that key.
  static constexpr std::size_t RowBytesFor(const PictureKey& key) noexcept {
    return ((std::size_t{key.width} * BitsFor(key.levels)) + 7) / 8;
  }

  // Stores the pictures in `folder` on `storage`, and creates the folder,
  // and any of its parents that are missing, when it first writes a picture.
  // `folder` must outlive the cache.
  PictureCache(core::Storage& storage, std::string_view folder) noexcept;
  // Sets the memory in which the cache gathers rows on their way to and from
  // storage: the cache uses as many whole sectors of `buffer` as it holds.
  // Until the cache has at least one sector, it rejects every call. A few KB
  // is the right size: a picture then needs only a few reads and writes.
  // Storage may need the buffer at an address that is a multiple of four to
  // use it directly. The buffer must outlive the cache, or last until the
  // next call of GatherIn(), which ends whatever was begun. The cache keeps
  // nothing in the buffer while no picture is open, or between BeginWrite()
  // and the first WriteRows(), so the caller may use it for something else
  // until then.
  void GatherIn(std::span<std::uint8_t> buffer) noexcept;
  ~PictureCache() { Close(); }
  PictureCache(const PictureCache&) = delete;
  PictureCache& operator=(const PictureCache&) = delete;

  // Begins storing the picture of `key` in one of its places, chosen as
  // above. To choose, the cache reads the places' headers, up to the first
  // place that has no file. The first call in a folder that already exists
  // also reads the header of each of the kSlots files that is there. If
  // storage fails for one of them, the call reads no more of them, and the
  // next call reads them all again. Never replaces a picture whose key is in
  // `keep`, listed or not. Returns kStoreFailed if all the places hold
  // pictures the caller still needs.
  [[nodiscard]] PictureCacheStatus BeginWrite(const PictureKey& key,
                                              std::span<const PictureKey* const> keep = {}) noexcept;
  // Writes the picture's next rows, complete: a multiple of RowBytesFor()
  // bytes.
  [[nodiscard]] PictureCacheStatus WriteRows(std::span<const std::uint8_t> rows) noexcept;
  // Once every row is written: writes the header and closes the file. With
  // `listed` false, only the mark that Stored() returns finds the picture.
  [[nodiscard]] PictureCacheStatus FinishWrite(bool listed = true) noexcept;

  // Finds the picture of `key` in its places, up to the first place that has
  // no file, and begins reading it. Returns kOk only if a file there records
  // that it holds that picture and has the expected size. If the cache finds
  // the picture nowhere, the status is the worst of what it found, in this
  // order: kStoreFailed, then kDamaged (which may have been this picture,
  // unfinished), then kOther, then kMissing.
  [[nodiscard]] PictureCacheStatus BeginRead(const PictureKey& key) noexcept;
  // Reads the picture's next complete rows into all of `rows`: a multiple of
  // RowBytesFor() bytes. Returns kDamaged if they are not all there, or, at
  // the last row, if the rows differ from what the cache wrote. In that last
  // case it also unlists the picture, which costs one more open of the file
  // and one write of the header's sector.
  [[nodiscard]] PictureCacheStatus ReadRows(std::span<std::uint8_t> rows) noexcept;

  // The rows written or read so far.
  std::uint32_t Rows() const noexcept { return rows_; }

  // Where a read stands: the place, among the picture's places, whose file
  // holds the picture; the rows read so far, and their checksum; and the
  // checksum of all the rows that the file's header records.
  struct Mark {
    std::uint8_t place = 0;
    std::uint32_t rows = 0;
    std::uint32_t crc = 0;
    std::uint32_t kept = 0;
  };
  // While the cache reads a picture, and has not read its last row: where the
  // read stands, so that the caller can continue it later (Resume()).
  std::optional<Mark> Where() const noexcept;
  // Once FinishWrite() has returned kOk, and until the next call that begins
  // something: where a read of the picture just stored begins, so that the
  // caller can read it (Resume()) without searching for it.
  Mark Stored() const noexcept { return {.place = place_, .rows = 0, .crc = 0, .kept = crc_}; }
  // Continues reading the picture of `key` from where `mark` stands: the next
  // ReadRows() returns the row after the last one read. The cache opens the
  // file at the mark's place and reads its header again, and continues only
  // if the file still holds that picture, listed or not, complete, with the
  // checksum of its rows that the mark records. Otherwise it returns kOther,
  // or kDamaged for that picture cut short, or what reading the header
  // returned. The first read begins where the sector that holds the next row
  // begins, and reads only the whole sectors that hold the next `nextRows`
  // rows, the rows the caller expects to read before it leaves the read again,
  // if the memory holds them; with `nextRows` 0, it reads as much as the memory
  // holds. The check of the rows' checksum at the last row covers the rows read
  // before the mark as well.
  [[nodiscard]] PictureCacheStatus Resume(const PictureKey& key, const Mark& mark, std::uint32_t nextRows) noexcept;

  // Ends whatever was begun. The cache leaves an unfinished picture without
  // its header, so a later search finds it damaged.
  void Close() noexcept;

  // Discards every cached size and orientation whose source is in the
  // inclusive range. Requires a gather buffer. Leaves other keys reachable
  // even if they were stored after one of these files in a collision.
  [[nodiscard]] PictureCacheStatus DiscardSources(std::uint64_t first, std::uint64_t last) noexcept;

 private:
  enum class Mode : std::uint8_t { kNone, kWriting, kReading };

  // What one file holds, according to its header.
  struct Held {
    PictureCacheStatus status = PictureCacheStatus::kMissing;  // kOk for a complete header.
    PictureKey key;
    std::uint32_t order = 0;  // When the cache stored it, relative to the pictures in its places.
    std::uint32_t rowsCrc = 0;
    std::uint32_t size = 0;  // The file's size.
    bool unlisted = false;
  };

  // The home file of the picture of `key`.
  static std::size_t HomeOf(const PictureKey& key) noexcept;
  // The path of the file at `place` from `home`: the folder, a '/' and two
  // hex digits.
  std::string_view SlotPath(std::size_t home, std::size_t place) noexcept;
  // Opens `path` and reads its header. Leaves the file open only when the
  // header is complete.
  Held Look(std::string_view path) noexcept;
  // Writes the bytes gathered in the buffer at their position in the file.
  bool Flush() noexcept;
  // Writes the header of the picture of `key_` and `order_` over the header's
  // sector of the open file, in the buffer, which holds nothing here.
  bool WriteHeader(std::uint32_t crc, bool unlisted) noexcept;
  // Unlists the picture just read, whose rows are damaged.
  void Unlist() noexcept;

  core::Storage& storage_;
  std::string_view folder_;
  std::span<std::uint8_t> buffer_;  // As many whole sectors as the caller provided.
  std::size_t gathered_ = 0;        // Bytes in it: waiting to be written, or read and not yet all returned,
  std::size_t given_ = 0;           // of which the cache has returned this many.
  std::uint32_t position_ = 0;      // The position in the file of the buffer's next write or read.
  std::array<char, kLongestFolder + 4> path_{};
  core::FileHandle file_ = core::kNoFile;
  Mode mode_ = Mode::kNone;
  PictureKey key_;
  std::uint32_t order_ = 0;   // Of the picture being written or read.
  std::uint32_t latest_ = 0;  // The latest order seen in a header,
  bool seen_ = false;         // once the cache has seen one.
  bool surveyed_ = false;     // The cache has read every file's header, so `latest_` is the latest of them all.
  std::uint32_t rows_ = 0;
  std::uint32_t crc_ = 0;   // Of the rows so far,
  std::uint32_t kept_ = 0;  // and as the header records it, when reading.
  std::uint8_t place_ = 0;  // The place of the file being written or read.
  bool unlisted_ = false;   // The picture being read is unlisted.
  std::size_t skip_ = 0;    // Bytes of the next read to pass over: a resumed read begins at a sector's start.
  std::size_t ahead_ = 0;   // The most bytes the next read reads, if not 0: a resumed read reads what the caller needs.
};

}  // namespace bn::draw

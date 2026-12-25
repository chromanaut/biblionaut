#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

#include "core/storage.h"

namespace bn::draw {

// The width and height of a picture in pixels, or zeros for a size that is not
// known.
struct PictureSize {
  std::uint32_t width = 0;
  std::uint32_t height = 0;

  bool Known() const noexcept { return width != 0 && height != 0; }
  bool operator==(const PictureSize&) const noexcept = default;

  // The size of this picture as large as fits in `box` with its own proportions,
  // reduced or enlarged until it is as wide or as high as the box. Each side is at
  // least 1. Both sizes must be known.
  PictureSize FittedTo(PictureSize box) const noexcept;
};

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
  // Chooses the list that the cache keeps it in: the same number for a picture
  // at every size, and another for another picture, such as its number in the
  // book. Pictures that share a number share a list, which costs a search more
  // reads.
  std::uint16_t list = 0;

  bool operator==(const PictureKey& other) const noexcept = default;

  // Hashes a path into a number for `source`: 64-bit FNV-1a.
  static std::uint64_t PathHash(std::string_view path) noexcept;
};

// The result of a call to the cache.
enum class PictureCacheStatus : std::uint8_t {
  kOk,
  kMissing,      // The cache has no such picture.
  kOther,        // Only something else is stored where it would be: other pictures, or those of another owner.
  kDamaged,      // What is stored there is incomplete, differs from what the cache wrote, or is unlisted.
  kStoreFailed,  // A storage call failed.
  // The caller requested something impossible: a key with no pixels, with
  // levels out of range or of a picture larger than the longest file, rows that
  // are incomplete or more than the picture has, rows when no picture has been
  // begun, a path that is too long, or a buffer smaller than a sector.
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
// The cache is one file, such as the file of a book's pictures, and it keeps
// every picture stored in it. The file is:
//
//   0          its header, a sector: how many lists it has, and whose
//              pictures it holds
//   512        for each list, where its newest picture begins, or 0: four
//              bytes each, in whole sectors
//   then       the pictures, one after another
//
// A picture is a header of kHeaderBytes, which records what the picture is, the
// size of the original that it was made from, where the picture before it in its
// list begins, and a checksum of the rows, and carries a checksum of itself; then the rows, RowBytesFor() bytes each,
// and zeros to the end of the last sector. Each pixel is its level, 0 for
// black, packed into BitsFor() bits, with the leftmost pixel in the top bits
// of the first byte.
//
// So a search reads the entry of one list, and then a header for each picture
// in that list, from the newest, until it finds the picture. Where a list
// belongs to one picture, those are the sizes at which it has been shown. A
// search looks at the kLooks newest and no further, so that no file makes it
// read more: an older one is made again.
//
// A caller that shows a picture as large as fits in a box does not know its size
// until it knows the original's, which it would have to read from the original's
// file. Each picture's header states that size, so one search finds the picture
// for the box (BeginReadFitted()), and the original's file stays closed.
//
// The caller says whose pictures the file holds (Use()), such as the EPUB that
// a book's pictures come from. When the cache stores a picture, it starts the
// file over if its owner or its number of lists is another, if its header is
// damaged, or if the picture would make it longer than the most that the cache
// was given.
//
// The cache keeps its file open from one picture to the next, so that finding
// one does not cost a search of the card's folders. It opens the file for
// reading, and again for writing before it first stores a picture. Settle()
// closes a file that is open for writing, because storage can jump about in a
// large file quickly only while it is open for reading (hw/esp32/
// sd_storage.cpp).
//
// Storage reads and writes in sectors, and a write that begins or ends
// partway through a sector costs a read of that sector and a write of all of
// it. So everything in the file begins on a sector, and the cache gathers the
// rows in memory that the caller provides. It writes them to storage as many
// whole sectors at a time as that memory holds, and reads them back the same
// way.
//
// The cache writes a new picture after all the others: its header and its
// rows, then the header again unless that memory held them all, and last the
// entry of its list; and then it syncs the file. Until then no list leads to
// the picture, so a button press or a power loss before that leaves the cache
// as it was, and the next picture is written over the unfinished one. A power
// loss can also leave an entry that leads to a picture that the card does not
// have, or a damaged sector of entries. An entry that does not lead to a whole
// picture ends its list, and those pictures are made again.
//
// A picture can be unlisted: its header says so, and no search for its key
// (BeginRead()) finds it, so that the picture is made again the next time it is
// needed. A caller stores a picture unlisted (FinishWrite()) to show it once,
// because a later making of it would be better. The cache also unlists a
// picture whose rows it finds damaged, in the call that reads the last of them
// (ReadRows()). Only a caller that has a mark for the picture (Stored(),
// Where()) can still read it (Resume()), until the cache stores that picture
// again. It then stores it in the same place, so that a picture that has to be
// made at every visit does not make the file grow.
//
// The cache does not trust what it reads: whatever a file holds, reading it
// ends in a status, and the cache never returns a row that is not complete.
//
// A caller that reads several pictures a few rows at a time, as the glyph
// panel reads pictures that stand side by side on a page, can leave a read
// and continue it later from where it stood (Where(), Resume()), rather than
// read the picture again from its first row. While the file stays open, a
// resumed read costs nothing but the reads of the rows.
//
// After a call that storage failed, the cache closes its file, and opens it
// again for the next. Before it uses a file that it has kept open, it asks
// storage for the file's size, which reads nothing. That call fails for a file
// that storage has finished, because someone has taken the card out and put it
// back, or because the card has rejected a write (core/storage.h), and the
// cache then opens the file again.
class PictureCache {
 public:
  // The most pictures of a list that a search looks at.
  static constexpr std::size_t kLooks = 8;
  // The unit in which storage reads and writes.
  static constexpr std::size_t kSectorBytes = 512;
  // A sector, of which a picture's header uses the first 52 bytes.
  static constexpr std::size_t kHeaderBytes = kSectorBytes;
  // The longest path that the cache can store pictures at: given a longer one,
  // the cache rejects every call.
  static constexpr std::size_t kLongestPath = 96;
  // How many lists a file has: a sector of them at least, and at most the
  // number that keeps making a file to a few writes. Pictures of a book with
  // more share lists.
  static constexpr std::uint32_t kLeastLists = kSectorBytes / 4;
  static constexpr std::uint32_t kMostLists = 4096;
  // The most bytes of a file, unless the caller gives another number. A file on
  // a FAT card holds at most 4 GB, and the larger a file is, the longer the card
  // takes to empty it.
  static constexpr std::uint32_t kMostFileBytes = 0x80000000;

  // The bits that a pixel uses at `levels` levels: 1, 2, 4 or 8. 0 for a
  // number of levels that the cache cannot store.
  static constexpr unsigned BitsFor(std::uint32_t levels) noexcept {
    return levels < 2 ? 0 : levels <= 2 ? 1 : levels <= 4 ? 2 : levels <= 16 ? 4 : levels <= 256 ? 8 : 0;
  }
  // The bytes of each row of a picture with that key.
  static constexpr std::size_t RowBytesFor(const PictureKey& key) noexcept {
    return ((std::size_t{key.width} * BitsFor(key.levels)) + 7) / 8;
  }
  // How many lists the file of `pictures` pictures has: whole sectors of them.
  static constexpr std::uint32_t ListsFor(std::uint32_t pictures) noexcept {
    const std::uint32_t wanted = pictures < kLeastLists ? kLeastLists : pictures > kMostLists ? kMostLists : pictures;
    return ((wanted + kLeastLists - 1) / kLeastLists) * kLeastLists;
  }

  explicit PictureCache(core::Storage& storage, std::uint32_t mostBytes = kMostFileBytes) noexcept
      : storage_(storage), mostBytes_(mostBytes) {}
  ~PictureCache() { Close(); }
  PictureCache(const PictureCache&) = delete;
  PictureCache& operator=(const PictureCache&) = delete;

  // Sets the file: at `path`, for about `pictures` pictures (ListsFor()),
  // which belong to `owner`. Ends whatever was begun, and closes the file
  // before, unless it is the same. Reads nothing. The cache creates the file,
  // and any folder above it that is missing, when it first stores a picture.
  void Use(std::string_view path, std::uint32_t pictures, std::uint64_t owner) noexcept;
  // Sets the memory in which the cache gathers rows on their way to and from
  // storage: the cache uses as many whole sectors of `buffer` as it holds.
  // Until the cache has a sector, it rejects every call. A few KB is the right
  // size: a picture then needs only a few reads and writes. Storage may
  // need the buffer at an address that is a multiple of four to use it
  // directly. The buffer must outlive the cache, or last until the next call of
  // GatherIn(), which ends whatever was begun and closes the file. The cache
  // keeps nothing in the buffer while no picture is open, or between
  // BeginWrite() and the first WriteRows(), so the caller may use it for
  // something else until then.
  void GatherIn(std::span<std::uint8_t> buffer) noexcept;

  // Begins storing the picture of `key`, which writes nothing yet to a file
  // that is there. If a search would come to a copy of that picture, listed or
  // not, the picture will take that copy's place, and the copy can no longer be
  // read. Otherwise it goes after all the others. The caller lists in `keep`
  // where the pictures begin that it will still read (Mark::at), and the cache
  // replaces none of those. `original` is the size of the original, for
  // BeginReadFitted(), if the caller knows it. Costs the search that BeginRead() costs, and the
  // opening of the file for writing. For a new file it writes the header and
  // the lists: at most 33 sectors.
  [[nodiscard]] PictureCacheStatus BeginWrite(const PictureKey& key, std::span<const std::uint32_t> keep = {},
                                              PictureSize original = {}) noexcept;
  // Writes the picture's next rows, complete: a multiple of RowBytesFor()
  // bytes.
  [[nodiscard]] PictureCacheStatus WriteRows(std::span<const std::uint8_t> rows) noexcept;
  // Once every row is written: writes the last of them, the header and the
  // entry of the list, and syncs the file. With `listed` false, only the mark
  // that Stored() returns finds the picture.
  [[nodiscard]] PictureCacheStatus FinishWrite(bool listed = true) noexcept;

  // Finds the picture of `key`, and begins reading it: a read of its list's
  // entry, and at most kLooks reads of a header. Returns kOk only if the
  // picture is there, whole as far as its header and the file's size tell. If
  // the cache does not find it, the status is the worst of what it found, in
  // this order: kStoreFailed, then kDamaged (which may have been this
  // picture), then kOther, then kMissing.
  [[nodiscard]] PictureCacheStatus BeginRead(const PictureKey& key) noexcept;
  // The same for the picture that is as large as fits in a box: `key` has the
  // box's width and height. The picture must be stored with the size of its
  // original, which says how large that is (PictureSize::FittedTo()). If it
  // returns kOk, `key` has the picture's own width and height; if not, `key` is
  // unchanged. Costs what BeginRead() costs.
  [[nodiscard]] PictureCacheStatus BeginReadFitted(PictureKey& key) noexcept;
  // Reads the picture's next complete rows into all of `rows`: a multiple of
  // RowBytesFor() bytes. Returns kDamaged if they are not all there, or, at
  // the last row, if the rows differ from what the cache wrote. In that last
  // case it also unlists the picture, which costs one more open of the file,
  // for writing, a read and a write of the header's sector, and a sync.
  [[nodiscard]] PictureCacheStatus ReadRows(std::span<std::uint8_t> rows) noexcept;

  // The rows written or read so far.
  std::uint32_t Rows() const noexcept { return rows_; }

  // Where a read stands: where in the file the picture begins; the rows read
  // so far, and their checksum; the checksum of all the rows that the picture's
  // header records; and which opening of the file the mark was made in.
  struct Mark {
    std::uint32_t at = 0;
    std::uint32_t rows = 0;
    std::uint32_t crc = 0;
    std::uint32_t kept = 0;
    std::uint32_t opened = 0;
  };
  // While the cache reads a picture, and has not read its last row: where the
  // read stands, so that the caller can continue it later (Resume()).
  std::optional<Mark> Where() const noexcept;
  // Once FinishWrite() has returned kOk, and until the next call that begins
  // something: where a read of the picture just stored begins, so that the
  // caller can read it (Resume()) without searching for it.
  Mark Stored() const noexcept { return {.at = at_, .rows = 0, .crc = 0, .kept = crc_, .opened = opened_}; }
  // Continues reading the picture of `key` from where `mark` stands: the next
  // ReadRows() returns the row after the last one read. While the file has
  // stayed open since the mark was made, this reads nothing, and the check of
  // the rows' checksum at the last row finds out if they are no longer the
  // same. Where the cache has opened the file again since, it reads the
  // picture's header, and continues only if that is still the header of that
  // picture, listed or not, with the checksum of its rows that the mark
  // records. If not, it returns kOther, or what opening the file or reading the
  // header returned.
  // The first read begins where the sector that holds the next row begins, and
  // reads only the whole sectors that hold the next `nextRows` rows, the rows
  // the caller expects to read before it leaves the read again, if the memory
  // holds them; with `nextRows` 0, it reads as much as the memory holds. The
  // check of the rows' checksum at the last row covers the rows read before the
  // mark as well.
  [[nodiscard]] PictureCacheStatus Resume(const PictureKey& key, const Mark& mark, std::uint32_t nextRows) noexcept;

  // Ends whatever was begun, and keeps the file open. No search finds a picture
  // that was not finished.
  void End() noexcept { mode_ = Mode::kNone; }
  // The same, and closes the file if it is open for writing.
  void Settle() noexcept;
  // Ends whatever was begun, and closes the file.
  void Close() noexcept;

 private:
  enum class Mode : std::uint8_t { kNone, kWriting, kReading };

  // What a picture's header holds.
  struct Held {
    PictureCacheStatus status =
        PictureCacheStatus::kMissing;  // kOk for a whole header of a picture that fits in the file.
    PictureKey key;
    PictureSize original;
    std::uint32_t before = 0;  // Where the picture before it in its list begins, or 0.
    std::uint32_t rowsCrc = 0;
    bool unlisted = false;
  };
  // What a search found.
  struct Found {
    PictureCacheStatus status = PictureCacheStatus::kMissing;  // kOk if it found the picture, listed.
    PictureKey key;                                            // Its key,
    std::uint32_t at = 0;                                      // where it begins,
    std::uint32_t rowsCrc = 0;                                 // and the checksum of its rows.
    std::uint32_t newest = 0;  // Where the newest picture of the list begins, or 0 if none is whole.
    // The newest copy of the picture that the caller does not keep, listed or
    // not: where it begins, or 0, and the picture before it in the list.
    std::uint32_t copyAt = 0;
    std::uint32_t copyBefore = 0;
  };

  // Whether the cache has what it needs, and can store a picture with this key.
  bool Ready(const PictureKey& key) const noexcept;
  // Where the entry of the list of `key` is in the file.
  std::uint32_t EntryAt(const PictureKey& key) const noexcept;
  // The bytes that a picture with this key takes in the file.
  static std::uint64_t BytesOf(const PictureKey& key) noexcept;
  // Opens the file, if it is not open so already, and checks its header.
  // Returns kMissing if there is none, and kOther or kDamaged, with the file
  // closed, if it is not one that this cache can use.
  PictureCacheStatus OpenFile(bool writing) noexcept;
  // Makes the file anew, with no picture in it, open for writing.
  PictureCacheStatus MakeFile() noexcept;
  void CloseFile() noexcept;
  // Reads a sector of the file into `sector`: false, with the file closed, if
  // storage fails.
  bool ReadSector(std::uint32_t at, std::span<std::uint8_t> sector) noexcept;
  // Writes bytes into the file at `at`: false, with the file closed, if storage
  // fails.
  bool Write(std::uint32_t at, std::span<const std::uint8_t> bytes) noexcept;
  bool Sync() noexcept;
  // Reads the header of the picture at `at`. The picture is damaged unless it
  // ends at `end` or before. Reads nothing if it does not begin before that.
  Held Look(std::uint32_t at, std::uint32_t end) noexcept;
  // Which picture a search looks for: the one of a key, or the one of a key whose
  // width and height are those of a box that the picture fits in.
  enum class Wanted : std::uint8_t { kExact, kFitted };
  // Whether `held` is that picture.
  static bool Is(const Held& held, const PictureKey& key, Wanted wanted) noexcept;
  // Looks for the picture of `key` in the file, which it opens for reading or,
  // if `writing`, for writing.
  Found Search(const PictureKey& key, Wanted wanted, bool writing, std::span<const std::uint32_t> keep) noexcept;
  // Finds that picture and begins reading it.
  Found BeginFound(const PictureKey& key, Wanted wanted) noexcept;
  // Writes the bytes gathered in the buffer at their position in the file.
  bool Flush() noexcept;
  // Fills the first sector of the buffer with the header of the picture of
  // `key_`, whose rows have the checksum `crc`.
  void FillHeader(std::uint32_t crc, bool unlisted) noexcept;
  // Begins reading the picture of `key` from where `mark` stands.
  void BeginRows(const PictureKey& key, const Mark& mark) noexcept;
  // Unlists the picture just read, whose rows are damaged.
  void Unlist() noexcept;

  core::Storage& storage_;
  std::uint32_t mostBytes_;
  std::array<char, kLongestPath> path_{};
  std::size_t pathBytes_ = 0;  // 0 for none, or for a path that is too long.
  std::uint32_t lists_ = 0;
  std::uint64_t owner_ = 0;
  std::span<std::uint8_t> buffer_;  // As many whole sectors as the caller provided.
  std::size_t gathered_ = 0;        // Bytes in it: waiting to be written, or read and not yet all returned,
  std::size_t given_ = 0;           // of which the cache has returned this many.
  std::uint32_t position_ = 0;      // The position in the file of the buffer's next write or read.
  core::FileHandle file_ = core::kNoFile;
  bool writable_ = false;     // The file is open for writing.
  std::uint32_t opened_ = 0;  // How many times the cache has opened a file.
  std::uint32_t size_ = 0;    // The whole sectors of the file, as it was when last open.
  // Where the next new picture goes: past the last one that was finished.
  std::uint32_t end_ = 0;
  Mode mode_ = Mode::kNone;
  // The picture being written or read, and where it begins.
  PictureKey key_;
  PictureSize original_;  // When writing.
  std::uint32_t at_ = 0;
  std::uint32_t before_ = 0;  // The picture before it in its list, or 0, when writing.
  bool added_ = false;        // It goes after all the others, when writing.
  std::uint32_t rows_ = 0;
  std::uint32_t crc_ = 0;   // Of the rows so far,
  std::uint32_t kept_ = 0;  // and as the header records it, when reading.
  std::size_t skip_ = 0;    // Bytes of the next read to pass over: a resumed read begins at a sector's start.
  std::size_t ahead_ = 0;   // The most bytes the next read reads, if not 0: a resumed read reads what the caller needs.
};

}  // namespace bn::draw

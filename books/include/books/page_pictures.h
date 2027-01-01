#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <variant>

#include "core/byte_store.h"
#include "core/clock.h"
#include "core/work_slice.h"
#ifdef BN_PICTURE_JOBS
#include "core/job.h"
#include "draw/dither_jobs.h"
#endif
#include "books/book_epub.h"
#include "books/card_paths.h"
#include "books/epub_cover.h"
#include "books/workspace.h"
#include "core/picture_size.h"
#include "core/storage.h"
#include "draw/drawing_maker.h"
#include "draw/picture_cache.h"
#include "draw/picture_maker.h"
#include "draw/picture_rows.h"
#include "draw/spool.h"
#include "epub/bundle.h"
#include "epub/zip.h"

namespace bn::reader {

// The pictures of one page. PagePictures makes each picture at the size and in
// the levels that the panel shows, and stores it in the book's file of pictures
// (draw/picture_cache.h). Add() adds a picture as a box, whose rows
// PagePictures reads from that file while the glyph panel draws the page.
// AddBitmap() adds a small picture as a bitmap, which PagePictures fills before
// the page is shown. docs/page-pictures.md explains both.
//
// For each page, call Clear(), then Add(), AddFitted(), or AddBitmap() for each
// picture, then BeginMaking(), and then Step() or MakeUntil() until it returns
// false. Only then show the page.
//
// If PagePictures cannot show a picture, the picture's space stays blank.
// Note() returns the reason for a box, and BitmapRecord::note is a bitmap's.
//
// PagePictures allocates its memory when it first needs it, and can have three
// files open at once, of the few that storage allows (core::Storage::kMaxOpen).
// It keeps the memory and two of the files from page to page. GiveBackMemory()
// frees the memory and closes the files.
//
// Used by one task.
class PagePictures final : public draw::PictureRows {
 public:
  // The most boxes on a page.
  static constexpr std::size_t kMostPictures = draw::kMostPagePictures;
  // The least room for a picture's decoded rows.
  static constexpr std::size_t kLeastRowBytes = 16384;
  // The room for a picture's decoded rows on a page `pageWidth` pixels wide. It
  // is enough for a 4:2:0 JPEG twice as wide as the page, which the decoder
  // reads in units of 16 by 16 pixels, and for a drawing as large as the page.
  // PagePictures does not show a PNG or a GIF whose rows need more
  // (docs/page-pictures.md, Memory).
  static constexpr std::size_t RowBytesFor(std::uint16_t pageWidth) noexcept {
    const std::size_t units = ((std::size_t{pageWidth} * 2) + 15) / 16;
    return std::max({units * 256, kLeastRowBytes, draw::DrawingMaker::RowBytesFor(pageWidth)});
  }
  // The largest progressive JPEG, as a file, that PagePictures copies from the
  // EPUB so that the maker can read all of its scans.
  static constexpr std::uint32_t kMostCopyBytes = 8388608;
  // Add(), AddFitted(), and AddBitmap() return this for a picture that they
  // reject.
  static constexpr std::uint32_t kNone = 0xFFFFFFFF;
  // How many different bitmaps AddBitmap() accepts for a page. The limit bounds
  // its search for a bitmap that the page already has.
  static constexpr std::size_t kMostBitmaps = 32;
  // The most pixels on a side of a bitmap, which the glyph panel limits.
  static constexpr std::uint16_t kLargestBitmap = 255;

  // The state of one of the page's pictures.
  enum class State : std::uint8_t {
    kWaiting,   // PagePictures has not finished with it.
    kKept,      // The cache has it. If its rows proved to be damaged, Note() returns that.
    kNotShown,  // It cannot be shown. Note() returns the reason.
  };

  // How the maker drew an SVG: how many shapes it filled and stroked, and which
  // kinds of content it did not draw as written, as bits of draw::SvgLeftOut.
  struct Drawn {
    std::uint32_t shapes = 0;
    std::uint32_t strokes = 0;
    std::uint32_t leftOut = 0;
  };

  // The maker of the current picture: the first for a PNG, a JPEG, or a GIF,
  // and the second for a drawing. They use the same memory.
  using Maker = std::variant<draw::PictureMaker, draw::DrawingMaker>;

  // The record of a bitmap, which PagePictures keeps at the end of the memory
  // for bitmaps. `at` is where the bitmap begins in that memory. `made` is
  // whether PagePictures had to make the picture, because the cache did not
  // have it or had a damaged one.
  struct BitmapRecord {
    std::uint16_t number = 0;
    std::uint8_t width = 0;
    std::uint8_t height = 0;
    std::uint16_t at = 0;
    State state = State::kWaiting;
    bool made = false;
    core::PictureKind fileKind = core::PictureKind::kOther;
    std::uint32_t makingUs = 0;
    const char* note = nullptr;
  };

  // The longest name of the folder of the books' pictures.
  static constexpr std::size_t kLongestFolder = draw::PictureCache::kLongestPath - kPicturesNameBytes;

  // `folder` is the folder on the card that holds a file of pictures for each
  // book, and `levels` is the panel's number of gray levels. `storage`,
  // `clock`, and `workspace` must outlast this object.
  PagePictures(core::Storage& storage, core::Clock& clock, std::string_view folder, std::uint32_t levels,
               std::uint16_t pageWidth, ReaderWorkspace* workspace = nullptr) noexcept;
  // The size of the buffer in which the cache gathers its reads and writes.
  static constexpr std::size_t kGatherBytes = 4096;
  // A step of recording a drawing fills at most one gather buffer, so it writes
  // to the card at most once.
  static_assert(kGatherBytes % draw::SpoolWriter::kChunkBytes == 0);
  static_assert(draw::DrawingMaker::kChunksPerStep * draw::SpoolWriter::kChunkBytes <= kGatherBytes);

  PagePictures(const PagePictures&) = delete;
  PagePictures& operator=(const PagePictures&) = delete;
  ~PagePictures() { CloseScans(); }
#ifdef BN_PICTURE_JOBS
  // Call this once, before any other function. `jobs` must outlast this object,
  // which allocates the buffers for its jobs here and keeps them.
  void UseJobs(core::JobExecutor& jobs) noexcept;
#endif

  // Sets the book to which the pages belong: its bundle, and the path of its
  // EPUB. `bundle` must stay alive until the next call to Book() or NoBook().
  // It must be open, with no work in progress, at every call to Step() or
  // MakeUntil().
  void Book(epub::Bundle& bundle, std::string_view epubPath);
  // The same for a book that has no bundle, of which PagePictures can show only
  // the cover. `cover` must stay alive until the next call to Book() or
  // NoBook().
  void Book(const EpubCover& cover, std::string_view epubPath);
  // Forgets the book, and removes the page's pictures, as Book() also does.
  void NoBook() noexcept;

  // Removes the page's pictures, and abandons any that is being made.
  void Clear() noexcept;
  // Frees the memory, and closes the EPUB and the file of pictures.
  // PagePictures allocates and opens them again when it next needs them. This
  // also clears the page, unless `keepBitmaps` is true and the page has only
  // bitmaps, all of them finished. The caller can then still show the page and
  // read the bitmaps' records, for as long as it keeps the memory for bitmaps.
  void GiveBackMemory(bool keepBitmaps = false) noexcept;
  // Frees the memory for making pictures, so that other code can use the whole
  // of the workspace's first block. Row() still works. This also closes the
  // EPUB, which PagePictures opens and checks again for the next picture that
  // the cache does not have. Returns false if a picture is being made, if there
  // is no workspace, or if other code is using that block.
  [[nodiscard]] bool ReleaseDecoderMemory() noexcept;
  // Adds picture `number` of the book as a box, `width` by `height` pixels.
  // Returns the box's index, for the glyph panel, or kNone if the page has
  // kMostPictures boxes already, or if the size is zero or wider than the page.
  std::uint32_t Add(std::uint16_t number, std::uint16_t width, std::uint16_t height) noexcept;
  // Adds picture `number` of the book as a box, as large as fits in `width` by
  // `height` pixels with its own proportions. Width() and Height() return its
  // size once PagePictures has found or made it. Returns kNone as Add() does.
  // An SVG is not shown.
  std::uint32_t AddFitted(std::uint16_t number, std::uint16_t width, std::uint16_t height) noexcept;
  // Adds picture `number` of the book as a bitmap in `bitmaps`, the page's
  // memory for bitmaps, of which the caller already uses the first `used`
  // bytes. PagePictures fills the bitmap before the page is shown.
  //
  // Returns where in `bitmaps` the bitmap begins, for the glyph panel. If the
  // page already has a bitmap of the picture at this size, AddBitmap() returns
  // where that one begins. Otherwise the new bitmap takes draw::PictureBytes()
  // from `used` on, and AddBitmap() adds them to `used`. The bitmap's record
  // takes the last bytes of `bitmaps`, and AddBitmap() shortens `bitmaps` by
  // them.
  //
  // Returns kNone, and takes nothing, if:
  //   - AddBitmap() has already added kMostBitmaps bitmaps to the page;
  //   - `bitmaps` has no room for the bitmap and its record;
  //   - the bitmap would begin more than 65,535 bytes into `bitmaps`; or
  //   - a side is zero, more than kLargestBitmap, or wider than the page.
  //
  // `bitmaps` must begin at the same byte in every call for a page, and the
  // caller must not change the bitmap until the pictures are made.
  std::uint32_t AddBitmap(std::uint16_t number, std::uint16_t width, std::uint16_t height,
                          std::span<std::uint8_t>& bitmaps, std::uint32_t& used) noexcept;
  // How many boxes the page has, and how many bitmaps. Bitmap() returns the
  // record of a bitmap, by the order in which AddBitmap() added them.
  std::size_t Count() const noexcept { return count_; }
  std::size_t BitmapCount() const noexcept { return bitmapCount_; }
  BitmapRecord Bitmap(std::size_t index) const noexcept;
  bool Any() const noexcept { return count_ + bitmapCount_ != 0; }

  // Makes the pictures that the cache does not have, and fills the page's
  // bitmaps: BeginMaking(), and then Step() until it returns false.
  void BeginMaking() noexcept;
  [[nodiscard]] bool Step() noexcept;
  // Runs at least one step. Yields when input arrives, time runs out, or
  // the next step needs a worker result. Returns true if work remains.
  [[nodiscard]] bool MakeUntil(const core::Deadline& deadline) noexcept;
  // Whether PagePictures can do nothing until a worker finishes its job, so
  // that the caller can end its turn. The application may pause until then only
  // if JobWillWake() is true, because not every core::JobExecutor wakes the
  // loop.
  bool WaitingForJob() const noexcept {
#ifdef BN_PICTURE_JOBS
    return jobs_ && jobs_->Waiting();
#else
    return false;
#endif
  }
  bool JobWillWake() const noexcept {
#ifdef BN_PICTURE_JOBS
    return jobs_ && jobs_->WillWake();
#else
    return false;
#endif
  }

  // About box `index`: its number in the book, its size, what happened to it,
  // and the reason if it is not shown.
  std::uint16_t Number(std::uint32_t index) const noexcept { return pictures_[index].number; }
  std::uint16_t Width(std::uint32_t index) const noexcept { return pictures_[index].width; }
  std::uint16_t Height(std::uint32_t index) const noexcept { return pictures_[index].height; }
  State StateOf(std::uint32_t index) const noexcept { return pictures_[index].state; }
  const char* Note(std::uint32_t index) const noexcept { return pictures_[index].note; }
  // For the log. Made() is whether PagePictures had to make the picture,
  // because the cache did not have it. For a picture that it made, ReadWidth()
  // and ReadHeight() are the size at which it decoded the file, KindName() is
  // the kind of picture, such as "4:2:0" or "palette", and the times are those
  // that each part took. For an SVG, the size is 0, and KindName() is the
  // status of its reader, such as "ok".
  bool Made(std::uint32_t index) const noexcept { return pictures_[index].made; }
  std::uint32_t ReadWidth(std::uint32_t index) const noexcept { return pictures_[index].readWidth; }
  std::uint32_t ReadHeight(std::uint32_t index) const noexcept { return pictures_[index].readHeight; }
  const char* FileName(std::uint32_t index) const noexcept { return FileNameOf(pictures_[index].fileKind); }
  static const char* FileNameOf(core::PictureKind kind) noexcept {
    switch (kind) {
      case core::PictureKind::kJpeg:
        return "JPEG";
      case core::PictureKind::kGif:
        return "GIF";
      case core::PictureKind::kSvg:
        return "SVG";
      default:
        return "PNG";
    }
  }
  const char* KindName(std::uint32_t index) const noexcept { return pictures_[index].kind; }
  const draw::PictureMaker::Times& Timing(std::uint32_t index) const noexcept { return pictures_[index].times; }
  std::uint64_t KeepingUs(std::uint32_t index) const noexcept { return pictures_[index].keepingUs; }
  std::uint64_t MakingUs(std::uint32_t index) const noexcept { return pictures_[index].makingUs; }
  // For a progressive JPEG: whether PagePictures made it from a copy, how long
  // the copy took, how many scans the maker decoded, and how many it left out.
  bool Copied(std::uint32_t index) const noexcept { return pictures_[index].copied; }
  std::uint64_t CopyingUs(std::uint32_t index) const noexcept { return pictures_[index].copyingUs; }
  std::uint32_t Scans(std::uint32_t index) const noexcept { return pictures_[index].scans; }
  std::uint32_t ScansLeftOut(std::uint32_t index) const noexcept { return pictures_[index].scansLeftOut; }
  // Whether it is an SVG, and how the maker drew it. For an SVG, Timing()
  // returns the time spent drawing as `scaling`.
  bool IsDrawing(std::uint32_t index) const noexcept { return pictures_[index].fileKind == core::PictureKind::kSvg; }
  const Drawn& Drawing(std::uint32_t index) const noexcept { return pictures_[index].drawn; }

  // Whether PagePictures has found the book's EPUB, and its path, which is empty
  // until then.
  bool EpubFound() const noexcept { return epub_.Found(); }
  std::string_view EpubPath() const noexcept { return epub_.Path(); }

  // draw::PictureRows: reads row `y` of box `index` from the cache into `ink`,
  // a byte for each pixel, from 0 (paper) to 3 (black). Returns false if it
  // cannot read the row, which then stays blank.
  [[nodiscard]] bool Row(std::uint32_t index, std::uint32_t y, std::span<std::uint8_t> ink) noexcept override;

 private:
  // How far making the current picture has progressed.
  enum class Making : std::uint8_t {
    kRecord,      // Next: read its record from the bundle, and look in the cache.
    kEpub,        // Looking for the EPUB.
    kHeader,      // Reading its header.
    kCopy,        // Copying a progressive JPEG from the EPUB to the file for scans.
    kRows,        // Making its rows and storing them.
    kDrawing,     // Making a drawing, and storing its rows.
    kCheck,       // Reading the rest of its entry in the EPUB, to check the entry's checksum.
    kBitmapRows,  // Reading its rows from the cache into its bitmap.
  };

  struct Picture {
    std::uint16_t number = 0;
    std::uint16_t width = 0;
    std::uint16_t height = 0;
    // Whether AddFitted() added it. `width` and `height` are then those of its
    // box until PagePictures finds it in the cache or reads its header.
    bool fitted = false;
    State state = State::kWaiting;
    bool made = false;
    const char* note = nullptr;
    const char* kind = "?";
    epub::ZipEntry entry;
    core::PictureKind fileKind = core::PictureKind::kOther;
    draw::PictureKey key;
    std::uint32_t readWidth = 0;
    std::uint32_t readHeight = 0;
    draw::PictureMaker::Times times;
    std::uint64_t keepingUs = 0;
    std::uint64_t makingUs = 0;
    bool copied = false;
    // Whether it needed a copy that the card could not store.
    bool copyFailed = false;
    std::uint64_t copyingUs = 0;
    std::uint32_t scans = 0;
    std::uint32_t scansLeftOut = 0;
    Drawn drawn;
    // The picture's offset in the cache's file, and the number of rows that
    // PagePictures had read when the glyph panel last moved on to another box.
    draw::PictureCache::Mark mark;
  };

  // Receives each row that the picture maker makes, and packs and stores it.
  class Kept final : public draw::RowSink {
   public:
    explicit Kept(PagePictures& owner) noexcept : owner_(owner) {}
    void Row(std::uint32_t y, std::span<const std::uint8_t> gray) noexcept override;

   private:
    PagePictures& owner_;
  };

  // Keeps a drawing's recording in the file for scans. It gathers its writes in
  // the cache's gather buffer, which the cache does not use before the first
  // row.
  class Recording final : public draw::SpoolStore {
   public:
    explicit Recording(PagePictures& owner) noexcept : owner_(owner) {}
    [[nodiscard]] bool Append(std::span<const std::uint8_t> bytes) noexcept override;
    [[nodiscard]] bool ReadAt(std::uint32_t offset, std::span<std::uint8_t> bytes) noexcept override;
    // Writes the gathered bytes.
    [[nodiscard]] bool Flush() noexcept;

   private:
    PagePictures& owner_;
  };

  // ReadingMemory() allocates the memory for reading from the cache, and
  // MakingMemory() the memory for making a picture. Both return true if it is
  // allocated. FreeDecoder() frees the memory for making pictures, except
  // `sums_`, which is in the region of the cache's buffers. ReleaseDecoder()
  // frees only the part of a workspace that other code borrows while
  // PagePictures makes no picture (docs/import-memory.md).
  bool ReadingMemory() noexcept;
  void FreeDecoder() noexcept;
  void ReleaseDecoder() noexcept;
  bool MakingMemory() noexcept;
  // These return one of the two makers, and construct it in place of the other
  // if necessary.
  draw::PictureMaker::Memory PictureMemory() const noexcept;
  draw::PictureMaker& Pictures() noexcept;
  draw::DrawingMaker& Drawings() noexcept;
  // The book's EPUB, as its bundle or its cover's record describes it.
  struct Source {
    BookEpub::Identity epub;
    std::uint16_t pictures = 0;
  };
  Source BookSource() const noexcept;
  void SetBook(epub::Bundle* bundle, const EpubCover* cover, std::string_view epubPath);
  // Finds the record of picture `number`. False if the book has no such
  // picture, the EPUB lacks its file, or the bundle cannot be read.
  bool FindFile(std::uint16_t number, epub::BundleFile& file) noexcept;
  // Begins making the current picture from the EPUB, or ends it if there is not
  // enough memory.
  void BeginEpub() noexcept;
  // Ends the current picture, and goes on to the next. `why` is the reason if
  // it is not shown, and null if it is.
  void Done(const char* why) noexcept;
  // Opens the current picture's entry at its start. False if that fails.
  bool OpenEntry() noexcept { return epub_.OpenEntry(Current().entry, *entry_); }
  // Sets the size of a fitted picture and of its key.
  static void Fit(Picture& picture, draw::PictureSize size) noexcept;
  // Creates the file for scans. False if that fails.
  bool OpenScans() noexcept;
  // Begins making the current picture, a drawing whose entry is open.
  void BeginDrawing() noexcept;
  // Records how making it ended, and stores it if it is complete.
  void DrawingMade() noexcept;
  // One step of the copy. Begins the picture's rows when the copy is complete,
  // or when the card cannot store it.
  void CopyStep() noexcept;
  // Closes and removes the file for scans.
  void CloseScans() noexcept;
  // Begins making the current picture's rows, from its copy, or from its open
  // entry if there is no copy.
  void BeginRows() noexcept;
  // Reads the next part of the entry that the picture's decoder left unread.
  // True once the entry has ended or the reading has failed.
  bool RestOfEntryRead() noexcept;
  // Completes the current picture in the cache, which has all of its rows.
  void Keep() noexcept;
  // A step of making the current picture.
  void MakeStep() noexcept;
  void KeepRow(std::span<const std::uint8_t> gray) noexcept;
  // The record of the current picture: a box's, or the one that the bitmaps
  // share.
  Picture& Current() noexcept { return at_ < bitmapCount_ ? currentBitmap_ : pictures_[at_ - bitmapCount_]; }
  // Begins storing the current picture in the cache.
  bool BeginWrite() noexcept;
  // Continues once the cache has the current picture: ends a box, or begins to
  // fill a bitmap. `open` is true if the cache has just
  // found the picture, and false if it has just stored it.
  void Stored(bool open) noexcept;
  // Reads the next row from the cache into the current bitmap.
  void BitmapRowStep() noexcept;
  // Replaces the record of bitmap `index`.
  void PutBitmap(std::size_t index, const BitmapRecord& record) noexcept;

  core::Storage& storage_;
  core::Clock& clock_;
  std::uint32_t levels_;
  std::uint16_t pageWidth_;
  ReaderWorkspace* workspace_;
  draw::PictureCache cache_;
  // The file for scans holds the copy of a progressive JPEG, or the recording
  // of a drawing. Its path is an array, because a string would allocate memory
  // in the constructor, which cannot report that the allocation failed.
  static constexpr std::string_view kScansSuffix = "/scans.tmp";
  std::array<char, kLongestFolder + kScansSuffix.size()> scansPathBytes_{};
  std::string_view scansPath_;
  std::string_view folder_;
  std::string picturesPath_;  // The file of the book's pictures.
  core::FileHandle scansFile_ = core::kNoFile;
  std::optional<core::FileByteStore> scansStore_;
  // How many bytes of the file are written, and how many wait in memory.
  std::uint32_t copied_ = 0;
  std::size_t copyHeld_ = 0;
  // Converts a level of a stored row, where 0 is black, to ink (Row()). Only a
  // damaged row can hold a level above the panel's highest, which converts to
  // the same ink as the highest.
  std::array<std::uint8_t, 256> inkOf_{};

  // The book: its bundle, or only its cover, or neither.
  epub::Bundle* bundle_ = nullptr;
  const EpubCover* cover_ = nullptr;
  BookEpub epub_;

  std::array<Picture, kMostPictures> pictures_{};
  // The page's bitmaps: how many there are, the memory that holds them and
  // their records, and, for the one that PagePictures is making, its picture
  // and its next row.
  std::size_t bitmapCount_ = 0;
  std::span<std::uint8_t> bitmapBytes_;
  Picture currentBitmap_;
  std::uint32_t bitmapRow_ = 0;
  std::size_t count_ = 0;
  std::size_t at_ = 0;  // The current picture: the bitmaps come first, then the boxes.
  Making making_ = Making::kRecord;
  bool makingOn_ = false;
  bool keptWell_ = true;  // The cache has stored every row of the current picture so far.

  // The box that Row() is reading from the cache, and its next row.
  std::uint32_t reading_ = kNone;
  std::uint32_t nextRow_ = 0;

  // For reading: the cache's sectors, and a row as the cache stores it.
  WorkspacePtr<std::uint8_t[]> gather_;
  WorkspacePtr<std::uint8_t[]> kept_;
  // For making.
  WorkspacePtr<std::uint8_t[]> zipWindow_;
  WorkspacePtr<std::uint8_t[]> pictureWindow_;
  WorkspacePtr<std::uint8_t[]> rows_;
  WorkspacePtr<std::uint32_t[]> sums_;
  WorkspacePtr<std::uint8_t[]> scaled_;
  WorkspacePtr<std::uint8_t[]> row_;
  WorkspacePtr<std::int16_t[]> errors_;
  WorkspacePtr<epub::ZipEntryReader> entry_;
#ifdef BN_PICTURE_JOBS
  // Declared before maker_, because the maker has to stop its last job before
  // this object is destroyed.
  std::unique_ptr<draw::DitherJobs> jobs_;
#endif
  WorkspacePtr<Maker> maker_;
  Kept keptSink_;
  Recording recording_;
};

}  // namespace bn::reader

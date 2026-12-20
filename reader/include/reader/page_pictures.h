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

#include "core/block_file.h"
#include "core/byte_store.h"
#include "core/clock.h"
#include "core/picture_size.h"
#include "core/storage.h"
#include "draw/picture_cache.h"
#include "draw/picture_maker.h"
#include "epub/bundle.h"
#include "epub/zip.h"
#include "reader/glyph_panel.h"

namespace bn::reader {

// The pictures of a page of a book. PagePictures makes each picture at the
// size it is shown and in the panel's levels, stores it in the picture
// cache (draw/picture_cache.h), and supplies its rows from there to the
// glyph panel as the glyph panel makes the page's bands
// (GlyphPanel::PictureRows).
//
// A bundle holds no pictures, only where each one is in the book's EPUB
// (epub/bundle.h), so PagePictures reads a picture that the cache does not
// have from the EPUB. It reads the EPUB at the path it is given if the file
// has the length the bundle records for its EPUB, and its ZIP directory has
// the checksum the bundle records (epub::ZipDirectorySum). PagePictures does
// not open the EPUB for a book whose pictures the cache has.
//
// The cache knows a picture by what the bundle records about it: its
// source is the checksum of its EPUB's directory and where its entry
// begins, and its size and time are the entry's size and checksum. So a
// picture made for one bundle serves every bundle of the same EPUB, and
// PagePictures makes a picture again when its file changes.
//
// PagePictures does not trust what it reads. It shows nothing for a picture
// that it cannot find, read or store, and reports what happened to it (Note()).
//
// A progressive JPEG has every block of the picture in each of its scans, and
// the picture maker reads those scans in step, each from its own place in the
// file (draw/jpeg.h). An entry of an EPUB is compressed, and can only be read
// from its start. So PagePictures first copies a progressive JPEG out of the
// EPUB into a file of its own on the card, `scans.tmp` in the cache's folder,
// and the picture maker makes the picture from that file. PagePictures
// removes the file once the picture is made, and a copy that a loss of power
// leaves behind is overwritten by the next one. Where it cannot write the
// copy, or the JPEG is larger than kMostCopyBytes, the picture maker makes
// the picture from the EPUB as it does without a file: from its first scan,
// an eighth of its size enlarged. If reading the entry or checking its
// checksum fails during the copy, PagePictures discards the picture.
//
// The ZIP reader knows whether an entry's bytes are the ones that the EPUB's
// directory records only at the entry's end, and a picture's reader stops at
// the picture's last row, which can come before that: a JPEG's first scan
// ends long before its file does. So once PagePictures has made a picture
// from the EPUB, it reads the rest of the picture's entry, 4 KB at a time,
// and stores the picture only if the entry's checksum is right. The
// cache knows the picture by that checksum, so a picture stored from damaged
// bytes would otherwise serve a sound copy of the same EPUB as well.
//
// PagePictures reads a picture's rows from the cache in order. Where the
// glyph panel moves from one picture to another and back, as it does for
// pictures that stand side by side, PagePictures continues the picture's
// read from the row where it stood, rather than from the first row. Each
// return to a picture costs an open of its file, a read of its header, and a
// read of the whole sectors that hold the band's rows.
//
// Memory. Reading a page's pictures from the cache uses about 4.5 KB, and
// making one that the cache does not have about 106 KB more: the EPUB's
// 4 KB block and the ZIP reader's 32 KB window, PNG's 32 KB window (which
// also holds a GIF's decoding tables), 16 KB or more for the rows of a
// picture as it is read (RowBytesFor()), the picture maker's 13.6 KB, and the
// scaler's and the ditherer's rows. PagePictures allocates each from the heap
// the first time it needs it, and keeps it.
//
// Nothing here waits. The caller begins making the page's pictures
// (BeginMaking()) and continues a step at a time (Step()). A step is one
// look for the EPUB (a file's size, opening it as a ZIP file, or one read
// of its directory), a record read from the bundle, a look in the cache,
// one read of up to 4 KB of a progressive JPEG from the EPUB with at most
// one write of 4 KB to its copy, or a step of the picture maker together
// with storing the rows it makes.
//
// One task uses it.
class PagePictures final : public GlyphPanel::PictureRows {
 public:
  // The most pictures of a page.
  static constexpr std::size_t kMostPictures = GlyphPanel::kMostPictures;
  // The least space for a picture's rows as they are read.
  static constexpr std::size_t kLeastRowBytes = 16384;
  // The space for them on a page `pageWidth` pixels wide. PagePictures does
  // not show a PNG or a GIF whose rows need more, and the picture maker reads
  // a JPEG whose rows need more at a smaller size, and enlarges it.
  //
  // It is enough for a 4:2:0 JPEG twice as wide as the page. A wider one is
  // at least as wide as the page at half its size, so the maker reads no
  // 4:2:0 JPEG smaller than the page shows it. Such a JPEG is read in rows of
  // units of 16 by 16 pixels.
  static constexpr std::size_t RowBytesFor(std::uint16_t pageWidth) noexcept {
    const std::size_t units = ((std::size_t{pageWidth} * 2) + 15) / 16;
    return std::max<std::size_t>(units * 256, kLeastRowBytes);
  }
  // The largest progressive JPEG, as a file, that PagePictures copies out of
  // the EPUB to read by every scan.
  static constexpr std::uint32_t kMostCopyBytes = 8388608;
  // What Add() returns for a picture that it does not add.
  static constexpr std::uint32_t kNone = 0xFFFFFFFF;

  // What happened to one of the page's pictures.
  enum class State : std::uint8_t {
    kWaiting,   // Not looked for yet.
    kKept,      // The cache has it: found there, or made just now.
    kNotShown,  // It cannot be shown: Note() returns why.
  };

  // `storage` is the card, `cacheFolder` where the cache keeps pictures,
  // `levels` the panel's. All outlast this.
  PagePictures(core::Storage& storage, core::Clock& clock, std::string_view cacheFolder, std::uint32_t levels,
               std::uint16_t pageWidth) noexcept;

  PagePictures(const PagePictures&) = delete;
  PagePictures& operator=(const PagePictures&) = delete;
  ~PagePictures() { CloseScans(); }

  // Sets the book whose pages these are: its open bundle, which outlasts
  // its use here, and the path of the EPUB it was made from. Forgets the
  // previous book's EPUB, and does not check this book's EPUB yet.
  void Book(epub::Bundle& bundle, std::string_view epubPath);
  // No book.
  void NoBook() noexcept;

  // Clears the page's pictures, and abandons whatever was being made or read.
  void Clear() noexcept;
  // Frees the memory it allocated from the heap. The page then has no
  // pictures. PagePictures closes the EPUB and looks for it again when it
  // next needs it, and allocates the memory again as it needs it.
  void GiveBackMemory() noexcept;
  // Adds picture `number` of the book to the page, to be shown `width` by
  // `height`. Returns its index, which the glyph panel receives, or kNone if
  // the page has kMostPictures already, or the size is zero or wider than
  // the page.
  std::uint32_t Add(std::uint16_t number, std::uint16_t width, std::uint16_t height) noexcept;
  // Adds picture `number` of the book to the page, to be shown as large as
  // fits in a box `width` by `height` with its own proportions: scaled down
  // or enlarged until it is as wide or as tall as the box. PagePictures reads
  // the picture's size from its file in the EPUB, so it opens the EPUB even
  // where the cache has the picture at that size; Width() and Height() return
  // the size once the picture is made. Returns kNone as Add() does.
  std::uint32_t AddFitted(std::uint16_t number, std::uint16_t width, std::uint16_t height) noexcept;
  std::size_t Count() const noexcept { return count_; }

  // Makes the page's pictures that the cache does not have: call
  // BeginMaking(), then Step() until it reports that there is no more.
  void BeginMaking() noexcept;
  [[nodiscard]] bool Step() noexcept;

  // For picture `index`: its number in the book, what happened to it, why
  // it is not shown if it is not, whether it was made just now (and not
  // found in the cache), the size at which it was read, its kind of file
  // ("JPEG", "PNG" or "GIF") and of picture ("4:2:0", "palette", "89a"),
  // and how long making it took and on what. For a progressive JPEG that
  // PagePictures copied out of the EPUB: that it did, how long the copy
  // took, how many scans the picture maker decoded, and how many scans that
  // hold Y it left out for lack of room.
  std::uint16_t Number(std::uint32_t index) const noexcept { return pictures_[index].number; }
  std::uint16_t Width(std::uint32_t index) const noexcept { return pictures_[index].width; }
  std::uint16_t Height(std::uint32_t index) const noexcept { return pictures_[index].height; }
  State StateOf(std::uint32_t index) const noexcept { return pictures_[index].state; }
  const char* Note(std::uint32_t index) const noexcept { return pictures_[index].note; }
  bool Made(std::uint32_t index) const noexcept { return pictures_[index].made; }
  std::uint32_t ReadWidth(std::uint32_t index) const noexcept { return pictures_[index].readWidth; }
  std::uint32_t ReadHeight(std::uint32_t index) const noexcept { return pictures_[index].readHeight; }
  const char* FileName(std::uint32_t index) const noexcept {
    switch (pictures_[index].fileKind) {
      case core::PictureKind::kJpeg:
        return "JPEG";
      case core::PictureKind::kGif:
        return "GIF";
      default:
        return "PNG";
    }
  }
  const char* KindName(std::uint32_t index) const noexcept { return pictures_[index].kind; }
  const draw::PictureMaker::Times& Timing(std::uint32_t index) const noexcept { return pictures_[index].times; }
  std::uint64_t KeepingUs(std::uint32_t index) const noexcept { return pictures_[index].keepingUs; }
  std::uint64_t MakingUs(std::uint32_t index) const noexcept { return pictures_[index].makingUs; }
  bool Copied(std::uint32_t index) const noexcept { return pictures_[index].copied; }
  std::uint64_t CopyingUs(std::uint32_t index) const noexcept { return pictures_[index].copyingUs; }
  std::uint32_t Scans(std::uint32_t index) const noexcept { return pictures_[index].scans; }
  std::uint32_t ScansLeftOut(std::uint32_t index) const noexcept { return pictures_[index].scansLeftOut; }

  // Whether the book's EPUB has been found, and its path; or why it was
  // not, once it has been looked for.
  bool EpubFound() const noexcept { return epub_ == Epub::kFound; }
  const std::string& EpubPath() const noexcept { return epubPath_; }

  // GlyphPanel::PictureRows: reads a row of a stored picture from the
  // cache, and writes its levels into `ink` as ink.
  [[nodiscard]] bool Row(std::uint32_t index, std::uint32_t y, std::span<std::uint8_t> ink) noexcept override;

 private:
  // How far the search for the book's EPUB has progressed.
  enum class Epub : std::uint8_t {
    kUnknown,  // Not looked for.
    kLooking,  // The EPUB is to be checked.
    kSumming,  // A file of the right length is open, and its directory's checksum is being computed.
    kFound,
    kAbsent,  // The file at the path is missing, or is not the EPUB.
  };

  // How far making the current picture has progressed.
  enum class Making : std::uint8_t {
    kRecord,  // Next: read its record from the bundle, and look in the cache.
    kEpub,    // Looking for the EPUB.
    kHeader,  // Reading its header.
    kCopy,    // Copying a progressive JPEG out of the EPUB into a file of its own.
    kRows,    // Making its rows and storing them.
    kCheck,   // Reading the rest of its entry in the EPUB, whose checksum the picture is stored on.
  };

  struct Picture {
    std::uint16_t number = 0;
    std::uint16_t width = 0;
    std::uint16_t height = 0;
    // AddFitted() added it: `width` and `height` are its box until its
    // header is read.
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
    std::uint64_t copyingUs = 0;
    std::uint32_t scans = 0;
    std::uint32_t scansLeftOut = 0;
    // Where the read of its rows stood when the glyph panel moved on to
    // another picture, if it did.
    std::optional<draw::PictureCache::Mark> mark;
  };

  // Receives each row that the picture maker makes, and packs and stores it.
  class Kept final : public draw::RowSink {
   public:
    explicit Kept(PagePictures& owner) noexcept : owner_(owner) {}
    void Row(std::uint32_t y, std::span<const std::uint8_t> gray) noexcept override;

   private:
    PagePictures& owner_;
  };

  // Allocates the memory for reading from the cache, and for making a
  // picture: true if the memory is allocated.
  bool ReadingMemory() noexcept;
  bool MakingMemory() noexcept;
  // One step of looking for the EPUB.
  void LookStep() noexcept;
  // Finishes the current picture: stored, or not shown for `why`.
  void Done(const char* why) noexcept;
  // Opens the current picture's entry from its start, for the picture's
  // reader. False if it cannot.
  bool OpenEntry() noexcept;
  // Sets a fitted picture's size, and its key's, from its own size `width`
  // by `height`, within the box that its size holds until then.
  static void Fit(Picture& picture, std::uint32_t width, std::uint32_t height) noexcept;
  // Begins copying the current picture's entry into the file for scans.
  // False if it cannot.
  bool BeginCopy() noexcept;
  // One step of that copy, which begins the picture's rows when the copy is
  // finished or the file could not be written.
  void CopyStep() noexcept;
  // Closes and removes the file for scans, if it is open.
  void CloseScans() noexcept;
  // Begins making the current picture's rows, from the file for scans, or
  // from the open entry in the EPUB if there is no copy.
  void BeginRows() noexcept;
  // Reads the next part of what the current picture's reader left of its
  // entry. True once the entry has ended or its reading has failed.
  bool RestOfEntryRead() noexcept;
  // Has the cache keep the current picture, whose rows it has, and goes on to
  // the next one.
  void Keep() noexcept;
  // A step of making the current picture.
  void MakeStep() noexcept;
  void KeepRow(std::span<const std::uint8_t> gray) noexcept;

  core::Storage& storage_;
  core::Clock& clock_;
  std::uint32_t levels_;
  std::uint16_t pageWidth_;
  draw::PictureCache cache_;
  // The file that holds a copy of the progressive JPEG being made, while it
  // is open, and how much of the copy is written and how much waits in memory.
  std::string scansPath_;
  core::FileHandle scansFile_ = core::kNoFile;
  std::optional<core::FileByteStore> scansStore_;
  std::uint32_t copied_ = 0;
  std::size_t copyHeld_ = 0;
  // The ink for each level that a pixel of a stored row can have, which
  // maps the panel's levels to a glyph's four: black, level 0, has the most
  // ink. A level above the panel's top level, which only a damaged row
  // could have, gets the top level's ink.
  std::array<std::uint8_t, 256> inkOf_{};

  epub::Bundle* bundle_ = nullptr;
  std::string bookEpub_;  // The path of the book's EPUB.
  Epub epub_ = Epub::kUnknown;
  std::string epubPath_;  // The same, once it has been checked.
  const char* epubNote_ = nullptr;

  std::array<Picture, kMostPictures> pictures_{};
  std::size_t count_ = 0;
  std::size_t at_ = 0;  // The picture being made.
  Making making_ = Making::kRecord;
  bool makingOn_ = false;
  bool keptWell_ = true;  // Every row of the picture being made was stored.

  // The picture whose rows are being read from the cache, and its next row.
  // The glyph panel reads pictures that stand side by side a band at a time,
  // each in turn; PagePictures then continues each picture's read where it
  // stood (draw::PictureCache::Resume()).
  std::uint32_t reading_ = kNone;
  std::uint32_t nextRow_ = 0;

  // For reading: the cache's sectors, and a row as the cache stores it.
  std::unique_ptr<std::uint8_t[]> gather_;
  std::unique_ptr<std::uint8_t[]> kept_;
  // For making.
  std::unique_ptr<std::uint8_t[]> block_;
  std::unique_ptr<std::uint8_t[]> zipWindow_;
  std::unique_ptr<std::uint8_t[]> pictureWindow_;
  std::unique_ptr<std::uint8_t[]> rows_;
  std::unique_ptr<std::uint32_t[]> sums_;
  std::unique_ptr<std::uint8_t[]> scaled_;
  std::unique_ptr<std::uint8_t[]> row_;
  std::unique_ptr<std::int16_t[]> errors_;
  std::unique_ptr<core::BlockFile> epubFile_;
  std::unique_ptr<epub::ZipArchive> archive_;
  std::unique_ptr<epub::ZipDirectorySum> sum_;
  std::unique_ptr<epub::ZipEntryReader> entry_;
  std::unique_ptr<draw::PictureMaker> maker_;
  Kept keptSink_;
};

}  // namespace bn::reader

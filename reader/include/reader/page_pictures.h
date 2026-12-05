#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>

#include "core/block_file.h"
#include "core/clock.h"
#include "core/picture_size.h"
#include "core/storage.h"
#include "draw/picture_cache.h"
#include "draw/picture_maker.h"
#include "epub/bundle.h"
#include "epub/zip.h"
#include "reader/glyph_panel.h"

namespace bn::reader {

// The pictures of a page of a book: each made the size it is shown and the
// panel's levels and kept in the picture cache (draw/picture_cache.h),
// and its rows given to the glyph panel from there as the page's bands are
// made (GlyphPanel::PictureRows).
//
// A bundle has no picture in it, only where each is in the book's EPUB
// (epub/bundle.h), so a picture the cache does not have is read from the
// EPUB. That is found by the bundle's name, as the import check names a
// bundle after its book (reader/import_check.h): a bundle `NAME.bundle`, or
// `NAME`, is of `NAME.epub` beside it; or of `/books/NAME.epub`, or of `/books/A/B.epub`
// for a NAME that is `A-B`, which is what a book one folder down has its
// bundle called; and the same from the top of the card, which the import
// check looks in when `/books` has no book. The first such file that is as
// long as the bundle says its EPUB is, and whose ZIP directory has the
// checksum the bundle says (epub::ZipDirectorySum), is the one: when it was
// last written is not looked at, since a bundle made on a computer has the
// computer's time for its EPUB, which a card's file system keeps in
// another form. So nothing of the EPUB is opened for a book whose pictures
// the cache has, and only one of these names is ever looked for at a time,
// no folder being listed.
//
// A picture is known to the cache by what the bundle says of it: its
// source is the checksum of its EPUB's directory and where its entry
// begins, its size and time the entry's size and checksum. So a picture
// made for one bundle serves every bundle of the same EPUB, and a picture
// whose file changes is made again.
//
// What is read is not trusted. A picture that cannot be found, read or
// kept is shown as nothing, and what became of it is said (Note()).
//
// Memory. Reading a page's pictures from the cache takes about 4.5 KB, and
// making one the cache does not have about 106 KB more: the EPUB's 4 KB
// block and the ZIP reader's 32 KB window, PNG's 32 KB window (where a
// GIF's tables are undone), 16 KB for the rows of a picture as it is read,
// the maker of 13.0 KB, and the scaler's and the ditherer's rows. Each is
// taken from the heap the first time it is wanted, and kept.
//
// Nothing here waits. Making the page's pictures is begun (BeginMaking())
// and done a step at a time (Step()): a step is one look for the EPUB (a
// file's size, opening it as a ZIP file, or one read of its directory), a
// record read from the bundle, a look in the cache, or a step of the
// picture maker and the rows it gives being kept.
//
// Used by one task.
class PagePictures final : public GlyphPanel::PictureRows {
 public:
  // The most pictures of a page.
  static constexpr std::size_t kMostPictures = GlyphPanel::kMostPictures;
  // The room for a picture's rows as they are read: one whose rows need
  // more is not shown.
  static constexpr std::size_t kRowBytes = 16384;
  // What Add() gives for a picture that is not added.
  static constexpr std::uint32_t kNone = 0xFFFFFFFF;

  // What became of one of the page's pictures.
  enum class State : std::uint8_t {
    kWaiting,   // Not looked for yet.
    kKept,      // The cache has it: from there, or made just now.
    kNotShown,  // It cannot be: Note() says why.
  };

  // `storage` is the card, `cacheFolder` where the cache keeps pictures,
  // `levels` the panel's. All outlast this.
  PagePictures(core::Storage& storage, core::Clock& clock, std::string_view cacheFolder, std::uint32_t levels,
               std::uint16_t pageWidth) noexcept;

  PagePictures(const PagePictures&) = delete;
  PagePictures& operator=(const PagePictures&) = delete;
  ~PagePictures() = default;

  // The book whose pages these are: its bundle, open, which outlasts its
  // use here, and the path the bundle was opened by. The EPUB of the book
  // before is forgotten, and nothing of this one's is looked for yet.
  void Book(epub::Bundle& bundle, std::string_view bundlePath);
  // No book.
  void NoBook() noexcept;

  // A page with no pictures. What was being made or read is given up.
  void Clear() noexcept;
  // Adds picture `number` of the book to the page, to be shown `width` by
  // `height`: its index, which the glyph panel is given, or kNone if the
  // page has kMostPictures already or the size is nothing or wider than
  // the page.
  std::uint32_t Add(std::uint16_t number, std::uint16_t width, std::uint16_t height) noexcept;
  std::size_t Count() const noexcept { return count_; }

  // Makes what the cache does not have of the page's pictures: Begin, and
  // Step() until it says there is no more.
  void BeginMaking() noexcept;
  [[nodiscard]] bool Step() noexcept;

  // Of picture `index`: its number in the book, what became of it, why not
  // if it is not shown, whether it was made just now (and not found in the
  // cache), how large it was read, what kind of file it is ("JPEG", "PNG"
  // or "GIF") and of picture ("4:2:0", "palette", "89a"), and how long
  // making it took and in what.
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

  // Whether the book's EPUB has been found, and its path; or why it was
  // not, once it has been looked for.
  bool EpubFound() const noexcept { return epub_ == Epub::kFound; }
  const std::string& EpubPath() const noexcept { return epubPath_; }

  // GlyphPanel::PictureRows: a row of a picture that is kept, from the
  // cache, its levels as ink.
  [[nodiscard]] bool Row(std::uint32_t index, std::uint32_t y, std::span<std::uint8_t> ink) noexcept override;

 private:
  // How far looking for the book's EPUB has got.
  enum class Epub : std::uint8_t {
    kUnknown,  // Not looked for.
    kLooking,  // The next of the names it may have is to be looked at.
    kSumming,  // A file of the right length is open, its directory being summed.
    kFound,
    kAbsent,  // None of the names is it.
  };

  // How far making the picture in hand has got.
  enum class Making : std::uint8_t {
    kRecord,  // Its record is to be read from the bundle, and the cache looked in.
    kEpub,    // The EPUB is being looked for.
    kHeader,  // Its header is being read.
    kRows,    // Its rows are being made and kept.
  };

  struct Picture {
    std::uint16_t number = 0;
    std::uint16_t width = 0;
    std::uint16_t height = 0;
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
  };

  // Where a made row goes: packed, and kept.
  class Kept final : public draw::RowSink {
   public:
    explicit Kept(PagePictures& owner) noexcept : owner_(owner) {}
    void Row(std::uint32_t y, std::span<const std::uint8_t> gray) noexcept override;

   private:
    PagePictures& owner_;
  };

  // The memory for reading from the cache, and for making a picture: true
  // if it is had.
  bool ReadingMemory() noexcept;
  bool MakingMemory() noexcept;
  // The next name the EPUB may have, into epubPath_: false when there are
  // no more.
  bool NextName() noexcept;
  // One step of looking for the EPUB.
  void LookStep() noexcept;
  // The picture in hand is done with: kept, or not shown for `why`.
  void Done(const char* why) noexcept;
  // Its entry opened from its start, for its reader. False if it cannot be.
  bool OpenEntry() noexcept;
  // A step of making the picture in hand.
  void MakeStep() noexcept;
  void KeepRow(std::span<const std::uint8_t> gray) noexcept;

  core::Storage& storage_;
  core::Clock& clock_;
  std::uint32_t levels_;
  std::uint16_t pageWidth_;
  draw::PictureCache cache_;
  // The ink of each level a kept row's pixel can have, the panel's levels
  // made the four of a glyph's: black, level 0, the most. A level above
  // the panel's top, which only a damaged row could have, is the top's.
  std::array<std::uint8_t, 256> inkOf_{};

  epub::Bundle* bundle_ = nullptr;
  std::string bundlePath_;
  Epub epub_ = Epub::kUnknown;
  std::size_t nameAt_ = 0;  // Which of the names it may have is looked at next.
  std::string epubPath_;
  const char* epubNote_ = nullptr;

  std::array<Picture, kMostPictures> pictures_{};
  std::size_t count_ = 0;
  std::size_t at_ = 0;  // The picture being made.
  Making making_ = Making::kRecord;
  bool makingOn_ = false;
  bool keptWell_ = true;  // Every row of the picture being made was kept.

  // The picture whose rows are being read from the cache, and its next row.
  std::uint32_t reading_ = kNone;
  std::uint32_t nextRow_ = 0;

  // For reading: the cache's sectors, and a row as it keeps it.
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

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

#include "core/block_file.h"
#include "core/byte_store.h"
#include "core/clock.h"
#ifdef BN_PICTURE_JOBS
#include "core/job.h"
#include "draw/dither_jobs.h"
#endif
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

// The pictures of a page of a book. PagePictures makes each picture at the
// size it is shown and in the panel's levels, stores it in the picture
// cache (draw/picture_cache.h), and supplies its rows from there to the
// glyph panel as the glyph panel makes the page's bands
// (draw::PictureRows).
//
// A bundle holds no pictures, only where each one is in the book's EPUB
// (epub/bundle.h), so PagePictures reads a picture that the cache does not
// have from the EPUB. It reads the EPUB at the path it is given if the file
// has the length the bundle records for its EPUB, and its ZIP directory has
// the checksum the bundle records (epub::ZipDirectorySum). PagePictures does
// not open the EPUB for a book whose pictures the cache has.
//
// Each book's pictures are in a file of their own (PicturesPath()), which
// keeps every one that PagePictures has made for the book. The file belongs to
// the EPUB, by its length and its directory's checksum, and not to the bundle.
// So the pictures made for one bundle serve the next bundle of the same EPUB,
// and once another EPUB takes the first one's place on the card, the cache
// starts the file over. The cache knows a picture in the file by what the
// bundle records about it: its number in the book, where its entry in the EPUB
// begins, and the entry's size and checksum.
//
// A small picture, such as one among the words of a line, can instead be one
// of the page's own pictures (AddOwn()): PagePictures makes and stores it as
// it does any other, then reads its rows from the cache once, into bytes that
// the caller provides, in a glyph's format (draw/font.h). The glyph panel
// places it from there as it places a drop cap (GlyphPanel::PlaceOwn()), so it
// takes none of the page's kMostPictures, and PagePictures reads nothing for
// it while the panel shows the page. A picture that the page has at the same
// size already takes no more of those bytes. PagePictures keeps its record of
// each such picture at the end of the same bytes, so the page's own pictures
// take none of its own memory but the record that they share while each is
// made.
//
// PagePictures does not trust what it reads. It shows nothing for a picture
// that it cannot find, read or store, and reports what happened to it (Note()).
//
// The cache finds out only at a picture's last row that its copy is damaged,
// and then lists that copy no more, so PagePictures makes the picture again.
// For one of the page's own pictures, whose rows it reads before the page is
// shown, it does so at once, but only once: a picture that it has just made
// and that reads back damaged stays paper. For a box, whose rows it reads
// while the panel shows the page, it does so the next time a page needs the
// picture. Until then it returns the damaged rows, without the last, each time
// the panel requests them, because the panel needs the same strips in each of
// its passes (core::PanelPicture).
//
// A progressive JPEG has every block of the picture in each of its scans, and
// the picture maker reads those scans in step, each from its own place in the
// file (draw/jpeg.h). An entry of an EPUB is compressed, and can only be read
// from its start. So PagePictures first copies a progressive JPEG out of the
// EPUB into a file of its own on the card, `scans.tmp` in the pictures' folder,
// and the picture maker makes the picture from that file. PagePictures
// removes the file once the picture is made, and a copy that a loss of power
// leaves behind is overwritten by the next one. Where it cannot write the
// copy, or the JPEG is larger than kMostCopyBytes, the picture maker makes
// the picture from the EPUB as it does without a file: from its first scan,
// an eighth of its size enlarged. Where the copy failed, a later one may not,
// so PagePictures stores that picture unlisted (draw::PictureCache): this page
// shows it, and the next page that needs it makes it again. If reading the
// entry or checking its checksum fails during the copy, PagePictures discards
// the picture.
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
// An SVG drawing is made by draw::DrawingMaker, which works in the picture
// maker's memory and place: PagePictures holds one of the two at a time. It
// renders a small drawing in memory. It records a larger one in the file for
// a progressive JPEG's copy, reading the drawing's entry once, and draws the
// picture from the recording. It reads the entry to its end before it makes
// a row. PagePictures does not make a drawing fitted to a box (AddFitted()):
// a cover that is a drawing usually holds its picture as an `image`, which the
// renderer leaves out.
//
// PagePictures reads a picture's rows from the cache in order. Where the
// glyph panel moves from one picture to another and back, as it does for
// pictures that stand side by side, PagePictures continues the picture's
// read from the row where it stood, rather than from the first row. Each
// return to a picture costs a read of the whole sectors that hold the band's
// rows. It also costs a read of the picture's header if the cache has opened
// its file again since it found or stored the picture, as it does to store
// another picture of the page.
//
// The cache keeps the book's file open from one page to the next. The file
// takes one of the few that storage can have open (core::Storage::kMaxOpen),
// until PagePictures gives its memory back or has another book.
//
// Memory. Reading a page's pictures from the cache uses about 4.5 KB, and
// making one that the cache does not have about 106 KB more: the EPUB's
// 4 KB block and the ZIP reader's 32 KB window, PNG's 32 KB window (which
// also holds a GIF's decoding tables, or what a drawing defines), 16 KB or
// more for the rows of a picture as it is read (RowBytesFor()), the picture
// maker's 13.6 KB, and the scaler's and the ditherer's rows. PagePictures allocates these on demand
// in the supplied workspace or on the heap.
//
// Nothing here waits. The caller begins making the page's pictures
// (BeginMaking()) and continues a step at a time (Step()). A step is one
// look for the EPUB (a file's size, opening it as a ZIP file, or one read
// of its directory), a record read from the bundle, a look in the cache,
// one read of up to 4 KB of a progressive JPEG from the EPUB with at most
// one write of 4 KB to its copy, a step of the picture maker or the drawing
// maker together with storing the rows it makes, or the read of one row of an
// own picture from the cache into its bytes, with one write of a sector where
// the last row shows that the rows are damaged.
//
// One task uses it.
class PagePictures final : public draw::PictureRows {
 public:
  // The most pictures placed as boxes on a page.
  static constexpr std::size_t kMostPictures = draw::kMostPagePictures;
  // The least space for a picture's rows as they are read.
  static constexpr std::size_t kLeastRowBytes = 16384;
  // The space for them on a page `pageWidth` pixels wide. PagePictures does
  // not show a PNG or a GIF whose rows need more, and the picture maker reads
  // a JPEG whose rows need more at a smaller size, and enlarges it.
  //
  // It is enough for a 4:2:0 JPEG twice as wide as the page. A wider one is
  // at least as wide as the page at half its size, so the maker reads no
  // 4:2:0 JPEG smaller than the page shows it. Such a JPEG is read in rows of
  // units of 16 by 16 pixels. It is also enough for a drawing as large as the
  // page (draw::DrawingMaker::RowBytesFor()).
  static constexpr std::size_t RowBytesFor(std::uint16_t pageWidth) noexcept {
    const std::size_t units = ((std::size_t{pageWidth} * 2) + 15) / 16;
    return std::max({units * 256, kLeastRowBytes, draw::DrawingMaker::RowBytesFor(pageWidth)});
  }
  // The largest progressive JPEG, as a file, that PagePictures copies out of
  // the EPUB to read by every scan.
  static constexpr std::uint32_t kMostCopyBytes = 8388608;
  // What Add() returns for a picture that it does not add.
  static constexpr std::uint32_t kNone = 0xFFFFFFFF;
  // The most of the page's own pictures that differ (AddOwn()), which bounds
  // AddOwn()'s search for one that the page has already.
  static constexpr std::size_t kMostOwn = 32;
  // The widest and highest that one of them can be, as the glyph panel
  // places it.
  static constexpr std::uint16_t kLargestOwn = 255;

  // What happened to one of the page's pictures.
  enum class State : std::uint8_t {
    kWaiting,   // Not looked for yet.
    kKept,      // The cache has it: found there, or made just now. Note() states if its rows proved damaged.
    kNotShown,  // It cannot be shown: Note() returns why.
  };

  // What the renderer did with a drawing: how many shapes it filled and
  // stroked, and a bit of draw::SvgLeftOut for each kind of content that it did
  // not draw as written.
  struct Drawn {
    std::uint32_t shapes = 0;
    std::uint32_t strokes = 0;
    std::uint32_t leftOut = 0;
  };

  // The object that makes the current picture: one for a PNG, a JPEG or a GIF,
  // and one for a drawing. They work in the same memory.
  using Maker = std::variant<draw::PictureMaker, draw::DrawingMaker>;

  // One of the page's own pictures: its number in the book, its size, where
  // its bytes begin among the page's own bytes, what happened to it, why it is
  // not shown if it is not, whether it was made just now (and not found in the
  // cache), its kind of file, and how long making it took. PagePictures keeps
  // it at the end of those bytes.
  struct OwnPicture {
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

  // `storage` is the card, `folder` where each book's pictures have a file,
  // `levels` the panel's. All outlast this.
  PagePictures(core::Storage& storage, core::Clock& clock, std::string_view folder, std::uint32_t levels,
               std::uint16_t pageWidth, ReaderWorkspace* workspace = nullptr) noexcept;
  static constexpr std::size_t kGatherBytes = 4096;
  // Recording a drawing can fill at most one gather buffer per step.
  static_assert(kGatherBytes % draw::SpoolWriter::kChunkBytes == 0);
  static_assert(draw::DrawingMaker::kChunksPerStep * draw::SpoolWriter::kChunkBytes <= kGatherBytes);
  static constexpr std::size_t kBlockBytes = 4096;

  PagePictures(const PagePictures&) = delete;
  PagePictures& operator=(const PagePictures&) = delete;
  ~PagePictures() { CloseScans(); }
#ifdef BN_PICTURE_JOBS
  // Set once before use. The executor outlives these pictures.
  void UseJobs(core::JobExecutor& jobs) noexcept;
#endif

  // Sets the book whose pages these are: its open bundle, which outlasts
  // its use here, and the path of the EPUB it was made from. Forgets the
  // previous book's EPUB, and does not check this book's EPUB yet.
  void Book(epub::Bundle& bundle, std::string_view epubPath);
  // The same for a book that has no bundle, of which only the cover is known:
  // its number is the only one that the page's pictures can have. `cover` must
  // outlast its use here.
  void Book(const EpubCover& cover, std::string_view epubPath);
  // No book.
  void NoBook() noexcept;

  // Clears the page's pictures, and abandons whatever was being made or read.
  // The book's file of pictures stays open only if it is open for reading.
  void Clear() noexcept;
  // Releases the buffers and closes the EPUB and the file of pictures. The next
  // picture that needs them allocates and opens them again, and checks the
  // EPUB again. Clears the page unless the caller keeps its own bytes and the
  // page has only completed own pictures, whose records the viewer can still
  // report.
  void GiveBackMemory(bool keepOwn = false) noexcept;
  // After making pictures, let another worker use the whole first
  // block. The panel can still read every row from the cache.
  [[nodiscard]] bool ReleaseDecoderMemory() noexcept;
  // Adds picture `number` of the book to the page, to be shown `width` by
  // `height`. Returns its index, which the glyph panel receives, or kNone if
  // the page has kMostPictures already, or the size is zero or wider than
  // the page.
  std::uint32_t Add(std::uint16_t number, std::uint16_t width, std::uint16_t height) noexcept;
  // Adds picture `number` of the book to the page, to be shown as large as
  // fits in a box `width` by `height` with its own proportions: scaled down
  // or enlarged until it is as wide or as tall as the box. The cache finds such
  // a picture by the box, so the EPUB stays closed where the cache has it;
  // Width() and Height() return the size once the picture is found or made. It
  // does not show a drawing. Returns kNone as Add() does.
  std::uint32_t AddFitted(std::uint16_t number, std::uint16_t width, std::uint16_t height) noexcept;
  // Adds picture `number` of the book to the page as one of its own pictures,
  // `width` by `height`, which PagePictures makes in `own`, the page's own
  // bytes, of which the first `used` are taken. Returns where in `own` the
  // picture's bytes begin, which the glyph panel receives. Where the page has
  // the picture at that size already, returns where its bytes are. Otherwise
  // it takes draw::PictureBytes() of them from `used` on, clears them to
  // paper, and adds that to `used`; and it takes sizeof(OwnPicture) from the
  // end of `own` for its record, and shortens `own` by them, so that the
  // caller does not use them. Returns kNone, and takes nothing, if the page has
  // kMostOwn such pictures already, `own` has no room for the picture and its
  // record, the picture would begin past the first 65,535 bytes, the picture
  // is wider than the page, or a side is 0 or more than kLargestOwn. `own`
  // begins at the same byte for every call for a page, and the bytes must
  // stay unchanged until the pictures are made.
  std::uint32_t AddOwn(std::uint16_t number, std::uint16_t width, std::uint16_t height, std::span<std::uint8_t>& own,
                       std::uint32_t& used) noexcept;
  // The pictures that the glyph panel places as boxes (Add(), AddFitted()),
  // which the accessors below take the index of; and the page's own pictures.
  std::size_t Count() const noexcept { return count_; }
  std::size_t OwnCount() const noexcept { return ownCount_; }
  OwnPicture Own(std::size_t index) const noexcept;
  // Whether the page has any picture of either kind.
  bool Any() const noexcept { return count_ + ownCount_ != 0; }

  // Makes the page's pictures that the cache does not have, and fills its own
  // pictures' bytes: call BeginMaking(), then Step() until it reports that
  // there is no more.
  void BeginMaking() noexcept;
  [[nodiscard]] bool Step() noexcept;
  // Run a slice. True if another turn is needed, including a worker wait.
  [[nodiscard]] bool MakeUntil(std::uint64_t until) noexcept;
  // End the slice while the worker has the rows we need. Only an executor
  // that wakes the loop lets the application pause between polls.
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

  // For picture `index`: its number in the book, what happened to it, why
  // it is not shown if it is not, whether it was made just now (and not
  // found in the cache), the size at which it was read, its kind of file
  // ("JPEG", "PNG", "GIF" or "SVG") and of picture ("4:2:0", "palette",
  // "89a"), and how long making it took and on what. For a progressive JPEG that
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
  const char* FileName(std::uint32_t index) const noexcept { return FileNameOf(pictures_[index].fileKind); }
  // The name of a kind of file, as FileName() returns it.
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
  bool Copied(std::uint32_t index) const noexcept { return pictures_[index].copied; }
  std::uint64_t CopyingUs(std::uint32_t index) const noexcept { return pictures_[index].copyingUs; }
  std::uint32_t Scans(std::uint32_t index) const noexcept { return pictures_[index].scans; }
  std::uint32_t ScansLeftOut(std::uint32_t index) const noexcept { return pictures_[index].scansLeftOut; }
  // Whether it is a drawing, and what the renderer did with one made just now.
  // Timing() returns the time spent drawing as the time spent scaling, since a
  // drawing is not scaled.
  bool IsDrawing(std::uint32_t index) const noexcept { return pictures_[index].fileKind == core::PictureKind::kSvg; }
  const Drawn& Drawing(std::uint32_t index) const noexcept { return pictures_[index].drawn; }

  // Whether the book's EPUB has been found, and its path; or why it was
  // not, once it has been looked for.
  bool EpubFound() const noexcept { return epub_ == Epub::kFound || epub_ == Epub::kClosed; }
  const std::string& EpubPath() const noexcept { return epubPath_; }

  // draw::PictureRows: reads a row of a stored picture from the
  // cache, and writes its levels into `ink` as ink.
  [[nodiscard]] bool Row(std::uint32_t index, std::uint32_t y, std::span<std::uint8_t> ink) noexcept override;

 private:
  // How far the search for the book's EPUB has progressed.
  enum class Epub : std::uint8_t {
    kUnknown,  // Not looked for.
    kLooking,  // The EPUB is to be checked.
    kSumming,  // A file of the right length is open, and its directory's checksum is being computed.
    kFound,
    kClosed,  // Found for the retained page, but the decoder released the file.
    kAbsent,  // The file at the path is missing, or is not the EPUB.
  };

  // How far making the current picture has progressed.
  enum class Making : std::uint8_t {
    kRecord,   // Next: read its record from the bundle, and look in the cache.
    kEpub,     // Looking for the EPUB.
    kHeader,   // Reading its header.
    kCopy,     // Copying a progressive JPEG out of the EPUB into a file of its own.
    kRows,     // Making its rows and storing them.
    kDrawing,  // Making a drawing, and storing its rows.
    kCheck,    // Reading the rest of its entry in the EPUB, whose checksum the picture is stored on.
    kOwnRows,  // Reading one of the page's own pictures from the cache into its bytes.
  };

  struct Picture {
    std::uint16_t number = 0;
    std::uint16_t width = 0;
    std::uint16_t height = 0;
    // AddFitted() added it: `width` and `height` are its box until the cache
    // finds it, or its header is read.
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
    // It needed a copy, and the copy could not be opened or written.
    bool copyFailed = false;
    std::uint64_t copyingUs = 0;
    std::uint32_t scans = 0;
    std::uint32_t scansLeftOut = 0;
    Drawn drawn;
    // For a box in the cache: where it is in the book's file, and where the read
    // of its rows stood when the glyph panel last moved on to another picture.
    // Each read begins from it, so PagePictures searches the cache for a
    // picture once, however many passes the panel makes.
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

  // Keeps a drawing's recording in the file for scans. It gathers what it
  // writes in the memory where the cache gathers sectors, which the cache
  // needs only once the drawing's first row arrives.
  class Recording final : public draw::SpoolStore {
   public:
    explicit Recording(PagePictures& owner) noexcept : owner_(owner) {}
    [[nodiscard]] bool Append(std::span<const std::uint8_t> bytes) noexcept override;
    [[nodiscard]] bool ReadAt(std::uint32_t offset, std::span<std::uint8_t> bytes) noexcept override;
    // Writes what is gathered.
    [[nodiscard]] bool Flush() noexcept;

   private:
    PagePictures& owner_;
  };

  // Allocates the memory for reading from the cache, and for making a
  // picture: true if the memory is allocated.
  bool ReadingMemory() noexcept;
  void FreeDecoder() noexcept;
  void ReleaseDecoder() noexcept;
  bool MakingMemory() noexcept;
  // The maker of PNGs, JPEGs and GIFs, and the maker of drawings: each takes
  // the other's place.
  draw::PictureMaker::Memory PictureMemory() const noexcept;
  draw::PictureMaker& Pictures() noexcept;
  draw::DrawingMaker& Drawings() noexcept;
  // Which EPUB the book is, and how many pictures it has.
  struct Source {
    std::uint32_t bytes = 0;
    std::uint32_t directoryChecksum = 0;
    std::uint16_t pictures = 0;
  };
  Source BookSource() const noexcept;
  void SetBook(epub::Bundle* bundle, const EpubCover* cover, std::string_view epubPath);
  // Finds the file of the book's picture `number`. False if the book has none.
  bool FindFile(std::uint16_t number, epub::BundleFile& file) noexcept;
  // One step of looking for the EPUB.
  void LookStep() noexcept;
  // Goes on to make the current picture from the EPUB, or finishes it if there
  // is no memory for that.
  void BeginEpub() noexcept;
  // Finishes the current picture: stored, or not shown for `why`.
  void Done(const char* why) noexcept;
  // Opens the current picture's entry from its start, for the picture's
  // reader. False if it cannot.
  bool OpenEntry() noexcept;
  // Sets a fitted picture's size, and its key's, from its own size `width`
  // by `height`, within the box that its size holds until then.
  static void Fit(Picture& picture, draw::PictureSize size) noexcept;
  // Opens the file for scans, empty. False if it cannot.
  bool OpenScans() noexcept;
  // Begins making the current picture, a drawing whose entry is open; and
  // records how making it ended, and stores it if it is finished.
  void BeginDrawing() noexcept;
  void DrawingMade() noexcept;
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
  // The record of the picture being made: one of those placed as boxes, or
  // the one that the page's own pictures share.
  Picture& Current() noexcept { return at_ < ownCount_ ? ownMaking_ : pictures_[at_ - ownCount_]; }
  // Begins storing a picture without replacing a box the panel will read.
  bool BeginWrite() noexcept;
  // The current picture is in the cache, which has just found it and is open to
  // read it (`open`), or has just stored it. Records where a box's rows are, or
  // begins reading one of the page's own pictures into its bytes.
  void Stored(bool open) noexcept;
  // Reads the next row of the own picture being read into its bytes.
  void OwnRowStep() noexcept;
  // Replaces the record of own picture `index`.
  void PutOwn(std::size_t index, const OwnPicture& picture) noexcept;

  core::Storage& storage_;
  core::Clock& clock_;
  std::uint32_t levels_;
  std::uint16_t pageWidth_;
  ReaderWorkspace* workspace_;
  draw::PictureCache cache_;
  // The file that holds a copy of the progressive JPEG being made, or the
  // recording of the drawing being made, while it is open, and how much of it
  // is written and how much waits in memory.
  // Keep the path in this allocation so a failed startup can retry on the heap.
  static constexpr std::string_view kScansSuffix = "/scans.tmp";
  std::array<char, kLongestFolder + kScansSuffix.size()> scansPathBytes_{};
  std::string_view scansPath_;
  std::string_view folder_;
  std::string picturesPath_;  // The file of the book's pictures.
  core::FileHandle scansFile_ = core::kNoFile;
  std::optional<core::FileByteStore> scansStore_;
  std::uint32_t copied_ = 0;
  std::size_t copyHeld_ = 0;
  // The ink for each level that a pixel of a stored row can have, which
  // maps the panel's levels to a glyph's four: black, level 0, has the most
  // ink. A level above the panel's top level, which only a damaged row
  // could have, gets the top level's ink.
  std::array<std::uint8_t, 256> inkOf_{};

  // The book: its bundle, or only its cover, or neither.
  epub::Bundle* bundle_ = nullptr;
  const EpubCover* cover_ = nullptr;
  std::string bookEpub_;  // The path of the book's EPUB.
  Epub epub_ = Epub::kUnknown;
  std::string epubPath_;  // The same, once it has been checked.
  const char* epubNote_ = nullptr;

  std::array<Picture, kMostPictures> pictures_{};
  // How many own pictures the page has; the bytes they are made in, as long as
  // they were before any record was taken from their end; the record that the
  // pictures share while each is made; and the next row of the one being read
  // into its bytes.
  std::size_t ownCount_ = 0;
  std::span<std::uint8_t> ownBytes_;
  Picture ownMaking_;
  std::uint32_t ownRow_ = 0;
  std::size_t count_ = 0;
  std::size_t at_ = 0;  // The picture being made: the page's own pictures first, then the boxes.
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
  WorkspacePtr<std::uint8_t[]> gather_;
  WorkspacePtr<std::uint8_t[]> kept_;
  // For making.
  WorkspacePtr<std::uint8_t[]> block_;
  WorkspacePtr<std::uint8_t[]> zipWindow_;
  WorkspacePtr<std::uint8_t[]> pictureWindow_;
  WorkspacePtr<std::uint8_t[]> rows_;
  WorkspacePtr<std::uint32_t[]> sums_;
  WorkspacePtr<std::uint8_t[]> scaled_;
  WorkspacePtr<std::uint8_t[]> row_;
  WorkspacePtr<std::int16_t[]> errors_;
  WorkspacePtr<core::BlockFile> epubFile_;
  WorkspacePtr<epub::ZipArchive> archive_;
  WorkspacePtr<epub::ZipDirectorySum> sum_;
  WorkspacePtr<epub::ZipEntryReader> entry_;
#ifdef BN_PICTURE_JOBS
  // The maker must stop its last job before its scratch is destroyed.
  std::unique_ptr<draw::DitherJobs> jobs_;
#endif
  WorkspacePtr<Maker> maker_;
  Kept keptSink_;
  Recording recording_;
};

}  // namespace bn::reader

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "core/block_file.h"
#include "core/clock.h"
#include "core/display.h"
#include "core/input.h"
#include "core/picture_size.h"
#include "core/storage.h"
#include "core/trace_stream.h"
#include "draw/dither.h"
#include "draw/fill.h"
#include "draw/jpeg.h"
#include "draw/picture_cache.h"
#include "draw/picture_maker.h"
#include "draw/png.h"
#include "draw/row_sink.h"
#include "draw/scale.h"
#include "draw/spool.h"
#include "draw/svg_render.h"
#include "reader/screen.h"

namespace bn::reader {

// What the application shows in place of the test pattern when it is given
// a folder of drawings (App::ViewDrawings()): the SVG, PNG, JPEG and GIF files
// in it, one at a time. The viewer draws a drawing with the SVG renderer
// (draw/svg_render.h), and reads, scales and dithers a picture with the
// picture maker (draw/picture_maker.h), as the book viewer does.
//
//   at start         the first, by a full refresh
//   Down or Right    the next, by a half refresh
//   Up or Left       the one before, by a half refresh
//   Confirm, Back    the same one again, by a half or a full refresh
//
// The files are those in the folder whose names end in `.svg`, `.png`,
// `.jpg`, `.jpeg` or `.gif`, in the order of their names; going past the
// last comes round to the first.
//
// A drawing is fitted to the page the way the device is held to be read
// (core::Display::ReadingTurn()), as large as fits and in the middle of it,
// and turned into the panel's rows. It is drawn a band of kBandRows panel
// rows at a time, the file being read from its start for each, and each
// band is made the panel's levels (draw::Ditherer) and given to the panel
// as a strip of what it shows (core::PanelPicture), which takes it at once.
//
// A picture is fitted to the page in the same way, and read through once.
// Its rows are read (draw::PngReader, draw::GifReader, or draw::JpegReader:
// a JPEG at the most it can be made smaller as it is read and still be as
// large as it is shown, and a progressive one from its first scan, at an
// eighth), made the size it is shown at (draw::Scaler) and made the
// panel's levels (draw::Ditherer), and given to the panel as they come, a
// strip at a time: eight of the page's rows, which on a panel turned a
// quarter are eight of the panel's columns, the panel's height, and
// otherwise eight of its rows. The strips of the page above and below the
// picture are white. So no copy of the panel is kept.
//
// A drawing or picture is made as many levels as the panel shows
// (core::Display::Levels()), if that is two or four. Every one is shown by
// a half or full refresh, and the panel may ask for its strips more than
// once: on a panel with grays, such as the X4's, it is shown in black and
// white and then by a gray pass, and after that written once more for a
// fast refresh to follow (core/display.h). The first time, the strips are
// what was drawn; each time after, they are read back from the cache. One
// that could not be kept has its grays left out, and a line says why. A
// picture whose rows need more than kPictureRowBytes, an interlaced PNG, a
// JPEG of a kind that is not read, and a file that is not a picture are not
// shown, and a line says why. A GIF is found to be interlaced only as its
// rows begin: the page is shown white, and its line says why.
//
// Nothing here waits. Tick() draws for about kSliceUs and returns, so the
// buttons and the rest of the application go on around it, a drawing of
// megabytes taking many turns of the loop. A press while one drawing is
// being drawn begins the one it asks for, and one being shown is let go of
// (core::Display::Abandon()): its grays, if they have not been shown, are
// left out. The panel's drive voltages are switched off as each is shown:
// the next is not shown by a fast refresh, so nothing is gained by keeping
// them up. For each drawing, a line of log text says what it was, what it
// took, and what the renderer left out; for each picture, what it was, the
// size it was shown at, and how long the reading, the scaling, the
// dithering and the giving to the panel took; and for either, the gray
// pass.
//
// A drawing is read once and kept on the card (kSpoolPath), and each band
// drawn from what was kept; if it cannot be kept, it is read again for each
// band, and a line says why.
//
// What is shown is kept as well, in the cache of pictures on the card
// (draw::PictureCache, in kCacheFolder), the size it is shown and in the
// panel's levels, two bits a pixel in four: a drawing as it lies on the
// panel, in the
// order its bands are written; a picture as it lies on the page, in the
// order its rows come (so its key says it is not turned). Shown again,
// while its file has the same size and time, it is read from there a strip
// at a time and given to the panel as it was the first time, with nothing
// drawn. What the cache does not have, or has damaged, is drawn as above,
// and kept as it is written; a line says what the cache did.
//
// The memory for the bands, for the renderer, for what a drawing defines
// and for which band each chunk kept is of is taken from the heap at Start():
// about 97 KB for the X4's panel, most of it the filler's cells and the
// definitions. What a picture needs besides is taken the first time one is
// shown: about 46 KB, PNG's window, where a GIF's tables are undone too,
// the most of it. A picture's rows as they are read, the sums it is scaled
// with and the buffer its file is read through are not: they lie in the
// memory for what a drawing defines and for reading a drawing's file,
// since one thing is shown at a time.
class DrawingViewer final : public Screen {
 public:
  // Where on storage the drawings are looked for, by the firmware and the
  // desktop that ask for this viewer.
  static constexpr std::string_view kFolder = "/drawings";

  enum class State : std::uint8_t {
    kNotStarted,
    kReady,
    kFailed,  // The panel could not be set up, refused something, or never finished; or no memory.
    kAsleep,  // Asked to sleep, and the panel is asleep (Sleep()).
  };

  // Rows of the panel drawn at a time.
  static constexpr std::size_t kBandRows = 16;
  // The memory for a picture's rows as it is read (draw::PngReader::
  // RowBytesFor(), draw::JpegReader::RowBytesFor(), draw::GifReader::
  // RowBytesFor()). A picture that needs more is not shown.
  static constexpr std::size_t kPictureRowBytes = 16384;
  // About how long one Tick() draws for.
  static constexpr std::uint64_t kSliceUs = 20'000;
  // Bytes of a file read at a time (the card reads 4 KB at once half again
  // as fast as a kilobyte), and kept for what a drawing defines.
  static constexpr std::size_t kReadBytes = 8192;
  static constexpr std::size_t kDefinitionBytes = 24576;
  // What the cache gathers a picture's rows in, to read and write the card
  // this much at a time: whole sectors, begun where a sector begins.
  static constexpr std::size_t kCacheBufferBytes = 4096;
  // The thinnest a stroke is drawn: a pixel, in 4,096ths. One much thinner
  // would be a light gray, which black and white show as a broken line.
  static constexpr draw::Fixed kThinnestStroke = 4096;
  // Where a drawing is kept while it is shown, once read, to be drawn a
  // band at a time (draw/spool.h): a hidden file at the top of the card,
  // made again for each drawing. And how many chunks it may have: 2 MB,
  // which is twice what the largest drawing in the public books keeps, and
  // 4 KB to say which band each is of.
  static constexpr std::string_view kSpoolPath = "/.drawing-spool";
  static constexpr std::size_t kSpoolChunks = 4096;
  // Where what is shown is kept, to be shown again: a hidden folder at the
  // top of the card.
  static constexpr std::string_view kCacheFolder = "/.picture-cache";
  // The most drawings in the folder that are shown, and the longest name.
  static constexpr std::size_t kMostDrawings = 256;
  static constexpr std::size_t kLongestName = 255;

  // `folder` is a path on storage, which has to be started before Start().
  DrawingViewer(core::Display& display, core::Clock& clock, core::Storage& storage, core::TraceStream& stream,
                std::string_view folder);
  ~DrawingViewer() override;
  DrawingViewer(const DrawingViewer&) = delete;
  DrawingViewer& operator=(const DrawingViewer&) = delete;

  // Sets the panel up, finds the drawings, and begins the first. With no
  // drawings to show, the panel is left white, and a line says why.
  void Start() noexcept override;
  // Takes a button event. Only presses matter.
  void OnInput(const core::InputEvent& event) noexcept override;
  // Draws, or moves on, when the panel and the clock allow. Call often.
  void Tick() noexcept override;
  // Puts the panel to sleep, as PatternViewer::Sleep() does: the drawing
  // being drawn is given up.
  void Sleep() noexcept override;
  // A drawing or picture being read, drawn or kept, a strip the panel can
  // take, or another to begin.
  bool WorkWaiting() const noexcept override;
  bool Resting() const noexcept override { return state_ == State::kAsleep || state_ == State::kFailed; }

  State CurrentState() const noexcept { return state_; }
  // The drawings found, and which is on the panel or on its way: 0 for the
  // first. The number of drawings fully shown so far.
  std::size_t Drawings() const noexcept { return names_.size(); }
  std::size_t Current() const noexcept { return current_; }
  std::size_t Shown() const noexcept { return shown_; }
  // Goes round the drawings twice by itself, for timing them with nobody at
  // the buttons, the second time from the cache: once each is shown, the
  // next is begun as if Down had been pressed then, and after the last the
  // first, or a line saying the tour is over. One that cannot be shown is
  // passed over in the same way, once its line has said why. Call before
  // Start().
  void Tour() noexcept { touring_ = true; }

 private:
  enum class Phase : std::uint8_t {
    kIdle,        // A drawing is on the panel, or there is none.
    kSizing,      // Reading the file's first tag, for its size.
    kRecording,   // Reading the file once, and keeping what it draws for each band.
    kDrawing,     // Drawing a band from the file, when it was not kept.
    kReplaying,   // Drawing a band from what was kept.
    kPicturing,   // Reading a picture through, and giving it to the panel a strip at a time.
    kFromCache,   // The panel taking strips read from the cache.
    kWriting,     // A band or a picture drawn, for the panel to take.
    kRefreshing,  // The panel showing what was drawn: its refresh, its grays and what follows.
  };

  // Where a picture's rows go, made its size and the panel's levels: kept,
  // and given to the panel.
  class PictureRows final : public draw::RowSink {
   public:
    explicit PictureRows(DrawingViewer& viewer) noexcept : viewer_(viewer) {}
    void Row(std::uint32_t y, std::span<const std::uint8_t> gray) noexcept override { viewer_.TakeRow(y, gray); }

   private:
    DrawingViewer& viewer_;
  };

  // What is shown, as the panel is given it: a drawing in bands of
  // kBandRows of the panel's rows, a picture in strips of eight of the
  // page's rows, from the page's top. The first time the panel asks for
  // them they are what was drawn, each ready once it is, or what was read
  // from the cache; each time after, they are read from the cache.
  class Sheet final : public core::PanelPicture {
   public:
    explicit Sheet(DrawingViewer& viewer) noexcept : viewer_(viewer) {}
    std::uint32_t Levels() const noexcept override { return static_cast<std::uint32_t>(viewer_.levels_); }
    std::size_t StripCount() const noexcept override { return viewer_.SheetStrips(); }
    core::PanelRect StripRect(std::size_t index) const noexcept override { return viewer_.SheetRect(index); }
    bool StripReady(std::size_t index) const noexcept override { return viewer_.SheetReady(index); }
    std::span<const std::uint8_t> Strip(std::size_t index) noexcept override { return viewer_.SheetStrip(index); }
    void RefreshStarted() noexcept override { viewer_.RefreshStarted(); }

   private:
    DrawingViewer& viewer_;
  };

  // Begins drawing `index`, from reading its size.
  void Begin(std::size_t index) noexcept;
  // Once a drawing has been placed: its bands begun, read once and kept,
  // or read for each, and the panel given what it shows. False if they
  // cannot be.
  bool StartBands() noexcept;
  // Once a picture's size is known: reading it through begun, and the
  // panel given what it shows. False if it cannot be.
  bool StartPictureRead() noexcept;

  // The panel given what is shown, `made` by the viewer the first time it
  // is asked for, or else read from the cache. False, and the viewer
  // failed, if it would not take it.
  bool ShowSheet(bool made) noexcept;
  // What the panel is given: how many strips, where each lies, whether one
  // can be had now, and its pixels.
  std::size_t SheetStrips() const noexcept;
  core::PanelRect SheetRect(std::size_t index) const noexcept;
  bool SheetReady(std::size_t index) const noexcept;
  std::span<const std::uint8_t> SheetStrip(std::size_t index) noexcept;
  // Strip `index` read from the cache: empty if it cannot be, with why.
  std::span<const std::uint8_t> CacheStrip(std::size_t index) noexcept;
  // The panel has started the refresh that shows it.
  void RefreshStarted() noexcept;
  // A strip made, `index`, given to the panel, which takes it at once. False
  // if it does not.
  bool HandStrip(std::size_t index) noexcept;

  // The cache. What the drawing or picture in hand is kept as, from where
  // it lies on the page, the way the device is read.
  void KeyFor(std::size_t left, std::size_t top, std::size_t width, std::size_t height) noexcept;
  // Shows it from the cache, if the cache has it: true if it does. If not,
  // it is kept as it is drawn.
  bool FindInCache() noexcept;
  // The refresh begun: the lines said, and on to its grays.
  void Refreshing(std::uint64_t now) noexcept;
  // The refresh, and all the panel does after it, over: the lines said,
  // and on to the next.
  void Finished(std::uint64_t now) noexcept;
  // What was read from the cache is not what was written: drawn instead,
  // and kept again.
  void DrawInstead(draw::PictureCacheStatus read) noexcept;
  // Rows of the panel, `rows` of them from `firstRow`, a byte a pixel, each
  // the gray of its level: the part that is the drawing, kept.
  void CacheRows(std::span<const std::uint8_t> grays, std::size_t firstRow, std::size_t rows) noexcept;
  void FinishCaching() noexcept;
  void SayCache() noexcept;
  // The same for a picture: reads its header, fits it to the page, and
  // begins reading it through. False if it cannot be shown.
  bool BeginPicture(std::size_t index) noexcept;
  bool PictureMemory() noexcept;
  // Its header, a PNG's, a JPEG's or a GIF's. False, with a line saying
  // why, if it cannot be shown.
  bool ReadPictureHeader() noexcept;
  // How its reading went: its reader's status.
  const char* PictureStatusName() const noexcept;
  // Reads on until the time left: true when the picture has been read
  // through, or reading it failed.
  bool FeedPicture(std::uint64_t until) noexcept;
  // A row of the picture at the size shown, in its levels: kept, and put
  // in its strip.
  void TakeRow(std::uint32_t y, std::span<const std::uint8_t> gray) noexcept;
  // The rest of the picture's strips given to the panel, and the rest of
  // its rows kept. False if the panel did not take a strip.
  bool WritePicture() noexcept;

  // The strips of a picture, as it is read. The page's row `pageRow` is in
  // strip StripOf(pageRow); rows of one strip come one after another.
  std::size_t StripOf(std::size_t pageRow) const noexcept;
  // The page's rows strip `index` holds, from `first` to before `end`.
  void PageRowsOf(std::size_t index, std::size_t& first, std::size_t& end) const noexcept;
  // Back to the page's first row, nothing given.
  void ResetStrips() noexcept;
  // A row of the picture, the level of its pixel x levelAt(x), put in its
  // strip, which is open.
  template <typename LevelAt>
  void PutPageRow(std::size_t pageRow, LevelAt levelAt) noexcept;
  // Every strip up to and including that of `pageRow` begun, and those
  // before it given to the panel.
  void ReachRow(std::size_t pageRow) noexcept;
  // Strip `index` begun, white.
  void OpenStrip(std::size_t index) noexcept;
  void FlushStrip() noexcept;
  // The strips to the page's end given: false if any was not taken.
  bool FinishStrips() noexcept;
  // A row of a picture, kept; and the rows gathered, given to the cache.
  // As many rows are gathered as cacheRows_ holds, and the cache gathers
  // what it is given into whole sectors for the card.
  // The row is the dithered grays, each the gray of its level.
  void CachePictureRow(std::span<const std::uint8_t> grays) noexcept;
  void FlushCachedRows() noexcept;
  // On a tour, once a file has been shown or found not to be showable: the
  // next is asked for, or after the last the first, or a line saying the
  // tour is over.
  void TourOn(std::uint64_t now) noexcept;
  void SayPicture() noexcept;
  void SayNotShown(std::string_view why) noexcept;
  // Gives the renderer the file for up to the time left: true when the
  // file is over, or reading it failed. FeedSome() does it, and Feed()
  // times it.
  bool Feed(std::uint64_t until) noexcept;
  bool FeedSome(std::uint64_t until) noexcept;
  // Tick() times TickSome(), which does the work.
  void TickSome() noexcept;
  // The file read once into the spool: false, and why in spoolFailure_, if
  // it cannot be. A band given back from it, for up to the time left: true
  // when the band is all there.
  bool StartRecording() noexcept;
  bool StartReplay() noexcept;
  bool Replay(std::uint64_t until) noexcept;
  // Once the refresh is over, a second line for what was shown: where the
  // time went, the refresh's included.
  void SayTimes(std::uint64_t refreshUs) noexcept;
  // Starts a pass over the file: for its size if `filler` is null.
  bool StartPass(draw::Filler* filler) noexcept;
  // Fits the drawing to the page and puts it into the panel's rows.
  void Place() noexcept;
  // A band drawn: made the panel's levels, kept, and given to the panel.
  bool WriteBand() noexcept;
  void Say() noexcept;
  void Fail() noexcept;
  void CloseFile() noexcept;

  core::Display& display_;
  core::Clock& clock_;
  core::Storage& storage_;
  core::TraceStream& stream_;
  std::string folder_;
  std::vector<std::string> names_;

  State state_ = State::kNotStarted;
  Phase phase_ = Phase::kIdle;
  std::size_t current_ = 0;
  std::size_t shown_ = 0;
  std::size_t wanted_ = 0;     // What the buttons ask for: drawn next, if it is not `current_`.
  bool redrawWanted_ = false;  // The same again,
  core::RefreshMode redrawMode_ = core::RefreshMode::kHalf;  // by this.
  bool firstRefresh_ = true;
  core::RefreshMode mode_ = core::RefreshMode::kFull;  // The refresh the one in hand is shown by.
  bool sleepAsked_ = false;
  bool touring_ = false;
  bool secondLap_ = false;
  std::uint64_t phaseStartedUs_ = 0;
  std::uint64_t drawingStartedUs_ = 0;
  std::uint64_t pressToRefreshUs_ = 0;  // From the press to the refresh's start: a press during it moves the first.

  // The file being read.
  core::FileHandle file_ = core::kNoFile;
  std::uint32_t fileSize_ = 0;
  std::uint32_t offset_ = 0;  // Read up to here,
  std::size_t chunkAt_ = 0;   // and taken up to here of what was read.
  std::size_t chunkSize_ = 0;
  bool fileFailed_ = false;

  // Where the drawing goes: its size, fitted to the page, and the band of
  // the panel being drawn.
  draw::Fixed drawWidth_ = 0;
  draw::Fixed drawHeight_ = 0;
  std::size_t bandTop_ = 0;
  std::size_t levels_ = 2;  // The panel's, set at Start(): 2, or 4 with a gray pass.

  // The memory taken at Start().
  std::unique_ptr<draw::SvgRenderer> renderer_;
  std::unique_ptr<std::uint8_t[]> gray_;
  std::unique_ptr<std::int16_t[]> cells_;
  std::unique_ptr<std::int16_t[]> errors_;
  // A strip of what is shown, in the panel's levels: a band of the panel's
  // rows, or eight of its columns.
  std::unique_ptr<std::uint8_t[]> stripPixels_;
  std::unique_ptr<std::uint8_t[]> definitions_;
  std::unique_ptr<std::uint8_t[]> chunk_;
  draw::Filler filler_;
  draw::Ditherer ditherer_;

  // The spool: a file on the card, timed as it is written and read.
  class CardSpool final : public draw::SpoolStore {
   public:
    CardSpool(core::Storage& storage, core::Clock& clock) noexcept : storage_(storage), clock_(clock) {}
    [[nodiscard]] bool Open(std::string_view path) noexcept;
    void Close() noexcept;
    // Gathers what is added in `buffer`, and writes it when it is full, or
    // at Flush(): the card writes a few kilobytes at once faster than the
    // same a chunk at a time. Empty, each chunk is written as it comes.
    void Gather(std::span<std::uint8_t> buffer) noexcept;
    [[nodiscard]] bool Flush() noexcept;
    [[nodiscard]] bool Append(std::span<const std::uint8_t> bytes) noexcept override;
    [[nodiscard]] bool ReadAt(std::uint32_t offset, std::span<std::uint8_t> bytes) noexcept override;
    std::uint64_t writingUs = 0;
    std::uint32_t writes = 0;  // Writes to the card.
    std::uint64_t readingUs = 0;
    std::uint64_t bytesWritten = 0;
    std::uint64_t bytesRead = 0;

   private:
    core::Storage& storage_;
    core::Clock& clock_;
    // Writes `bytes` to the card, after what is there, and times it.
    [[nodiscard]] bool Write(std::span<const std::uint8_t> bytes) noexcept;
    core::FileHandle file_ = core::kNoFile;
    std::uint32_t size_ = 0;  // Written to the card,
    std::span<std::uint8_t> gather_;
    std::size_t gathered_ = 0;  // and gathered after it.
  };
  // The most a write of the spool gathers.
  static constexpr std::size_t kMostGathered = 8192;
  CardSpool spoolStore_{storage_, clock_};
  std::unique_ptr<draw::SpoolWriter> spool_;
  std::unique_ptr<std::uint8_t[]> chunkBands_;
  bool spooling_ = false;               // The drawing in hand is drawn from the spool.
  const char* spoolFailure_ = nullptr;  // Why it is not, if it was tried.
  std::uint64_t replayingUs_ = 0;
  // The viewer's own turns: when the one in hand began, how long they have
  // taken since the drawing began, and that when its refresh began.
  std::uint64_t tickStartedUs_ = 0;
  std::uint64_t turnsUs_ = 0;
  std::uint64_t turnsAtRefreshUs_ = 0;

  // A picture: its kind, and where it goes on the page.
  bool picture_ = false;
  core::PictureKind pictureKind_ = core::PictureKind::kPng;
  std::uint32_t shownWidth_ = 0;
  std::uint32_t shownHeight_ = 0;
  std::size_t pageWidth_ = 0;
  std::size_t pageHeight_ = 0;
  std::size_t left_ = 0;
  std::size_t top_ = 0;
  std::size_t passes_ = 0;  // The bands a drawing was drawn in.
  // What the panel has been given of it: the strips made, the strips taken
  // in the pass under way, and the passes begun; whether it was made by the
  // viewer the first time, or read from the cache; whether its refresh has
  // begun; why a pass after the first could not be given; and what reading
  // the cache the first time came to, if it failed.
  std::size_t madeStrips_ = 0;
  std::size_t takenStrips_ = 0;
  std::size_t sheetPasses_ = 0;
  bool madeFirst_ = true;
  bool refreshBegun_ = false;
  const char* sheetNote_ = nullptr;
  bool cacheFailed_ = false;
  draw::PictureCacheStatus cacheFailure_ = draw::PictureCacheStatus::kOk;
  // Its gray pass, and how long each part took, or why there was none.
  bool grayShown_ = false;
  std::uint64_t refreshUs_ = 0;
  std::uint64_t grayPlanesUs_ = 0;
  std::uint64_t grayPassUs_ = 0;
  const char* grayNote_ = nullptr;
  // How long each stage took, over all the bands, a drawing's or a
  // picture's: reading the file, drawing or scaling what it holds, making
  // the panel's levels of it, writing it to the panel, and waiting for the
  // panel to be ready for a band. And how much of a drawing's file was read
  // in all.
  std::uint64_t readingUs_ = 0;
  std::uint64_t renderingUs_ = 0;
  std::uint64_t scalingUs_ = 0;
  std::uint64_t ditheringUs_ = 0;
  std::uint64_t writingUs_ = 0;
  std::uint64_t waitingUs_ = 0;
  std::uint64_t bytesRead_ = 0;
  // A picture's own share of its dithering: setting the panel's bits.
  std::uint64_t packingUs_ = 0;

  // The strips of a picture: the next of the page's rows not yet reached,
  // the strip open and where it lies on the panel, and whether the panel
  // did not take one.
  std::size_t nextRow_ = 0;
  bool stripOpen_ = false;
  std::size_t stripIndex_ = 0;
  core::PanelRect stripRect_;
  bool stripFailed_ = false;
  std::size_t cachedRows_ = 0;  // A picture's rows gathered for the cache.

  // The cache: what the one in hand is kept as, where it lies on the
  // panel, its file's size and time, and what the cache has done with it.
  draw::PictureCache cache_{storage_, kCacheFolder};
  std::unique_ptr<std::uint8_t[]> cacheBuffer_;  // What it gathers rows in.
  std::unique_ptr<std::uint8_t[]> cacheRows_;    // Rows of it: a band of the panel's.
  std::size_t cacheRowsBytes_ = 0;
  draw::PictureKey key_;
  std::size_t cacheX_ = 0;
  std::size_t cacheY_ = 0;
  bool known_ = false;               // Its file's size and time are known, so it can be kept.
  bool fromCache_ = false;           // It is shown from the cache,
  bool caching_ = false;             // or being kept as it is drawn,
  bool cacheKept_ = false;           // and has been,
  const char* cacheNote_ = nullptr;  // or why not, or what was wrong with what was there.
  std::uint64_t cacheUs_ = 0;        // Writing to the cache, or reading from it.
  std::uint64_t cacheBytes_ = 0;

  // The memory a picture takes, the first time one is shown. Its rows as
  // they are read are in definitions_ and its file is read through chunk_,
  // which a picture leaves idle; the scaler's sums are in definitions_ too,
  // and in sums_ only on a panel too long for that; and a row is dithered
  // in gray_.
  std::unique_ptr<std::uint8_t[]> window_;
  std::unique_ptr<std::uint32_t[]> sums_;
  std::unique_ptr<std::uint8_t[]> scaledRow_;
  std::unique_ptr<core::BlockFile> pictureFile_;
  std::unique_ptr<draw::PictureMaker> maker_;
  PictureRows pictureRows_{*this};
  Sheet sheet_{*this};
};

}  // namespace bn::reader

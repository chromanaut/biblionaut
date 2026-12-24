#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "core/block_file.h"
#include "core/byte_store.h"
#include "core/clock.h"
#include "core/display.h"
#include "core/input.h"
#include "core/picture_size.h"
#include "core/storage.h"
#include "core/trace_stream.h"
#include "draw/dither.h"
#include "draw/drawing_maker.h"
#include "draw/fill.h"
#include "draw/picture_cache.h"
#include "draw/picture_maker.h"
#include "draw/row_sink.h"
#include "draw/spool.h"
#include "draw/svg_render.h"
#include "reader/card_paths.h"
#include "reader/screen.h"
#include "reader/viewer_menu.h"

namespace bn::reader {

// What the application shows in place of the test pattern when it is given a
// folder of drawings (ViewDrawings(), reader/viewers.h): the SVG, PNG, JPEG
// and GIF files in it, one at a time. The viewer draws a drawing with the SVG
// renderer (draw/svg_render.h), and reads, scales and dithers a picture with
// the picture maker (draw/picture_maker.h), as the book viewer does.
//
//   at start         the first, with a full refresh
//   Down or Right    the next, with a half refresh
//   Up or Left       the previous one, with a half refresh
//   Confirm, Back    the same one again, with a half or a full refresh
//
// The viewer takes the first kMostDrawings visible files the card lists with
// names ending in `.svg`, `.png`, `.jpg`, `.jpeg` or `.gif`. It sorts those
// names and wraps from the last to the first.
//
// The viewer fits a drawing to the page in the orientation in which the device
// is held for reading (core::Display::ReadingTurn()), as large as fits and
// centered, and turns it into the panel's rows. It draws the drawing one band
// of kBandRows panel rows at a time, reading the file from its start for each
// band. It dithers each band to the panel's levels (draw::Ditherer) and passes
// it to the panel as a strip of what the panel shows (core::PanelPicture),
// which the panel accepts at once.
//
// The viewer fits a picture to the page in the same way, and reads it through
// once. It reads the picture's rows (draw::PngReader, draw::GifReader or
// draw::JpegReader), scales them to the size shown (draw::Scaler), dithers them
// to the panel's levels (draw::Ditherer), and passes them to the panel as they
// come, a strip at a time. It decodes a JPEG at the smallest size it can while
// the result is still at least as large as it is shown, and a progressive JPEG
// from its first scan, at an eighth. A strip is eight of the page's rows: on a
// panel rotated a quarter turn, that is eight of the panel's columns over the
// panel's full height, and otherwise eight of its rows. The strips of the page
// above and below the picture are white. So the viewer keeps no copy of the
// panel.
//
// The viewer dithers a drawing or picture to as many levels as the panel shows
// (core::Display::Levels()), if that is two or four. It shows each one with a
// half or full refresh, and the panel may request its strips more than once. On
// a panel with grays, such as the X4's, the panel shows it in black and white
// and then with a gray pass, and after that writes it once more so that a fast
// refresh can follow (core/display.h). The first time, the strips are what the
// viewer drew; each time after, the viewer reads them back from the cache. A
// drawing or picture that the viewer could not store in the cache stays without
// its grays, and the viewer logs a line that states why. The viewer does not
// show a picture whose rows need more than kPictureRowBytes, an interlaced PNG,
// a JPEG of a kind that it does not read, or a file that is not a picture, and
// logs a line that states why. The viewer finds that a GIF is interlaced only
// when the GIF's rows begin: it then shows the page white, and the GIF's line
// states why.
//
// Nothing here waits. Tick() draws for about kSliceUs and returns, so the
// buttons and the rest of the application keep working around it, and a drawing
// of megabytes takes many turns of the loop. The viewer draws an outline a few
// lines at a time (draw::SvgRenderer::Continue()) and reads the clock in
// between, so no drawing makes a turn much longer than its slice. A press while
// the viewer draws one drawing begins the one that the press requests. A press
// while the panel shows one abandons it (core::Display::Abandon()), and the
// panel skips its grays if it has not shown them yet. The viewer has the panel
// switch its drive voltages off as soon as each one is shown: the next one is
// not shown with a fast refresh, so keeping them on gains nothing. For each
// drawing, the viewer logs a line that states what it was, how long it took, and
// what the renderer left out. For each picture, the line states what it was, the
// size it was shown at, and how long the reading, the scaling, the dithering and
// passing it to the panel took. For either, a line reports the gray pass.
//
// The viewer reads a drawing once and records it on the card (kSpoolPath), and
// draws each band from the recording. If it cannot record the drawing, it reads
// the file again for each band, and logs a line that states why.
//
// The viewer also stores what it shows in the picture cache on the card
// (draw::PictureCache, in kCacheFolder), at the size shown and in the panel's
// levels, two bits per pixel for four levels. It stores a drawing in the
// panel's orientation, in the order in which it writes the bands, and a picture
// in the page's orientation, in the order in which its rows come (so the
// picture's key records no turn). When the viewer shows one again, and its file
// still has the same size and time, it reads it from the cache a strip at a
// time and passes it to the panel as it did the first time, and draws nothing.
// It draws what the cache does not have, or has damaged, as above, and stores
// it as it passes it to the panel. A line reports what the cache did.
//
// Start() allocates the memory for the bands, for the renderer, for what a
// drawing defines, and for recording which band each recorded chunk belongs to:
// about 100 KB for the X4's panel, most of it the filler's cells and the
// definitions. The first time the viewer shows a picture, it allocates what a
// picture needs in addition: about 46 KB, most of it PNG's window, which also
// holds the tables the GIF reader decodes with. The viewer allocates nothing
// for a picture's rows as it reads them, for the sums it scales them with, or
// for the buffer it reads the file through: these lie in the memory for what a
// drawing defines and for reading a drawing's file, since the viewer shows one
// thing at a time.
class DrawingViewer final : public Screen {
 public:
  // The folder on storage in which the firmware and the desktop look for
  // drawings when they run this viewer.
  static constexpr std::string_view kFolder = "/drawings";

  enum class State : std::uint8_t {
    kNotStarted,
    kReady,
    kFailed,  // The panel failed to start, rejected something or never finished, or no memory.
    kAsleep,  // The application called Sleep(), and the panel is asleep.
  };

  // Rows of the panel drawn at a time.
  static constexpr std::size_t kBandRows = 16;
  // The memory for a picture's rows as the viewer reads them
  // (draw::PngReader::RowBytesFor(), draw::JpegReader::RowBytesFor(),
  // draw::GifReader::RowBytesFor()). The viewer does not show a picture that
  // needs more, as a JPEG does only where it needs more even at an eighth of
  // its size.
  static constexpr std::size_t kPictureRowBytes = 16384;
  // About how long one Tick() draws for.
  static constexpr std::uint64_t kSliceUs = 20'000;
  // The bytes of a file that the viewer reads at a time (the card reads 4 KB at
  // a time half again as fast as it reads a kilobyte at a time), and the bytes
  // for what a drawing defines.
  static constexpr std::size_t kReadBytes = 8192;
  static constexpr std::size_t kDefinitionBytes = 24576;
  // The buffer in which the cache gathers a picture's rows, so that it reads
  // and writes the card this much at a time: whole sectors, starting where a
  // sector starts.
  static constexpr std::size_t kCacheBufferBytes = 4096;
  // The most lines that the viewer draws in one reading of a drawing's file, as
  // many as a page's drawing may have. Once it has drawn this many, the viewer
  // logs that it stopped, and shows what it had drawn.
  static constexpr std::uint32_t kMostLines = draw::DrawingMaker::kMostLines;
  // The thinnest stroke the renderer draws: a pixel, in 4,096ths. A much
  // thinner stroke would come out as a light gray, which black and white show
  // as a broken line.
  static constexpr draw::Fixed kThinnestStroke = 4096;
  // Where the viewer records a drawing that it shows, once it has read the
  // drawing, to draw it a band at a time (draw/spool.h): a file in Biblionaut's
  // hidden folder on the card, which the viewer rebuilds for each drawing. And how many
  // chunks the recording may hold: 2 MB, which is twice what the largest
  // drawing in the public books records, and 4 KB to record which band each
  // chunk belongs to.
  static constexpr std::string_view kSpoolPath = kDrawingSpoolPath;
  static constexpr std::size_t kSpoolChunks = 4096;
  // Where the viewer stores what it shows, to show it again: a folder in
  // Biblionaut's hidden folder on the card.
  static constexpr std::string_view kCacheFolder = kPictureCacheFolder;
  // The most drawings the viewer shows from the folder, and the longest name.
  static constexpr std::size_t kMostDrawings = 256;
  static constexpr std::size_t kLongestName = 255;

  // `folder` is a path on storage. Start storage before Start().
  DrawingViewer(core::Display& display, core::Clock& clock, core::Storage& storage, core::TraceStream& stream,
                std::string_view folder);
  ~DrawingViewer() override;
  DrawingViewer(const DrawingViewer&) = delete;
  DrawingViewer& operator=(const DrawingViewer&) = delete;

  // Starts the panel and lists the first batch of files. Tick() continues a
  // longer listing. With nothing to show, the panel stays white and the
  // viewer logs the reason.
  void Start() noexcept override;
  // Handles a button event. Only presses matter.
  void OnInput(const core::InputEvent& event) noexcept override;
  // Draws, or moves on, when the panel and the clock allow. Call often.
  void Tick() noexcept override;
  // Puts the panel to sleep, as PatternViewer::Sleep() does, and abandons the
  // drawing that the viewer is drawing.
  void Sleep() noexcept override;
  // A folder to list, a file to read, draw or store, a strip the panel can accept,
  // or another one to begin.
  bool WorkWaiting() const noexcept override;
  bool Resting() const noexcept override { return state_ == State::kAsleep || state_ == State::kFailed; }

  State CurrentState() const noexcept { return state_; }
  // Drawings() returns zero until the listing finishes. Current() counts from
  // zero and Shown() counts only the drawings shown in full.
  std::size_t Drawings() const noexcept { return phase_ == Phase::kListing ? 0 : names_.size(); }
  std::size_t Current() const noexcept { return current_; }
  std::size_t Shown() const noexcept { return shown_; }
  // Shows the drawings twice by itself, the second time from the cache, for
  // timing them with nobody at the buttons. Once one is shown, the viewer
  // begins the next as if Down had been pressed then; after the last, it begins
  // the first, or logs a line that states that the tour is over. In the same
  // way, it skips a file that it cannot show, once it has logged the line that
  // states why. Call before Start().
  void Tour() noexcept { touring_ = true; }

 private:
  enum class Phase : std::uint8_t {
    kIdle,        // A drawing is on the panel, or there is none.
    kListing,     // Reading the folder before choosing the first file.
    kSizing,      // Reading the file's first tag, for its size.
    kRecording,   // Reading the file once, and recording what it draws for each band.
    kDrawing,     // Drawing a band from the file, when the viewer could not record it.
    kReplaying,   // Drawing a band from the recording.
    kPicturing,   // Reading a picture through, and passing it to the panel a strip at a time.
    kFromCache,   // The panel accepting strips that the viewer reads from the cache.
    kWriting,     // A band or a picture is drawn, for the panel to accept.
    kRefreshing,  // The panel showing what was drawn: its refresh, its grays and what follows.
  };

  // Receives a picture's rows, scaled to the size shown and dithered to the
  // panel's levels, stores them in the cache and passes them to the panel.
  class PictureRows final : public draw::RowSink {
   public:
    explicit PictureRows(DrawingViewer& viewer) noexcept : viewer_(viewer) {}
    void Row(std::uint32_t y, std::span<const std::uint8_t> gray) noexcept override { viewer_.TakeRow(y, gray); }

   private:
    DrawingViewer& viewer_;
  };

  // What the viewer shows, in the form in which the panel receives it: a
  // drawing in bands of kBandRows panel rows, a picture in strips of eight of
  // the page's rows, from the top of the page. The first time the panel
  // requests the strips, they are what the viewer drew, each ready once it is
  // drawn, or what the viewer read from the cache; each time after, the viewer
  // reads them from the cache.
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

  // Count skipped entries too, so a folder full of unrelated files yields.
  static constexpr std::size_t kListEntries = 16;
  void ListSome(std::uint64_t until) noexcept;
  void FinishListing(core::StorageStatus status) noexcept;
  void CloseDirectory() noexcept;

  // Begins drawing `index`, starting by reading its size.
  void Begin(std::size_t index) noexcept;
  // Once a drawing has been placed, begins its bands, either reading the file
  // once and recording it or reading it for each band, and passes the panel
  // what it shows. False if it cannot.
  bool StartBands() noexcept;
  // Once a picture's size is known, begins reading the picture through and
  // passes the panel what it shows. False if it cannot.
  bool StartPictureRead() noexcept;
  // Begins making the picture at the size it is shown, from its file's start.
  bool MakePicture() noexcept;
  // Closes the second handle on a progressive JPEG's file, if it is open.
  void ClosePictureStore() noexcept;

  // Passes the panel what the viewer shows: drawn by the viewer the first time
  // the panel requests it if `made`, or else read from the cache. False, and
  // the viewer fails, if the panel rejects it.
  bool ShowSheet(bool made) noexcept;
  // What the panel receives: how many strips, where each lies, whether one is
  // available now, and its pixels.
  std::size_t SheetStrips() const noexcept;
  core::PanelRect SheetRect(std::size_t index) const noexcept;
  bool SheetReady(std::size_t index) const noexcept;
  std::span<const std::uint8_t> SheetStrip(std::size_t index) noexcept;
  // Reads strip `index` from the cache: empty if it cannot, with the reason
  // recorded.
  std::span<const std::uint8_t> CacheStrip(std::size_t index) noexcept;
  // The panel has started the refresh that shows it.
  void RefreshStarted() noexcept;
  // Passes strip `index`, once it is made, to the panel, which accepts it at
  // once. False if the panel does not accept it.
  bool HandStrip(std::size_t index) noexcept;

  // The cache. Sets the key under which the cache stores the current drawing or
  // picture, and where it lies on the panel, from where it lies on the page in
  // the orientation in which the device is read.
  void KeyFor(std::size_t left, std::size_t top, std::size_t width, std::size_t height) noexcept;
  // Shows it from the cache if the cache has it, and returns true. If not,
  // begins storing it in the cache as the viewer draws it.
  bool FindInCache() noexcept;
  // The refresh has begun: logs the lines, and moves on to its grays.
  void Refreshing(std::uint64_t now) noexcept;
  // The refresh, and everything the panel does after it, is over: logs the
  // lines, and moves on to the next.
  void Finished(std::uint64_t now) noexcept;
  // What the viewer read from the cache is not what was written: draws it
  // instead, and stores it again.
  void DrawInstead(draw::PictureCacheStatus read) noexcept;
  // Stores in the cache the part of `rows` panel rows from `firstRow` that the
  // drawing covers. `grays` holds a byte per pixel, each the gray of its level.
  void CacheRows(std::span<const std::uint8_t> grays, std::size_t firstRow, std::size_t rows) noexcept;
  void FinishCaching() noexcept;
  void SayCache() noexcept;
  // Begin() for a picture: reads its header, fits it to the page, and begins
  // reading it through. False if the viewer cannot show it.
  bool BeginPicture(std::size_t index) noexcept;
  bool PictureMemory() noexcept;
  // Reads its header, a PNG's, a JPEG's or a GIF's. False, after logging a line
  // that states why, if the viewer cannot show it.
  bool ReadPictureHeader() noexcept;
  // How its reading went: its reader's status.
  const char* PictureStatusName() const noexcept;
  // Reads on until `until`: true when the picture has been read through, or
  // reading it failed.
  bool FeedPicture(std::uint64_t until) noexcept;
  // Stores a row of the picture, at the size shown and in its levels, in the
  // cache, and puts it in its strip.
  void TakeRow(std::uint32_t y, std::span<const std::uint8_t> gray) noexcept;
  // Passes the rest of the picture's strips to the panel, and stores the rest
  // of its rows. False if the panel did not accept a strip.
  bool WritePicture() noexcept;

  // The strips of a picture, as it is read. The page's row `pageRow` is in
  // strip StripOf(pageRow); rows of one strip come one after another.
  std::size_t StripOf(std::size_t pageRow) const noexcept;
  // The page's rows strip `index` holds, from `first` to before `end`.
  void PageRowsOf(std::size_t index, std::size_t& first, std::size_t& end) const noexcept;
  // Returns to the page's first row, with nothing passed to the panel.
  void ResetStrips() noexcept;
  // Puts a row of the picture, whose pixel x has the level levelAt(x), in its
  // strip, which is open.
  template <typename LevelAt>
  void PutPageRow(std::size_t pageRow, LevelAt levelAt) noexcept;
  // Begins every strip up to and including that of `pageRow`, and passes those
  // before it to the panel.
  void ReachRow(std::size_t pageRow) noexcept;
  // Begins strip `index`, white.
  void OpenStrip(std::size_t index) noexcept;
  void FlushStrip() noexcept;
  // Passes the strips to the page's end to the panel: false if the panel
  // rejected any of them.
  bool FinishStrips() noexcept;
  // Gathers a row of a picture for the cache; FlushCachedRows() passes the rows
  // gathered to the cache. The viewer gathers as many rows as cacheRows_ holds,
  // and the cache gathers what it receives into whole sectors for the card. The
  // row holds the dithered grays, each the gray of its level.
  void CachePictureRow(std::span<const std::uint8_t> grays) noexcept;
  void FlushCachedRows() noexcept;
  // On a tour, once a file has been shown or the viewer has found that it
  // cannot show it: requests the next, or after the last the first, or logs a
  // line that states that the tour is over.
  void TourOn(std::uint64_t now) noexcept;
  void SayPicture() noexcept;
  void SayNotShown(std::string_view why) noexcept;
  // Passes the file to the renderer until `until`: true once there is no more to
  // draw, at the end of the file, at an error in it, after kMostLines lines, or
  // when reading it failed. FeedSome() does the work, and Feed() times it.
  bool Feed(std::uint64_t until) noexcept;
  bool FeedSome(std::uint64_t until) noexcept;
  // Draws a few lines of the outline that the renderer is in, or fills it: true
  // if there is more of it to draw.
  bool DrawOutline() noexcept;
  // Tick() times TickSome(), which does the work.
  void TickSome() noexcept;
  // StartRecording() begins reading the file once into the spool: false, with
  // the reason in spoolFailure_, if it cannot. StartReplay() and Replay() draw
  // a band from the spool, Replay() until `until`: true once the band is drawn.
  bool StartRecording() noexcept;
  bool StartReplay() noexcept;
  bool Replay(std::uint64_t until) noexcept;
  // Once the refresh is over, logs a second line for what was shown: where the
  // time went, including the refresh.
  void SayTimes(std::uint64_t refreshUs) noexcept;
  // Starts a pass over the file: for its size if `filler` is null.
  bool StartPass(draw::Filler* filler) noexcept;
  // Fits the drawing to the page and puts it into the panel's rows.
  void Place() noexcept;
  // Dithers a drawn band to the panel's levels, stores it in the cache, and
  // passes it to the panel.
  bool WriteBand() noexcept;
  void Say() noexcept;
  void Fail() noexcept;
  void CloseFile() noexcept;

  ViewerMenu menu_{ViewerMenu::Kind::kRefresh};
  core::Display& display_;
  core::Clock& clock_;
  core::Storage& storage_;
  core::TraceStream& stream_;
  std::string folder_;
  core::DirectoryHandle directory_ = core::kNoDirectory;
  int moves_ = 0;  // Net navigation while the number of files is still unknown.
  std::vector<std::string> names_;

  State state_ = State::kNotStarted;
  Phase phase_ = Phase::kIdle;
  std::size_t current_ = 0;
  std::size_t shown_ = 0;
  std::size_t wanted_ = 0;     // What the buttons request: drawn next if it is not `current_`.
  bool redrawWanted_ = false;  // The same again,
  core::RefreshMode redrawMode_ = core::RefreshMode::kHalf;  // with this refresh.
  bool firstRefresh_ = true;
  core::RefreshMode mode_ = core::RefreshMode::kFull;  // The refresh that shows the current one.
  bool sleepAsked_ = false;
  bool touring_ = false;
  bool secondLap_ = false;
  std::uint64_t phaseStartedUs_ = 0;
  std::uint64_t drawingStartedUs_ = 0;
  std::uint64_t pressToRefreshUs_ = 0;  // From the press to the refresh's start; a later press restarts it.

  // The file being read.
  core::FileHandle file_ = core::kNoFile;
  std::uint32_t fileSize_ = 0;
  std::uint32_t offset_ = 0;  // Read up to here,
  std::size_t chunkAt_ = 0;   // and, of the chunk read, passed to the renderer up to here.
  std::size_t chunkSize_ = 0;
  bool inOutline_ = false;     // The renderer has more of the current outline to draw.
  bool fileFailed_ = false;    // A read of it failed, and the viewer reads no more of it for this drawing.
  bool tooManyLines_ = false;  // The viewer stopped reading it at kMostLines.

  // Where the drawing goes: its size, fitted to the page, and the band of
  // the panel being drawn.
  draw::Fixed drawWidth_ = 0;
  draw::Fixed drawHeight_ = 0;
  std::size_t bandTop_ = 0;
  std::size_t levels_ = 2;  // The panel's, set at Start(): 2, or 4 with a gray pass.

  // The memory that Start() allocates.
  std::unique_ptr<draw::SvgRenderer> renderer_;
  std::unique_ptr<draw::SvgRenderer::Steps> outlineSteps_;  // What it needs to pause within an outline.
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

  // The spool's store: a file on the card, which times its writes and reads.
  class CardSpool final : public draw::SpoolStore {
   public:
    CardSpool(core::Storage& storage, core::Clock& clock) noexcept : storage_(storage), clock_(clock) {}
    // Creates the file at `path`, empty, and the folder that holds it if that
    // is missing.
    [[nodiscard]] bool Open(std::string_view path) noexcept;
    void Close() noexcept;
    // Gathers what is appended in `buffer`, and writes it when the buffer is
    // full, or at Flush(): the card writes a few kilobytes at once faster than
    // it writes them a chunk at a time. With an empty `buffer`, it writes each
    // chunk as it comes.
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
  bool spooling_ = false;               // The viewer draws the current drawing from the spool.
  const char* spoolFailure_ = nullptr;  // Why it does not, if it tried.
  std::uint64_t replayingUs_ = 0;
  // The viewer's own turns: when the current one began, how long they have
  // taken since the drawing began, and that total when its refresh began.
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
  std::size_t passes_ = 0;  // The number of bands the viewer drew a drawing in.
  // What the panel has received of it: the strips made, the strips the panel
  // has taken in the current pass, and the passes begun; whether the viewer
  // drew it the first time, or read it from the cache; whether its refresh has
  // begun; why the viewer could not supply a pass after the first; and the
  // result of reading the cache the first time, if that failed.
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
  // How long each stage took, over all the bands, a drawing's or a picture's:
  // reading the file, drawing or scaling what it holds, dithering it to the
  // panel's levels, writing it to the panel, and waiting for the panel to be
  // ready for a band. And how much of a drawing's file the viewer read.
  std::uint64_t readingUs_ = 0;
  std::uint64_t renderingUs_ = 0;
  std::uint64_t scalingUs_ = 0;
  std::uint64_t ditheringUs_ = 0;
  std::uint64_t writingUs_ = 0;
  std::uint64_t waitingUs_ = 0;
  std::uint64_t bytesRead_ = 0;
  // A picture's own share of its dithering: setting the panel's bits.
  std::uint64_t packingUs_ = 0;

  // The strips of a picture: the next page row not yet reached, the open strip
  // and where it lies on the panel, and whether the panel rejected one.
  std::size_t nextRow_ = 0;
  bool stripOpen_ = false;
  std::size_t stripIndex_ = 0;
  core::PanelRect stripRect_;
  bool stripFailed_ = false;
  std::size_t cachedRows_ = 0;  // A picture's rows gathered for the cache.

  // The cache: the key it stores the current one under, where that lies on the
  // panel, its file's size and time, and what the cache has done with it.
  draw::PictureCache cache_{storage_, kCacheFolder};
  std::unique_ptr<std::uint8_t[]> cacheBuffer_;  // What it gathers rows in.
  std::unique_ptr<std::uint8_t[]> cacheRows_;    // Rows of it: a band of the panel's.
  std::size_t cacheRowsBytes_ = 0;
  draw::PictureKey key_;
  std::size_t cacheX_ = 0;
  std::size_t cacheY_ = 0;
  bool known_ = false;               // Its file's size and time are known, so the cache can store it.
  bool fromCache_ = false;           // It is shown from the cache,
  bool caching_ = false;             // or is being stored as it is drawn,
  bool cacheKept_ = false;           // and has been stored,
  const char* cacheNote_ = nullptr;  // or why not, or what was wrong with the cached copy.
  std::uint64_t cacheUs_ = 0;        // Writing to the cache, or reading from it.
  std::uint64_t cacheBytes_ = 0;

  // The memory the viewer allocates for pictures the first time it shows one. A
  // picture's rows, as the viewer reads them, lie in definitions_, and the
  // viewer reads its file through chunk_: memory for drawings, which a picture
  // otherwise leaves idle. The scaler's sums lie in definitions_ too, and in
  // sums_ only on a panel too long for that. The viewer dithers a row in gray_.
  std::unique_ptr<std::uint8_t[]> window_;
  std::unique_ptr<std::uint32_t[]> sums_;
  std::unique_ptr<std::uint8_t[]> scaledRow_;
  std::unique_ptr<core::BlockFile> pictureFile_;
  // A second handle on the file of a progressive JPEG, through which the
  // picture maker reads each of its scans from its own place.
  core::FileHandle pictureStoreFile_ = core::kNoFile;
  std::optional<core::FileByteStore> pictureStore_;
  std::unique_ptr<draw::PictureMaker> maker_;
  PictureRows pictureRows_{*this};
  Sheet sheet_{*this};
};

}  // namespace bn::reader

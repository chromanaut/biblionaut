#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "books/card_paths.h"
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
#include "trials/viewer_menu.h"
#include "ui/screen.h"

namespace bn::reader {

// Shows the SVG, PNG, JPEG, and GIF files of a folder, one at a time, in place
// of the test pattern. ViewDrawings() (app/viewers.h) sets it up.
// docs/drawing-viewer.md explains the design, the buttons, and the log lines.
// In this class, a drawing is an SVG file, and a picture is any of the others.
//
// The viewer draws on the whole panel, writes two files on the card (kSpoolPath
// and kCachePath), and logs how long each file took.
//
// Call Start() once, and then Tick() often. Tick() works for about kSliceUs and
// does not wait for the panel. Start() allocates about 100 KB for the X4's
// panel, and the first picture about 46 KB more.
//
// Used by one task.
class DrawingViewer final : public ui::Screen {
 public:
  // The folder that the firmware and the desktop application show.
  static constexpr std::string_view kFolder = "/drawings";

  enum class State : std::uint8_t {
    kNotStarted,
    kReady,
    kFailed,  // The panel failed, or Start() could not allocate the memory.
    kAsleep,  // The panel is asleep, after Sleep().
  };

  // The rows of the panel in one band of a drawing.
  static constexpr std::size_t kBandRows = 16;
  // The memory for a picture's rows during decoding
  // (draw::PictureMaker::Memory::rows). The viewer does not show a picture that
  // needs more.
  static constexpr std::size_t kPictureRowBytes = 16384;
  // About how long one Tick() works, in microseconds.
  static constexpr std::uint64_t kSliceUs = 20'000;
  // How much of a drawing's file one read requests. The card is faster with
  // larger reads (docs/drawing-spool.md).
  static constexpr std::size_t kReadBytes = 8192;
  // The memory for a drawing's definitions, such as its gradients
  // (draw::SvgRenderer::KeepDefinitionsIn()).
  static constexpr std::size_t kDefinitionBytes = 24576;
  // The buffer in which the cache gathers rows into whole sectors of the card
  // (draw::PictureCache::GatherIn()).
  static constexpr std::size_t kCacheBufferBytes = 4096;
  // The most short straight lines that the viewer draws in one reading of a
  // drawing's file. After that many, it shows what it has drawn, and logs that it
  // stopped.
  static constexpr std::uint32_t kMostLines = draw::DrawingMaker::kMostLines;
  // The thinnest stroke that the renderer draws: one pixel
  // (draw::SvgRenderer::SetThinnestStroke()).
  static constexpr draw::Fixed kThinnestStroke = 4096;
  // The file on the card in which the viewer records the current drawing
  // (draw/spool.h), and the most chunks in the recording.
  static constexpr std::string_view kSpoolPath = kDrawingSpoolPath;
  static constexpr std::size_t kSpoolChunks = 4096;
  // The file on the card in which the viewer stores the pages that it shows.
  static constexpr std::string_view kCachePath = kDrawingPicturesPath;
  // The most files that the viewer lists, and the longest file name in bytes.
  static constexpr std::size_t kMostDrawings = 256;
  static constexpr std::size_t kLongestName = 255;

  // `folder` is a path on `storage`. The other arguments must outlast the
  // viewer. Start the storage before you call Start().
  DrawingViewer(core::Display& display, core::Clock& clock, core::Storage& storage, core::TraceStream& stream,
                std::string_view folder);
  ~DrawingViewer() override;
  DrawingViewer(const DrawingViewer&) = delete;
  DrawingViewer& operator=(const DrawingViewer&) = delete;

  // Starts the panel and begins to list the folder. Tick() continues the
  // listing. If there is nothing to show, the viewer logs the reason and leaves
  // the panel as it is.
  void Start() noexcept override;
  // Handles a button press or a touch, including one in the refresh menu.
  void OnInput(const core::InputEvent& event) noexcept override;
  void Tick() noexcept override;
  // Abandons the listing of the folder, or the file that the viewer is reading or
  // drawing. Tick() then puts the panel to sleep once any refresh has finished.
  void Sleep() noexcept override;
  bool WorkWaiting() const noexcept override;
  bool Resting() const noexcept override { return state_ == State::kAsleep || state_ == State::kFailed; }

  State CurrentState() const noexcept { return state_; }
  // The number of files in the list, which is 0 until the listing is complete.
  std::size_t Drawings() const noexcept { return phase_ == Phase::kListing ? 0 : names_.size(); }
  // The position of the current file in the list, from 0.
  std::size_t Current() const noexcept { return current_; }
  // How many times the viewer has shown a file.
  std::size_t Shown() const noexcept { return shown_; }
  // Makes the viewer show every file twice without a press, to time them
  // (docs/drawing-viewer.md, The tour). Call before Start().
  void Tour() noexcept { touring_ = true; }

 private:
  enum class Phase : std::uint8_t {
    kIdle,        // Waiting for a press, or for the panel to finish.
    kListing,     // Listing the folder.
    kSizing,      // Reading a drawing's first tag, for its size.
    kRecording,   // Reading a drawing once, and recording it in the spool.
    kDrawing,     // Drawing a band from the file, because the spool failed.
    kReplaying,   // Drawing a band from the spool.
    kPicturing,   // Decoding a picture, and passing its strips to the panel.
    kFromCache,   // Passing strips from the cache to the panel.
    kWriting,     // Passing a finished band, or the rest of a picture, to the panel.
    kRefreshing,  // Waiting for the refresh, the grays, and any strips that the panel requests again.
  };

  // Receives the rows of a picture from the picture maker.
  class PictureRows final : public draw::RowSink {
   public:
    explicit PictureRows(DrawingViewer& viewer) noexcept : viewer_(viewer) {}
    void Row(std::uint32_t y, std::span<const std::uint8_t> gray) noexcept override { viewer_.TakeRow(y, gray); }

   private:
    DrawingViewer& viewer_;
  };

  // Supplies the page to the panel. A strip of a drawing is a band of kBandRows
  // panel rows. A strip of a picture is eight rows of the page, from its top.
  // The panel may request all the strips more than once. In the first pass, the
  // viewer may have just drawn them. In every later pass, they come from the
  // cache.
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

  // The most entries of the folder that one turn reads, including those that
  // the viewer skips.
  static constexpr std::size_t kListEntries = 16;
  void ListSome(std::uint64_t until) noexcept;
  void FinishListing(core::StorageStatus status) noexcept;
  void CloseDirectory() noexcept;

  // Begins to show file `index`.
  void Begin(std::size_t index) noexcept;
  // Begins to draw the bands of a drawing that Place() has placed, and gives the
  // page to the panel. Returns false if it cannot.
  bool StartBands() noexcept;
  // Begins to decode a picture whose size is known, and gives the page to the
  // panel. Returns false if it cannot.
  bool StartPictureRead() noexcept;
  // Makes the picture maker begin the picture, at the size shown.
  bool MakePicture() noexcept;
  // Closes the second handle on a progressive JPEG's file, if it is open.
  void ClosePictureStore() noexcept;

  // Gives the page to the panel. `made` is whether the viewer draws the strips
  // of the first pass, instead of reading them from the cache. If the panel
  // rejects the page, the viewer fails, and this returns false.
  bool ShowSheet(bool made) noexcept;
  // These implement Sheet.
  std::size_t SheetStrips() const noexcept;
  core::PanelRect SheetRect(std::size_t index) const noexcept;
  bool SheetReady(std::size_t index) const noexcept;
  std::span<const std::uint8_t> SheetStrip(std::size_t index) noexcept;
  // Reads strip `index` from the cache. Returns an empty span if it cannot, and
  // records the reason.
  std::span<const std::uint8_t> CacheStrip(std::size_t index) noexcept;
  void RefreshStarted() noexcept;
  // Makes the panel read strip `index`, which the viewer has just drawn, so that
  // the viewer can reuse the memory. Returns false if the panel did not read it.
  bool HandStrip(std::size_t index) noexcept;

  // Sets the drawing's size in the cache's key (key_) and its position on the
  // panel (cacheX_ and cacheY_), from the rectangle of the page that it covers.
  void KeyFor(std::size_t left, std::size_t top, std::size_t width, std::size_t height) noexcept;
  // If the cache has the file, begins to show it from there, and returns true.
  // Otherwise begins to store it, and returns false.
  bool FindInCache() noexcept;
  // Completes the copy in the cache and logs the result, once the refresh has
  // begun.
  void Refreshing(std::uint64_t now) noexcept;
  // Logs the times, once the panel has finished with the page.
  void Finished(std::uint64_t now) noexcept;
  // Draws the file and stores it again, because its copy in the cache is
  // damaged.
  void DrawInstead(draw::PictureCacheStatus read) noexcept;
  // Stores the drawing's part of `rows` panel rows, from `firstRow`, in the
  // cache. `grays` has one byte per pixel, dithered.
  void CacheRows(std::span<const std::uint8_t> grays, std::size_t firstRow, std::size_t rows) noexcept;
  void FinishCaching() noexcept;
  void SayCache() noexcept;
  // Begins to show a picture. Returns false, and logs the reason, if the viewer
  // cannot show it.
  bool BeginPicture(std::size_t index) noexcept;
  // Allocates the memory for pictures, if the viewer does not have it yet.
  bool PictureMemory() noexcept;
  // Returns false, and logs the reason, if the picture maker rejects the file.
  bool ReadPictureHeader() noexcept;
  // Returns the status of the picture's decoder.
  const char* PictureStatusName() const noexcept;
  // Decodes the picture until `until`. Returns true once the picture maker has
  // stopped, at the end of the picture or at an error.
  bool FeedPicture(std::uint64_t until) noexcept;
  // Stores a dithered row of the picture in the cache, and puts it in its strip.
  void TakeRow(std::uint32_t y, std::span<const std::uint8_t> gray) noexcept;
  // Passes the rest of the page to the panel, and the rest of the rows to the
  // cache. Returns false if the panel did not read a strip.
  bool WritePicture() noexcept;

  // Returns the strip of a picture's page that holds the page's row `pageRow`.
  std::size_t StripOf(std::size_t pageRow) const noexcept;
  // Sets `first` and `end` to the page rows in strip `index`, without `end`.
  void PageRowsOf(std::size_t index, std::size_t& first, std::size_t& end) const noexcept;
  // Starts again at the page's first row.
  void ResetStrips() noexcept;
  // Writes a row of the picture into the open strip, which must be the strip of
  // `pageRow`. Pixel x has the level levelAt(x).
  template <typename LevelAt>
  void PutPageRow(std::size_t pageRow, LevelAt levelAt) noexcept;
  // Passes all the strips above `pageRow` to the panel, and then opens the strip
  // of `pageRow`.
  void ReachRow(std::size_t pageRow) noexcept;
  // Begins strip `index`, and makes it white.
  void OpenStrip(std::size_t index) noexcept;
  // Passes the open strip to the panel, if there is one.
  void FlushStrip() noexcept;
  // Passes the rest of the page to the panel. Returns false if the panel did not
  // read one of the page's strips.
  bool FinishStrips() noexcept;
  // Gathers a dithered row of a picture in cacheRows_, and calls
  // FlushCachedRows() when that is full.
  void CachePictureRow(std::span<const std::uint8_t> grays) noexcept;
  void FlushCachedRows() noexcept;
  // On a tour, requests the next file, or logs that the tour is over.
  void TourOn(std::uint64_t now) noexcept;
  void SayPicture() noexcept;
  void SayNotShown(std::string_view why) noexcept;
  // Passes the drawing's file to the renderer until `until`. Returns true once
  // there is no more to draw: at the end of the file, at an error, after
  // kMostLines lines, or, while sizing, once the size is known. Feed() times
  // FeedSome(), which does the work.
  bool Feed(std::uint64_t until) noexcept;
  bool FeedSome(std::uint64_t until) noexcept;
  // Draws a few lines of the renderer's current outline, or fills it. Returns
  // true if there is more to draw.
  bool DrawOutline() noexcept;
  // Does the work of Tick(), which times it.
  void TickSome() noexcept;
  // Begins to read the file and record it in the spool. Returns false, and sets
  // spoolFailure_, if it cannot.
  bool StartRecording() noexcept;
  // Begins to draw the current band from the spool.
  bool StartReplay() noexcept;
  // Draws the band until `until`. Returns true once the band is complete. If it
  // cannot read the spool, it begins to draw the band from the file instead.
  bool Replay(std::uint64_t until) noexcept;
  // Logs the time of each stage, and of the refresh and the gray pass.
  void SayTimes(std::uint64_t refreshUs) noexcept;
  // Begins to read the drawing's file from its start, to draw the current band
  // with `filler`, or only to find the drawing's size if `filler` is null.
  bool StartPass(draw::Filler* filler) noexcept;
  // Fits the drawing to the page, and turns it to the panel's orientation.
  void Place() noexcept;
  // Dithers the current band, stores it in the cache, and passes it to the
  // panel. Returns false if the panel did not read it.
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
  int moves_ = 0;  // The steps forward, minus the steps back, that presses requested during the listing.
  std::vector<std::string> names_;

  State state_ = State::kNotStarted;
  Phase phase_ = Phase::kIdle;
  std::size_t current_ = 0;
  std::size_t shown_ = 0;
  std::size_t wanted_ = 0;                                   // The file that the presses have selected.
  bool redrawWanted_ = false;                                // Whether to show that file even if it is the current one.
  core::RefreshMode redrawMode_ = core::RefreshMode::kHalf;  // The refresh for redrawWanted_.
  bool firstRefresh_ = true;
  core::RefreshMode mode_ = core::RefreshMode::kFull;  // The refresh for the current file.
  bool sleepAsked_ = false;
  bool touring_ = false;
  bool secondLap_ = false;
  std::uint64_t phaseStartedUs_ = 0;
  std::uint64_t drawingStartedUs_ = 0;
  std::uint64_t pressToRefreshUs_ = 0;  // The time from the last press to the start of the refresh.

  // The drawing's file.
  core::FileHandle file_ = core::kNoFile;
  std::uint32_t fileSize_ = 0;
  std::uint32_t offset_ = 0;   // The end of the last read.
  std::size_t chunkAt_ = 0;    // How much of chunk_ the renderer has consumed.
  std::size_t chunkSize_ = 0;  // How much of chunk_ the last read filled.
  bool inOutline_ = false;     // Whether the renderer has more of the current outline to draw.
  bool fileFailed_ = false;    // Whether a read of the file failed. The viewer then reads no more of it.
  bool tooManyLines_ = false;  // Whether the viewer stopped at kMostLines.

  draw::Fixed drawWidth_ = 0;  // The drawing's size on the page.
  draw::Fixed drawHeight_ = 0;
  std::size_t bandTop_ = 0;  // The panel row at which the current band begins.
  std::size_t levels_ = 2;   // The levels to which the viewer dithers: 4 if the panel has 4, and otherwise 2.

  // The memory that Start() allocates.
  std::unique_ptr<draw::SvgRenderer> renderer_;
  std::unique_ptr<draw::SvgRenderer::Steps> outlineSteps_;  // Lets the renderer pause within an outline.
  std::unique_ptr<std::uint8_t[]> gray_;
  std::unique_ptr<std::int16_t[]> cells_;
  std::unique_ptr<std::int16_t[]> errors_;
  // The current strip, in the panel's levels.
  std::unique_ptr<std::uint8_t[]> stripPixels_;
  std::unique_ptr<std::uint8_t[]> definitions_;
  std::unique_ptr<std::uint8_t[]> chunk_;
  draw::Filler filler_;
  draw::Ditherer ditherer_;

  // Stores the spool's chunks in a file on the card, and times the card.
  class CardSpool final : public draw::SpoolStore {
   public:
    CardSpool(core::Storage& storage, core::Clock& clock) noexcept : storage_(storage), clock_(clock) {}
    // Creates an empty file at `path`, and its folder if that is missing.
    [[nodiscard]] bool Open(std::string_view path) noexcept;
    void Close() noexcept;
    // Makes Append() gather the chunks in `buffer`, which must stay valid until
    // the next call, or Close(). The store writes them when the buffer is full,
    // or at Flush(). If `buffer` is empty, Append() writes each chunk directly.
    // Any chunks in the previous buffer are lost, so call Flush() first.
    void Gather(std::span<std::uint8_t> buffer) noexcept;
    [[nodiscard]] bool Flush() noexcept;
    [[nodiscard]] bool Append(std::span<const std::uint8_t> bytes) noexcept override;
    [[nodiscard]] bool ReadAt(std::uint32_t offset, std::span<std::uint8_t> bytes) noexcept override;
    std::uint64_t writingUs = 0;
    std::uint32_t writes = 0;  // The number of writes to the card.
    std::uint64_t readingUs = 0;
    std::uint64_t bytesWritten = 0;
    std::uint64_t bytesRead = 0;

   private:
    core::Storage& storage_;
    core::Clock& clock_;
    // Appends `bytes` to the file.
    [[nodiscard]] bool Write(std::span<const std::uint8_t> bytes) noexcept;
    core::FileHandle file_ = core::kNoFile;
    std::uint32_t size_ = 0;  // The bytes in the file.
    std::span<std::uint8_t> gather_;
    std::size_t gathered_ = 0;  // The bytes in gather_, which come after those in the file.
  };
  // The most bytes that CardSpool gathers for one write.
  static constexpr std::size_t kMostGathered = 8192;
  CardSpool spoolStore_{storage_, clock_};
  std::unique_ptr<draw::SpoolWriter> spool_;
  std::unique_ptr<std::uint8_t[]> chunkBands_;
  bool spooling_ = false;               // Whether the viewer draws the bands from the spool.
  const char* spoolFailure_ = nullptr;  // The reason that the viewer cannot use the spool, or null.
  std::uint64_t replayingUs_ = 0;
  std::uint64_t tickStartedUs_ = 0;     // When the current Tick() began.
  std::uint64_t turnsUs_ = 0;           // The time in Tick() since the viewer began the file.
  std::uint64_t turnsAtRefreshUs_ = 0;  // turnsUs_ at the start of the refresh.

  // Whether the current file is a picture, and the picture's kind, its size on
  // the page, the size of the page, and the picture's position on the page.
  bool picture_ = false;
  core::PictureKind pictureKind_ = core::PictureKind::kPng;
  std::uint32_t shownWidth_ = 0;
  std::uint32_t shownHeight_ = 0;
  std::size_t pageWidth_ = 0;
  std::size_t pageHeight_ = 0;
  std::size_t left_ = 0;
  std::size_t top_ = 0;
  std::size_t passes_ = 0;  // The number of strips that the viewer has supplied for the first refresh.

  // The state of Sheet, for the current page.
  std::size_t madeStrips_ = 0;   // The strips that the viewer has drawn.
  std::size_t takenStrips_ = 0;  // The strips that the panel has read in the current pass.
  std::size_t sheetPasses_ = 0;  // The passes that the panel has begun.
  bool madeFirst_ = true;        // Whether the viewer draws the strips of the first pass.
  bool refreshBegun_ = false;
  const char* sheetNote_ = nullptr;  // The reason that the viewer could not supply a later pass.
  bool cacheFailed_ = false;         // Whether the cache failed in the first pass.
  draw::PictureCacheStatus cacheFailure_ = draw::PictureCacheStatus::kOk;

  // The refresh and the gray pass of the current file.
  bool grayShown_ = false;
  std::uint64_t refreshUs_ = 0;
  std::uint64_t grayPlanesUs_ = 0;
  std::uint64_t grayPassUs_ = 0;
  const char* grayNote_ = nullptr;  // The reason that the panel did not show the grays.

  // The time of each stage, for the current file.
  std::uint64_t readingUs_ = 0;
  std::uint64_t renderingUs_ = 0;
  std::uint64_t scalingUs_ = 0;
  std::uint64_t ditheringUs_ = 0;  // For a picture, includes packingUs_.
  std::uint64_t writingUs_ = 0;    // The panel, reading the strips.
  std::uint64_t waitingUs_ = 0;    // From the turn that finishes a band to WriteBand().
  std::uint64_t bytesRead_ = 0;    // From a drawing's file.
  std::uint64_t packingUs_ = 0;    // Writing a picture's rows into strips.

  // The strips of a picture.
  std::size_t nextRow_ = 0;  // The first page row that ReachRow() has not reached.
  bool stripOpen_ = false;
  std::size_t stripIndex_ = 0;
  core::PanelRect stripRect_;
  bool stripFailed_ = false;    // Whether the panel did not read a strip.
  std::size_t cachedRows_ = 0;  // The rows of a picture in cacheRows_.

  // The cache, and the current file's copy in it.
  draw::PictureCache cache_{storage_};
  std::unique_ptr<std::uint8_t[]> cacheBuffer_;  // See kCacheBufferBytes.
  std::unique_ptr<std::uint8_t[]> cacheRows_;    // Packed rows on their way to or from the cache.
  std::size_t cacheRowsBytes_ = 0;
  draw::PictureKey key_;
  std::size_t cacheX_ = 0;  // A drawing's position on the panel.
  std::size_t cacheY_ = 0;
  bool known_ = false;               // Whether the card returned the file's size and time, which the key needs.
  bool fromCache_ = false;           // Whether the viewer shows the copy.
  bool caching_ = false;             // Whether the viewer is writing the copy.
  bool cacheKept_ = false;           // Whether the copy is complete.
  const char* cacheNote_ = nullptr;  // The reason that there is no copy, or the fault in the previous one.
  std::uint64_t cacheUs_ = 0;        // The time that the cache took.
  std::uint64_t cacheBytes_ = 0;

  // The memory that PictureMemory() allocates. A picture also uses
  // definitions_, chunk_, gray_, and errors_.
  std::unique_ptr<std::uint8_t[]> window_;
  std::unique_ptr<std::uint32_t[]> sums_;  // Only if the sums do not fit in definitions_.
  std::unique_ptr<std::uint8_t[]> scaledRow_;
  std::unique_ptr<core::BlockFile> pictureFile_;
  // A second handle on the file of a progressive JPEG, through which the
  // picture maker reads every scan that holds Y.
  core::FileHandle pictureStoreFile_ = core::kNoFile;
  std::optional<core::FileByteStore> pictureStore_;
  std::unique_ptr<draw::PictureMaker> maker_;
  PictureRows pictureRows_{*this};
  Sheet sheet_{*this};
};

}  // namespace bn::reader

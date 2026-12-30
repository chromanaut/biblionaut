#include "reader/drawing_viewer.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <new>
#include <span>
#include <string>
#include <string_view>
#include <utility>

#include "core/display.h"
#include "core/log_line.h"
#include "core/metrics.h"
#include "core/text.h"
#include "core/trace.h"
#include "draw/fixed.h"
#include "reader/gray_rows.h"
#include "reader/trace_ids.h"

namespace bn::reader {

namespace {

// Drawings shown in full, and the time the last one took, from the press (or
// the start) to the start of its refresh.
core::Counter drawingsShown{"drawings_shown"};
core::Gauge drawingMs{"drawing_ms"};

// Whether a file named `name` has this ending, in any case.
bool EndsWith(std::string_view name, std::string_view ending) noexcept {
  // A name that is only the ending names no file.
  return name.size() > ending.size() && core::EndsWithButForCase(name, ending);
}

bool IsDrawing(std::string_view name) noexcept { return EndsWith(name, ".svg"); }
bool IsJpeg(std::string_view name) noexcept { return EndsWith(name, ".jpg") || EndsWith(name, ".jpeg"); }
bool IsGif(std::string_view name) noexcept { return EndsWith(name, ".gif"); }
bool IsPicture(std::string_view name) noexcept { return EndsWith(name, ".png") || IsJpeg(name) || IsGif(name); }

// The kind of picture a file is by its name, if it is one.
core::PictureKind PictureKindOf(std::string_view name) noexcept {
  if (IsJpeg(name)) {
    return core::PictureKind::kJpeg;
  }
  return IsGif(name) ? core::PictureKind::kGif : core::PictureKind::kPng;
}

// The buffer a picture's file is read through: a part of the memory a
// drawing's file is read into.
constexpr std::size_t kFileBufferBytes = 4096;

// Where pixel (x, y) of a page `pageWidth` by `pageHeight`, in the orientation
// in which the device is read, lies on the panel: the same rotation back as
// Unturned().
struct PanelPixel {
  std::size_t x;
  std::size_t y;
};

PanelPixel OnPanel(core::PanelTurn turn, std::size_t pageWidth, std::size_t pageHeight, std::size_t x,
                   std::size_t y) noexcept {
  switch (turn) {
    case core::PanelTurn::kNone:
      break;
    case core::PanelTurn::kClockwise:
      return {.x = y, .y = pageWidth - 1 - x};
    case core::PanelTurn::kHalf:
      return {.x = pageWidth - 1 - x, .y = pageHeight - 1 - y};
    case core::PanelTurn::kAnticlockwise:
      return {.x = pageHeight - 1 - y, .y = x};
  }
  return {.x = x, .y = y};
}

// The level of pixel `x` of a kept row of `bits` bits a pixel.
unsigned KeptLevel(std::span<const std::uint8_t> kept, std::size_t x, unsigned bits) noexcept {
  const std::size_t bit = x * bits;
  return (static_cast<unsigned>(kept[bit / 8]) >> (8U - bits - (bit % 8))) & ((1U << bits) - 1U);
}

// Sets the pixel at (x, y) of the panel, which lies in `strip`, a strip at
// `rect` whose rows are `rowBytes` each, to `level`, of `bits` bits.
void SetLevel(std::span<std::uint8_t> strip, const core::PanelRect& rect, std::size_t rowBytes, unsigned bits,
              std::size_t x, std::size_t y, unsigned level) noexcept {
  const std::size_t bit = (x - rect.firstColumn) * bits;
  const std::size_t at = ((y - rect.firstRow) * rowBytes) + (bit / 8);
  const unsigned shift = 8U - bits - static_cast<unsigned>(bit % 8);
  const unsigned mask = ((1U << bits) - 1U) << shift;
  strip[at] = static_cast<std::uint8_t>((strip[at] & ~mask) | (level << shift));
}

// From a page drawn in the orientation in which the device is read, `page`
// across and down, to the panel's rows: the rotation back.
draw::Matrix Unturned(core::PanelTurn turn, draw::Fixed pageWidth, draw::Fixed pageHeight) noexcept {
  constexpr draw::Coefficient kOne = draw::kCoefficientOne;
  switch (turn) {
    case core::PanelTurn::kNone:
      break;
    case core::PanelTurn::kClockwise:
      // The panel's picture is turned clockwise to be read: its left edge
      // is the page's top.
      return {.a = 0, .b = -kOne, .c = kOne, .d = 0, .e = 0, .f = pageWidth};
    case core::PanelTurn::kHalf:
      return {.a = -kOne, .b = 0, .c = 0, .d = -kOne, .e = pageWidth, .f = pageHeight};
    case core::PanelTurn::kAnticlockwise:
      return {.a = 0, .b = kOne, .c = -kOne, .d = 0, .e = pageHeight, .f = 0};
  }
  return {};
}

}  // namespace

DrawingViewer::DrawingViewer(core::Display& display, core::Clock& clock, core::Storage& storage,
                             core::TraceStream& stream, std::string_view folder)
    : display_(display), clock_(clock), storage_(storage), stream_(stream), folder_(folder) {}

DrawingViewer::~DrawingViewer() {
  CloseDirectory();
  CloseFile();
}

void DrawingViewer::Start() noexcept {
  if (state_ != State::kNotStarted) {
    return;
  }
  if (!display_.Start()) {
    Fail();
    return;
  }
  // The memory for drawing, for a panel of this width.
  const core::DisplaySize size = display_.Size();
  const std::size_t width = size.width;
  // A picture's rows run across the page, which is the panel's height
  // across when the panel is turned a quarter: the ditherer's memory is for
  // the longer side.
  const std::size_t widest = std::max<std::size_t>(size.width, size.height);
  // As many levels as the panel shows, if it is two or four.
  levels_ = display_.Levels() == 4 ? 4 : 2;
  const auto levels = static_cast<std::uint32_t>(levels_);
  // A strip: a band of the panel's rows, or eight of its columns.
  const std::size_t stripBytes = std::max(kBandRows * core::PixelRowBytes(size.width, levels),
                                          std::size_t{size.height} * core::PixelRowBytes(8, levels));
  renderer_.reset(new (std::nothrow) draw::SvgRenderer());
  outlineSteps_.reset(new (std::nothrow) draw::SvgRenderer::Steps());
  gray_.reset(new (std::nothrow) std::uint8_t[widest * kBandRows]);
  cells_.reset(new (std::nothrow) std::int16_t[draw::Filler::CellsFor(width, kBandRows)]);
  errors_.reset(new (std::nothrow) std::int16_t[draw::Ditherer::ErrorsFor(widest)]);
  stripPixels_.reset(new (std::nothrow) std::uint8_t[stripBytes]);
  definitions_.reset(new (std::nothrow) std::uint8_t[kDefinitionBytes]);
  chunk_.reset(new (std::nothrow) std::uint8_t[kReadBytes]);
  // A band of a drawing as it lies on the panel, or of a picture's rows
  // across the page, in those levels.
  cacheRowsBytes_ = (((widest * draw::PictureCache::BitsFor(static_cast<std::uint32_t>(levels_))) + 7) / 8) * kBandRows;
  cacheRows_.reset(new (std::nothrow) std::uint8_t[cacheRowsBytes_]);
  cacheBuffer_.reset(new (std::nothrow) std::uint8_t[kCacheBufferBytes]);
  if (!renderer_ || !outlineSteps_ || !gray_ || !cells_ || !errors_ || !stripPixels_ || !definitions_ || !chunk_ ||
      !cacheRows_ || !cacheBuffer_) {
    stream_.SendText("drawings: the viewer cannot allocate the memory to draw them");
    Fail();
    return;
  }
  cache_.GatherIn({cacheBuffer_.get(), kCacheBufferBytes});
  // The drawings are nobody's but the card's.
  cache_.Use(kCachePath, kMostDrawings, 0);
  renderer_->KeepDefinitionsIn({definitions_.get(), kDefinitionBytes});
  renderer_->SetThinnestStroke(kThinnestStroke);
  spool_.reset(new (std::nothrow) draw::SpoolWriter());
  chunkBands_.reset(new (std::nothrow) std::uint8_t[kSpoolChunks]);
  state_ = State::kReady;

  const std::uint64_t until = clock_.NowUs() + kSliceUs;
  const std::expected<core::DirectoryHandle, core::StorageStatus> opened = storage_.OpenDirectory(folder_);
  directory_ = opened.value_or(core::kNoDirectory);
  if (!opened) {
    // A card with no drawings folder has nothing to show.
    FinishListing(opened.error() == core::StorageStatus::kNotFound ? core::StorageStatus::kOk : opened.error());
    return;
  }
  phase_ = Phase::kListing;
  if (clock_.NowUs() < until) {
    ListSome(until);
  }
}

void DrawingViewer::ListSome(std::uint64_t until) noexcept {
  std::array<char, kLongestName + 1> name{};
  for (std::size_t entry = 0; entry < kListEntries; ++entry) {
    std::size_t length = 0;
    core::FileInfo info;
    const core::StorageStatus status = storage_.NextInDirectory(directory_, name, length, info);
    if (status != core::StorageStatus::kOk || length == 0) {
      FinishListing(status);
      return;
    }
    const std::string_view found(name.data(), std::min(length, name.size()));
    if (!info.isDirectory && !found.starts_with('.') && (IsDrawing(found) || IsPicture(found))) {
      names_.emplace_back(found);
      if (names_.size() == kMostDrawings) {
        FinishListing(core::StorageStatus::kOk);
        return;
      }
    }
    if (clock_.NowUs() >= until) {
      return;
    }
  }
}

void DrawingViewer::CloseDirectory() noexcept {
  if (directory_ != core::kNoDirectory) {
    storage_.CloseDirectory(directory_);
    directory_ = core::kNoDirectory;
  }
}

void DrawingViewer::FinishListing(core::StorageStatus status) noexcept {
  CloseDirectory();
  phase_ = Phase::kIdle;
  if (status != core::StorageStatus::kOk) {
    names_.clear();
    core::LogLine line;
    line.Text("drawings: cannot list ").Text(folder_).Text(" (").Text(core::StorageStatusName(status)).Text(")");
    stream_.SendText(line.View());
    return;
  }
  if (names_.empty()) {
    core::LogLine line;
    line.Text("drawings: ").Text(folder_).Text(" holds no drawing or picture");
    stream_.SendText(line.View());
    return;
  }
  std::sort(names_.begin(), names_.end());
  // Apply presses to the sorted list, wrapping in either direction.
  const int count = static_cast<int>(names_.size());
  const int first = (moves_ % count + count) % count;
  drawingStartedUs_ = clock_.NowUs();
  tickStartedUs_ = drawingStartedUs_;  // Exclude the listing from the first drawing's time.
  Begin(static_cast<std::size_t>(first));
}

void DrawingViewer::OnInput(const core::InputEvent& event) noexcept {
  if (state_ != State::kReady || sleepAsked_) {
    return;
  }
  const std::size_t count = Drawings();
  if (count == 0 && phase_ != Phase::kListing) {
    return;
  }
  const auto input = menu_.Take(event);
  if (!input.button && !input.restore) {
    return;
  }
  // Back in the title bar restores the picture with a half refresh.
  const core::Button button = input.button.value_or(core::Button::kConfirm);
  if (input.restore) {
    redrawWanted_ = true;
    redrawMode_ = core::RefreshMode::kHalf;
  }
  switch (button) {
    case core::Button::kDown:
    case core::Button::kRight:
      if (count == 0) {
        ++moves_;
        return;
      }
      wanted_ = (wanted_ + 1) % count;
      break;
    case core::Button::kUp:
    case core::Button::kLeft:
      if (count == 0) {
        --moves_;
        return;
      }
      wanted_ = (wanted_ + count - 1) % count;
      break;
    case core::Button::kConfirm:
    case core::Button::kBack:
      if (count == 0) {
        return;  // No drawing to redraw yet.
      }
      redrawWanted_ = true;
      redrawMode_ = button == core::Button::kBack ? core::RefreshMode::kFull : core::RefreshMode::kHalf;
      break;
    default:
      return;
  }
  drawingStartedUs_ = event.timeUs;
  // Abandon a drawing being drawn that is no longer wanted; TickSome() abandons
  // one that the panel is showing when its next turn begins.
  if ((phase_ == Phase::kSizing || phase_ == Phase::kRecording || phase_ == Phase::kDrawing ||
       phase_ == Phase::kReplaying || phase_ == Phase::kPicturing || phase_ == Phase::kWriting ||
       phase_ == Phase::kFromCache) &&
      wanted_ != current_) {
    CloseFile();
    static_cast<void>(display_.Abandon());
    phase_ = Phase::kIdle;
  }
}

bool DrawingViewer::WorkWaiting() const noexcept {
  if (state_ != State::kReady) {
    return false;
  }
  switch (phase_) {
    case Phase::kListing:
    case Phase::kSizing:
    case Phase::kRecording:
    case Phase::kDrawing:
    case Phase::kReplaying:
    case Phase::kPicturing:
    case Phase::kWriting:
      return true;
    case Phase::kFromCache:
    case Phase::kRefreshing:
      return display_.WorkWaiting();
    case Phase::kIdle:
      return !sleepAsked_ && !names_.empty() && (wanted_ != current_ || redrawWanted_ || menu_.Requested()) &&
             !display_.Busy();
  }
  return false;
}

void DrawingViewer::Sleep() noexcept {
  sleepAsked_ = true;
  if (phase_ == Phase::kListing) {
    CloseDirectory();
    names_.clear();
    phase_ = Phase::kIdle;
    return;
  }
  if (phase_ == Phase::kSizing || phase_ == Phase::kRecording || phase_ == Phase::kDrawing ||
      phase_ == Phase::kReplaying || phase_ == Phase::kPicturing || phase_ == Phase::kWriting ||
      phase_ == Phase::kFromCache) {
    CloseFile();
    static_cast<void>(display_.Abandon());
    phase_ = Phase::kIdle;  // Sleep() switches the voltages off.
  }
}

void DrawingViewer::Tick() noexcept {
  tickStartedUs_ = clock_.NowUs();
  TickSome();
  turnsUs_ += clock_.NowUs() - tickStartedUs_;
}

void DrawingViewer::TickSome() noexcept {
  if (state_ != State::kReady) {
    return;
  }
  const std::uint64_t now = clock_.NowUs();
  switch (phase_) {
    case Phase::kListing:
      ListSome(now + kSliceUs);
      return;
    case Phase::kIdle:
      if (display_.Busy()) {
        // Finishing what the viewer abandoned.
        display_.Tick(now + kSliceUs);
        if (display_.Failed()) {
          Fail();
        }
        return;
      }
      if (sleepAsked_) {
        // The voltages, if they are on, go off first.
        if (display_.Sleep()) {
          state_ = State::kAsleep;
        } else if (display_.Failed()) {
          Fail();
        }
        return;
      }
      if (!names_.empty() && (wanted_ != current_ || redrawWanted_)) {
        Begin(wanted_);
      } else if (!names_.empty() && menu_.Requested() && !menu_.Show(display_)) {
        Fail();
      }
      return;

    case Phase::kSizing:
      if (!Feed(now + kSliceUs)) {
        return;
      }
      if (!renderer_->Size().known && renderer_->Status() == draw::SvgStatus::kOk) {
        // The viewer read all of the file that it could and found no tag, so
        // there is nothing to read again.
        fileSize_ = 0;
      }
      Place();
      if (FindInCache()) {
        return;
      }
      if (!StartBands()) {
        Fail();
      }
      return;

    case Phase::kRecording: {
      if (!Feed(now + kSliceUs)) {
        return;
      }
      static_cast<void>(renderer_->Finish());
      draw::SpoolStatus kept = spool_->Finish();
      // The store writes what it has gathered to the card before the bands need
      // the band of grays.
      if (kept == draw::SpoolStatus::kOk && !spoolStore_.Flush()) {
        kept = draw::SpoolStatus::kStoreFailed;
      }
      spoolStore_.Gather({});
      spooling_ = kept == draw::SpoolStatus::kOk;
      if (spooling_) {
        phase_ = Phase::kReplaying;
        if (!StartReplay()) {
          Fail();
        }
        return;
      }
      // The spool did not record it whole: draw each band from the file.
      spoolFailure_ = draw::SpoolStatusName(kept);
      spoolStore_.Close();
      phase_ = Phase::kDrawing;
      if (!StartPass(&filler_)) {
        Fail();
      }
      return;
    }

    case Phase::kReplaying:
      if (!Replay(now + kSliceUs)) {
        return;
      }
      phase_ = Phase::kWriting;
      phaseStartedUs_ = now;
      return;

    case Phase::kDrawing:
      if (!Feed(now + kSliceUs)) {
        return;
      }
      static_cast<void>(renderer_->Finish());
      phase_ = Phase::kWriting;
      phaseStartedUs_ = now;
      [[fallthrough]];

    case Phase::kWriting: {
      if (picture_) {
        if (!WritePicture() || !refreshBegun_) {
          Fail();
          return;
        }
        Refreshing(now);
        return;
      }
      waitingUs_ += now - phaseStartedUs_;
      if (!WriteBand()) {
        Fail();
        return;
      }
      bandTop_ += kBandRows;
      if (bandTop_ < display_.Size().height) {
        phase_ = spooling_ ? Phase::kReplaying : Phase::kDrawing;
        if (!(spooling_ ? StartReplay() : StartPass(&filler_))) {
          Fail();
        }
        return;
      }
      // The panel has taken the whole drawing, and begun its refresh.
      if (!refreshBegun_) {
        Fail();
        return;
      }
      Refreshing(now);
      return;
    }

    case Phase::kPicturing:
      // The viewer passes its strips to the panel as its rows come.
      if (!FeedPicture(now + kSliceUs)) {
        return;
      }
      phase_ = Phase::kWriting;
      phaseStartedUs_ = now;
      return;

    case Phase::kFromCache: {
      // The panel receives the strips, which the viewer reads from the cache as
      // the panel requests them.
      const std::uint64_t cacheBefore = cacheUs_;
      display_.Tick(now + kSliceUs);
      writingUs_ += (clock_.NowUs() - now) - (cacheUs_ - cacheBefore);
      if (display_.Failed()) {
        Fail();
        return;
      }
      if (cacheFailed_) {
        // The cached copy is damaged: the panel gave it up, so draw it.
        DrawInstead(cacheFailure_);
        return;
      }
      if (refreshBegun_) {
        Refreshing(now);
      }
      return;
    }

    case Phase::kRefreshing:
      if ((wanted_ != current_ || sleepAsked_) && display_.Holding()) {
        // Another request waits: do not wait for this one's grays.
        static_cast<void>(display_.Abandon());
      }
      display_.Tick(now + kSliceUs);
      if (display_.Failed()) {
        Fail();
        return;
      }
      if (!display_.Holding() && !display_.Busy()) {
        Finished(now);
      }
      return;
  }
}

void DrawingViewer::Finished(std::uint64_t now) noexcept {
  cache_.Close();  // The grays came from it. The viewer waits with no file open.
  const core::ShowReport& report = display_.LastShow();
  refreshUs_ = report.refreshUs;
  grayShown_ = report.grays;
  grayPlanesUs_ = report.grayWriteUs;
  grayPassUs_ = report.grayPassUs;
  if (!report.grays && report.graysLeftOut) {
    grayNote_ = sheetNote_ != nullptr ? sheetNote_ : "something else was requested";
  }
  ++shown_;
  drawingsShown.Add();
  SayTimes(refreshUs_);
  phase_ = Phase::kIdle;
  TourOn(now);
  phaseStartedUs_ = now;
}

void DrawingViewer::TourOn(std::uint64_t now) noexcept {
  if (!touring_) {
    return;
  }
  if (current_ + 1 < names_.size()) {
    wanted_ = current_ + 1;
    drawingStartedUs_ = now;
    return;
  }
  if (!secondLap_) {
    secondLap_ = true;
    wanted_ = 0;
    if (wanted_ == current_) {
      redrawWanted_ = true;
      redrawMode_ = core::RefreshMode::kHalf;
    }
    drawingStartedUs_ = now;
    return;
  }
  core::LogLine line;
  line.Text("drawings: the tour is over, ").Count(shown_, " shown", " shown");
  stream_.SendText(line.View());
  touring_ = false;
}

void DrawingViewer::RefreshStarted() noexcept {
  refreshBegun_ = true;
  const std::uint64_t now = clock_.NowUs();
  pressToRefreshUs_ = now - drawingStartedUs_;
  turnsAtRefreshUs_ = turnsUs_ + (now - tickStartedUs_);
  BN_TRACE_TOP_SPAN_SINCE(kSpanDrawing, static_cast<std::uint32_t>(drawingStartedUs_),
                          static_cast<std::uint32_t>(current_ + 1));
  drawingMs.Set(static_cast<std::uint32_t>(std::min<std::uint64_t>((now - drawingStartedUs_) / 1000, UINT32_MAX)));
}

void DrawingViewer::Refreshing(std::uint64_t now) noexcept {
  FinishCaching();
  CloseFile();
  if (picture_) {
    SayPicture();
  } else {
    Say();
  }
  SayCache();
  firstRefresh_ = false;
  phase_ = Phase::kRefreshing;
  phaseStartedUs_ = now;
}

// ---- What the panel is given ----

bool DrawingViewer::ShowSheet(bool made) noexcept {
  madeFirst_ = made;
  madeStrips_ = 0;
  takenStrips_ = 0;
  sheetPasses_ = 0;
  refreshBegun_ = false;
  sheetNote_ = nullptr;
  cacheFailed_ = false;
  // The voltages go off as soon as it is shown.
  if (!display_.Show(sheet_, mode_, 0)) {
    Fail();
    return false;
  }
  return true;
}

std::size_t DrawingViewer::SheetStrips() const noexcept {
  const core::DisplaySize size = display_.Size();
  if (!picture_) {
    return (std::size_t{size.height} + kBandRows - 1) / kBandRows;
  }
  return core::IsQuarterTurn(display_.ReadingTurn()) ? (std::size_t{size.width} + 7) / 8
                                                     : (std::size_t{size.height} + 7) / 8;
}

core::PanelRect DrawingViewer::SheetRect(std::size_t index) const noexcept {
  const core::DisplaySize size = display_.Size();
  if (!picture_) {
    const std::size_t first = index * kBandRows;
    return {.firstRow = static_cast<std::uint16_t>(first),
            .rows = static_cast<std::uint16_t>(std::min<std::size_t>(kBandRows, size.height - first)),
            .firstColumn = 0,
            .columns = size.width};
  }
  // From the page's top, which on a panel turned half way round or
  // anticlockwise is the panel's last row or column.
  const core::PanelTurn turn = display_.ReadingTurn();
  const bool fromEnd = turn == core::PanelTurn::kHalf || turn == core::PanelTurn::kAnticlockwise;
  const std::size_t first = (fromEnd ? SheetStrips() - 1 - index : index) * 8;
  if (core::IsQuarterTurn(turn)) {
    return {.firstRow = 0,
            .rows = size.height,
            .firstColumn = static_cast<std::uint16_t>(first),
            .columns = static_cast<std::uint16_t>(std::min<std::size_t>(8, size.width - first))};
  }
  return {.firstRow = static_cast<std::uint16_t>(first),
          .rows = static_cast<std::uint16_t>(std::min<std::size_t>(8, size.height - first)),
          .firstColumn = 0,
          .columns = size.width};
}

bool DrawingViewer::SheetReady(std::size_t index) const noexcept {
  // A strip that the viewer makes is ready once it is made; the viewer reads a
  // strip from the cache when the panel requests it.
  return !madeFirst_ || sheetPasses_ > 1 || index < madeStrips_;
}

std::span<const std::uint8_t> DrawingViewer::SheetStrip(std::size_t index) noexcept {
  if (index == 0) {
    ++sheetPasses_;
  }
  takenStrips_ = index + 1;
  if (sheetPasses_ == 1 && madeFirst_) {
    const core::PanelRect rect = SheetRect(index);
    return {stripPixels_.get(),
            std::size_t{rect.rows} * core::PixelRowBytes(rect.columns, static_cast<std::uint32_t>(levels_))};
  }
  return CacheStrip(index);
}

std::span<const std::uint8_t> DrawingViewer::CacheStrip(std::size_t index) noexcept {
  const bool first = sheetPasses_ == 1;
  if (index == 0 && !first) {
    // Read it from its start once more: for its grays, or to write it again.
    if (!fromCache_ && !cacheKept_) {
      sheetNote_ = "it was not stored in the cache";
      return {};
    }
    if (cache_.BeginRead(key_) != draw::PictureCacheStatus::kOk) {
      sheetNote_ = "the viewer could not read it back from the cache";
      return {};
    }
  }
  const auto levels = static_cast<std::uint32_t>(levels_);
  const unsigned bits = core::BitsPerPixel(levels);
  const unsigned top = levels - 1U;
  stripRect_ = SheetRect(index);
  const std::size_t rowBytes = core::PixelRowBytes(stripRect_.columns, levels);
  const std::span<std::uint8_t> strip(stripPixels_.get(), std::size_t{stripRect_.rows} * rowBytes);
  std::fill(strip.begin(), strip.end(), KeptWhite(bits, top));
  // The rows of the cached copy that fall in the strip: rows of the panel for a
  // drawing, of the page for a picture.
  std::size_t from = 0;
  std::size_t to = 0;
  if (picture_) {
    PageRowsOf(index, from, to);
    from = std::max(from, top_);
    to = std::min<std::size_t>(to, top_ + key_.height);
  } else {
    from = std::max<std::size_t>(stripRect_.firstRow, cacheY_);
    to = std::min<std::size_t>(std::size_t{stripRect_.firstRow} + stripRect_.rows, cacheY_ + key_.height);
  }
  if (from < to) {
    const std::size_t keptBytes = draw::PictureCache::RowBytesFor(key_);
    const std::span<std::uint8_t> kept(cacheRows_.get(), (to - from) * keptBytes);
    const std::uint64_t reading = clock_.NowUs();
    const draw::PictureCacheStatus read = cache_.ReadRows(kept);
    if (first) {
      cacheUs_ += clock_.NowUs() - reading;
    }
    if (read != draw::PictureCacheStatus::kOk) {
      if (first) {
        cacheFailed_ = true;
        cacheFailure_ = read;
      } else {
        sheetNote_ = "the viewer could not read it back from the cache";
      }
      return {};
    }
    if (first) {
      cacheBytes_ += kept.size();
    }
    // The pixels a cached byte holds, and such a byte of white pixels, which
    // the loop skips whole.
    const std::size_t each = 8 / bits;
    const std::uint8_t white = KeptWhite(bits, top);
    for (std::size_t row = from; row < to; ++row) {
      const std::span<const std::uint8_t> one = kept.subspan((row - from) * keptBytes, keptBytes);
      if (picture_) {
        PutPageRow(row, [one, bits](std::size_t x) { return KeptLevel(one, x, bits); });
        continue;
      }
      for (std::size_t at = 0; at < one.size(); ++at) {
        if (one[at] == white) {
          continue;
        }
        const std::size_t end = std::min<std::size_t>((at + 1) * each, key_.width);
        for (std::size_t x = at * each; x < end; ++x) {
          const unsigned level = KeptLevel(one, x, bits);
          if (level != top) {
            SetLevel(strip, stripRect_, rowBytes, bits, cacheX_ + x, row, level);
          }
        }
      }
    }
  }
  if (first) {
    ++passes_;
  }
  return strip;
}

bool DrawingViewer::HandStrip(std::size_t index) noexcept {
  madeStrips_ = index + 1;
  const std::uint64_t started = clock_.NowUs();
  // A step of the panel's: it accepts the strip, and after the last begins
  // the refresh.
  display_.Tick(started);
  writingUs_ += clock_.NowUs() - started;
  return takenStrips_ > index && !display_.Failed();
}

void DrawingViewer::Begin(std::size_t index) noexcept {
  CloseFile();
  current_ = index;
  wanted_ = index;
  picture_ = IsPicture(names_[index]);
  pictureKind_ = PictureKindOf(names_[index]);
  // The key the cache would store it under, so far: its file.
  {
    const std::string path = folder_ + "/" + names_[index];
    const std::expected<core::FileInfo, core::StorageStatus> found = storage_.Stat(path);
    known_ = found.has_value();
    const core::FileInfo info = found.value_or(core::FileInfo{});
    const std::uint64_t source = draw::PictureKey::PathHash(path);
    key_ = {.source = source,
            .sourceSize = info.size,
            .sourceModified = info.modified,
            .width = 0,
            .height = 0,
            .levels = static_cast<std::uint16_t>(levels_),
            .turn = std::to_underlying(display_.ReadingTurn()),
            .list = static_cast<std::uint16_t>(source)};
    fromCache_ = false;
    caching_ = false;
    cacheKept_ = false;
    cacheNote_ = nullptr;
    cacheUs_ = 0;
    cacheBytes_ = 0;
  }
  grayShown_ = false;
  grayNote_ = nullptr;
  refreshUs_ = 0;
  grayPlanesUs_ = 0;
  grayPassUs_ = 0;
  mode_ = firstRefresh_ ? core::RefreshMode::kFull : redrawWanted_ ? redrawMode_ : core::RefreshMode::kHalf;
  redrawWanted_ = false;
  if (picture_) {
    if (!BeginPicture(index)) {
      CloseFile();
      phase_ = Phase::kIdle;
      TourOn(clock_.NowUs());
    }
    return;
  }
  const std::string path = folder_ + "/" + names_[index];
  std::expected<std::uint32_t, core::StorageStatus> size = std::unexpected(core::StorageStatus::kFailed);
  file_ = storage_.Open(path, core::OpenMode::kRead).value_or(core::kNoFile);
  if (file_ != core::kNoFile) {
    size = storage_.Size(file_);
  }
  if (!size) {
    core::LogLine line;
    line.Text("drawing ").Number(index + 1).Text(": the viewer cannot read ").Text(names_[index]);
    stream_.SendText(line.View());
    CloseFile();
    phase_ = Phase::kIdle;
    TourOn(clock_.NowUs());
    return;
  }
  fileSize_ = *size;
  fileFailed_ = false;
  tooManyLines_ = false;
  readingUs_ = 0;
  renderingUs_ = 0;
  ditheringUs_ = 0;
  writingUs_ = 0;
  waitingUs_ = 0;
  bytesRead_ = 0;
  passes_ = 0;
  spooling_ = false;
  spoolFailure_ = nullptr;
  replayingUs_ = 0;
  turnsUs_ = 0;
  spoolStore_.writingUs = 0;
  spoolStore_.writes = 0;
  spoolStore_.readingUs = 0;
  spoolStore_.bytesWritten = 0;
  spoolStore_.bytesRead = 0;
  phase_ = Phase::kSizing;
  phaseStartedUs_ = clock_.NowUs();
  // The size first: with nothing to draw into, the renderer reads only as far
  // as the drawing's first tag before FeedSome() stops it.
  static_cast<void>(StartPass(nullptr));
}

bool DrawingViewer::StartBands() noexcept {
  bandTop_ = 0;
  if (!ditherer_.Begin(display_.Size().width, static_cast<std::uint32_t>(levels_),
                       {errors_.get(), draw::Ditherer::ErrorsFor(display_.Size().width)}) ||
      !ShowSheet(true)) {
    return false;
  }
  if (StartRecording()) {
    phase_ = Phase::kRecording;
    return true;
  }
  phase_ = Phase::kDrawing;
  return StartPass(&filler_);
}

bool DrawingViewer::StartPass(draw::Filler* filler) noexcept {
  offset_ = 0;
  chunkAt_ = 0;
  chunkSize_ = 0;
  inOutline_ = false;
  if (filler == nullptr) {
    renderer_->Begin(nullptr, draw::kFixedOne, draw::kFixedOne);
    return true;
  }
  const core::DisplaySize size = display_.Size();
  const std::size_t width = size.width;
  const std::size_t rows = std::min<std::size_t>(kBandRows, size.height - bandTop_);
  const std::span<std::uint8_t> band(gray_.get(), width * rows);
  std::fill(band.begin(), band.end(), std::uint8_t{255});
  if (!filler->Begin(band, width, static_cast<std::int32_t>(bandTop_),
                     {cells_.get(), draw::Filler::CellsFor(width, kBandRows)})) {
    return false;
  }
  renderer_->Begin(filler, drawWidth_, drawHeight_, draw::SvgRenderer::kDefaultTolerance, outlineSteps_.get());
  return true;
}

bool DrawingViewer::Feed(std::uint64_t until) noexcept {
  const std::uint64_t started = clock_.NowUs();
  const std::uint64_t readBefore = readingUs_;
  const std::uint64_t spooledBefore = spoolStore_.writingUs;
  const bool over = FeedSome(until);
  renderingUs_ += (clock_.NowUs() - started) - (readingUs_ - readBefore) - (spoolStore_.writingUs - spooledBefore);
  return over;
}

bool DrawingViewer::FeedSome(std::uint64_t until) noexcept {
  const bool sizing = phase_ == Phase::kSizing;
  for (bool called = false;; called = true) {
    if (renderer_->Report().lines >= kMostLines) {
      tooManyLines_ = true;
      return true;
    }
    if (called && clock_.NowUs() >= until) {
      return false;
    }
    if (inOutline_) {
      inOutline_ = DrawOutline();
      continue;
    }
    if (renderer_->Status() != draw::SvgStatus::kOk) {
      return true;  // The renderer draws nothing after an error.
    }
    if (sizing && renderer_->Size().known) {
      return true;
    }
    // The renderer can still have work to do from the last bytes it consumed,
    // even at the file's end.
    if (chunkAt_ == chunkSize_ && !renderer_->Pending()) {
      if (fileFailed_ || offset_ >= fileSize_) {
        return true;
      }
      const std::uint64_t reading = clock_.NowUs();
      const std::size_t read = storage_.ReadAt(file_, offset_, {chunk_.get(), kReadBytes}).value_or(0);
      readingUs_ += clock_.NowUs() - reading;
      if (read == 0) {
        fileFailed_ = true;
        return true;
      }
      bytesRead_ += read;
      offset_ += static_cast<std::uint32_t>(read);
      chunkAt_ = 0;
      chunkSize_ = read;
    }
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): the bytes read, as the characters they are.
    const std::string_view bytes(reinterpret_cast<const char*>(chunk_.get()) + chunkAt_, chunkSize_ - chunkAt_);
    chunkAt_ += renderer_->Step(bytes);
    inOutline_ = DrawOutline();
  }
}

bool DrawingViewer::DrawOutline() noexcept {
  // A call halves a curve, draws a line or a dash, or fills the outline. Most
  // outlines are over in fewer calls than this, and reading the clock after
  // each call would cost as much as some of the calls do.
  constexpr std::uint32_t kCalls = 32;
  constexpr std::uint32_t kLines = 32;
  const std::uint32_t before = renderer_->Report().lines;
  bool more = true;
  for (std::uint32_t i = 0; i < kCalls && more && renderer_->Report().lines - before < kLines; ++i) {
    more = renderer_->Continue();
  }
  return more;
}

bool DrawingViewer::StartRecording() noexcept {
  if (!spool_ || !chunkBands_) {
    spoolFailure_ = "the viewer could not allocate the recorder";
    return false;
  }
  if (!spoolStore_.Open(kSpoolPath)) {
    spoolFailure_ = "the viewer cannot create the spool file on the card";
    return false;
  }
  // The filler does not need its cells until the viewer has read the file:
  // meanwhile they hold each band's chunk in progress.
  const core::DisplaySize size = display_.Size();
  const std::size_t cells = draw::Filler::CellsFor(size.width, kBandRows);
  // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): the cells' memory, as bytes.
  const std::span<std::uint8_t> buffers(reinterpret_cast<std::uint8_t*>(cells_.get()), cells * sizeof(std::int16_t));
  if (!spool_->Begin(static_cast<std::int32_t>(size.width), static_cast<std::int32_t>(size.height),
                     static_cast<std::int32_t>(kBandRows), buffers, {chunkBands_.get(), kSpoolChunks}, spoolStore_)) {
    spoolFailure_ = "the spool cannot record a panel of this size";
    spoolStore_.Close();
    return false;
  }
  // The bands do not need the band of grays either: the store gathers the
  // recording there, to write it a few kilobytes at a time.
  const std::size_t grays = std::max<std::size_t>(size.width, size.height) * kBandRows;
  const std::size_t gather =
      std::min(kMostGathered, (grays / draw::SpoolWriter::kChunkBytes) * draw::SpoolWriter::kChunkBytes);
  spoolStore_.Gather({gray_.get(), gather});
  offset_ = 0;
  chunkAt_ = 0;
  chunkSize_ = 0;
  inOutline_ = false;
  renderer_->Begin(spool_.get(), drawWidth_, drawHeight_, draw::SvgRenderer::kDefaultTolerance, outlineSteps_.get());
  return true;
}

bool DrawingViewer::StartReplay() noexcept {
  const core::DisplaySize size = display_.Size();
  const std::size_t width = size.width;
  const std::size_t rows = std::min<std::size_t>(kBandRows, size.height - bandTop_);
  const std::span<std::uint8_t> band(gray_.get(), width * rows);
  std::fill(band.begin(), band.end(), std::uint8_t{255});
  return filler_.Begin(band, width, static_cast<std::int32_t>(bandTop_),
                       {cells_.get(), draw::Filler::CellsFor(width, kBandRows)}) &&
         spool_->BeginBand(bandTop_ / kBandRows, {chunk_.get(), kReadBytes});
}

bool DrawingViewer::Replay(std::uint64_t until) noexcept {
  const std::uint64_t started = clock_.NowUs();
  const std::uint64_t readBefore = spoolStore_.readingUs;
  bool over = false;
  do {
    over = !spool_->ReplayStep(filler_);
  } while (!over && clock_.NowUs() < until);
  replayingUs_ += (clock_.NowUs() - started) - (spoolStore_.readingUs - readBefore);
  if (over && spool_->Status() != draw::SpoolStatus::kOk) {
    // The recording could not be read back: draw this band and the rest from
    // the file.
    spoolFailure_ = draw::SpoolStatusName(spool_->Status());
    spooling_ = false;
    spoolStore_.Close();
    phase_ = Phase::kDrawing;
    if (!StartPass(&filler_)) {
      Fail();
    }
    return false;
  }
  return over;
}

bool DrawingViewer::CardSpool::Open(std::string_view path) noexcept {
  Close();
  size_ = 0;
  std::expected<core::FileHandle, core::StorageStatus> opened = storage_.Open(path, core::OpenMode::kCreate);
  const std::size_t slash = path.rfind('/');
  if (!opened && opened.error() == core::StorageStatus::kNotFound && slash != std::string_view::npos && slash > 0) {
    // The folder that holds the file is missing: create it, and try again.
    std::string_view folder = path;
    folder.remove_suffix(path.size() - slash);
    const core::StorageStatus made = core::MakeDirectories(storage_, folder);
    if (made == core::StorageStatus::kOk || made == core::StorageStatus::kExists) {
      opened = storage_.Open(path, core::OpenMode::kCreate);
    }
  }
  file_ = opened.value_or(core::kNoFile);
  return opened.has_value();
}

void DrawingViewer::CardSpool::Close() noexcept {
  if (file_ != core::kNoFile) {
    storage_.Close(file_);
    file_ = core::kNoFile;
  }
  gather_ = {};
  gathered_ = 0;
}

void DrawingViewer::CardSpool::Gather(std::span<std::uint8_t> buffer) noexcept {
  gather_ = buffer;
  gathered_ = 0;
}

bool DrawingViewer::CardSpool::Flush() noexcept {
  if (gathered_ == 0) {
    return true;
  }
  const std::span<const std::uint8_t> pending(gather_.data(), gathered_);
  gathered_ = 0;
  return Write(pending);
}

bool DrawingViewer::CardSpool::Append(std::span<const std::uint8_t> bytes) noexcept {
  if (gather_.empty() || bytes.size() > gather_.size()) {
    return Flush() && Write(bytes);
  }
  if (gathered_ + bytes.size() > gather_.size() && !Flush()) {
    return false;
  }
  std::copy(bytes.begin(), bytes.end(), gather_.subspan(gathered_, bytes.size()).begin());
  gathered_ += bytes.size();
  bytesWritten += bytes.size();
  return gathered_ < gather_.size() || Flush();
}

bool DrawingViewer::CardSpool::Write(std::span<const std::uint8_t> bytes) noexcept {
  const std::uint64_t started = clock_.NowUs();
  const bool written = file_ != core::kNoFile && storage_.WriteAt(file_, size_, bytes) == core::StorageStatus::kOk;
  writingUs += clock_.NowUs() - started;
  if (written) {
    size_ += static_cast<std::uint32_t>(bytes.size());
    ++writes;
  }
  return written;
}

bool DrawingViewer::CardSpool::ReadAt(std::uint32_t offset, std::span<std::uint8_t> bytes) noexcept {
  if (!Flush()) {
    return false;
  }
  const std::uint64_t started = clock_.NowUs();
  std::expected<std::size_t, core::StorageStatus> read = std::unexpected(core::StorageStatus::kFailed);
  if (file_ != core::kNoFile) {
    read = storage_.ReadAt(file_, offset, bytes);
  }
  readingUs += clock_.NowUs() - started;
  bytesRead += read.value_or(0);
  return read == bytes.size();
}

void DrawingViewer::Place() noexcept {
  const core::DisplaySize size = display_.Size();
  const core::PanelTurn turn = display_.ReadingTurn();
  const bool quarter = core::IsQuarterTurn(turn);
  // The page, in the orientation in which the device is read.
  const draw::Fixed pageWidth = static_cast<draw::Fixed>((quarter ? size.height : size.width) * draw::kFixedOne);
  const draw::Fixed pageHeight = static_cast<draw::Fixed>((quarter ? size.width : size.height) * draw::kFixedOne);
  draw::Fixed width = 0;
  draw::Fixed height = 0;
  renderer_->Size().Natural(width, height);
  if (width <= 0 || height <= 0) {
    // Nothing to fit: the drawing draws nothing, whatever size it is given.
    width = pageWidth;
    height = pageHeight;
  }
  // As large as fits, keeping its shape. A side that comes out shorter than the
  // least a Fixed holds is that long: a drawing with a side of 0 has no place,
  // and the renderer would draw it at its own scale from the panel's corner.
  constexpr draw::Fixed kLeast = 1;
  if (std::int64_t{width} * pageHeight >= std::int64_t{height} * pageWidth) {
    drawWidth_ = pageWidth;
    drawHeight_ = std::max(kLeast, static_cast<draw::Fixed>((std::int64_t{height} * pageWidth) / width));
  } else {
    drawHeight_ = pageHeight;
    drawWidth_ = std::max(kLeast, static_cast<draw::Fixed>((std::int64_t{width} * pageHeight) / height));
  }
  bool clamped = false;
  const draw::Fixed left = (pageWidth - drawWidth_) / 2;
  const draw::Fixed top = (pageHeight - drawHeight_) / 2;
  const draw::Matrix middle = draw::Translation(left, top);
  renderer_->PlaceOn(draw::Multiply(Unturned(turn, pageWidth, pageHeight), middle, clamped));
  // The pixels it covers, in part or in full; the renderer draws on no pixel
  // outside them.
  pageWidth_ = quarter ? size.height : size.width;
  pageHeight_ = quarter ? size.width : size.height;
  const auto from = [](draw::Fixed at) { return static_cast<std::size_t>(at / draw::kFixedOne); };
  const auto to = [](draw::Fixed at) {
    return static_cast<std::size_t>((std::int64_t{at} + draw::kFixedOne - 1) / draw::kFixedOne);
  };
  const std::size_t x = from(left);
  const std::size_t y = from(top);
  KeyFor(x, y, std::min(to(left + drawWidth_), pageWidth_) - x, std::min(to(top + drawHeight_), pageHeight_) - y);
}

bool DrawingViewer::WriteBand() noexcept {
  const core::DisplaySize size = display_.Size();
  const std::size_t width = size.width;
  const std::size_t rows = std::min<std::size_t>(kBandRows, size.height - bandTop_);
  const auto levels = static_cast<std::uint32_t>(levels_);
  const std::size_t rowBytes = core::PixelRowBytes(size.width, levels);
  const std::uint64_t dithering = clock_.NowUs();
  for (std::size_t row = 0; row < rows; ++row) {
    const std::span<std::uint8_t> grays(gray_.get() + (row * width), width);
    if (!ditherer_.Row(grays)) {
      return false;
    }
    // Each pixel its level, the leftmost in the top bits of the first byte.
    PackLevels(grays, core::BitsPerPixel(levels), levels - 1U,
               std::span(stripPixels_.get() + (row * rowBytes), rowBytes));
  }
  ditheringUs_ += clock_.NowUs() - dithering;
  ++passes_;
  CacheRows(std::span(gray_.get(), rows * width), bandTop_, rows);
  return HandStrip(bandTop_ / kBandRows);
}

void DrawingViewer::Say() noexcept {
  const draw::SvgReport& report = renderer_->Report();
  core::LogLine line;
  line.Text("drawing ").Number(current_ + 1).Text(" of ").Number(names_.size()).Text(": ").Text(names_[current_]);
  if (fromCache_) {
    line.Text(", from the cache, ").Number((clock_.NowUs() - drawingStartedUs_) / 1000).Text(" ms");
    stream_.SendText(line.View());
    return;
  }
  line.Text(", ").Text(draw::SvgStatusName(renderer_->Status())).Text(", ");
  line.Count(report.shapes, " shape", " shapes").Text(", ");
  line.Count(report.strokes, " stroke", " strokes").Text(", ");
  line.Number((clock_.NowUs() - drawingStartedUs_) / 1000).Text(" ms");
  if (fileFailed_) {
    line.Text(", the viewer could not read the whole file");
  }
  if (tooManyLines_) {
    line.Text(", the viewer stopped at ").Number(kMostLines).Text(" lines");
  }
  if (report.leftOut != 0) {
    line.Text("; left out, or not drawn as written:");
    for (unsigned bit = 0; bit < 32; ++bit) {
      if ((report.leftOut & (1U << bit)) != 0) {
        line.Text(" ").Text(draw::SvgLeftOutName(static_cast<draw::SvgLeftOut>(1U << bit))).Text(",");
      }
    }
  }
  stream_.SendText(line.View());
}

void DrawingViewer::SayTimes(std::uint64_t refreshUs) noexcept {
  core::LogLine line;
  if (picture_) {
    line.Text("picture ").Number(current_ + 1).Text(" timed: refreshing ").Number(refreshUs / 1000).Text(" ms");
  } else {
    line.Text("drawing ").Number(current_ + 1).Text(" timed: ");
    line.Count(passes_, " band", " bands").Text(", ").Number(bytesRead_ / 1024).Text(" KB read in ");
    line.Number(readingUs_ / 1000).Text(" ms; rendering ").Number(renderingUs_ / 1000);
    line.Text(" ms, dithering ").Number(ditheringUs_ / 1000).Text(" ms, writing ").Number(writingUs_ / 1000);
    line.Text(" ms, waiting ").Number(waitingUs_ / 1000);
    // From the press to the refresh, the time the viewer did not spend on these
    // went to the loop's other turns.
    // Of the rest, the line reports what went in the viewer's own turns, and
    // what went between them.
    const std::uint64_t untilRefresh = pressToRefreshUs_;
    const std::uint64_t spent = readingUs_ + renderingUs_ + ditheringUs_ + writingUs_ + waitingUs_ +
                                spoolStore_.writingUs + spoolStore_.readingUs + replayingUs_ + cacheUs_;
    const std::uint64_t inTurns = std::max(turnsAtRefreshUs_, spent);
    line.Text(" ms, other ").Number((inTurns - spent) / 1000);
    line.Text(" ms, between turns ").Number((untilRefresh > inTurns ? untilRefresh - inTurns : 0) / 1000);
    line.Text(" ms, refreshing ").Number(refreshUs / 1000).Text(" ms");
  }
  // The gray pass: on a picture's line, and on a separate line after a
  // drawing's, which is long enough already.
  core::LogLine grays;
  core::LogLine& gray = picture_ ? line : grays;
  if (!picture_) {
    gray.Text("drawing ").Number(current_ + 1).Text(" timed");
  }
  if (grayShown_) {
    gray.Text(picture_ ? "; " : ": ").Text("gray planes ").Number(grayPlanesUs_ / 1000).Text(" ms, gray pass ");
    gray.Number(grayPassUs_ / 1000).Text(" ms");
  } else if (grayNote_ != nullptr) {
    gray.Text(picture_ ? "; " : ": ").Text("not in grays: ").Text(grayNote_);
  }
  stream_.SendText(line.View());
  if (!picture_ && (spooling_ || spoolFailure_ != nullptr)) {
    core::LogLine spooled;
    spooled.Text("drawing ").Number(current_ + 1).Text(" timed: ");
    if (!spooling_) {
      spooled.Text("not spooled: ").Text(spoolFailure_);
    } else {
      spooled.Text("spool ").Number(spoolStore_.bytesWritten / 1024).Text(" KB written in ");
      spooled.Number(spoolStore_.writingUs / 1000).Text(" ms (").Count(spoolStore_.writes, " write", " writes");
      spooled.Text("), ").Number(spoolStore_.bytesRead / 1024);
      spooled.Text(" KB read in ").Number(spoolStore_.readingUs / 1000).Text(" ms; replaying ");
      spooled.Number(replayingUs_ / 1000).Text(" ms");
    }
    stream_.SendText(spooled.View());
  }
  if (!picture_ && (grayShown_ || grayNote_ != nullptr)) {
    stream_.SendText(grays.View());
  }
}

void DrawingViewer::Fail() noexcept {
  CloseFile();
  state_ = State::kFailed;
}

void DrawingViewer::CloseFile() noexcept {
  if (file_ != core::kNoFile) {
    storage_.Close(file_);
    file_ = core::kNoFile;
  }
  // No search finds a picture that the cache has not stored in full.
  cache_.Close();
  caching_ = false;
  spoolStore_.Close();
  if (pictureFile_) {
    pictureFile_->Close();
  }
  ClosePictureStore();
}

void DrawingViewer::ClosePictureStore() noexcept {
  pictureStore_.reset();
  if (pictureStoreFile_ != core::kNoFile) {
    storage_.Close(pictureStoreFile_);
    pictureStoreFile_ = core::kNoFile;
  }
}

// ---- Pictures ----

bool DrawingViewer::PictureMemory() noexcept {
  if (maker_) {
    return true;
  }
  const core::DisplaySize size = display_.Size();
  const auto widest = static_cast<std::uint32_t>(std::max<std::size_t>(size.width, size.height));
  // The viewer shows one thing at a time, and begins each with nothing left of
  // the one before. So what a picture needs only while the viewer reads it lies
  // in memory that belongs to the drawings and that a picture leaves idle. The
  // viewer reads the picture's file through the memory that it reads a
  // drawing's file into. The picture's rows lie in the memory for what a
  // drawing defines, with the scaler's sums after them where there is room, as
  // there is for a panel up to 1,024 pixels on its longer side. The viewer
  // dithers a row in a band's grays.
  static_assert(kFileBufferBytes <= kReadBytes && kPictureRowBytes <= kDefinitionBytes);
  const std::span<std::uint8_t> fileBuffer(chunk_.get(), kFileBufferBytes);
  const std::span<std::uint8_t> rows(definitions_.get(), kPictureRowBytes);
  const std::size_t sumCount = draw::Scaler::SumsFor(widest);
  std::span<std::uint32_t> sums;
  if (sumCount <= (kDefinitionBytes - kPictureRowBytes) / sizeof(std::uint32_t)) {
    // An array of bytes from the heap can hold objects of other types, and the
    // sums begin at an offset that is a whole multiple of their alignment.
    static_assert(kPictureRowBytes % alignof(std::uint32_t) == 0);
    sums = {::new (static_cast<void*>(definitions_.get() + kPictureRowBytes)) std::uint32_t[sumCount], sumCount};
  } else {
    sums_.reset(new (std::nothrow) std::uint32_t[sumCount]);
    sums = {sums_.get(), sums_ ? sumCount : 0};
  }
  // Allocate the largest first, while the heap has the most room in one piece.
  window_.reset(new (std::nothrow) std::uint8_t[draw::PngReader::kWindowBytes]);
  scaledRow_.reset(new (std::nothrow) std::uint8_t[widest]);
  if (window_ && !sums.empty() && scaledRow_) {
    pictureFile_.reset(new (std::nothrow) core::BlockFile(fileBuffer));
    const draw::PictureMaker::Memory memory{
        .window = {window_.get(), draw::PngReader::kWindowBytes},
        .rows = rows,
        .sums = sums,
        .scaled = {scaledRow_.get(), widest},
        .row = {gray_.get(), widest},
        .errors = {errors_.get(), draw::Ditherer::ErrorsFor(widest)},
    };
    maker_.reset(new (std::nothrow) draw::PictureMaker(memory, &clock_));
  }
  if (!pictureFile_ || !maker_) {
    // All of it, or none: free what was allocated.
    maker_.reset();
    pictureFile_.reset();
    window_.reset();
    sums_.reset();
    scaledRow_.reset();
    return false;
  }
  return true;
}

bool DrawingViewer::BeginPicture(std::size_t index) noexcept {
  if (!PictureMemory()) {
    SayNotShown("the viewer cannot allocate the memory to show it");
    return false;
  }
  const std::string path = folder_ + "/" + names_[index];
  if (pictureFile_->Open(storage_, path, core::OpenMode::kRead) != core::StorageStatus::kOk) {
    SayNotShown("the viewer cannot read it");
    return false;
  }
  if (!ReadPictureHeader()) {
    return false;
  }
  // The picture maker reads a progressive JPEG by every scan, each from its
  // own place in the file. Without the second handle, it reads the picture's
  // first scan alone.
  ClosePictureStore();
  if (maker_->WantsFile()) {
    pictureStoreFile_ = storage_.Open(path, core::OpenMode::kRead).value_or(core::kNoFile);
    if (pictureStoreFile_ != core::kNoFile) {
      pictureStore_.emplace(storage_, pictureStoreFile_);
    }
  }
  // As large as fits on the page in the orientation in which the device is
  // read, keeping its shape, and centered.
  const core::DisplaySize size = display_.Size();
  const core::PanelTurn turn = display_.ReadingTurn();
  const bool quarter = core::IsQuarterTurn(turn);
  pageWidth_ = quarter ? size.height : size.width;
  pageHeight_ = quarter ? size.width : size.height;
  const std::uint64_t width = maker_->Width();
  const std::uint64_t height = maker_->Height();
  if (width * pageHeight_ >= height * pageWidth_) {
    shownWidth_ = static_cast<std::uint32_t>(pageWidth_);
    shownHeight_ =
        static_cast<std::uint32_t>(std::max<std::uint64_t>(1, ((2 * height * pageWidth_) + width) / (2 * width)));
  } else {
    shownHeight_ = static_cast<std::uint32_t>(pageHeight_);
    shownWidth_ =
        static_cast<std::uint32_t>(std::max<std::uint64_t>(1, ((2 * width * pageHeight_) + height) / (2 * height)));
  }
  left_ = (pageWidth_ - shownWidth_) / 2;
  top_ = (pageHeight_ - shownHeight_) / 2;
  // Check whether the maker can make it that size before looking in the cache:
  // the viewer neither shows nor stores a picture whose rows need more room
  // than there is.
  if (!MakePicture()) {
    if (maker_->Status() == draw::PictureMakeStatus::kNoRoom) {
      core::LogLine why;
      why.Text("its rows need ").Number(maker_->RowRoom()).Text(" bytes");
      SayNotShown(why.View());
    } else {
      SayNotShown("the viewer cannot scale it");
    }
    return false;
  }
  readingUs_ = 0;
  scalingUs_ = 0;
  ditheringUs_ = 0;
  packingUs_ = 0;
  writingUs_ = 0;
  waitingUs_ = 0;
  bytesRead_ = 0;
  passes_ = 0;
  turnsUs_ = 0;
  // The cache stores it as it lies on the page, its rows in the order they
  // come: not turned, whichever way the panel is.
  key_.width = static_cast<std::uint16_t>(shownWidth_);
  key_.height = static_cast<std::uint16_t>(shownHeight_);
  key_.turn = std::to_underlying(core::PanelTurn::kNone);
  if (FindInCache()) {
    return true;
  }
  if (!StartPictureRead()) {
    SayNotShown("the viewer cannot scale it");
    return false;
  }
  return true;
}

bool DrawingViewer::MakePicture() noexcept {
  const auto levels = static_cast<std::uint32_t>(levels_);
  if (pictureStore_) {
    return maker_->Make(*pictureStore_, shownWidth_, shownHeight_, levels, pictureRows_);
  }
  return pictureFile_->Seek(0) && maker_->Make(*pictureFile_, shownWidth_, shownHeight_, levels, pictureRows_);
}

bool DrawingViewer::ReadPictureHeader() noexcept {
  // The header alone, which states its size: a few steps.
  maker_->BeginHeader(*pictureFile_, pictureKind_);
  while (maker_->Step()) {
  }
  switch (maker_->Status()) {
    case draw::PictureMakeStatus::kOk:
      return true;
    case draw::PictureMakeStatus::kUnreadable:
      SayNotShown(maker_->ReaderStatusName());
      return false;
    default:
      SayNotShown(draw::PictureMakeStatusName(maker_->Status()));
      return false;
  }
}

const char* DrawingViewer::PictureStatusName() const noexcept { return maker_->ReaderStatusName(); }

bool DrawingViewer::StartPictureRead() noexcept {
  // Read the picture from its start, into the page's strips from the first.
  ResetStrips();
  cachedRows_ = 0;
  if (!MakePicture()) {
    return false;
  }
  phase_ = Phase::kPicturing;
  phaseStartedUs_ = clock_.NowUs();
  return ShowSheet(true);
}

bool DrawingViewer::FeedPicture(std::uint64_t until) noexcept {
  bool more = true;
  do {
    more = maker_->Step();
  } while (more && clock_.NowUs() < until);
  // The viewer handles the rows that the maker passes out: it sets the panel's
  // bits, writes their strips and stores them. It counts setting the bits with
  // the dithering, and the rest separately.
  const draw::PictureMaker::Times& times = maker_->Timing();
  readingUs_ = times.reading;
  scalingUs_ = times.scaling;
  ditheringUs_ = times.dithering + packingUs_;
  return !more;
}

void DrawingViewer::TakeRow(std::uint32_t y, std::span<const std::uint8_t> gray) noexcept {
  const std::uint64_t started = clock_.NowUs();
  const std::uint64_t others = writingUs_ + cacheUs_;
  CachePictureRow(gray);
  const std::size_t pageRow = top_ + y;
  ReachRow(pageRow);
  // Rows come in order; skip one whose strip has already gone to the panel.
  if (pageRow < pageHeight_ && stripOpen_ && StripOf(pageRow) == stripIndex_) {
    const unsigned top = static_cast<unsigned>(levels_) - 1U;
    PutPageRow(pageRow, [gray, top](std::size_t x) { return x < gray.size() ? LevelOf(gray[x], top) : top; });
  }
  packingUs_ += (clock_.NowUs() - started) - ((writingUs_ + cacheUs_) - others);
}

bool DrawingViewer::WritePicture() noexcept {
  // Do not store a picture that was not read in full: the card may have failed.
  if (caching_ && !maker_->Finished()) {
    cache_.Close();
    caching_ = false;
    cacheNote_ = PictureStatusName();
  }
  FlushCachedRows();
  return FinishStrips();
}

// ---- A picture's strips ----

std::size_t DrawingViewer::StripOf(std::size_t pageRow) const noexcept {
  const core::PanelTurn turn = display_.ReadingTurn();
  const PanelPixel at = OnPanel(turn, pageWidth_, pageHeight_, 0, pageRow);
  // Turned a quarter, a row of the page is a column of the panel's.
  const std::size_t onPanel = core::IsQuarterTurn(turn) ? at.x / 8 : at.y / 8;
  const bool fromEnd = turn == core::PanelTurn::kHalf || turn == core::PanelTurn::kAnticlockwise;
  return fromEnd ? SheetStrips() - 1 - onPanel : onPanel;
}

void DrawingViewer::PageRowsOf(std::size_t index, std::size_t& first, std::size_t& end) const noexcept {
  const core::PanelRect rect = SheetRect(index);
  const core::PanelTurn turn = display_.ReadingTurn();
  // The panel's rows the strip spans, or its columns turned a quarter.
  const std::size_t from = core::IsQuarterTurn(turn) ? rect.firstColumn : rect.firstRow;
  const std::size_t across = core::IsQuarterTurn(turn) ? rect.columns : rect.rows;
  if (turn == core::PanelTurn::kHalf || turn == core::PanelTurn::kAnticlockwise) {
    first = pageHeight_ - (from + across);
    end = pageHeight_ - from;
    return;
  }
  first = from;
  end = from + across;
}

void DrawingViewer::ResetStrips() noexcept {
  nextRow_ = 0;
  stripOpen_ = false;
  stripFailed_ = false;
}

void DrawingViewer::OpenStrip(std::size_t index) noexcept {
  stripIndex_ = index;
  stripRect_ = SheetRect(index);
  // White, as a picture's page is around it.
  std::fill_n(
      stripPixels_.get(),
      std::size_t{stripRect_.rows} * core::PixelRowBytes(stripRect_.columns, static_cast<std::uint32_t>(levels_)),
      std::uint8_t{0xFF});
  stripOpen_ = true;
}

void DrawingViewer::FlushStrip() noexcept {
  if (!stripOpen_) {
    return;
  }
  stripOpen_ = false;
  if (stripFailed_) {
    return;
  }
  stripFailed_ = !HandStrip(stripIndex_);
  ++passes_;
}

void DrawingViewer::ReachRow(std::size_t pageRow) noexcept {
  for (; nextRow_ <= pageRow && nextRow_ < pageHeight_; ++nextRow_) {
    const std::size_t index = StripOf(nextRow_);
    if (stripOpen_ && index != stripIndex_) {
      FlushStrip();
    }
    if (!stripOpen_) {
      OpenStrip(index);
    }
  }
}

template <typename LevelAt>
void DrawingViewer::PutPageRow(std::size_t pageRow, LevelAt levelAt) noexcept {
  const auto levels = static_cast<std::uint32_t>(levels_);
  const unsigned bits = core::BitsPerPixel(levels);
  const unsigned top = levels - 1U;
  const std::size_t rowBytes = core::PixelRowBytes(stripRect_.columns, levels);
  const std::span<std::uint8_t> strip(stripPixels_.get(), std::size_t{stripRect_.rows} * rowBytes);
  const core::PanelTurn turn = display_.ReadingTurn();
  // Along a row of the page, the panel's pixel moves one place per pixel: up or
  // down a column of the panel when it is turned a quarter, and along a row of
  // it otherwise. So the loop finds where the row's first pixel falls once, and
  // the rest from it.
  const PanelPixel first = OnPanel(turn, pageWidth_, pageHeight_, left_, pageRow);
  const bool quarter = core::IsQuarterTurn(turn);
  const bool forward = turn == core::PanelTurn::kNone || turn == core::PanelTurn::kAnticlockwise;
  const std::size_t along = quarter ? first.y : first.x;
  for (std::size_t x = 0; x < shownWidth_; ++x) {
    const unsigned level = levelAt(x);
    if (level == top) {
      continue;  // White, as the strip is.
    }
    const std::size_t place = forward ? along + x : along - x;
    SetLevel(strip, stripRect_, rowBytes, bits, quarter ? first.x : place, quarter ? place : first.y, level);
  }
}

bool DrawingViewer::FinishStrips() noexcept {
  if (pageHeight_ > 0) {
    ReachRow(pageHeight_ - 1);
  }
  FlushStrip();
  return !stripFailed_;
}

void DrawingViewer::CachePictureRow(std::span<const std::uint8_t> grays) noexcept {
  if (!caching_) {
    return;
  }
  const std::size_t keptBytes = draw::PictureCache::RowBytesFor(key_);
  if ((cachedRows_ + 1) * keptBytes > cacheRowsBytes_) {
    FlushCachedRows();
  }
  // Each pixel its level, BitsFor() bits of it, the leftmost in the top
  // bits of the first byte.
  PackLevels(grays, draw::PictureCache::BitsFor(key_.levels), key_.levels - 1U,
             std::span(cacheRows_.get() + (cachedRows_ * keptBytes), keptBytes));
  ++cachedRows_;
}

void DrawingViewer::FlushCachedRows() noexcept {
  if (!caching_ || cachedRows_ == 0) {
    cachedRows_ = 0;
    return;
  }
  const std::uint64_t started = clock_.NowUs();
  const std::span<const std::uint8_t> kept(cacheRows_.get(), cachedRows_ * draw::PictureCache::RowBytesFor(key_));
  cachedRows_ = 0;
  const draw::PictureCacheStatus written = cache_.WriteRows(kept);
  cacheUs_ += clock_.NowUs() - started;
  cacheBytes_ += kept.size();
  if (written != draw::PictureCacheStatus::kOk) {
    cache_.Close();
    caching_ = false;
    cacheNote_ = draw::PictureCacheStatusName(written);
  }
}

void DrawingViewer::SayPicture() noexcept {
  core::LogLine line;
  line.Text("picture ").Number(current_ + 1).Text(" of ").Number(names_.size()).Text(": ").Text(names_[current_]);
  if (fromCache_) {
    line.Text(", from the cache, shown ").Number(shownWidth_).Text("x").Number(shownHeight_).Text("; ");
    line.Number((clock_.NowUs() - drawingStartedUs_) / 1000).Text(" ms");
    stream_.SendText(line.View());
    return;
  }
  line.Text(", ").Text(PictureStatusName()).Text(", ");
  line.Number(maker_->Width()).Text("x").Number(maker_->Height()).Text(" ").Text(maker_->KindName());
  const draw::JpegReduction reduction = maker_->Reduction();
  if (reduction != draw::JpegReduction::kNone) {
    line.Text(" read at 1/").Number(unsigned{std::to_underlying(reduction)});
  }
  line.Text(" shown ").Number(shownWidth_).Text("x").Number(shownHeight_);
  line.Text(": reading ").Number(readingUs_ / 1000);
  line.Text(" ms, scaling ").Number(scalingUs_ / 1000).Text(" ms, dithering ").Number(ditheringUs_ / 1000);
  line.Text(" ms, writing ").Number(writingUs_ / 1000).Text(" ms; ");
  line.Number((clock_.NowUs() - drawingStartedUs_) / 1000).Text(" ms");
  stream_.SendText(line.View());
}

// ---- The cache ----

void DrawingViewer::KeyFor(std::size_t left, std::size_t top, std::size_t width, std::size_t height) noexcept {
  // As it lies on the panel: its corners, turned.
  const core::PanelTurn turn = display_.ReadingTurn();
  const PanelPixel one = OnPanel(turn, pageWidth_, pageHeight_, left, top);
  const PanelPixel other = OnPanel(turn, pageWidth_, pageHeight_, left + std::max<std::size_t>(width, 1) - 1,
                                   top + std::max<std::size_t>(height, 1) - 1);
  cacheX_ = std::min(one.x, other.x);
  cacheY_ = std::min(one.y, other.y);
  key_.width = static_cast<std::uint16_t>(width == 0 ? 0 : std::max(one.x, other.x) - cacheX_ + 1);
  key_.height = static_cast<std::uint16_t>(height == 0 ? 0 : std::max(one.y, other.y) - cacheY_ + 1);
}

bool DrawingViewer::FindInCache() noexcept {
  if (!known_) {
    cacheNote_ = "the viewer cannot read the file's size and last-modified time";
    return false;
  }
  const std::uint64_t started = clock_.NowUs();
  const draw::PictureCacheStatus found = cache_.BeginRead(key_);
  cacheUs_ += clock_.NowUs() - started;
  if (found == draw::PictureCacheStatus::kOk) {
    fromCache_ = true;
    bandTop_ = 0;
    ResetStrips();
    phase_ = Phase::kFromCache;
    phaseStartedUs_ = clock_.NowUs();
    static_cast<void>(ShowSheet(false));
    return true;
  }
  // Not there, or not as it should be: draw it, and store it while drawing it.
  if (found != draw::PictureCacheStatus::kMissing && found != draw::PictureCacheStatus::kOther) {
    cacheNote_ = draw::PictureCacheStatusName(found);
  }
  const std::uint64_t writing = clock_.NowUs();
  const draw::PictureCacheStatus begun = cache_.BeginWrite(key_);
  cacheUs_ += clock_.NowUs() - writing;
  caching_ = begun == draw::PictureCacheStatus::kOk;
  if (!caching_) {
    cacheNote_ = draw::PictureCacheStatusName(begun);
  }
  return false;
}

void DrawingViewer::DrawInstead(draw::PictureCacheStatus read) noexcept {
  fromCache_ = false;
  cacheNote_ = draw::PictureCacheStatusName(read);
  const std::uint64_t writing = clock_.NowUs();
  caching_ = cache_.BeginWrite(key_) == draw::PictureCacheStatus::kOk;
  cacheUs_ += clock_.NowUs() - writing;
  writingUs_ = 0;
  cacheBytes_ = 0;
  passes_ = 0;
  if (!(picture_ ? StartPictureRead() : StartBands())) {
    Fail();
  }
}

void DrawingViewer::CacheRows(std::span<const std::uint8_t> grays, std::size_t firstRow, std::size_t rows) noexcept {
  if (!caching_) {
    return;
  }
  const std::size_t width = display_.Size().width;
  const std::size_t keptBytes = draw::PictureCache::RowBytesFor(key_);
  const std::size_t first = std::max(firstRow, cacheY_);
  const std::size_t last = std::min(firstRow + rows, cacheY_ + key_.height);
  if (first >= last) {
    return;
  }
  const std::uint64_t started = clock_.NowUs();
  const std::span<std::uint8_t> kept(cacheRows_.get(), (last - first) * keptBytes);
  for (std::size_t row = first; row < last; ++row) {
    PackLevels(grays.subspan(((row - firstRow) * width) + cacheX_, key_.width),
               draw::PictureCache::BitsFor(key_.levels), key_.levels - 1U,
               kept.subspan((row - first) * keptBytes, keptBytes));
  }
  const draw::PictureCacheStatus written = cache_.WriteRows(kept);
  cacheUs_ += clock_.NowUs() - started;
  cacheBytes_ += kept.size();
  if (written != draw::PictureCacheStatus::kOk) {
    cache_.Close();
    caching_ = false;
    cacheNote_ = draw::PictureCacheStatusName(written);
  }
}

void DrawingViewer::FinishCaching() noexcept {
  if (!caching_) {
    return;
  }
  caching_ = false;
  // Do not store a drawing whose file could not be read in full: the card may
  // have failed, and next time it may not.
  if (!picture_ && fileFailed_) {
    cache_.Close();
    cacheNote_ = "the viewer could not read the whole file";
    return;
  }
  const std::uint64_t started = clock_.NowUs();
  const draw::PictureCacheStatus finished = cache_.FinishWrite();
  cacheUs_ += clock_.NowUs() - started;
  if (finished != draw::PictureCacheStatus::kOk) {
    cacheNote_ = draw::PictureCacheStatusName(finished);
    return;
  }
  cacheKept_ = true;
}

void DrawingViewer::SayCache() noexcept {
  core::LogLine line;
  line.Text(picture_ ? "picture " : "drawing ").Number(current_ + 1).Text(" cache: ");
  if (fromCache_) {
    line.Text("read ").Number(cacheBytes_ / 1024).Text(" KB in ").Number(cacheUs_ / 1000).Text(" ms");
  } else if (cacheKept_) {
    line.Text("stored, ").Number(cacheBytes_ / 1024).Text(" KB in ").Number(cacheUs_ / 1000).Text(" ms");
    if (cacheNote_ != nullptr) {
      line.Text(", after the cache reported its copy as ").Text(cacheNote_);
    }
  } else {
    line.Text("not stored: ").Text(cacheNote_ != nullptr ? cacheNote_ : "no reason given");
  }
  stream_.SendText(line.View());
}

void DrawingViewer::SayNotShown(std::string_view why) noexcept {
  core::LogLine line;
  line.Text("picture ").Number(current_ + 1).Text(" of ").Number(names_.size()).Text(": ").Text(names_[current_]);
  line.Text(", not shown: ").Text(why);
  stream_.SendText(line.View());
}

}  // namespace bn::reader

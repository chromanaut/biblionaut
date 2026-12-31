#include "ui/glyph_panel.h"

#include <algorithm>
#include <new>
#include <utility>

#include "core/trace.h"
#include "draw/fixed.h"
#include "ui/trace_ids.h"

namespace bn::ui {

namespace {

// The number of levels in which the panel receives a page: a glyph's four
// levels of ink.
constexpr std::uint32_t kLevels = 4;

// A pixel's level is this much less its ink: black ink is level 0.
constexpr std::uint32_t kPaper = kLevels - 1;
// A band's bytes before anything is put in it: paper in every pixel.
constexpr std::uint8_t kPaperByte = 0xFF;

// How ink goes over the level that a pixel has. Where glyphs, rectangles of
// ink or pictures overlap, the darker one shows; and an inverted rectangle
// turns the level that is there into its opposite.
constexpr auto kDarker = [](std::uint32_t there, std::uint32_t ink) noexcept {
  return std::min<std::uint32_t>(there, kPaper - ink);
};
constexpr auto kInverted = [](std::uint32_t there, std::uint32_t) noexcept { return kPaper - there; };

}  // namespace

GlyphPanel::GlyphPanel(core::Display& display, core::Clock& clock, const draw::FontImage& fonts) noexcept
    : display_(display), clock_(clock), fonts_(fonts) {}

bool GlyphPanel::Start() noexcept {
  if (!display_.Start()) {
    phase_ = Phase::kFailed;
    return false;
  }
  // This class reads the size and the turn once: they decide where each pixel
  // of a page goes.
  size_ = display_.Size();
  turn_ = display_.ReadingTurn();
  const core::DisplaySize size = size_;
  const bool quarter = core::IsQuarterTurn(turn_);
  pageWidth_ = quarter ? size.height : size.width;
  pageHeight_ = quarter ? size.width : size.height;
  // A band of the panel's rows, or, turned a quarter, of its columns.
  bandBytes_ = kBandRows * core::PixelRowBytes(size.width, kLevels);
  if (quarter) {
    bandBytes_ = std::max<std::size_t>(bandBytes_, std::size_t{size.height} * core::PixelRowBytes(kBandRows, kLevels));
  }
  placed_.reset(new (std::nothrow) Placed[placementLimit_]);
  band_.reset(new (std::nothrow) std::uint8_t[bandBytes_]);
  pictureRow_.reset(new (std::nothrow) std::uint8_t[pageWidth_]);
  if (!placed_ || !band_ || !pictureRow_) {
    phase_ = Phase::kFailed;
    return false;
  }
  phase_ = Phase::kIdle;
  sinceHalf_ = 0;
  return true;
}

std::int32_t GlyphPanel::SafeHorizontalInset(std::int32_t top, std::int32_t height) const noexcept {
  const std::int32_t radius = std::min<std::int32_t>(size_.cornerRadius, std::min(pageWidth_, pageHeight_) / 2);
  const std::int64_t bottom = std::int64_t{top} + height;
  if (radius == 0 || height <= 0 || top >= pageHeight_ || bottom <= 0) {
    return 0;
  }
  // The end of the band nearest a page edge needs the most clearance.
  // Round the distance from the circle's center down so the inset rounds up.
  const std::int64_t edge = std::max<std::int64_t>(0, std::min<std::int64_t>(top, pageHeight_ - bottom));
  if (edge >= radius) {
    return 0;
  }
  // The radius is at most half a 16-bit page dimension, so both squares fit.
  const std::int32_t dy = radius - static_cast<std::int32_t>(edge);
  const auto square = static_cast<std::uint64_t>((radius * radius) - (dy * dy));
  return radius - static_cast<std::int32_t>(draw::SquareRoot(square));
}

bool GlyphPanel::StartAgain() noexcept {
  if (!display_.Start()) {
    phase_ = Phase::kFailed;
    return false;
  }
  phase_ = Phase::kIdle;
  prepared_ = false;
  refreshStarted_ = false;
  firstRefresh_ = true;
  // The refresh that failed may have left part of a picture.
  firstMode_ = core::RefreshMode::kFull;
  sinceHalf_ = 0;
  return true;
}

void GlyphPanel::LetGo() noexcept {
  // Stop writing a page ahead, so that the panel accepts the next page at once.
  if (phase_ == Phase::kShowing || phase_ == Phase::kPreparing) {
    static_cast<void>(display_.Abandon());
  }
  if (phase_ == Phase::kShowing || phase_ == Phase::kAsked || phase_ == Phase::kPreparing) {
    phase_ = Phase::kIdle;
  }
}

void GlyphPanel::OfferSpare(std::size_t reserved) noexcept {
  if (!source_) {
    return;
  }
  if (!placed_ || reserved >= placementLimit_ - placedCount_) {
    source_->spare_.Offer({});
    return;
  }
  const auto tail = std::as_writable_bytes(std::span(placed_.get(), placementLimit_).subspan(placedCount_ + reserved));
  source_->spare_.Offer({reinterpret_cast<std::uint8_t*>(tail.data()), tail.size()});
}

void GlyphPanel::ResolveGlyphs() noexcept {
  if (source_ != nullptr && !resolved_) {
    OfferSpare(0);
    source_->Resolve(fonts_, {placed_.get(), placedCount_});
    source_->spare_.Offer({});
    resolved_ = true;
  }
}

void GlyphPanel::Changing() noexcept {
  resolved_ = false;
  LetGo();
  if (prepared_) {
    // To the panel, the page written ahead is the picture it wrote, until it
    // shows that page: the changed list becomes the other picture.
    pageAt_ = 1 - pageAt_;
    prepared_ = false;
  }
}

void GlyphPanel::Clear() noexcept {
  Changing();
  if (source_ != nullptr) {
    source_->Clear();
    source_->spare_ = {};
    source_->textCount_ = 0;
  }
  placedCount_ = 0;
  passingFrom_ = 0;
  passingTo_ = 0;
  leftOut_ = 0;
  pictureCount_ = 0;
}

void GlyphPanel::GiveBackMemory() noexcept {
  Clear();
  if (source_ != nullptr) {
    source_->GiveBackMemory();
  }
  bitmaps_ = {};
  placed_.reset();
  band_.reset();
  pictureRow_.reset();
}

bool GlyphPanel::TakeMemoryBack() noexcept {
  if (!placed_) {
    placed_.reset(new (std::nothrow) Placed[placementLimit_]);
  }
  if (!band_) {
    band_.reset(new (std::nothrow) std::uint8_t[bandBytes_]);
  }
  if (!pictureRow_) {
    pictureRow_.reset(new (std::nothrow) std::uint8_t[pageWidth_]);
  }
  return placed_ && band_ && pictureRow_;
}

void GlyphPanel::GiveUp() noexcept {
  if (Writing()) {
    LetGo();
  }
}

void GlyphPanel::Place(const draw::Glyph& glyph, std::int32_t pen, std::int32_t baseline) noexcept {
  if (glyph.picture.empty()) {
    return;  // A space, or the like: nothing to draw.
  }
  Placed placed{.width = glyph.width, .height = glyph.height, .picture = glyph.pictureAt};
  if (source_ != nullptr) {
    OfferSpare(1);  // Leave room for this placement.
    if (const auto handle = source_->Handle(glyph)) {
      placed.kind = Placed::Kind::kStored;
      placed.picture = *handle;
    }
    source_->spare_.Offer({});
  }
  Keep(placed, pen + glyph.left, baseline - glyph.top);
}

void GlyphPanel::PlaceBitmap(std::uint32_t at, std::uint8_t width, std::uint8_t height, std::int32_t left,
                             std::int32_t top) noexcept {
  if (width == 0 || height == 0) {
    return;
  }
  Keep(Placed{.width = width, .height = height, .kind = Placed::Kind::kBitmap, .picture = at}, left, top);
}

std::span<std::uint8_t> GlyphPanel::TakeSpare(std::size_t bytes, std::size_t placements) noexcept {
  if (!source_) {
    return {};
  }
  OfferSpare(placements);
  const auto picture = source_->spare_.Take(bytes);
  source_->spare_.Offer({});
  return picture;
}

void GlyphPanel::PlaceSpare(std::span<const std::uint8_t> picture, std::uint8_t width, std::uint8_t height,
                            std::int32_t left, std::int32_t top) noexcept {
  if (!source_ || picture.empty() || picture.size() != draw::PictureBytes(width, height)) {
    return;
  }
  const auto at = reinterpret_cast<std::uintptr_t>(picture.data()) - reinterpret_cast<std::uintptr_t>(placed_.get());
  const auto end = placementLimit_ * sizeof(Placed);
  if (at < end - source_->spare_.Used() || at > end || picture.size() > end - at) {
    return;
  }
  Keep(
      Placed{.width = width, .height = height, .kind = Placed::Kind::kSpare, .picture = static_cast<std::uint32_t>(at)},
      left, top);
}

void GlyphPanel::PlaceInk(const Area& area, std::uint8_t ink) noexcept {
  if (ink != 0) {
    KeepArea(area, Placed::Kind::kInk, std::min(ink, kBlack));
  }
}

void GlyphPanel::Invert(const Area& area) noexcept { KeepArea(area, Placed::Kind::kInvert, 0); }

void GlyphPanel::KeepArea(const Area& area, Placed::Kind kind, std::uint8_t ink) noexcept {
  const std::int32_t right = std::min<std::int32_t>(area.left + area.width, pageWidth_);
  const std::int32_t bottom = std::min<std::int32_t>(area.top + area.height, pageHeight_);
  for (std::int32_t top = std::max<std::int32_t>(area.top, 0); top < bottom; top += UINT8_MAX) {
    for (std::int32_t left = std::max<std::int32_t>(area.left, 0); left < right; left += UINT8_MAX) {
      Keep(Placed{.width = static_cast<std::uint8_t>(std::min<std::int32_t>(right - left, UINT8_MAX)),
                  .height = static_cast<std::uint8_t>(std::min<std::int32_t>(bottom - top, UINT8_MAX)),
                  .kind = kind,
                  .ink = ink},
           left, top);
    }
  }
}

bool GlyphPanel::PlacePicture(std::uint32_t index, std::int32_t left, std::int32_t top, std::uint16_t width,
                              std::uint16_t height) noexcept {
  Changing();  // It would be a page other than the one shown.
  if (pictureRows_ == nullptr || pictureCount_ == kMostPictures || width == 0 || height == 0 || width > pageWidth_) {
    return false;
  }
  if (left >= pageWidth_ || top >= pageHeight_ || left + width <= 0 || top + height <= 0) {
    return true;  // None of it is on the page.
  }
  boxes_[pictureCount_++] = Box{.index = index, .left = left, .top = top, .width = width, .height = height};
  return true;
}

void GlyphPanel::LeaveOutFrom(std::int32_t top) noexcept {
  Changing();  // It would be a page other than the one shown.
  const auto textEnd = source_ ? source_->textCount_ : 0;
  std::size_t glyphs = 0;
  for (std::size_t i = 0; i < placedCount_; ++i) {
    Placed placed = placed_[i];
    if (std::int32_t{placed.y} + placed.height > top) {
      const bool piece = placed.kind == Placed::Kind::kInk || placed.kind == Placed::Kind::kInvert;
      if (!piece || placed.y >= top) {
        if (source_ && i < textEnd) {
          --source_->textCount_;
        }
        continue;
      }
      placed.height = static_cast<std::uint8_t>(top - placed.y);
    }
    placed_[glyphs++] = placed;
  }
  placedCount_ = glyphs;
  passingFrom_ = 0;
  passingTo_ = 0;
  std::size_t pictures = 0;
  for (std::size_t i = 0; i < pictureCount_; ++i) {
    Box box = boxes_[i];
    if (box.top >= top) {
      continue;
    }
    if (box.top + std::int32_t{box.height} > top) {
      box.height = static_cast<std::uint16_t>(top - box.top);
    }
    boxes_[pictures++] = box;
  }
  pictureCount_ = pictures;
}

void GlyphPanel::MarkPassing(std::size_t first) noexcept {
  passingFrom_ = std::min(first, placedCount_);
  passingTo_ = placedCount_;
}

void GlyphPanel::LeaveOutPassing() noexcept {
  if (passingFrom_ == passingTo_) {
    return;
  }
  Changing();  // It would be a page other than the one shown.
  std::copy(placed_.get() + passingTo_, placed_.get() + placedCount_, placed_.get() + passingFrom_);
  if (source_) {
    auto& end = source_->textCount_;
    end -= std::min(end, passingTo_) - std::min(end, passingFrom_);
  }
  placedCount_ -= passingTo_ - passingFrom_;
  passingFrom_ = 0;
  passingTo_ = 0;
}

void GlyphPanel::Keep(Placed placed, std::int32_t left, std::int32_t top) noexcept {
  Changing();  // It would be a page other than the one shown.
  if (!placed_ || left >= pageWidth_ || top >= pageHeight_ || left + placed.width <= 0 || top + placed.height <= 0 ||
      left > INT16_MAX || top > INT16_MAX || left < INT16_MIN || top < INT16_MIN) {
    return;  // None of it is on the page.
  }
  const auto free = (placementLimit_ - placedCount_) * sizeof(Placed);
  if (free < sizeof(Placed) || (source_ && source_->spare_.Used() > free - sizeof(Placed))) {
    ++leftOut_;
    return;
  }
  placed.x = static_cast<std::int16_t>(left);
  placed.y = static_cast<std::int16_t>(top);
  // This slot may have held a different object on the previous page.
  std::construct_at(placed_.get() + placedCount_++, placed);
}

void GlyphPanel::Show(Change change, Press press) noexcept {
  if (phase_ == Phase::kFailed) {
    return;
  }
  // The page that the panel is writing ahead: a change to the list would have
  // ended the writing, so the page is the one the panel is writing. The panel
  // accepts it, and continues the writing where it can (core::Display::Show()).
  const bool ahead = phase_ == Phase::kPreparing;
  if (!ahead) {
    LetGo();
  }
  const bool fast = change == Change::kMore || (change == Change::kTurn && sinceHalf_ + 1 < kHalfEvery);
  asked_ = firstRefresh_ ? firstMode_ : fast ? core::RefreshMode::kFast : core::RefreshMode::kHalf;
  change_ = change;
  press_ = press;
  pressToRefreshUs_ = 0;
  pressToShownUs_ = 0;
  report_ = {};
  refreshStarted_ = false;
  phase_ = Phase::kAsked;
  ResolveGlyphs();
  Hand(ahead);
}

bool GlyphPanel::Prepare() noexcept {
  if (phase_ != Phase::kIdle || firstRefresh_) {
    return false;
  }
  ResolveGlyphs();
  if (!display_.Prepare(CurrentPage())) {
    return false;
  }
  prepared_ = true;
  phase_ = Phase::kPreparing;
  return true;
}

void GlyphPanel::Hand(bool ahead) noexcept {
  if (phase_ != Phase::kAsked || (display_.Busy() && !ahead)) {
    return;
  }
  // The voltages go off as soon as it is shown: the next page is some
  // seconds away, as a rule.
  if (!display_.Show(CurrentPage(), asked_, 0)) {
    phase_ = Phase::kFailed;
    return;
  }
  // The panel is finished with what was written ahead, whether it shows that
  // page or not.
  prepared_ = false;
  phase_ = Phase::kShowing;
}

bool GlyphPanel::Writing() const noexcept {
  return phase_ == Phase::kAsked || (phase_ == Phase::kShowing && !refreshStarted_);
}

bool GlyphPanel::WorkWaiting() const noexcept {
  switch (phase_) {
    case Phase::kAsked:
      return !display_.Busy() || display_.WorkWaiting();
    case Phase::kShowing:
      return display_.WorkWaiting() || (refreshStarted_ && source_ != nullptr && source_->WorkWaiting());
    case Phase::kPreparing:
      return display_.WorkWaiting();
    case Phase::kIdle:
    case Phase::kFailed:
      break;
  }
  return false;
}

bool GlyphPanel::Busy(std::uint64_t until) noexcept {
  display_.Tick(until);
  if (display_.Failed()) {
    phase_ = Phase::kFailed;
  }
  return display_.Busy();
}

GlyphPanel::Turn GlyphPanel::Tick(std::uint64_t until, bool hurried) noexcept {
  switch (phase_) {
    case Phase::kIdle:
      return Turn::kIdle;
    case Phase::kFailed:
      return Turn::kFailed;
    case Phase::kAsked:
      // The panel finishing what came before.
      display_.Tick(until);
      if (!display_.Failed()) {
        Hand();
      }
      if (display_.Failed() || phase_ == Phase::kFailed) {
        phase_ = Phase::kFailed;
        return Turn::kFailed;
      }
      if (phase_ == Phase::kAsked) {
        return Turn::kWaiting;
      }
      break;
    case Phase::kPreparing:
      display_.Tick(until);
      if (display_.Failed()) {
        phase_ = Phase::kFailed;
        return Turn::kFailed;
      }
      if (display_.Busy()) {
        return display_.WorkWaiting() ? Turn::kWorking : Turn::kWaiting;
      }
      phase_ = Phase::kIdle;
      return Turn::kIdle;
    case Phase::kShowing:
      break;
  }
  if (hurried) {
    display_.Hurry();
  }
  display_.Tick(until);
  if (display_.Failed()) {
    phase_ = Phase::kFailed;
    return Turn::kFailed;
  }
  if (display_.Holding()) {
    if (display_.WorkWaiting()) {
      return Turn::kWorking;
    }
    if (refreshStarted_ && source_ != nullptr && source_->WorkWaiting() && clock_.NowUs() < until) {
      source_->Step();
      return Turn::kWorking;
    }
    return Turn::kWaiting;
  }
  return Shown();
}

GlyphPanel::Turn GlyphPanel::Shown() noexcept {
  report_ = display_.LastShow();
  phase_ = Phase::kIdle;
  return Turn::kShown;
}

void GlyphPanel::Page::RefreshStarted() noexcept {
  GlyphPanel& panel = owner_;
  panel.refreshStarted_ = true;
  panel.firstRefresh_ = false;
  // The panel makes a half refresh where a fast one would not be correct.
  panel.mode_ = panel.display_.LastShow().mode;
  if (panel.mode_ != core::RefreshMode::kFast) {
    panel.sinceHalf_ = 0;
  } else if (panel.change_ != Change::kMore) {
    ++panel.sinceHalf_;
  }
  if (panel.press_.atUs != 0) {
    panel.pressToRefreshUs_ = panel.clock_.NowUs() - panel.press_.atUs;
    if (panel.press_.asked) {
      BN_TRACE_TOP_SPAN_SINCE(kSpanAskedToRefresh, static_cast<std::uint32_t>(panel.press_.atUs), std::uint32_t{0});
    } else {
      BN_TRACE_TOP_SPAN_SINCE(kSpanPressToRefresh, static_cast<std::uint32_t>(panel.press_.atUs),
                              std::uint32_t{std::to_underlying(panel.press_.button)});
    }
  }
}

void GlyphPanel::Page::OnThePanel() noexcept {
  GlyphPanel& panel = owner_;
  if (panel.press_.atUs != 0) {
    panel.pressToShownUs_ = panel.clock_.NowUs() - panel.press_.atUs;
    if (panel.press_.asked) {
      BN_TRACE_TOP_SPAN_SINCE(kSpanAskedToShown, static_cast<std::uint32_t>(panel.press_.atUs), std::uint32_t{0});
    } else {
      BN_TRACE_TOP_SPAN_SINCE(kSpanPressToShown, static_cast<std::uint32_t>(panel.press_.atUs),
                              std::uint32_t{std::to_underlying(panel.press_.button)});
    }
  }
}

std::span<const std::uint8_t> GlyphPanel::Page::Strip(std::size_t index) noexcept {
  GlyphPanel& panel = owner_;
  if (!panel.band_ || index >= panel.BandCount()) {
    return {};
  }
  const Band band = panel.BandAt(index);
  panel.MakeBand(band);
  return {panel.band_.get(), std::size_t{band.rect.rows} * panel.bandRowBytes_};
}

const char* GlyphPanel::RefreshName() const noexcept {
  switch (mode_) {
    case core::RefreshMode::kFull:
      return "full refresh";
    case core::RefreshMode::kHalf:
      return "half refresh";
    case core::RefreshMode::kFast:
      return "fast refresh";
  }
  return "refresh";
}

std::size_t GlyphPanel::BandCount() const noexcept {
  const core::DisplaySize size = size_;
  if (pictureCount_ != 0 && core::IsQuarterTurn(turn_)) {
    return (std::size_t{size.width} + kBandRows - 1) / kBandRows;
  }
  return (std::size_t{size.height} + kBandRows - 1) / kBandRows;
}

GlyphPanel::Band GlyphPanel::BandAt(std::size_t index) const noexcept {
  const core::DisplaySize size = size_;
  const core::PanelTurn turn = turn_;
  // The panel receives a page with pictures from its top, which on a panel
  // turned half way round or anticlockwise is the panel's last row or column.
  const bool fromEnd =
      pictureCount_ != 0 && (turn == core::PanelTurn::kHalf || turn == core::PanelTurn::kAnticlockwise);
  const std::size_t at = fromEnd ? BandCount() - 1 - index : index;
  const std::size_t first = at * kBandRows;
  Band band;
  if (pictureCount_ != 0 && core::IsQuarterTurn(turn)) {
    band.rect =
        core::PanelRect{.firstRow = 0,
                        .rows = size.height,
                        .firstColumn = static_cast<std::uint16_t>(first),
                        .columns = static_cast<std::uint16_t>(std::min<std::size_t>(kBandRows, size.width - first))};
  } else {
    band.rect =
        core::PanelRect{.firstRow = static_cast<std::uint16_t>(first),
                        .rows = static_cast<std::uint16_t>(std::min<std::size_t>(kBandRows, size.height - first)),
                        .firstColumn = 0,
                        .columns = size.width};
  }
  // The part of the page the band shows, which depends on the panel's turn.
  const std::int32_t px0 = band.rect.firstColumn;
  const std::int32_t px1 = px0 + band.rect.columns;
  const std::int32_t py0 = band.rect.firstRow;
  const std::int32_t py1 = py0 + band.rect.rows;
  switch (turn) {
    case core::PanelTurn::kNone:
      band.x0 = px0;
      band.x1 = px1;
      band.y0 = py0;
      band.y1 = py1;
      break;
    case core::PanelTurn::kHalf:
      band.x0 = pageWidth_ - px1;
      band.x1 = pageWidth_ - px0;
      band.y0 = pageHeight_ - py1;
      band.y1 = pageHeight_ - py0;
      break;
    case core::PanelTurn::kClockwise:
      band.x0 = pageWidth_ - py1;
      band.x1 = pageWidth_ - py0;
      band.y0 = px0;
      band.y1 = px1;
      break;
    case core::PanelTurn::kAnticlockwise:
      band.x0 = py0;
      band.x1 = py1;
      band.y0 = pageHeight_ - px1;
      band.y1 = pageHeight_ - px0;
      break;
  }
  return band;
}

template <typename InkAt, typename Over>
void GlyphPanel::PutRow(const Band& band, std::int32_t x0, std::int32_t x1, std::int32_t y, InkAt inkAt,
                        Over over) noexcept {
  // The panel's pixel that shows the first pixel, and how far along the panel's
  // columns and down its rows each step along the row moves.
  std::int32_t panelX = x0;
  std::int32_t panelY = y;
  std::int32_t stepX = 1;
  std::int32_t stepY = 0;
  switch (turn_) {
    case core::PanelTurn::kNone:
      break;
    case core::PanelTurn::kHalf:
      panelX = pageWidth_ - 1 - x0;
      panelY = pageHeight_ - 1 - y;
      stepX = -1;
      break;
    case core::PanelTurn::kClockwise:
      panelX = y;
      panelY = pageWidth_ - 1 - x0;
      stepX = 0;
      stepY = -1;
      break;
    case core::PanelTurn::kAnticlockwise:
      panelX = pageHeight_ - 1 - y;
      panelY = x0;
      stepX = 0;
      stepY = 1;
      break;
  }
  // The loop stores bytes, after which the compiler would read a member
  // again, so it works from copies. The row's first byte moves by a whole row
  // at each step down, or up: a step up adds the two's complement of a row.
  std::uint8_t* const levels = band_.get();
  const std::size_t rowBytes = bandRowBytes_;
  const std::size_t rowStep = static_cast<std::size_t>(stepY) * rowBytes;
  std::size_t rowAt = static_cast<std::size_t>(panelY - band.rect.firstRow) * rowBytes;
  std::int32_t across = panelX - band.rect.firstColumn;
  for (std::int32_t x = x0; x < x1; ++x, across += stepX, rowAt += rowStep) {
    const std::uint32_t ink = inkAt(x);
    if (ink == 0) {
      continue;
    }
    const std::size_t at = rowAt + (static_cast<std::size_t>(across) / 4);
    const unsigned shift = 6U - ((static_cast<unsigned>(across) % 4) * 2);
    const std::uint32_t byte = levels[at];
    const std::uint32_t there = (byte >> shift) & 3U;
    const std::uint32_t becomes = over(there, ink);
    if (becomes != there) {
      levels[at] = static_cast<std::uint8_t>((byte & ~(3U << shift)) | (becomes << shift));
    }
  }
}

void GlyphPanel::MakeBand(const Band& band) noexcept {
  bandRowBytes_ = core::PixelRowBytes(band.rect.columns, kLevels);
  const std::size_t bytes = std::size_t{band.rect.rows} * bandRowBytes_;
  std::fill(band_.get(), band_.get() + bytes, kPaperByte);
  for (std::size_t i = 0; i < placedCount_; ++i) {
    // A copy, which the compiler need not read again after each byte stored.
    const Placed placed = placed_[i];
    const std::int32_t left = std::max<std::int32_t>(placed.x, band.x0);
    const std::int32_t right = std::min<std::int32_t>(placed.x + placed.width, band.x1);
    const std::int32_t above = std::max<std::int32_t>(placed.y, band.y0);
    const std::int32_t below = std::min<std::int32_t>(placed.y + placed.height, band.y1);
    if (left >= right || above >= below) {
      continue;
    }
    if (placed.kind == Placed::Kind::kInk || placed.kind == Placed::Kind::kInvert) {
      for (std::int32_t y = above; y < below; ++y) {
        if (placed.kind == Placed::Kind::kInk) {
          PutRow(band, left, right, y, [ink = std::uint32_t{placed.ink}](std::int32_t) { return ink; }, kDarker);
        } else {
          PutRow(band, left, right, y, [](std::int32_t) { return std::uint32_t{kBlack}; }, kInverted);
        }
      }
      continue;
    }
    draw::Glyph glyph;
    glyph.width = placed.width;
    glyph.height = placed.height;
    const std::size_t pictureBytes = draw::PictureBytes(placed.width, placed.height);
    if (placed.kind == Placed::Kind::kStored) {
      if (source_ == nullptr) {
        continue;
      }
      const auto pictures = source_->Picture(placed.picture);
      if (pictures.size() < pictureBytes) {
        // A missing picture must not turn a letter into a space.
        for (auto y = above; y < below; ++y) {
          const bool edge = y == placed.y || y == placed.y + placed.height - 1;
          PutRow(
              band, left, right, y,
              [edge, &placed](std::int32_t x) {
                return edge || x == placed.x || x == placed.x + placed.width - 1 ? kBlack : 0U;
              },
              kDarker);
        }
        continue;
      }
      glyph.picture = pictures.first(pictureBytes);
    } else if (placed.kind == Placed::Kind::kSpare) {
      const auto end = placementLimit_ * sizeof(Placed);
      if (!source_ || placed.picture < end - source_->spare_.Used() || placed.picture > end ||
          pictureBytes > end - placed.picture) {
        continue;
      }
      glyph.picture = {reinterpret_cast<const std::uint8_t*>(placed_.get()) + placed.picture, pictureBytes};
    } else if (placed.kind == Placed::Kind::kBitmap) {
      if (placed.picture > bitmaps_.size() || pictureBytes > bitmaps_.size() - placed.picture) {
        continue;
      }
      glyph.picture = bitmaps_.subspan(placed.picture, pictureBytes);
    } else {
      glyph.picture = fonts_.Bytes(placed.picture, pictureBytes);
    }
    if (glyph.picture.empty()) {
      continue;  // Its face is no longer held: none of it can be read.
    }
    const std::int32_t glyphLeft = placed.x;
    for (std::int32_t y = above; y < below; ++y) {
      const auto glyphY = static_cast<std::uint32_t>(y - placed.y);
      PutRow(
          band, left, right, y,
          [&glyph, glyphLeft, glyphY](std::int32_t x) {
            return glyph.Ink(static_cast<std::uint32_t>(x - glyphLeft), glyphY);
          },
          kDarker);
    }
  }
  // The pictures' rows that fall in the band, each requested once, in the order
  // of the page's rows, since the bands come in that order.
  for (std::size_t i = 0; i < pictureCount_; ++i) {
    const Box box = boxes_[i];
    const std::int32_t left = std::max<std::int32_t>(box.left, band.x0);
    const std::int32_t right = std::min<std::int32_t>(box.left + box.width, band.x1);
    const std::int32_t above = std::max<std::int32_t>(box.top, band.y0);
    const std::int32_t below = std::min<std::int32_t>(box.top + box.height, band.y1);
    if (left >= right || above >= below) {
      continue;
    }
    const std::span<std::uint8_t> row(pictureRow_.get(), box.width);
    for (std::int32_t y = above; y < below; ++y) {
      if (!pictureRows_->Row(box.index, static_cast<std::uint32_t>(y - box.top), row)) {
        continue;
      }
      PutRow(
          band, left, right, y,
          [row, boxLeft = box.left](std::int32_t x) { return row[static_cast<std::size_t>(x - boxLeft)] & 3U; },
          kDarker);
    }
  }
}

}  // namespace bn::ui

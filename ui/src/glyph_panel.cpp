#include "ui/glyph_panel.h"

#include <algorithm>
#include <new>
#include <utility>

#include "core/trace.h"
#include "draw/fixed.h"
#include "ui/trace_ids.h"

namespace bn::ui {

namespace {

// The number of levels of a page's pixels.
constexpr std::uint32_t kLevels = 4;

}  // namespace

GlyphPanel::GlyphPanel(core::Display& display, core::Clock& clock, const draw::FontImage& fonts) noexcept
    : display_(display), clock_(clock), fonts_(fonts) {}

bool GlyphPanel::Start() noexcept {
  if (!display_.Start()) {
    phase_ = Phase::kFailed;
    return false;
  }
  size_ = display_.Size();
  turn_ = display_.ReadingTurn();
  const core::DisplaySize size = size_;
  const bool quarter = core::IsQuarterTurn(turn_);
  pageWidth_ = quarter ? size.height : size.width;
  pageHeight_ = quarter ? size.width : size.height;
  // A band is kBandRows of the panel's rows, or of its columns if the page has
  // a picture and the panel is turned a quarter (BandAt()).
  const auto largestBand = [&size, quarter](std::uint32_t levels) {
    const std::size_t rows = kBandRows * core::PixelRowBytes(size.width, levels);
    const std::size_t columns = quarter ? size.height * core::PixelRowBytes(kBandRows, levels) : 0;
    return std::max(rows, columns);
  };
  inkWords_ = InkBand::WordsFor(pageWidth_, kBandRows);
  if (quarter) {
    inkWords_ = std::max(inkWords_, InkBand::WordsFor(kBandRows, pageHeight_));
  }
  levelBytes_ = largestBand(2) <= display_.MostPlaneStripBytes() ? 0 : largestBand(kLevels);
  if (!Allocate()) {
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
  // The row nearest the top or bottom of the page needs the largest inset.
  // SquareRoot() rounds down, so the inset rounds up.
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
  // The refresh that failed may have left part of a page on the panel.
  firstMode_ = core::RefreshMode::kFull;
  sinceHalf_ = 0;
  return true;
}

void GlyphPanel::LetGo() noexcept {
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
    // The panel would show what it wrote ahead if it received the same object
    // again (pages_).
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
  ink_.reset();
  levels_.reset();
  pictureRow_.reset();
}

bool GlyphPanel::TakeMemoryBack() noexcept { return Allocate(); }

bool GlyphPanel::Allocate() noexcept {
  if (!placed_) {
    placed_.reset(new (std::nothrow) Placed[placementLimit_]);
  }
  if (!ink_) {
    ink_.reset(new (std::nothrow) std::uint32_t[inkWords_]);
  }
  if (!levels_ && levelBytes_ != 0) {
    levels_.reset(new (std::nothrow) std::uint8_t[levelBytes_]);
  }
  if (!pictureRow_) {
    pictureRow_.reset(new (std::nothrow) std::uint8_t[pageWidth_]);
  }
  return placed_ && ink_ && (levels_ || levelBytes_ == 0) && pictureRow_;
}

void GlyphPanel::GiveUp() noexcept {
  if (Writing()) {
    LetGo();
  }
}

void GlyphPanel::Place(const draw::Glyph& glyph, std::int32_t pen, std::int32_t baseline) noexcept {
  if (glyph.picture.empty()) {
    return;  // A space, for example.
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
  Changing();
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
  Changing();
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
  Changing();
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
  Changing();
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
  // A glyph source may have put other objects here for the previous page.
  std::construct_at(placed_.get() + placedCount_++, placed);
}

void GlyphPanel::Show(Change change, Press press) noexcept {
  if (phase_ == Phase::kFailed) {
    return;
  }
  // In kPreparing, the panel is writing this page and no other, because a
  // change to the list stops the writing. The panel accepts the page although
  // it is busy, and continues the writing if it can (core::Display::Show()).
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
  // The 0 switches the drive voltages off as soon as the panel has shown the
  // page, because the reader usually stays on a page for many seconds.
  if (!display_.Show(CurrentPage(), asked_, 0)) {
    phase_ = Phase::kFailed;
    return;
  }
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
      // The panel finishes its earlier work first.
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
  // The panel makes a half refresh if a fast one would not be correct.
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
  if (!panel.ink_ || !panel.levels_ || index >= panel.BandCount()) {
    return {};
  }
  const Band band = panel.BandAt(index);
  const std::span<std::uint8_t> levels(panel.levels_.get(),
                                       band.rect.rows * core::PixelRowBytes(band.rect.columns, kLevels));
  panel.DrawBand(band).Levels(levels);
  return levels;
}

core::StripBits GlyphPanel::Page::WriteBits(std::size_t index, std::span<const core::PlaneStrip> planes) noexcept {
  GlyphPanel& panel = owner_;
  if (!panel.ink_ || index >= panel.BandCount()) {
    return core::StripBits::kNotWritten;
  }
  const InkBand ink = panel.DrawBand(panel.BandAt(index));
  for (const core::PlaneStrip& plane : planes) {
    ink.Bits(plane.rule, plane.bits);
  }
  return ink.HasGray() ? core::StripBits::kGrays : core::StripBits::kNoGrays;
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
  // The bands of a page with pictures go from the top of the page down. On a
  // panel turned half way or anticlockwise, the top of the page is the panel's
  // last row or column.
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
  // The part of the page in the band.
  const std::int32_t px0 = band.rect.firstColumn;
  const std::int32_t px1 = px0 + band.rect.columns;
  const std::int32_t py0 = band.rect.firstRow;
  const std::int32_t py1 = py0 + band.rect.rows;
  switch (turn) {
    case core::PanelTurn::kNone:
      band.page = {.left = px0, .top = py0, .right = px1, .bottom = py1};
      break;
    case core::PanelTurn::kHalf:
      band.page = {
          .left = pageWidth_ - px1, .top = pageHeight_ - py1, .right = pageWidth_ - px0, .bottom = pageHeight_ - py0};
      break;
    case core::PanelTurn::kClockwise:
      band.page = {.left = pageWidth_ - py1, .top = px0, .right = pageWidth_ - py0, .bottom = px1};
      break;
    case core::PanelTurn::kAnticlockwise:
      band.page = {.left = py0, .top = pageHeight_ - px1, .right = py1, .bottom = pageHeight_ - px0};
      break;
  }
  return band;
}

InkBand GlyphPanel::DrawBand(const Band& band) noexcept {
  InkBand ink({ink_.get(), inkWords_}, band.page, turn_);
  for (const Placed& placed : Glyphs()) {
    const PageRect rect{
        .left = placed.x, .top = placed.y, .right = placed.x + placed.width, .bottom = placed.y + placed.height};
    if (!ink.Reaches(rect)) {
      continue;
    }
    if (placed.kind == Placed::Kind::kInk) {
      ink.Fill(rect, placed.ink);
      continue;
    }
    if (placed.kind == Placed::Kind::kInvert) {
      ink.Invert(rect);
      continue;
    }
    const auto bitmap = BitmapOf(placed);
    if (!bitmap) {
      // Draw a hollow box, so that a missing letter does not look like a space.
      ink.Fill({.left = rect.left, .top = rect.top, .right = rect.right, .bottom = rect.top + 1}, kBlack);
      ink.Fill({.left = rect.left, .top = rect.bottom - 1, .right = rect.right, .bottom = rect.bottom}, kBlack);
      ink.Fill({.left = rect.left, .top = rect.top, .right = rect.left + 1, .bottom = rect.bottom}, kBlack);
      ink.Fill({.left = rect.right - 1, .top = rect.top, .right = rect.right, .bottom = rect.bottom}, kBlack);
    } else if (!bitmap->empty()) {
      ink.DrawBitmap(*bitmap, rect);
    }
  }
  DrawPictures(band, ink);
  return ink;
}

void GlyphPanel::DrawPictures(const Band& band, InkBand& ink) noexcept {
  // Request each row of a picture once and in order, because pictureRows_ may
  // read the rows from the card in sequence. The order holds because BandAt()
  // returns the bands of such a page from the top down.
  for (const Box& box : std::span(boxes_).first(pictureCount_)) {
    const PageRect rect{
        .left = box.left, .top = box.top, .right = box.left + box.width, .bottom = box.top + box.height};
    if (!ink.Reaches(rect)) {
      continue;
    }
    const std::span<std::uint8_t> row(pictureRow_.get(), box.width);
    const std::int32_t bottom = std::min<std::int32_t>(rect.bottom, band.page.bottom);
    for (std::int32_t y = std::max<std::int32_t>(rect.top, band.page.top); y < bottom; ++y) {
      if (pictureRows_->Row(box.index, static_cast<std::uint32_t>(y - box.top), row)) {
        ink.DrawRow(row, box.left, y);
      }
    }
  }
}

std::optional<std::span<const std::uint8_t>> GlyphPanel::BitmapOf(const Placed& placed) const noexcept {
  const std::size_t bytes = draw::PictureBytes(placed.width, placed.height);
  switch (placed.kind) {
    case Placed::Kind::kStored: {
      if (source_ == nullptr) {
        break;
      }
      const auto bitmap = source_->Picture(placed.picture);
      if (bitmap.size() < bytes) {
        return std::nullopt;
      }
      return bitmap.first(bytes);
    }
    case Placed::Kind::kSpare: {
      const auto end = placementLimit_ * sizeof(Placed);
      if (source_ == nullptr || placed.picture < end - source_->spare_.Used() || placed.picture > end ||
          bytes > end - placed.picture) {
        break;
      }
      return std::span(reinterpret_cast<const std::uint8_t*>(placed_.get()) + placed.picture, bytes);
    }
    case Placed::Kind::kBitmap:
      if (placed.picture > bitmaps_.size() || bytes > bitmaps_.size() - placed.picture) {
        break;
      }
      return bitmaps_.subspan(placed.picture, bytes);
    case Placed::Kind::kGlyph:
      return fonts_.Bytes(placed.picture, bytes);
    case Placed::Kind::kInk:
    case Placed::Kind::kInvert:
      break;
  }
  return std::span<const std::uint8_t>{};
}

}  // namespace bn::ui

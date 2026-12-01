#include "reader/glyph_panel.h"

#include <algorithm>
#include <new>

#include "core/trace.h"
#include "hw/plane_controller.h"
#include "reader/trace_ids.h"

namespace bn::reader {

namespace {

// On a panel of two levels, a pixel is black with this much ink of three,
// or more.
constexpr std::uint32_t kBlackInk = 2;
// The levels of ink the gray pass makes gray: light, and dark.
constexpr std::uint32_t kLightInk = 1;
constexpr std::uint32_t kDarkInk = 2;

bool Quarter(core::PanelTurn turn) noexcept {
  return turn == core::PanelTurn::kClockwise || turn == core::PanelTurn::kAnticlockwise;
}

// The bytes of each of the panel's rows that a band of the page's rows is,
// on a panel turned a quarter.
constexpr std::size_t kBandBytes = GlyphPanel::kBandRows / 8;

}  // namespace

GlyphPanel::GlyphPanel(hw::PlaneController& display, core::Clock& clock, const draw::FontImage& fonts) noexcept
    : display_(display), clock_(clock), fonts_(fonts) {}

bool GlyphPanel::Start() noexcept {
  if (!display_.Start()) {
    phase_ = Phase::kFailed;
    return false;
  }
  grays_ = display_.Levels() >= 4;
  const core::DisplaySize size = display_.Size();
  const bool quarter = Quarter(display_.ReadingTurn());
  pageWidth_ = quarter ? size.height : size.width;
  pageHeight_ = quarter ? size.width : size.height;
  // A band of the panel's rows, or, turned a quarter, of the page's: a
  // window of kBandBytes of each of the panel's rows.
  std::size_t inkBytes = size.RowBytes() * 2 * kBandRows;
  std::size_t bitBytes = size.RowBytes() * kBandRows;
  if (quarter) {
    inkBytes = std::max<std::size_t>(inkBytes, std::size_t{size.height} * (kBandBytes * 2));
    bitBytes = std::max<std::size_t>(bitBytes, std::size_t{size.height} * kBandBytes);
  }
  placed_.reset(new (std::nothrow) Placed[kMostGlyphs]);
  ink_.reset(new (std::nothrow) std::uint8_t[inkBytes]);
  bits_.reset(new (std::nothrow) std::uint8_t[bitBytes]);
  gray_.reset(new (std::nothrow) std::uint8_t[bitBytes]);
  pictureRow_.reset(new (std::nothrow) std::uint8_t[pageWidth_]);
  if (!placed_ || !ink_ || !bits_ || !gray_ || !pictureRow_) {
    phase_ = Phase::kFailed;
    return false;
  }
  phase_ = Phase::kIdle;
  sinceUs_ = clock_.NowUs();
  // Both planes are white, and the panel shows what it showed before.
  oldKnown_ = false;
  fastPowered_ = false;
  sinceHalf_ = 0;
  return true;
}

void GlyphPanel::Clear() noexcept {
  placedCount_ = 0;
  leftOut_ = 0;
  pictureCount_ = 0;
  if (phase_ == Phase::kOldPlane) {
    // The page the old-image plane was being written with again is gone.
    phase_ = Phase::kIdle;
  }
  GiveUp();
}

void GlyphPanel::GiveUp() noexcept {
  if (phase_ == Phase::kWriting) {
    phase_ = Phase::kIdle;
  }
}

void GlyphPanel::Place(const draw::Glyph& glyph, std::int32_t pen, std::int32_t baseline) noexcept {
  if (glyph.picture.empty()) {
    return;  // A space, or the like: nothing to draw.
  }
  Keep(Placed{.width = glyph.width, .height = glyph.height, .own = false, .picture = glyph.pictureAt}, pen + glyph.left,
       baseline - glyph.top);
}

void GlyphPanel::PlaceOwn(std::uint32_t at, std::uint8_t width, std::uint8_t height, std::int32_t left,
                          std::int32_t top) noexcept {
  if (width == 0 || height == 0) {
    return;
  }
  Keep(Placed{.width = width, .height = height, .own = true, .picture = at}, left, top);
}

bool GlyphPanel::PlacePicture(std::uint32_t index, std::int32_t left, std::int32_t top, std::uint16_t width,
                              std::uint16_t height) noexcept {
  if (phase_ == Phase::kOldPlane) {
    // It would be a page other than the one shown.
    phase_ = Phase::kIdle;
  }
  if (pictureRows_ == nullptr || pictureCount_ == kMostPictures || width == 0 || height == 0 || width > pageWidth_) {
    return false;
  }
  if (left >= pageWidth_ || top >= pageHeight_ || left + width <= 0 || top + height <= 0) {
    return true;  // None of it is on the page.
  }
  boxes_[pictureCount_++] = Box{.index = index, .left = left, .top = top, .width = width, .height = height};
  return true;
}

void GlyphPanel::Keep(Placed placed, std::int32_t left, std::int32_t top) noexcept {
  if (phase_ == Phase::kOldPlane) {
    // It would be a page other than the one shown.
    phase_ = Phase::kIdle;
  }
  if (!placed_ || left >= pageWidth_ || top >= pageHeight_ || left + placed.width <= 0 || top + placed.height <= 0 ||
      left > INT16_MAX || top > INT16_MAX || left < INT16_MIN || top < INT16_MIN) {
    return;  // None of it is on the page.
  }
  if (placedCount_ == kMostGlyphs) {
    ++leftOut_;
    return;
  }
  placed.x = static_cast<std::int16_t>(left);
  placed.y = static_cast<std::int16_t>(top);
  placed_[placedCount_++] = placed;
}

void GlyphPanel::Show(std::uint64_t now, Change change, Press press) noexcept {
  if (phase_ == Phase::kFailed) {
    return;
  }
  fast_ = !firstRefresh_ && oldKnown_ && change == Change::kTurn && sinceHalf_ + 1 < kHalfEvery;
  if (!fast_) {
    oldKnown_ = false;  // Both planes are written for it.
  }
  press_ = press;
  graySeen_ = false;
  grayNext_ = false;
  grayNote_ = nullptr;
  planesUs_ = 0;
  refreshUs_ = 0;
  grayPlanesUs_ = 0;
  grayPassUs_ = 0;
  oldPlaneUs_ = 0;
  oldPlaneWritten_ = false;
  pressToRefreshUs_ = 0;
  pressToShownUs_ = 0;
  band_ = 0;
  phase_ = Phase::kWriting;
  sinceUs_ = now;
}

bool GlyphPanel::Busy(std::uint64_t now) noexcept {
  if (!display_.Busy()) {
    return false;
  }
  if (now - sinceUs_ > kGiveUpUs) {
    phase_ = Phase::kFailed;
  }
  return true;
}

GlyphPanel::Turn GlyphPanel::Tick(std::uint64_t now, std::uint64_t until, bool hurried) noexcept {
  switch (phase_) {
    case Phase::kIdle:
      return Turn::kIdle;

    case Phase::kFailed:
      return Turn::kFailed;

    case Phase::kWriting: {
      const bool written = WriteBands(fast_ ? Bands::kNew : Bands::kBoth, until);
      const std::uint64_t after = clock_.NowUs();
      planesUs_ += after - now;
      if (written) {
        StartRefresh(after);
      }
      if (phase_ == Phase::kFailed) {
        return Turn::kFailed;
      }
      return written ? Turn::kWaiting : Turn::kWorking;
    }

    case Phase::kRefreshing:
      if (Busy(now)) {
        return phase_ == Phase::kFailed ? Turn::kFailed : Turn::kWaiting;
      }
      refreshUs_ = now - sinceUs_;
      if (press_.atUs != 0) {
        pressToShownUs_ = now - press_.atUs;
        BN_TRACE_TOP_SPAN_SINCE(kSpanPressToShown, static_cast<std::uint32_t>(press_.atUs),
                                static_cast<std::uint32_t>(press_.button));
      }
      if (grayNext_) {
        grayNext_ = false;
        // Something else asked for while the refresh went on is not kept
        // waiting for this page's grays.
        if (hurried) {
          return WithoutGrays("something else was asked for", now);
        }
        band_ = 0;
        phase_ = Phase::kGraying;
        oldKnown_ = false;  // The planes are to hold the marks of the grays.
        sinceUs_ = now;
        return Turn::kWorking;
      }
      return OnThePanel(now);

    case Phase::kGraying: {
      if (hurried) {
        return WithoutGrays("something else was asked for", now);
      }
      const bool written = WriteBands(Bands::kGrayMarks, until);
      const std::uint64_t after = clock_.NowUs();
      grayPlanesUs_ += after - now;
      if (phase_ == Phase::kFailed) {
        return Turn::kFailed;
      }
      if (!written) {
        return Turn::kWorking;
      }
      if (!display_.StartGrayRefresh(hw::AfterRefresh::kPowerOff)) {
        return WithoutGrays("the panel would not start the gray pass", after);
      }
      PoweringOff();
      phase_ = Phase::kGrayRefreshing;
      sinceUs_ = after;
      return Turn::kWaiting;
    }

    case Phase::kGrayRefreshing:
      if (Busy(now)) {
        return phase_ == Phase::kFailed ? Turn::kFailed : Turn::kWaiting;
      }
      grayPassUs_ = now - sinceUs_;
      grayShown_ = true;
      return OnThePanel(now);

    case Phase::kOldPlane: {
      // Nothing can be written until the voltages are off.
      if (Busy(now)) {
        return phase_ == Phase::kFailed ? Turn::kFailed : Turn::kWaiting;
      }
      const bool written = WriteBands(Bands::kOld, until);
      const std::uint64_t after = clock_.NowUs();
      oldPlaneUs_ += after - now;
      if (phase_ == Phase::kFailed) {
        return Turn::kFailed;
      }
      if (!written) {
        return Turn::kWorking;
      }
      oldKnown_ = true;
      oldPlaneWritten_ = true;
      return Shown(after);
    }
  }
  return Turn::kIdle;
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
  const core::DisplaySize size = display_.Size();
  if (pictureCount_ != 0 && Quarter(display_.ReadingTurn())) {
    return (size.RowBytes() + kBandBytes - 1) / kBandBytes;
  }
  return (std::size_t{size.height} + kBandRows - 1) / kBandRows;
}

GlyphPanel::Band GlyphPanel::BandAt(std::size_t index) const noexcept {
  const core::DisplaySize size = display_.Size();
  const core::PanelTurn turn = display_.ReadingTurn();
  // A page with pictures is written from its top, which on a panel turned
  // half way round or anticlockwise is the panel's last row or column.
  const bool fromEnd =
      pictureCount_ != 0 && (turn == core::PanelTurn::kHalf || turn == core::PanelTurn::kAnticlockwise);
  const std::size_t at = fromEnd ? BandCount() - 1 - index : index;
  Band band;
  if (pictureCount_ != 0 && Quarter(turn)) {
    const std::size_t first = at * kBandBytes;
    band.window = hw::DisplayWindow{.firstRow = 0,
                                    .rows = size.height,
                                    .firstByte = static_cast<std::uint16_t>(first),
                                    .bytes = static_cast<std::uint16_t>(std::min(kBandBytes, size.RowBytes() - first))};
  } else {
    const std::size_t first = at * kBandRows;
    band.window =
        hw::DisplayWindow{.firstRow = static_cast<std::uint16_t>(first),
                          .rows = static_cast<std::uint16_t>(std::min<std::size_t>(kBandRows, size.height - first)),
                          .firstByte = 0,
                          .bytes = static_cast<std::uint16_t>(size.RowBytes())};
  }
  // The part of the page the window shows, which way depending on how the
  // panel is turned.
  const std::int32_t px0 = std::int32_t{band.window.firstByte} * 8;
  const std::int32_t px1 = std::min<std::int32_t>(px0 + (std::int32_t{band.window.bytes} * 8), size.width);
  const std::int32_t py0 = band.window.firstRow;
  const std::int32_t py1 = py0 + band.window.rows;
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

void GlyphPanel::PutInk(const Band& band, std::int32_t x, std::int32_t y, std::uint32_t ink) noexcept {
  // The pixel of the panel that shows this pixel of the page.
  std::int32_t panelX = x;
  std::int32_t panelY = y;
  switch (display_.ReadingTurn()) {
    case core::PanelTurn::kNone:
      break;
    case core::PanelTurn::kHalf:
      panelX = pageWidth_ - 1 - x;
      panelY = pageHeight_ - 1 - y;
      break;
    case core::PanelTurn::kClockwise:
      panelX = y;
      panelY = pageWidth_ - 1 - x;
      break;
    case core::PanelTurn::kAnticlockwise:
      panelX = pageHeight_ - 1 - y;
      panelY = x;
      break;
  }
  const auto across = static_cast<std::size_t>(panelX - (std::int32_t{band.window.firstByte} * 8));
  const std::size_t at = (static_cast<std::size_t>(panelY - band.window.firstRow) * inkRowBytes_) + (across / 4);
  const unsigned shift = 6U - ((static_cast<unsigned>(across) % 4) * 2);
  // The darker, where glyphs meet.
  if (ink > ((std::uint32_t{ink_[at]} >> shift) & 3U)) {
    ink_[at] = static_cast<std::uint8_t>((ink_[at] & ~(3U << shift)) | (ink << shift));
  }
}

void GlyphPanel::MakeBand(const Band& band) noexcept {
  inkRowBytes_ = std::size_t{band.window.bytes} * 2;
  std::fill(ink_.get(), ink_.get() + (std::size_t{band.window.rows} * inkRowBytes_), std::uint8_t{0});
  for (std::size_t i = 0; i < placedCount_; ++i) {
    const Placed& placed = placed_[i];
    const std::int32_t left = std::max<std::int32_t>(placed.x, band.x0);
    const std::int32_t right = std::min<std::int32_t>(placed.x + placed.width, band.x1);
    const std::int32_t above = std::max<std::int32_t>(placed.y, band.y0);
    const std::int32_t below = std::min<std::int32_t>(placed.y + placed.height, band.y1);
    if (left >= right || above >= below) {
      continue;
    }
    draw::Glyph glyph;
    glyph.width = placed.width;
    glyph.height = placed.height;
    const std::size_t bytes = draw::PictureBytes(placed.width, placed.height);
    if (placed.own) {
      if (placed.picture > own_.size() || bytes > own_.size() - placed.picture) {
        continue;  // It is not among the owner's pictures.
      }
      glyph.picture = own_.subspan(placed.picture, bytes);
    } else {
      glyph.picture = fonts_.Bytes(placed.picture, bytes);
    }
    if (glyph.picture.empty()) {
      continue;  // Its face is no longer held: nothing of it can be read.
    }
    for (std::int32_t y = above; y < below; ++y) {
      for (std::int32_t x = left; x < right; ++x) {
        const std::uint32_t ink =
            glyph.Ink(static_cast<std::uint32_t>(x - placed.x), static_cast<std::uint32_t>(y - placed.y));
        if (ink != 0) {
          PutInk(band, x, y, ink);
        }
      }
    }
  }
  // The pictures' rows that fall in the band, each asked for once, and in
  // the order of the page's rows, since the bands are.
  for (std::size_t i = 0; i < pictureCount_; ++i) {
    const Box& box = boxes_[i];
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
      for (std::int32_t x = left; x < right; ++x) {
        const std::uint32_t ink = row[static_cast<std::size_t>(x - box.left)] & 3U;
        if (ink != 0) {
          PutInk(band, x, y, ink);
        }
      }
    }
  }
}

bool GlyphPanel::WriteBands(Bands bands, std::uint64_t until) noexcept {
  const bool grays = bands == Bands::kGrayMarks;
  const bool toNew = bands != Bands::kOld;
  const bool toOld = bands != Bands::kNew;
  const core::DisplaySize size = display_.Size();
  // For black and white: black wherever there is ink, if grays are to
  // follow, and where there is more ink than not if they are not.
  const std::uint32_t blackInk = grays_ ? kLightInk : kBlackInk;
  const std::size_t count = BandCount();
  do {
    if (band_ >= count) {
      return true;
    }
    const Band band = BandAt(band_);
    MakeBand(band);
    const std::size_t rows = band.window.rows;
    const std::size_t rowBytes = band.window.bytes;
    const std::size_t left = std::size_t{band.window.firstByte} * 8;
    const std::span<std::uint8_t> bits(bits_.get(), rows * rowBytes);
    const std::span<std::uint8_t> either(gray_.get(), rows * rowBytes);
    // A set bit is white, in black and white, and marks a gray among the
    // marks: in the new-image plane the dark grays, in the old every gray.
    std::fill(bits.begin(), bits.end(), grays ? std::uint8_t{0} : std::uint8_t{0xFF});
    std::fill(either.begin(), either.end(), std::uint8_t{0});
    for (std::size_t row = 0; row < rows; ++row) {
      const std::uint8_t* inkRow = ink_.get() + (row * inkRowBytes_);
      const std::size_t rowAt = row * rowBytes;
      for (std::size_t four = 0; four < inkRowBytes_; ++four) {
        if (inkRow[four] == 0) {
          continue;  // Four pixels of paper, as most are.
        }
        for (unsigned pixel = 0; pixel < 4; ++pixel) {
          const std::uint32_t ink = (std::uint32_t{inkRow[four]} >> (6U - (pixel * 2))) & 3U;
          const std::size_t x = (four * 4) + pixel;
          if (ink == 0 || left + x >= size.width) {
            continue;
          }
          const auto mask = static_cast<std::uint8_t>(0x80U >> (x % 8));
          const std::size_t at = rowAt + (x / 8);
          const bool gray = ink == kLightInk || ink == kDarkInk;
          if (!grays) {
            graySeen_ = graySeen_ || gray;
            if (ink >= blackInk) {
              bits[at] = static_cast<std::uint8_t>(std::uint32_t{bits[at]} & ~std::uint32_t{mask});
            }
          } else if (gray) {
            either[at] = static_cast<std::uint8_t>(either[at] | mask);
            if (ink == kDarkInk) {
              bits[at] = static_cast<std::uint8_t>(bits[at] | mask);
            }
          }
        }
      }
    }
    const std::span<const std::uint8_t> old = grays ? either : bits;
    // A band of whole rows is written as rows, and a window of them as one.
    const bool whole = rowBytes == size.RowBytes();
    const auto write = [&](hw::DisplayPlane plane, std::span<const std::uint8_t> bytes) {
      return whole ? display_.WriteRows(plane, band.window.firstRow, bytes)
                   : display_.WriteWindow(plane, band.window, bytes);
    };
    if ((toNew && !write(hw::DisplayPlane::kNew, bits)) || (toOld && !write(hw::DisplayPlane::kOld, old))) {
      phase_ = Phase::kFailed;
      return false;
    }
    ++band_;
  } while (clock_.NowUs() < until);
  return band_ >= count;
}

void GlyphPanel::StartRefresh(std::uint64_t now) noexcept {
  mode_ = firstRefresh_ ? core::RefreshMode::kFull : fast_ ? core::RefreshMode::kFast : core::RefreshMode::kHalf;
  // The voltages are kept up for a gray pass to follow, which a page with
  // no gray in it has no need of.
  grayNext_ = grays_ && graySeen_;
  const hw::AfterRefresh after = grayNext_ ? hw::AfterRefresh::kStayPowered : hw::AfterRefresh::kPowerOff;
  if (!display_.StartRefresh(mode_, after)) {
    phase_ = Phase::kFailed;
    return;
  }
  if (press_.atUs != 0) {
    pressToRefreshUs_ = now - press_.atUs;
    BN_TRACE_TOP_SPAN_SINCE(kSpanPressToRefresh, static_cast<std::uint32_t>(press_.atUs),
                            static_cast<std::uint32_t>(press_.button));
  }
  // Once it is over, the old-image plane holds the page as the new one
  // does: after a fast refresh, which swaps the planes or copies the new
  // into the old, as after a half or full one, for which both were written.
  oldKnown_ = true;
  if (mode_ == core::RefreshMode::kFast) {
    fastPowered_ = true;
    ++sinceHalf_;
  } else {
    sinceHalf_ = 0;
  }
  if (after == hw::AfterRefresh::kPowerOff) {
    PoweringOff();
  }
  firstRefresh_ = false;
  grayShown_ = false;
  phase_ = Phase::kRefreshing;
  sinceUs_ = now;
}

void GlyphPanel::PoweringOff() noexcept {
  // A panel that swaps its planes puts them back, as it switches off, as
  // they were when the voltages came on: after a fast refresh, perhaps a
  // page behind. One that copies the new image into the old changes
  // neither.
  if (fastPowered_ && display_.PlanesKept() == hw::PlaneKeeping::kSwapping) {
    oldKnown_ = false;
  }
  fastPowered_ = false;
}

GlyphPanel::Turn GlyphPanel::WithoutGrays(const char* why, std::uint64_t now) noexcept {
  grayNote_ = why;
  // The voltages were kept up for the gray pass.
  if (!display_.PowerOff()) {
    phase_ = Phase::kFailed;
    return Turn::kFailed;
  }
  PoweringOff();
  sinceUs_ = now;
  return OnThePanel(now);
}

GlyphPanel::Turn GlyphPanel::OnThePanel(std::uint64_t now) noexcept {
  if (oldKnown_) {
    return Shown(now);
  }
  // Written while the page's list is here to make it from, and before
  // anything else is asked of the panel.
  band_ = 0;
  phase_ = Phase::kOldPlane;
  sinceUs_ = now;
  return Turn::kWorking;
}

GlyphPanel::Turn GlyphPanel::Shown(std::uint64_t now) noexcept {
  phase_ = Phase::kIdle;
  sinceUs_ = now;
  return Turn::kShown;
}

}  // namespace bn::reader

#include "reader/glyph_panel.h"

#include <algorithm>
#include <new>

#include "core/trace.h"
#include "reader/trace_ids.h"

namespace bn::reader {

namespace {

// On a panel of two levels, a pixel is black with this much ink of three,
// or more.
constexpr std::uint32_t kBlackInk = 2;
// The levels of ink the gray pass makes gray: light, and dark.
constexpr std::uint32_t kLightInk = 1;
constexpr std::uint32_t kDarkInk = 2;

}  // namespace

GlyphPanel::GlyphPanel(core::Display& display, core::Clock& clock, const draw::FontImage& fonts) noexcept
    : display_(display), clock_(clock), fonts_(fonts) {}

bool GlyphPanel::Start() noexcept {
  if (!display_.Start()) {
    phase_ = Phase::kFailed;
    return false;
  }
  grays_ = display_.Levels() >= 4;
  const core::DisplaySize size = display_.Size();
  const core::PanelTurn turn = display_.ReadingTurn();
  const bool quarter = turn == core::PanelTurn::kClockwise || turn == core::PanelTurn::kAnticlockwise;
  pageWidth_ = quarter ? size.height : size.width;
  pageHeight_ = quarter ? size.width : size.height;
  inkRowBytes_ = (static_cast<std::size_t>(size.width) + 3) / 4;
  placed_.reset(new (std::nothrow) Placed[kMostGlyphs]);
  ink_.reset(new (std::nothrow) std::uint8_t[inkRowBytes_ * kBandRows]);
  bits_.reset(new (std::nothrow) std::uint8_t[size.RowBytes() * kBandRows]);
  gray_.reset(new (std::nothrow) std::uint8_t[size.RowBytes() * kBandRows]);
  if (!placed_ || !ink_ || !bits_ || !gray_) {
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
  bandTop_ = 0;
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
        bandTop_ = 0;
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
      if (!display_.StartGrayRefresh(core::AfterRefresh::kPowerOff)) {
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

std::size_t GlyphPanel::MakeBand(std::size_t top) noexcept {
  const core::DisplaySize size = display_.Size();
  const std::size_t rows = std::min<std::size_t>(kBandRows, size.height - top);
  std::fill(ink_.get(), ink_.get() + (rows * inkRowBytes_), std::uint8_t{0});
  // The part of the page the band shows: all of it one way, and `rows` of
  // it the other, which way depending on how the panel is turned.
  const core::PanelTurn turn = display_.ReadingTurn();
  const auto first = static_cast<std::int32_t>(top);
  const auto count = static_cast<std::int32_t>(rows);
  std::int32_t x0 = 0;
  std::int32_t x1 = pageWidth_;
  std::int32_t y0 = 0;
  std::int32_t y1 = pageHeight_;
  switch (turn) {
    case core::PanelTurn::kNone:
      y0 = first;
      y1 = first + count;
      break;
    case core::PanelTurn::kHalf:
      y0 = pageHeight_ - first - count;
      y1 = pageHeight_ - first;
      break;
    case core::PanelTurn::kClockwise:
      x0 = pageWidth_ - first - count;
      x1 = pageWidth_ - first;
      break;
    case core::PanelTurn::kAnticlockwise:
      x0 = first;
      x1 = first + count;
      break;
  }
  for (std::size_t i = 0; i < placedCount_; ++i) {
    const Placed& placed = placed_[i];
    const std::int32_t left = std::max<std::int32_t>(placed.x, x0);
    const std::int32_t right = std::min<std::int32_t>(placed.x + placed.width, x1);
    const std::int32_t above = std::max<std::int32_t>(placed.y, y0);
    const std::int32_t below = std::min<std::int32_t>(placed.y + placed.height, y1);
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
        if (ink == 0) {
          continue;
        }
        // The pixel of the panel that shows this pixel of the page.
        std::int32_t panelX = x;
        std::int32_t panelY = y;
        switch (turn) {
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
        // The darker, where glyphs meet.
        const std::size_t at =
            (static_cast<std::size_t>(panelY - first) * inkRowBytes_) + (static_cast<std::size_t>(panelX) / 4);
        const unsigned shift = 6U - ((static_cast<unsigned>(panelX) % 4) * 2);
        if (ink > ((std::uint32_t{ink_[at]} >> shift) & 3U)) {
          ink_[at] = static_cast<std::uint8_t>((ink_[at] & ~(3U << shift)) | (ink << shift));
        }
      }
    }
  }
  return rows;
}

bool GlyphPanel::WriteBands(Bands bands, std::uint64_t until) noexcept {
  const bool grays = bands == Bands::kGrayMarks;
  const bool toNew = bands != Bands::kOld;
  const bool toOld = bands != Bands::kNew;
  const core::DisplaySize size = display_.Size();
  const std::size_t rowBytes = size.RowBytes();
  // For black and white: black wherever there is ink, if grays are to
  // follow, and where there is more ink than not if they are not.
  const std::uint32_t blackInk = grays_ ? kLightInk : kBlackInk;
  do {
    if (bandTop_ >= size.height) {
      return true;
    }
    const std::size_t rows = MakeBand(bandTop_);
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
          if (ink == 0 || x >= size.width) {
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
    const auto first = static_cast<std::uint16_t>(bandTop_);
    if ((toNew && !display_.WriteRows(core::DisplayPlane::kNew, first, bits)) ||
        (toOld && !display_.WriteRows(core::DisplayPlane::kOld, first, grays ? either : bits))) {
      phase_ = Phase::kFailed;
      return false;
    }
    bandTop_ += rows;
  } while (clock_.NowUs() < until);
  return bandTop_ >= size.height;
}

void GlyphPanel::StartRefresh(std::uint64_t now) noexcept {
  mode_ = firstRefresh_ ? core::RefreshMode::kFull : fast_ ? core::RefreshMode::kFast : core::RefreshMode::kHalf;
  // The voltages are kept up for a gray pass to follow, which a page with
  // no gray in it has no need of.
  grayNext_ = grays_ && graySeen_;
  const core::AfterRefresh after = grayNext_ ? core::AfterRefresh::kStayPowered : core::AfterRefresh::kPowerOff;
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
  if (after == core::AfterRefresh::kPowerOff) {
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
  if (fastPowered_ && display_.PlanesKept() == core::PlaneKeeping::kSwapping) {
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
  bandTop_ = 0;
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

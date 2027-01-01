#include "draw/scale.h"

#include <algorithm>
#include <cstdint>
#include <span>

namespace bn::draw {

namespace {

// The full weight of an old pixel in a blend. Weights in 256ths would be too
// coarse, because their rounding could move a pixel by almost half a gray on
// each axis. A picture enlarged on both axes might then differ from the exact
// result by more than one gray.
constexpr std::uint32_t kWeightOne = 4096;

}  // namespace

const char* ScaleStatusName(ScaleStatus status) noexcept {
  switch (status) {
    case ScaleStatus::kOk:
      return "ok";
    case ScaleStatus::kNotBegun:
      return "not begun";
    case ScaleStatus::kBadSize:
      return "bad size";
    case ScaleStatus::kNoRoom:
      return "no room";
    case ScaleStatus::kOutOfTurn:
      return "unexpected row";
  }
  return "unknown";
}

// ---- The blend of each new pixel, if an axis grows ----

void Scaler::Blend::Begin(std::uint32_t oldSize, std::uint32_t newSize) noexcept {
  // In old pixels, the center of new pixel x is at (x + 1/2) * old / new - 1/2,
  // which is ((2x + 1) * old - new) / (2 * new). The center of new pixel 0 is
  // before the center of old pixel 0, because old < new. So the blend begins at
  // old pixel -1, with a weight of (old + new) / (2 * new) for old pixel 0.
  oldSize_ = oldSize;
  newSize_ = newSize;
  before_ = -1;
  remainder_ = oldSize + newSize;
  twiceNew_ = Divider(2U * newSize);
}

void Scaler::Blend::Next() noexcept {
  // The next center is 2 * old / (2 * new) further on, which is less than one
  // old pixel.
  remainder_ += 2U * oldSize_;
  if (remainder_ >= 2U * newSize_) {
    remainder_ -= 2U * newSize_;
    ++before_;
  }
}

std::uint32_t Scaler::Blend::Weight() const noexcept { return twiceNew_.Divide((remainder_ * kWeightOne) + newSize_); }

// ---- An old row, resized to the new width ----

template <typename Put>
void Scaler::Across(std::span<const std::uint8_t> gray, Put put) noexcept {
  std::uint32_t x = part_.made;
  if (oldWidth_ == newWidth_) {
    for (const std::uint8_t pixel : gray) {
      put(x, std::uint32_t{pixel} << 8U);
      ++x;
    }
  } else if (oldWidth_ < newWidth_) {
    const std::uint32_t from = part_.old;
    const std::uint32_t end = from + static_cast<std::uint32_t>(gray.size());
    const std::uint32_t last = oldWidth_ - 1U;
    Blend blend = part_.blend;
    for (; x < newWidth_; ++x) {
      const std::int32_t before = blend.Before();
      const std::uint32_t next = std::min(static_cast<std::uint32_t>(before + 1), last);
      if (next >= end) {
        break;  // The blend needs an old pixel of the next part.
      }
      // The left pixel is in this part, or is the last of the previous part.
      const std::uint32_t one = before < 0 ? 0U : static_cast<std::uint32_t>(before);
      const std::uint32_t left = one < from ? part_.last : gray[one - from];
      const std::uint32_t right = gray[next - from];
      const std::uint32_t weight = blend.Weight();
      blend.Next();
      // Rounds from 4096ths of a gray to 256ths.
      put(x, ((left * (kWeightOne - weight)) + (right * weight) + 8U) >> 4U);
    }
    part_.blend = blend;
    part_.last = gray.back();
  } else {
    // A new pixel covers `oldWidth_` units, and an old pixel covers
    // `newWidth_`. To make a new pixel, the scaler multiplies each old pixel by
    // the units that the new pixel covers of it, adds up the products, and
    // divides by `oldWidth_`. It averages the grays as stored, not the light
    // that they represent, because that keeps thin dark lines darker.
    const std::uint32_t half = oldWidth_ / 2U;
    std::uint32_t left = part_.left;
    std::uint32_t whole = part_.whole;
    std::uint32_t sum = part_.sum;
    std::size_t at = 0;
    while (true) {
      // Adds up the old pixels that the new pixel covers completely. They all
      // have the same weight, so one multiplication below is enough.
      for (; left >= newWidth_ && at < gray.size(); left -= newWidth_) {
        whole += gray[at];
        ++at;
      }
      if (left >= newWidth_ || (left > 0 && at == gray.size())) {
        break;  // The new pixel needs an old pixel of the next part.
      }
      sum += whole * newWidth_;
      whole = 0;
      // If the new pixel ends inside an old pixel, `rest` is the units of that
      // old pixel that the next new pixel covers.
      std::uint32_t rest = 0;
      std::uint32_t pixel = 0;
      if (left > 0) {
        pixel = gray[at];
        ++at;
        sum += pixel * left;
        rest = newWidth_ - left;
      }
      put(x, byOldWidth_.Divide((sum * 256U) + half));
      ++x;
      sum = pixel * rest;
      left = oldWidth_ - rest;
    }
    part_.left = left;
    part_.whole = whole;
    part_.sum = sum;
  }
  part_.made = x;
  part_.old += static_cast<std::uint32_t>(gray.size());
}

// ---- The scaler ----

Scaler::Scaler(std::span<std::uint32_t> sums, std::span<std::uint8_t> row) noexcept : sums_(sums), row_(row) {}

ScaleStatus Scaler::Begin(std::uint32_t oldWidth, std::uint32_t oldHeight, std::uint32_t newWidth,
                          std::uint32_t newHeight, RowSink& out) noexcept {
  out_ = &out;
  taken_ = 0;
  given_ = 0;
  current_ = 0;
  filled_ = 0;
  waiting_ = false;
  part_ = {};
  const auto allowed = [](std::uint32_t side) { return side >= 1 && side <= kMaxSide; };
  if (!allowed(oldWidth) || !allowed(oldHeight) || !allowed(newWidth) || !allowed(newHeight)) {
    status_ = ScaleStatus::kBadSize;
    return status_;
  }
  if (sums_.size() < SumsFor(newWidth) || row_.size() < newWidth) {
    status_ = ScaleStatus::kNoRoom;
    return status_;
  }
  oldWidth_ = oldWidth;
  oldHeight_ = oldHeight;
  newWidth_ = newWidth;
  newHeight_ = newHeight;
  if (oldWidth < newWidth) {
    across_.Begin(oldWidth, newWidth);
  }
  byOldWidth_ = Divider(oldWidth);
  if (newHeight == oldHeight) {
    vertical_ = Vertical::kSame;
  } else if (newHeight < oldHeight) {
    vertical_ = Vertical::kSmaller;
    byUnits_ = Divider(oldHeight * 256U);
    std::fill_n(sums_.begin(), SumsFor(newWidth), 0U);
  } else {
    vertical_ = Vertical::kLarger;
    down_.Begin(oldHeight, newHeight);
  }
  status_ = ScaleStatus::kOk;
  return status_;
}

bool Scaler::Ready() const noexcept {
  if (status_ != ScaleStatus::kOk || given_ == newHeight_) {
    return false;
  }
  switch (vertical_) {
    case Vertical::kSame:
      return taken_ > given_;
    case Vertical::kSmaller:
      return waiting_;
    case Vertical::kLarger: {
      // The new row blends the old rows on both sides of its center, so the
      // scaler must have the later of the two.
      const std::int32_t later = std::min<std::int32_t>(down_.Before() + 1, static_cast<std::int32_t>(oldHeight_ - 1U));
      return static_cast<std::int32_t>(taken_) > std::max<std::int32_t>(later, 0);
    }
  }
  return false;
}

void Scaler::Row(std::uint32_t y, std::span<const std::uint8_t> gray) noexcept {
  if (status_ == ScaleStatus::kOk && gray.size() != oldWidth_) {
    Fail(ScaleStatus::kOutOfTurn);
    return;
  }
  RowPiece(y, 0, gray);
}

void Scaler::RowPiece(std::uint32_t y, std::uint32_t x, std::span<const std::uint8_t> gray) noexcept {
  if (status_ != ScaleStatus::kOk) {
    return;
  }
  if (y != taken_ || y >= oldHeight_ || x != part_.old || gray.empty() || gray.size() > oldWidth_ - part_.old ||
      Ready()) {
    Fail(ScaleStatus::kOutOfTurn);
    return;
  }
  if (x == 0) {
    part_.left = oldWidth_;
    part_.blend = across_;
  }
  const std::span<std::uint32_t> first = sums_.first(newWidth_);
  const std::span<std::uint32_t> second = sums_.subspan(newWidth_, newWidth_);
  switch (vertical_) {
    case Vertical::kSame:
      Across(gray, [first](std::uint32_t at, std::uint32_t pixel) { first[at] = pixel; });
      break;
    case Vertical::kSmaller: {
      // A new row covers `oldHeight_` units, and an old row covers
      // `newHeight_`. `take` units of this old row go to the new row in
      // progress. If they complete it, the remaining units go to the next new
      // row.
      const std::uint32_t take = std::min(newHeight_, oldHeight_ - filled_);
      const std::uint32_t rest = newHeight_ - take;
      const std::span<std::uint32_t> making = current_ == 0 ? first : second;
      const std::span<std::uint32_t> next = current_ == 0 ? second : first;
      if (rest == 0) {
        Across(gray, [making, take](std::uint32_t at, std::uint32_t pixel) { making[at] += pixel * take; });
      } else {
        Across(gray, [making, next, take, rest](std::uint32_t at, std::uint32_t pixel) {
          making[at] += pixel * take;
          next[at] += pixel * rest;
        });
      }
      if (part_.old < oldWidth_) {
        return;  // More parts of the row follow.
      }
      filled_ += take;
      if (filled_ == oldHeight_) {
        // The new row is complete. The next new row has the rest of this old
        // row.
        waiting_ = true;
        current_ ^= 1U;
        filled_ = rest;
      }
      break;
    }
    case Vertical::kLarger: {
      const std::span<std::uint32_t> into = (y & 1U) == 0 ? first : second;
      Across(gray, [into](std::uint32_t at, std::uint32_t pixel) { into[at] = pixel; });
      break;
    }
  }
  if (part_.old == oldWidth_) {
    part_ = {};
    ++taken_;
  }
}

bool Scaler::Step() noexcept {
  if (!Ready()) {
    return false;
  }
  const std::span<std::uint32_t> first = sums_.first(newWidth_);
  const std::span<std::uint32_t> second = sums_.subspan(newWidth_, newWidth_);
  const std::span<std::uint8_t> row = row_.first(newWidth_);
  switch (vertical_) {
    case Vertical::kSame:
      for (std::uint32_t x = 0; x < newWidth_; ++x) {
        row[x] = static_cast<std::uint8_t>((first[x] + 128U) >> 8U);
      }
      break;
    case Vertical::kSmaller: {
      // The complete row is the one that is not in progress. The loop also
      // clears it, because the row after next will add to it.
      const std::span<std::uint32_t> whole = current_ == 0 ? second : first;
      const std::uint32_t half = oldHeight_ * 128U;
      for (std::uint32_t x = 0; x < newWidth_; ++x) {
        row[x] = static_cast<std::uint8_t>(byUnits_.Divide(whole[x] + half));
        whole[x] = 0;
      }
      waiting_ = false;
      break;
    }
    case Vertical::kLarger: {
      const std::int32_t before = down_.Before();
      const std::uint32_t weight = down_.Weight();
      const std::uint32_t upper = before < 0 ? 0U : static_cast<std::uint32_t>(before);
      const std::uint32_t lower = std::min(static_cast<std::uint32_t>(before + 1), oldHeight_ - 1U);
      const std::span<std::uint32_t> above = (upper & 1U) == 0 ? first : second;
      const std::span<std::uint32_t> below = (lower & 1U) == 0 ? first : second;
      // The old rows are in 256ths of a gray and the weights in 4096ths, so the
      // sum is in 2^20ths of a gray, and 524288 is half a gray.
      for (std::uint32_t x = 0; x < newWidth_; ++x) {
        row[x] = static_cast<std::uint8_t>(((above[x] * (kWeightOne - weight)) + (below[x] * weight) + 524288U) >> 20U);
      }
      down_.Next();
      break;
    }
  }
  out_->Row(given_, row);
  ++given_;
  return true;
}

void Scaler::Fail(ScaleStatus status) noexcept { status_ = status; }

}  // namespace bn::draw

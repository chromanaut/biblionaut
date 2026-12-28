#include "hw/level_panel.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "core/display.h"
#include "core/trace.h"
#include "hw/level_frames.h"
#include "hw/trace_ids.h"

namespace bn::hw {

namespace {

// The panel level, of four, nearest to a picture's level, with halves
// rounded up, as PlanePanel computes it.
constexpr std::uint32_t Nearest(std::uint32_t level, std::uint32_t levels) noexcept {
  const std::uint32_t top = levels - 1;
  return ((level * 3 * 2) + top) / (2 * top);
}

// Eight black or white pixels expand into two bytes of four-level pixels.
constexpr auto kFromTwo = []() consteval {
  std::array<std::uint16_t, 256> table{};
  for (std::uint32_t byte = 0; byte < table.size(); ++byte) {
    std::uint32_t two = 0;
    for (std::uint32_t k = 0; k < 8; ++k) {
      two = (two << 2U) | (((byte >> (7 - k)) & 1U) != 0 ? kWhiteLevel : kBlackLevel);
    }
    table[byte] = static_cast<std::uint16_t>(two);
  }
  return table;
}();

// Two sixteen-level pixels contract into a nibble of four-level pixels.
constexpr auto kFromSixteen = []() consteval {
  std::array<std::uint8_t, 256> table{};
  for (std::uint32_t byte = 0; byte < table.size(); ++byte) {
    table[byte] = static_cast<std::uint8_t>((Nearest(byte >> 4U, 16) << 2U) | Nearest(byte & 0xFU, 16));
  }
  return table;
}();

// Whether a byte of levels has a gray among its four pixels: a pixel whose
// two bits differ.
bool HasGray(std::uint8_t byte) noexcept {
  const unsigned levels = byte;
  return ((levels ^ (levels >> 1U)) & 0x55U) != 0U;
}

// The pass's number in the trace (kSpanPicturePass), as PlanePanel numbers
// its passes: the strips for a refresh, and those written ahead.
constexpr std::uint32_t kRefreshPass = 0;
constexpr std::uint32_t kAheadPass = 3;

}  // namespace

LevelPanel::LevelPanel(LevelController& controller, core::Clock& clock) noexcept
    : controller_(controller), clock_(clock) {}

bool LevelPanel::Start() noexcept {
  showing_ = nullptr;
  prepared_ = nullptr;
  report_ = {};
  shownKnown_ = false;
  if (!controller_.Start()) {
    started_ = false;
    phase_ = Phase::kFailed;
    return false;
  }
  started_ = true;
  phase_ = Phase::kIdle;
  return true;
}

bool LevelPanel::Show(core::PanelPicture& picture, core::RefreshMode mode, std::uint64_t /*restAfterUs*/) noexcept {
  // The panel accepts the picture that it is writing ahead, although it is
  // busy writing it.
  const bool ahead = phase_ == Phase::kPreparing && prepared_ == &picture;
  if (!started_ || (Busy() && !ahead) || core::BitsPerPixel(picture.Levels()) == 0) {
    return false;
  }
  report_ = {};
  showing_ = &picture;
  if (mode == core::RefreshMode::kFast && !shownKnown_) {
    mode = core::RefreshMode::kHalf;
  }
  mode_ = mode;
  report_.mode = mode;
  if (ahead) {
    // Every refresh shows the next image, which is where the panel is writing
    // the picture. The rest of the pass becomes the strips for the refresh,
    // timed from now, and keeps the grays found in the strips already written.
    prepared_ = nullptr;
    BN_TRACE_TOP_SPAN_SINCE(kSpanPicturePass, pass_.traceStartUs, kAheadPass);
    pass_.ahead = false;
    pass_.startedUs = clock_.NowUs();
    pass_.traceStartUs = BN_TRACE_NOW();
    phase_ = Phase::kWriting;
    return true;
  }
  if (prepared_ == &picture) {
    // Written ahead, and nothing has been written into the next image since.
    prepared_ = nullptr;
    graysSeen_ = preparedGrays_;
    StartRefresh(clock_.NowUs());
    return phase_ != Phase::kFailed;
  }
  prepared_ = nullptr;
  BeginPass(picture, false);
  phase_ = Phase::kWriting;
  return true;
}

bool LevelPanel::Prepare(core::PanelPicture& picture) noexcept {
  if (!started_ || Busy() || !shownKnown_ || core::BitsPerPixel(picture.Levels()) == 0) {
    return false;
  }
  if (prepared_ == &picture) {
    return true;  // Written ahead already.
  }
  prepared_ = &picture;
  BeginPass(picture, true);
  phase_ = Phase::kPreparing;
  return true;
}

bool LevelPanel::WorkWaiting() const noexcept {
  return (phase_ == Phase::kWriting || phase_ == Phase::kPreparing) && NextStripReady();
}

bool LevelPanel::Abandon() noexcept {
  // Stop writing a picture that is being written ahead. The part already
  // written is only in the next image, and the next picture shown overwrites
  // that image in full.
  const bool preparing = phase_ == Phase::kPreparing;
  if (preparing) {
    prepared_ = nullptr;
    phase_ = Phase::kIdle;
  }
  if (showing_ == nullptr) {
    return preparing;
  }
  showing_ = nullptr;
  if (phase_ == Phase::kWriting) {
    // The picture is not shown. The part already written is only in the
    // next image, which the next picture overwrites.
    report_.givenUp = true;
    phase_ = Phase::kIdle;
  }
  // A refresh under way continues, and at its end the panel makes no call
  // to the picture.
  return true;
}

bool LevelPanel::Sleep() noexcept {
  if (Busy()) {
    return false;
  }
  if (!started_) {
    return true;
  }
  const bool slept = controller_.Sleep();
  started_ = false;
  phase_ = Phase::kIdle;
  showing_ = nullptr;
  prepared_ = nullptr;
  shownKnown_ = false;
  if (!slept) {
    // The controller has already tried for as long as it can. The caller
    // learns that the panel failed, and decides what else to switch off.
    Fail();
  }
  return slept;
}

void LevelPanel::Tick(std::uint64_t untilUs) noexcept {
  if (!started_) {
    return;
  }
  do {
    const std::uint64_t now = clock_.NowUs();
    switch (phase_) {
      case Phase::kIdle:
      case Phase::kFailed:
        return;

      case Phase::kWriting:
      case Phase::kPreparing:
        if (!NextStripReady()) {
          return;  // The picture's owner has not made the strip yet.
        }
        if (WriteNextStrip() && (phase_ == Phase::kWriting || phase_ == Phase::kPreparing)) {
          EndPass(clock_.NowUs());
        }
        break;

      case Phase::kRefreshing: {
        if (controller_.Busy()) {
          if (now - waitSinceUs_ > kGiveUpUs) {
            Fail();
          }
          return;
        }
        report_.refreshUs = now - report_.refreshAtUs;
        if (!controller_.LastSent()) {
          // The controller could not send the refresh, or sent only part of
          // it. The picture is not on the panel, so the panel does not tell
          // the picture that it is: the panel has failed, as when a
          // controller rejects a refresh at its start.
          shownKnown_ = false;
          Fail();
          return;
        }
        report_.shownAtUs = now;
        // A half or full refresh makes known what the panel shows, unless
        // some of its rows did not reach the panel. The next refresh then
        // drives every pixel, whatever the panel shows.
        shownKnown_ = controller_.LastExact() && (shownKnown_ || mode_ != core::RefreshMode::kFast);
        report_.grays = graysSeen_;
        phase_ = Phase::kIdle;
        if (showing_ != nullptr) {
          core::PanelPicture* shown = showing_;
          showing_ = nullptr;
          shown->OnThePanel();
        }
        return;
      }
    }
  } while (clock_.NowUs() < untilUs);
}

void LevelPanel::BeginPass(core::PanelPicture& picture, bool ahead) noexcept {
  pass_ = PassState{
      .picture = &picture, .ahead = ahead, .next = 0, .startedUs = clock_.NowUs(), .traceStartUs = BN_TRACE_NOW()};
  graysSeen_ = false;
}

bool LevelPanel::NextStripReady() const noexcept {
  return pass_.picture == nullptr || pass_.next >= pass_.picture->StripCount() || pass_.picture->StripReady(pass_.next);
}

bool LevelPanel::WriteNextStrip() noexcept {
  core::PanelPicture& picture = *pass_.picture;
  const std::size_t count = picture.StripCount();
  if (pass_.next >= count) {
    return true;
  }
  const std::size_t index = pass_.next++;
  const core::PanelRect rect = picture.StripRect(index);
  const core::DisplaySize size = controller_.Size();
  const std::uint32_t levels = picture.Levels();
  const std::size_t pixelRowBytes = core::PixelRowBytes(rect.columns, levels);
  // An image stores four pixels per byte, and a strip holds whole bytes of it.
  const bool fits = rect.rows > 0 && rect.columns > 0 && std::size_t{rect.firstRow} + rect.rows <= size.height &&
                    std::size_t{rect.firstColumn} + rect.columns <= size.width && rect.firstColumn % 4 == 0 &&
                    (rect.columns % 4 == 0 || std::size_t{rect.firstColumn} + rect.columns == size.width);
  const std::span<const std::uint8_t> pixels = fits ? picture.Strip(index) : std::span<const std::uint8_t>{};
  if (!fits || pixels.size() != pixelRowBytes * rect.rows) {
    GiveUpPass();
    return true;
  }
  const std::span<std::uint8_t> image = controller_.NextImage();
  const std::size_t imageRowBytes = LevelRowBytes(size.width);
  if (image.size() < imageRowBytes * size.height) {
    Fail();
    return true;
  }
  const std::size_t across = LevelRowBytes(rect.columns);
  for (std::size_t row = 0; row < rect.rows; ++row) {
    const std::span<std::uint8_t> out =
        image.subspan(((rect.firstRow + row) * imageRowBytes) + (rect.firstColumn / 4), across);
    TurnRow(pixels.subspan(row * pixelRowBytes, pixelRowBytes), levels, out);
    if (levels > 2 && !graysSeen_) {
      graysSeen_ = std::ranges::any_of(out, HasGray);
    }
  }
  return pass_.next >= count;
}

void LevelPanel::TurnRow(std::span<const std::uint8_t> pixels, std::uint32_t levels,
                         std::span<std::uint8_t> out) const noexcept {
  switch (levels) {
    case 4:
      // Already in the panel's levels, four pixels per byte.
      std::copy_n(pixels.begin(), std::min(pixels.size(), out.size()), out.begin());
      return;
    case 2:
      // Eight pixels per byte, converted into two bytes of levels.
      for (std::size_t i = 0; i < pixels.size(); ++i) {
        const std::uint16_t two = kFromTwo.at(pixels[i]);
        if (2 * i < out.size()) {
          out[2 * i] = static_cast<std::uint8_t>(two >> 8U);
        }
        if ((2 * i) + 1 < out.size()) {
          out[(2 * i) + 1] = static_cast<std::uint8_t>(two);
        }
      }
      return;
    default:
      // Sixteen levels: two pixels per byte, converted into half a byte of
      // levels.
      for (std::size_t i = 0; i < out.size(); ++i) {
        const std::size_t first = 2 * i;
        const unsigned high = first < pixels.size() ? kFromSixteen.at(pixels[first]) : 0U;
        const unsigned low = first + 1 < pixels.size() ? kFromSixteen.at(pixels[first + 1]) : 0U;
        out[i] = static_cast<std::uint8_t>((high << 4U) | low);
      }
      return;
  }
}

void LevelPanel::EndPass(std::uint64_t now) noexcept {
  BN_TRACE_TOP_SPAN_SINCE(kSpanPicturePass, pass_.traceStartUs, pass_.ahead ? kAheadPass : kRefreshPass);
  if (pass_.ahead) {
    preparedGrays_ = graysSeen_;
    phase_ = Phase::kIdle;
    return;
  }
  report_.writeUs = now - pass_.startedUs;
  StartRefresh(now);
}

void LevelPanel::GiveUpPass() noexcept {
  if (pass_.ahead) {
    prepared_ = nullptr;
  } else {
    report_.givenUp = true;
    showing_ = nullptr;
  }
  phase_ = Phase::kIdle;
}

void LevelPanel::StartRefresh(std::uint64_t now) noexcept {
  if (!controller_.StartRefresh(mode_)) {
    Fail();
    return;
  }
  report_.refreshAtUs = now;
  waitSinceUs_ = now;
  phase_ = Phase::kRefreshing;
  showing_->RefreshStarted();
}

void LevelPanel::Fail() noexcept {
  phase_ = Phase::kFailed;
  showing_ = nullptr;
  prepared_ = nullptr;
}

}  // namespace bn::hw

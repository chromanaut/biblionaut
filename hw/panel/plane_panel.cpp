#include "hw/plane_panel.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <utility>

#include "core/display.h"
#include "core/metrics.h"
#include "core/trace.h"
#include "hw/plane_controller.h"
#include "hw/trace_ids.h"

namespace bn::hw {

namespace {

// How many times the plane check read both planes, and how many planes did not
// hold what they should.
core::Counter planeChecks{"plane_checks"};
core::Counter planesUnexpected{"planes_unexpected"};

using PlaneBits = std::array<std::uint8_t, 256>;

// The bits of a plane for each byte of a picture's pixels. `monochrome` rounds
// each pixel to black or white, for a panel of two levels. The others are for a
// panel of four levels: `white` marks the white pixels, `dark` the dark grays,
// and `either` both grays.
struct PlaneTables {
  PlaneBits monochrome{};
  PlaneBits white{};
  PlaneBits dark{};
  PlaneBits either{};
};

consteval PlaneTables MakeTables(std::uint32_t levels) {
  PlaneTables tables;
  const std::uint32_t bits = core::BitsPerPixel(levels);
  const std::uint32_t top = levels - 1;
  for (std::uint32_t byte = 0; byte < tables.white.size(); ++byte) {
    for (std::uint32_t shift = 8; shift > 0; shift -= bits) {
      const std::uint32_t level = (byte >> (shift - bits)) & top;
      const std::uint32_t near = ((level * 6) + top) / (2 * top);
      const auto append = [](std::uint8_t& entry, bool bit) {
        entry = static_cast<std::uint8_t>((std::uint32_t{entry} << 1U) | (bit ? 1U : 0U));
      };
      append(tables.monochrome[byte], level * 2 >= top);
      append(tables.white[byte], near == 3);
      append(tables.dark[byte], near == 1);
      append(tables.either[byte], near == 1 || near == 2);
    }
  }
  return tables;
}

constexpr auto kFromFour = MakeTables(4);
constexpr auto kFromSixteen = MakeTables(16);

// Converts a row of a picture's pixels into a plane's bits. The table gives
// `perByte` bits, 4 or 2, for each byte of pixels. Every pixel of every plane
// goes through this loop, so each iteration converts the 2 or 4 bytes of pixels
// that fill a byte of bits, without a branch.
void TurnRow(std::span<const std::uint8_t> pixels, const PlaneBits& table, std::uint32_t perByte,
             std::span<std::uint8_t> bits) noexcept {
  const std::size_t whole = std::min<std::size_t>(pixels.size() * perByte / 8, bits.size());
  std::size_t in = 0;
  if (perByte == 4) {
    for (std::size_t out = 0; out < whole; ++out, in += 2) {
      bits[out] = static_cast<std::uint8_t>((std::uint32_t{table.at(pixels[in])} << 4U) | table.at(pixels[in + 1]));
    }
  } else {
    for (std::size_t out = 0; out < whole; ++out, in += 4) {
      bits[out] = static_cast<std::uint8_t>((std::uint32_t{table.at(pixels[in])} << 6U) |
                                            (std::uint32_t{table.at(pixels[in + 1])} << 4U) |
                                            (std::uint32_t{table.at(pixels[in + 2])} << 2U) | table.at(pixels[in + 3]));
    }
  }
  // The last pixels may not fill a byte of bits.
  if (whole < bits.size() && in < pixels.size()) {
    std::uint32_t gathered = 0;
    std::uint32_t count = 0;
    for (; in < pixels.size(); ++in) {
      gathered = (gathered << perByte) | table.at(pixels[in]);
      count += perByte;
    }
    bits[whole] = static_cast<std::uint8_t>(gathered << (8 - count));
  }
}

}  // namespace

bool PlanePanel::Start() noexcept {
  showing_ = nullptr;
  prepared_ = nullptr;
  report_ = {};
  if (!controller_.Start()) {
    started_ = false;
    phase_ = Phase::kFailed;
    BN_TRACE_INSTANT(kInstantPanelFailed, std::uint32_t{std::to_underlying(Step::kStart)});
    return false;
  }
  started_ = true;
  phase_ = Phase::kIdle;
  panelLevels_ = controller_.Levels() >= 4 ? 4 : 2;
  // The controller has made both planes white, but the panel may show anything.
  memory_ = {kBlank, kBlank};
  newIs_ = 0;
  newIsAtPowerOn_ = 0;
  powered_ = false;
  shown_ = kUnknown;
  if (checking_) {
    const core::DisplaySize size = controller_.Size();
    std::uint32_t blank = 0;
    for (std::size_t i = 0; i < size.RowBytes() * size.height; ++i) {
      blank += Sum(i, 0xFF);
    }
    memorySum_ = {blank, blank};
    blankSum_ = blank;
    shownKnown_ = false;
    marksKnown_ = false;
    aheadKnown_ = false;
    Changed();
  }
  return true;
}

bool PlanePanel::Show(core::PanelPicture& picture, core::RefreshMode mode, std::uint64_t restAfterUs) noexcept {
  // Accept the picture that the panel is writing ahead, although Busy() is
  // true.
  const bool ahead = phase_ == Phase::kPreparing && prepared_ == &picture;
  if (!started_ || (Busy() && !ahead) || core::BitsPerPixel(picture.Levels()) == 0) {
    return false;
  }
  const std::uint64_t now = clock_.NowUs();
  report_ = {};
  showing_ = &picture;
  restAfterUs_ = restAfterUs;
  hurried_ = false;
  turnQueued_ = false;
  if (mode == core::RefreshMode::kFast && !FastRight()) {
    mode = core::RefreshMode::kHalf;
  }
  mode_ = mode;
  report_.mode = mode;
  const bool both = NeedsBothPlanes();
  if (ahead) {
    prepared_ = nullptr;
    if (!both) {
      // The pass in progress writes the new-image plane, and the refresh needs
      // no other plane. So continue the pass as part of the refresh, timed from
      // now. graysSeen_ keeps the grays found in the strips already written.
      BN_TRACE_TOP_SPAN_SINCE(kSpanPicturePass, pass_.traceStartUs, std::uint32_t{std::to_underlying(Pass::kPrepare)});
      showingContent_ = preparedContent_;
      pass_.pass = Pass::kRefresh;
      pass_.startedUs = now;
      pass_.traceStartUs = BN_TRACE_NOW();
      phase_ = Phase::kWriting;
      return true;
    }
    // The refresh needs both planes, so write the picture again from the start.
  }
  graysSeen_ = false;
  if (!both && prepared_ == &picture && memory_.at(newIs_) == preparedContent_) {
    showingContent_ = preparedContent_;
    graysSeen_ = preparedGrays_;
    prepared_ = nullptr;
    StartRefresh(now);
    return phase_ != Phase::kFailed;
  }
  prepared_ = nullptr;
  showingContent_ = nextContent_++;
  BeginPass(picture, Pass::kRefresh, true, both);
  phase_ = Phase::kWriting;
  return true;
}

bool PlanePanel::NeedsBothPlanes() const noexcept {
  // A fast refresh swaps the planes itself, and on a panel that copies, every
  // refresh fills both. If the voltages switch off after the refresh, AtRest()
  // writes the old-image plane. In the remaining case, the refresh leaves the
  // old-image plane unchanged, and a fast refresh may follow.
  return mode_ != core::RefreshMode::kFast && restAfterUs_ > 0 && controller_.PlanesKept() == PlaneKeeping::kSwapping;
}

bool PlanePanel::Prepare(core::PanelPicture& picture) noexcept {
  if (!started_ || Busy() || WaitingForTurn() || !FastRight() || core::BitsPerPixel(picture.Levels()) == 0) {
    return false;
  }
  if (prepared_ == &picture && memory_.at(newIs_) == preparedContent_) {
    return true;  // The new-image plane still holds it.
  }
  afterPrepare_ = phase_;
  prepared_ = &picture;
  preparedContent_ = nextContent_++;
  BeginPass(picture, Pass::kPrepare, true, false);
  phase_ = Phase::kPreparing;
  return true;
}

bool PlanePanel::Busy() const noexcept { return phase_ != Phase::kIdle && phase_ != Phase::kResting; }

bool PlanePanel::Abandon() noexcept {
  // Stop a pass that writes a picture ahead. If it has written anything,
  // WritePlane() has already marked the plane as unknown.
  const bool preparing = phase_ == Phase::kPreparing;
  if (preparing) {
    prepared_ = nullptr;
    phase_ = afterPrepare_;
  }
  if (showing_ == nullptr) {
    return preparing;
  }
  showing_ = nullptr;
  switch (phase_) {
    case Phase::kWriting:
      // The panel never shows the picture.
      report_.givenUp = true;
      if (powered_) {
        if (!controller_.PowerOff()) {
          Fail(Step::kPowerOff);
          return true;
        }
        waitSinceUs_ = clock_.NowUs();
        phase_ = Phase::kPoweringOff;
      } else {
        phase_ = Phase::kIdle;
      }
      break;
    case Phase::kRefreshing:
    case Phase::kGrayRefreshing:
      // The refresh continues, and the voltages switch off at its end.
      hurried_ = true;
      break;
    case Phase::kGrayWriting:
      LeaveGraysOut(clock_.NowUs());
      break;
    case Phase::kSettling:
      // The old-image plane does not receive the picture, so the next refresh
      // cannot be a fast one.
      Done();
      break;
    case Phase::kResting:
    case Phase::kPoweringOff:
    case Phase::kPreparing:
    case Phase::kIdle:
    case Phase::kFailed:
      break;
  }
  return true;
}

bool PlanePanel::WorkWaiting() const noexcept {
  switch (phase_) {
    case Phase::kWriting:
    case Phase::kGrayWriting:
    case Phase::kSettling:
    case Phase::kPreparing:
      return NextStripReady();
    default:
      return false;
  }
}

bool PlanePanel::NextStripReady() const noexcept {
  return pass_.picture == nullptr || pass_.next >= pass_.picture->StripCount() || pass_.picture->StripReady(pass_.next);
}

void PlanePanel::Hurry() noexcept {
  turnQueued_ = false;
  if (showing_ != nullptr || WaitingForTurn()) {
    hurried_ = true;
  }
}

void PlanePanel::HurryForTurn() noexcept {
  Hurry();
  turnQueued_ = phase_ == Phase::kRefreshing && mode_ == core::RefreshMode::kFast && !offAfterRefresh_;
}

bool PlanePanel::Sleep() noexcept {
  if (Busy()) {
    return false;
  }
  if (!started_) {
    return true;
  }
  if (powered_) {
    // Switch the voltages off first. Release the picture too, because the
    // controller loses its planes in sleep, and AtRest() would write one again.
    showing_ = nullptr;
    if (!controller_.PowerOff()) {
      Fail(Step::kPowerOff);
      return false;
    }
    waitSinceUs_ = clock_.NowUs();
    phase_ = Phase::kPoweringOff;
    return false;
  }
  if (!controller_.Sleep()) {
    Fail(Step::kSleep);
    return false;
  }
  started_ = false;
  phase_ = Phase::kIdle;
  showing_ = nullptr;
  prepared_ = nullptr;
  memory_ = {kUnknown, kUnknown};
  shown_ = kUnknown;
  powered_ = false;
  return true;
}

void PlanePanel::Tick(std::uint64_t untilUs) noexcept {
  if (!started_) {
    return;
  }
  do {
    const std::uint64_t now = clock_.NowUs();
    switch (phase_) {
      case Phase::kIdle:
        if (CheckStep()) {
          break;
        }
        return;

      case Phase::kFailed:
        return;

      case Phase::kGrayWriting:
        if (hurried_) {
          LeaveGraysOut(now);
          break;
        }
        [[fallthrough]];
      case Phase::kWriting:
      case Phase::kSettling:
      case Phase::kPreparing:
        if (!NextStripReady()) {
          return;  // The picture does not have the strip ready.
        }
        if (WriteNextStrip() && phase_ != Phase::kFailed) {
          EndPass(clock_.NowUs());
        }
        break;

      case Phase::kRefreshing: {
        if (!ControllerFree(now, Step::kRefresh)) {
          return;
        }
        report_.refreshUs = now - report_.refreshAtUs;
        shown_ = showingContent_;
        if (controller_.PlanesKept() == PlaneKeeping::kSwapping) {
          if (mode_ == core::RefreshMode::kFast) {
            newIs_ ^= 1U;
          }
        } else {
          memory_.at(OldIs()) = memory_.at(newIs_);
          memorySum_.at(OldIs()) = memorySum_.at(newIs_);
        }
        if (offAfterRefresh_) {
          PoweredOff();
        }
        Changed();
        report_.shownAtUs = now;
        if (showing_ != nullptr) {
          showing_->OnThePanel();
        }
        if (showing_ != nullptr && graysSeen_ && panelLevels_ == 4 && !hurried_) {
          BeginPass(*showing_, Pass::kGrays, true, true);
          phase_ = Phase::kGrayWriting;
        } else {
          if (graysSeen_) {
            report_.graysLeftOut = true;
          }
          AfterShown(now);
        }
        break;
      }

      case Phase::kGrayRefreshing:
        if (!ControllerFree(now, Step::kGrayPass)) {
          return;
        }
        report_.grayPassUs = now - waitSinceUs_;
        report_.grays = true;
        // Nobody knows whether a panel that swaps its planes also swaps them in
        // a gray pass. This code assumes that it does not, and relies on
        // neither plane once the voltages are off (PoweredOff()).
        if (controller_.PlanesKept() == PlaneKeeping::kCopying) {
          memory_.at(OldIs()) = memory_.at(newIs_);
          memorySum_.at(OldIs()) = memorySum_.at(newIs_);
        }
        if (offAfterRefresh_) {
          PoweredOff();
        }
        Changed();
        AfterShown(now);
        break;

      case Phase::kResting:
        if (!hurried_ && now < restUntilUs_) {
          if (CheckStep()) {
            break;
          }
          return;
        }
        if (!controller_.PowerOff()) {
          Fail(Step::kPowerOff);
          return;
        }
        waitSinceUs_ = now;
        phase_ = Phase::kPoweringOff;
        break;

      case Phase::kPoweringOff:
        if (!ControllerFree(now, Step::kPowerOff)) {
          return;
        }
        PoweredOff();
        Changed();
        AtRest(now);
        break;
    }
  } while (clock_.NowUs() < untilUs);
}

void PlanePanel::BeginPass(core::PanelPicture& picture, Pass pass, bool toNew, bool toOld) noexcept {
  pass_ = PassState{.picture = &picture,
                    .pass = pass,
                    .toNew = toNew,
                    .toOld = toOld,
                    .next = 0,
                    .startedUs = clock_.NowUs(),
                    .traceStartUs = BN_TRACE_NOW()};
  if (pass == Pass::kPrepare) {
    // These describe the previous picture.
    preparedGrays_ = false;
    graysSeen_ = false;
  }
  passSum_ = {0, 0};
  Changed();
}

bool PlanePanel::WriteNextStrip() noexcept {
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
  const bool fits = rect.rows > 0 && rect.columns > 0 && std::size_t{rect.firstRow} + rect.rows <= size.height &&
                    std::size_t{rect.firstColumn} + rect.columns <= size.width && rect.firstColumn % 8 == 0 &&
                    (rect.columns % 8 == 0 || std::size_t{rect.firstColumn} + rect.columns == size.width);
  if (fits && WriteStripBits(picture, index, rect)) {
    return pass_.next >= count;
  }
  const std::span<const std::uint8_t> pixels = fits ? picture.Strip(index) : std::span<const std::uint8_t>{};
  if (!fits || pixels.size() != pixelRowBytes * rect.rows) {
    GiveUpPass(clock_.NowUs());
    return false;
  }
  const bool grays = pass_.pass == Pass::kGrays;
  const bool seeking = !grays && panelLevels_ == 4 && levels > 2;
  // The pixels of a two-level picture are already a plane's bits.
  if (levels == 2 && !grays) {
    static_cast<void>(WritePlanes(rect, rect.firstRow, rect.rows, pixels, pixels));
    return pass_.next >= count;
  }
  const PlaneTables& tables = levels == 4 ? kFromFour : kFromSixteen;
  const PlaneBits& white = panelLevels_ == 4 ? tables.white : tables.monochrome;
  const std::uint32_t pixelsPerByte = levels == 4 ? 4U : 2U;
  const std::size_t bitRowBytes = (std::size_t{rect.columns} + 7) / 8;
  const std::size_t chunkRows = std::max<std::size_t>(1, kChunkBytes / bitRowBytes);
  for (std::size_t row = 0; row < rect.rows; row += chunkRows) {
    const std::size_t rows = std::min<std::size_t>(chunkRows, rect.rows - row);
    for (std::size_t r = 0; r < rows; ++r) {
      const std::span<const std::uint8_t> line = pixels.subspan((row + r) * pixelRowBytes, pixelRowBytes);
      const std::span<std::uint8_t> newRow = std::span(newBits_).subspan(r * bitRowBytes, bitRowBytes);
      const std::span<std::uint8_t> oldRow = std::span(oldBits_).subspan(r * bitRowBytes, bitRowBytes);
      TurnRow(line, grays ? tables.dark : white, pixelsPerByte, newRow);
      if (grays) {
        TurnRow(line, tables.either, pixelsPerByte, oldRow);
      } else if (seeking && !graysSeen_) {
        graysSeen_ = std::ranges::any_of(line, [&tables](std::uint8_t b) { return tables.either.at(b) != 0; });
      }
    }
    const auto first = static_cast<std::uint16_t>(rect.firstRow + row);
    const auto count16 = static_cast<std::uint16_t>(rows);
    const std::span<const std::uint8_t> newPart = std::span(newBits_).first(rows * bitRowBytes);
    const std::span<const std::uint8_t> oldPart = grays ? std::span(oldBits_).first(rows * bitRowBytes) : newPart;
    if (!WritePlanes(rect, first, count16, newPart, oldPart)) {
      return true;
    }
  }
  return pass_.next >= count;
}

bool PlanePanel::WriteStripBits(core::PanelPicture& picture, std::size_t index, const core::PanelRect& rect) noexcept {
  const std::size_t bytes = ((std::size_t{rect.columns} + 7) / 8) * rect.rows;
  if (picture.Levels() != 4 || bytes > kChunkBytes) {
    return false;
  }
  const bool grays = pass_.pass == Pass::kGrays;
  const core::PlaneRule image = panelLevels_ == 4 ? core::PlaneRule::kWhite : core::PlaneRule::kLight;
  const std::array<core::PlaneStrip, 2> planes{
      {{.rule = grays ? core::PlaneRule::kDarkGray : image, .bits = std::span(newBits_).first(bytes)},
       {.rule = core::PlaneRule::kEitherGray, .bits = std::span(oldBits_).first(bytes)}}};
  const core::StripBits written = picture.WriteBits(index, std::span(planes).first(grays ? 2 : 1));
  if (written == core::StripBits::kNotWritten) {
    return false;
  }
  if (written == core::StripBits::kGrays && !grays && panelLevels_ == 4) {
    graysSeen_ = true;
  }
  static_cast<void>(WritePlanes(rect, rect.firstRow, rect.rows, planes[0].bits, planes[grays ? 1 : 0].bits));
  return true;
}

bool PlanePanel::WritePlanes(const core::PanelRect& rect, std::uint16_t firstRow, std::uint16_t rows,
                             std::span<const std::uint8_t> newBits, std::span<const std::uint8_t> oldBits) noexcept {
  if ((pass_.toNew && !WritePlane(DisplayPlane::kNew, rect, firstRow, rows, newBits)) ||
      (pass_.toOld && !WritePlane(DisplayPlane::kOld, rect, firstRow, rows, oldBits))) {
    Fail(Step::kWrite);
    return false;
  }
  return true;
}

bool PlanePanel::WritePlane(DisplayPlane plane, const core::PanelRect& rect, std::uint16_t firstRow, std::uint16_t rows,
                            std::span<const std::uint8_t> bits) noexcept {
  // From the first write until EndPass(), the plane holds neither its previous
  // content nor the picture. If a pass ends before its first write, the plane
  // is unchanged.
  memory_.at(plane == DisplayPlane::kNew ? newIs_ : OldIs()) = kUnknown;
  const core::DisplaySize size = controller_.Size();
  if (checking_) {
    const std::size_t rowBytes = size.RowBytes();
    const std::size_t across = (std::size_t{rect.columns} + 7) / 8;
    std::uint32_t& sum = passSum_.at(plane == DisplayPlane::kNew ? 0 : 1);
    for (std::size_t r = 0; r < rows; ++r) {
      for (std::size_t c = 0; c < across; ++c) {
        sum += Sum(((firstRow + r) * rowBytes) + (rect.firstColumn / 8) + c, bits[(r * across) + c]);
      }
    }
  }
  if (rect.firstColumn == 0 && rect.columns == size.width) {
    return controller_.WriteRows(plane, firstRow, bits.first(std::size_t{rows} * size.RowBytes()));
  }
  const DisplayWindow window{.firstRow = firstRow,
                             .rows = rows,
                             .firstByte = static_cast<std::uint16_t>(rect.firstColumn / 8),
                             .bytes = static_cast<std::uint16_t>((rect.columns + 7) / 8)};
  return controller_.WriteWindow(plane, window, bits.first(window.Size()));
}

void PlanePanel::EndPass(std::uint64_t now) noexcept {
  const std::uint64_t took = now - pass_.startedUs;
  BN_TRACE_TOP_SPAN_SINCE(kSpanPicturePass, pass_.traceStartUs, std::uint32_t{std::to_underlying(pass_.pass)});
  Content written = showingContent_;
  if (pass_.pass == Pass::kGrays) {
    written = kMarks;
  } else if (pass_.pass == Pass::kPrepare) {
    written = preparedContent_;
  }
  if (pass_.toNew) {
    memory_.at(newIs_) = written;
    memorySum_.at(newIs_) = passSum_[0];
  }
  if (pass_.toOld) {
    memory_.at(OldIs()) = written;
    memorySum_.at(OldIs()) = passSum_[1];
  }
  Changed();
  switch (pass_.pass) {
    case Pass::kRefresh:
      report_.writeUs = took;
      StartRefresh(now);
      break;
    case Pass::kGrays: {
      report_.grayWriteUs = took;
      darkSum_ = passSum_[0];
      eitherSum_ = passSum_[1];
      marksKnown_ = checking_;
      offAfterRefresh_ = restAfterUs_ == 0 || hurried_;
      if (!controller_.StartGrayRefresh(offAfterRefresh_ ? AfterRefresh::kPowerOff : AfterRefresh::kStayPowered)) {
        Fail(Step::kGrayPass);
        return;
      }
      waitSinceUs_ = now;
      phase_ = Phase::kGrayRefreshing;
      break;
    }
    case Pass::kSettle:
      report_.settleUs = took;
      report_.settled = true;
      Done();
      break;
    case Pass::kPrepare:
      preparedGrays_ = graysSeen_;
      graysSeen_ = false;
      aheadSum_ = passSum_[0];
      aheadKnown_ = checking_;
      phase_ = afterPrepare_;
      break;
  }
}

void PlanePanel::LeaveGraysOut(std::uint64_t now) noexcept {
  report_.graysLeftOut = true;
  if (!controller_.PowerOff()) {
    Fail(Step::kPowerOff);
    return;
  }
  waitSinceUs_ = now;
  phase_ = Phase::kPoweringOff;
}

void PlanePanel::GiveUpPass(std::uint64_t now) noexcept {
  switch (pass_.pass) {
    case Pass::kRefresh:
      report_.givenUp = true;
      showing_ = nullptr;
      if (powered_) {
        if (!controller_.PowerOff()) {
          Fail(Step::kPowerOff);
          return;
        }
        waitSinceUs_ = now;
        phase_ = Phase::kPoweringOff;
      } else {
        phase_ = Phase::kIdle;
      }
      break;
    case Pass::kGrays:
      // Skip the grays, and request no more strips from this picture.
      showing_ = nullptr;
      LeaveGraysOut(now);
      break;
    case Pass::kSettle:
      Done();
      break;
    case Pass::kPrepare:
      prepared_ = nullptr;
      phase_ = afterPrepare_;
      break;
  }
}

void PlanePanel::StartRefresh(std::uint64_t now) noexcept {
  // Keep the voltages on for the gray pass, or for the time that Show()
  // requested.
  const bool grayPass = graysSeen_ && panelLevels_ == 4;
  offAfterRefresh_ = !grayPass && (restAfterUs_ == 0 || hurried_);
  PowerOn();
  if (!controller_.StartRefresh(mode_, offAfterRefresh_ ? AfterRefresh::kPowerOff : AfterRefresh::kStayPowered)) {
    Fail(Step::kRefresh);
    return;
  }
  report_.refreshAtUs = now;
  waitSinceUs_ = now;
  phase_ = Phase::kRefreshing;
  shownSum_ = memorySum_.at(newIs_);
  shownKnown_ = checking_ && memory_.at(newIs_) >= kBlank;
  showing_->RefreshStarted();
}

void PlanePanel::PowerOn() noexcept {
  if (!powered_) {
    powered_ = true;
    newIsAtPowerOn_ = newIs_;
  }
}

void PlanePanel::PoweredOff() noexcept {
  if (powered_ && controller_.PlanesKept() == PlaneKeeping::kSwapping) {
    // On an X4, the planes return to the roles that they had when the voltages
    // came on, but only if every refresh since then was a fast one. After any
    // other refresh, nobody knows their roles. So treat both planes as unknown,
    // and write the picture again.
    newIs_ = newIsAtPowerOn_;
    memory_ = {kUnknown, kUnknown};
  }
  powered_ = false;
}

void PlanePanel::AfterShown(std::uint64_t now) noexcept {
  if (!powered_) {
    AtRest(now);
    return;
  }
  // After a fast refresh without grays, the old-image plane holds the picture.
  // So release the picture, and wait for the next page. If the voltages switch
  // off before a page comes, a panel that swaps loses its planes, and the next
  // turn uses a half refresh.
  if (turnQueued_ && turnWaitUs_ != 0 && showing_ != nullptr && FastRight()) {
    showing_ = nullptr;
    hurried_ = false;
    restAfterUs_ = turnWaitUs_;
  }
  if (restAfterUs_ > 0 && !hurried_) {
    restUntilUs_ = now + restAfterUs_;
    phase_ = Phase::kResting;
    return;
  }
  if (!controller_.PowerOff()) {
    Fail(Step::kPowerOff);
    return;
  }
  waitSinceUs_ = now;
  phase_ = Phase::kPoweringOff;
}

void PlanePanel::AtRest(std::uint64_t now) noexcept {
  static_cast<void>(now);
  if (showing_ != nullptr && !FastRight()) {
    BeginPass(*showing_, Pass::kSettle, false, true);
    phase_ = Phase::kSettling;
    return;
  }
  Done();
}

void PlanePanel::Done() noexcept {
  showing_ = nullptr;
  phase_ = Phase::kIdle;
}

bool PlanePanel::ControllerFree(std::uint64_t now, Step step) noexcept {
  if (controller_.Busy()) {
    if (now - waitSinceUs_ > kGiveUpUs) {
      Fail(step);
    }
    return false;
  }
  // Busy() itself sends the later commands of a refresh, which can fail.
  if (controller_.Failed()) {
    Fail(step);
    return false;
  }
  return true;
}

void PlanePanel::Changed() noexcept {
  if (checking_) {
    checkDue_ = true;
    checkRow_ = 0;
  }
}

bool PlanePanel::CheckStep() noexcept {
  if (!checking_ || !checkDue_ || controller_.Busy()) {
    return false;
  }
  const core::DisplaySize size = controller_.Size();
  const std::size_t rowBytes = size.RowBytes();
  const std::size_t height = size.height;
  if (checkRow_ == 0) {
    readSum_ = {0, 0};
  }
  const std::size_t which = checkRow_ >= height ? 1 : 0;
  const std::size_t row = checkRow_ - (which * height);
  const std::size_t rows = std::min(std::max<std::size_t>(1, kChunkBytes / rowBytes), height - row);
  const std::span<std::uint8_t> read = std::span(newBits_).first(rows * rowBytes);
  if (!controller_.ReadRows(which == 0 ? DisplayPlane::kNew : DisplayPlane::kOld, static_cast<std::uint16_t>(row),
                            read)) {
    BN_TRACE_INSTANT(kInstantPlanesUnreadable, 0);
    checking_ = false;
    return true;
  }
  for (std::size_t i = 0; i < read.size(); ++i) {
    readSum_.at(which) += Sum((row * rowBytes) + i, read[i]);
  }
  checkRow_ += rows;
  if (checkRow_ < 2 * height) {
    return true;
  }
  // The check has read both planes. Compare each with what it should hold.
  checkDue_ = false;
  checkRow_ = 0;
  ++planesChecked_;
  planeChecks.Add();
  for (std::size_t plane = 0; plane < 2; ++plane) {
    const std::size_t memory = plane == 0 ? newIs_ : OldIs();
    std::uint32_t held = 2;
    if (memory_.at(memory) != kUnknown) {
      held = readSum_.at(plane) == memorySum_.at(memory) ? 1 : 0;
    }
    if (held == 0) {
      ++planesUnexpected_;
      planesUnexpected.Add();
    }
    BN_TRACE_INSTANT(plane == 0 ? kInstantNewPlaneHeld : kInstantOldPlaneHeld, held);
    if (held != 1) {
      BN_TRACE_INSTANT(plane == 0 ? kInstantNewPlaneFound : kInstantOldPlaneFound,
                       Found(readSum_.at(plane), plane == 0 ? OldIs() : newIs_));
    }
  }
  return true;
}

std::uint32_t PlanePanel::Found(std::uint32_t sum, std::size_t other) const noexcept {
  if (memory_.at(other) != kUnknown && sum == memorySum_.at(other)) {
    return 2;
  }
  if (shownKnown_ && sum == shownSum_) {
    return 3;
  }
  if (marksKnown_ && sum == darkSum_) {
    return 4;
  }
  if (marksKnown_ && sum == eitherSum_) {
    return 5;
  }
  if (sum == blankSum_) {
    return 6;
  }
  return aheadKnown_ && sum == aheadSum_ ? 7 : 0;
}

std::uint32_t PlanePanel::Sum(std::size_t position, std::uint8_t value) noexcept {
  std::uint32_t x = (static_cast<std::uint32_t>(position) * 0x9E3779B1U) ^ (std::uint32_t{value} * 0x85EBCA6BU);
  x ^= x >> 15U;
  x *= 0x2C1B3C6DU;
  x ^= x >> 12U;
  return x;
}

void PlanePanel::Fail(Step step) noexcept {
  BN_TRACE_INSTANT(kInstantPanelFailed, std::uint32_t{std::to_underlying(step)});
  // The controller may be in the middle of a refresh that never ends, or at
  // rest with its drive voltages on. Only Stop() then switches the voltages
  // off.
  controller_.Stop();
  started_ = false;
  powered_ = false;
  memory_ = {kUnknown, kUnknown};
  shown_ = kUnknown;
  phase_ = Phase::kFailed;
  showing_ = nullptr;
  prepared_ = nullptr;
}

}  // namespace bn::hw

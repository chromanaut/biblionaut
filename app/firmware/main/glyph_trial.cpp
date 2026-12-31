#include "glyph_trial.h"

#include <array>
#include <cstdint>
#include <string_view>

#include "books/card_paths.h"
#include "font/runtime_face.h"
#include "font_policy.h"
#include "hw/platform.h"

namespace bn::firmware {
namespace {

constexpr std::string_view kComparisons[] = {"BN-GLYPHS-SD",
                                             "BN-GLYPHS-SD-SANS",
                                             "BN-GLYPHS-RAM-32",
                                             "BN-GLYPHS-RAM-38",
                                             "BN-GLYPHS-RAM-SD-METRIC-FIFO-32",
                                             "BN-GLYPHS-RAM-SD-METRIC-FIFO-38",
                                             "BN-GLYPHS-RAM-SD-METRIC",
                                             "BN-GLYPHS-RAM-SD-METRIC-SANS",
                                             "BN-GLYPHS-RAM-SD-METRIC-28",
                                             "BN-GLYPHS-RAM-SD-METRIC-FIFO",
                                             "BN-GLYPHS-RAM-SD-METRIC-FIFO-SANS",
                                             "BN-GLYPHS-RAM-SD-METRIC-FIFO-28",
                                             "BN-GLYPHS-RAM-SD-METRIC-SIZE",
                                             "BN-GLYPHS-RAM-SD-METRIC-SIZE-WIDE",
                                             "BN-GLYPHS-RAM-SD-METRIC-SIZE-BATCH",
                                             "BN-GLYPHS-RAM-SD-METRIC-SIZE-KEEP",
                                             "BN-GLYPHS-RAM-SD-METRIC-SIZE-FIXED",
                                             "BN-GLYPHS-RAM-SD-METRIC-SIZE-SPLIT",
                                             "BN-GLYPHS-RAM-SD-METRIC-SIZE-SANS",
                                             "BN-GLYPHS-RAM-SD-METRIC-SIZE-28",
                                             "BN-GLYPHS-RAM-SD-METRIC-CLOCK",
                                             "BN-GLYPHS-RAM-SD-METRIC-CLOCK-SANS",
                                             "BN-GLYPHS-RAM-SD-METRIC-CLOCK-28",
                                             "BN-GLYPHS-RAM-SD-JOIN",
                                             "BN-GLYPHS-RAM-SD-JOIN-SANS",
                                             "BN-GLYPHS-RAM-SD",
                                             "BN-GLYPHS-RAM-SD-SANS",
                                             "BN-GLYPHS-HOT",
                                             "BN-GLYPHS-HOT-SANS",
                                             "BN-GLYPHS-RAM-HOT",
                                             "BN-GLYPHS-RAM-HOT-SANS",
                                             "BN-GLYPHS",
                                             "BN-GLYPHS-SANS",
                                             "BN-GLYPHS-RAM",
                                             "BN-GLYPHS-RAM-SANS",
                                             "BN-SCALED",
                                             "BN-SCALED-SANS",
                                             "BN-RUNS-SD-MENU",
                                             "BN-RUNS-SD-22",
                                             "BN-RUNS-SD-22-SANS",
                                             "BN-RUNS-SD-38",
                                             "BN-RUNS-SD-38-SANS",
                                             "BN-RUNS-SD",
                                             "BN-RUNS-SD-SANS",
                                             "BN-RUNS",
                                             "BN-RUNS-SANS"};
std::string_view selected;
bool resume = false;
bool coldCard = false;

constexpr std::string_view kCardPath = reader::kGlyphCachePath;
// Use the interactive cache policy on a scripted page, including
// measurements and retained RAM pictures, under the tour's card root.
bool LiveCaches() noexcept { return selected.starts_with("BN-RUNS-SD"); }
bool BySize() noexcept { return LiveCaches() || selected.starts_with("BN-GLYPHS-RAM-SD-METRIC-SIZE"); }

bool UsesMetrics() noexcept { return LiveCaches() || selected.starts_with("BN-GLYPHS-RAM-SD-METRIC"); }
bool KeepBody() noexcept { return LiveCaches() || selected.ends_with("-KEEP"); }
bool BatchPreviews() noexcept { return BySize() && (selected.ends_with("-BATCH") || KeepBody()); }
bool UsesCard() noexcept { return selected.contains("-SD"); }

FontPolicy PolicyForSelection() noexcept {
  using Card = font_tool::CardGlyphs;
  using Policy = font_tool::MetricCache::Policy;
  FontPolicy policy;
  policy.flash = !selected.starts_with("BN-GLYPHS-RAM");
  policy.card = UsesCard();
  policy.retain = policy.card || selected.contains("-HOT");
  policy.metrics = UsesMetrics();
  policy.bySize = BySize();
  policy.base = LiveCaches();
  policy.keepBody = KeepBody();
  policy.batch = BatchPreviews();
  policy.wide = selected.ends_with("-WIDE") || policy.batch;
  if (!UsesMetrics() && !selected.contains("-JOIN")) {
    policy.reads = Card::Reads::kSeparate;
  }
  if (selected.ends_with("-FIXED")) {
    policy.growth = Card::Growth::kFixed;
  }
  if (selected.ends_with("-SPLIT")) {
    policy.growth = Card::Growth::kOnCollision;
  }
  if (selected.contains("-CLOCK")) {
    policy.replacement = Policy::kSecondChance;
  } else if (!BySize() && !selected.contains("-FIFO")) {
    policy.replacement = Policy::kOriginalLimit;
  }
  return policy;
}

FontPolicy policyForRun;
}  // namespace

bool SelectGlyphTrial(std::string_view request) noexcept {
  constexpr std::string_view kResume = " RESUME";
  const bool saved = request.ends_with(kResume);
  if (saved) {
    request.remove_suffix(kResume.size());
  }
  constexpr std::string_view kCold = " COLD";
  const bool reset = !saved && request.ends_with(kCold);
  if (reset) {
    request.remove_suffix(kCold.size());
  }
  for (const auto& comparison : kComparisons) {
    if (request == comparison) {
      if (reset && !comparison.starts_with("BN-GLYPHS-RAM-SD") && comparison != "BN-RUNS-SD-MENU") {
        return false;
      }
      coldCard = reset;
      selected = comparison;
      policyForRun = PolicyForSelection();
      resume = saved;
      return true;
    }
  }
  return false;
}

std::string_view GlyphTrialCommand() noexcept { return selected; }

bool UsesSizeMenu() noexcept { return selected == "BN-RUNS-SD-MENU"; }

std::uint16_t GlyphTrialSize() noexcept {
  if (selected.starts_with("BN-RUNS-SD-22")) {
    return 22;
  }
  if (selected.starts_with("BN-RUNS-SD-38")) {
    return 38;
  }
  if (selected.ends_with("-32")) {
    return 32;
  }
  if (selected.ends_with("-38")) {
    return 38;
  }
  if (selected.ends_with("-28")) {
    return 28;
  }
  if ((UsesSizeMenu() && resume) || selected.starts_with("BN-SCALED") || selected.starts_with("BN-GLYPHS")) {
    return 31;
  }
  return 30;
}
bool GlyphTrialResumes() noexcept { return resume; }

FontPolicy ReaderFontPolicy() noexcept { return policyForRun; }

bool ResetTrialCaches() noexcept {
  static_assert(reader::kCardRoot == "/.bn-sizes");

  if (coldCard) {
    const auto remove = [](std::string_view path) {
      const auto status = hw::SystemStorage().Remove(path);
      return status == core::StorageStatus::kOk || status == core::StorageStatus::kNotFound;
    };
    // The menu control isolates measurement time. Keep the pictures
    // warm and reset just the three sizes used by this script.
    if (!UsesSizeMenu() && !remove(kCardPath)) {
      return false;
    }
    if (UsesSizeMenu()) {
      for (const auto size : std::array<std::uint16_t, 3>{29, 30, 31}) {
        if (!remove(MetricPath(size).path.data())) {
          return false;
        }
      }
    } else if (BySize()) {
      constexpr auto kSizes = font_tool::kRuntimeBodySizes;
      for (auto size = kSizes.first; size <= kSizes.last; ++size) {
        if (!remove(MetricPath(size).path.data())) {
          return false;
        }
      }
    } else if (UsesMetrics() && !remove(MetricPath(0).path.data())) {
      return false;
    }
  }
  return true;
}
}  // namespace bn::firmware

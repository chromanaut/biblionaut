#include "fonts/shaped_line.h"

#include <SheenBidi/SBAlgorithm.h>
#include <SheenBidi/SBBase.h>
#include <SheenBidi/SBCodepointSequence.h>
#include <SheenBidi/SBLine.h>
#include <SheenBidi/SBParagraph.h>
#include <SheenBidi/SBScript.h>
#include <SheenBidi/SBScriptLocator.h>
#include <hb-ot.h>
#include <hb.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <limits>
#include <memory>

#include "core/region_heap.h"
#include "core/utf8.h"

namespace {
// The heap of the current call. The allocation hooks of both libraries have no
// context argument. An object that a library keeps between calls must not use
// this heap (Initialize()).
bn::fonts::ShapeMemory active{};
bool exhausted = false;

void* Resize(void* p, std::size_t n) {
  void* result = active.resize(active.context, p, n);
  exhausted |= n != 0 && result == nullptr;
  return result;
}
}  // namespace

// The allocator hooks must match the C symbols used by HarfBuzz and SheenBidi.
// NOLINTBEGIN(readability-identifier-naming)
extern "C" void* hb_malloc_impl(std::size_t size) { return Resize(nullptr, size); }
extern "C" void* hb_realloc_impl(void* p, std::size_t size) { return Resize(p, size); }
extern "C" void hb_free_impl(void* p) {
  if (p != nullptr) {
    Resize(p, 0);
  }
}
extern "C" void* hb_calloc_impl(std::size_t count, std::size_t size) {
  if (size != 0 && count > std::numeric_limits<std::size_t>::max() / size) {
    exhausted = true;
    return nullptr;
  }
  void* result = Resize(nullptr, count * size);
  if (result != nullptr) {
    std::memset(result, 0, count * size);
  }
  return result;
}
extern "C" void* bn_bidi_malloc(std::size_t size) { return Resize(nullptr, size); }
extern "C" void bn_bidi_free(void* p) { hb_free_impl(p); }
// NOLINTEND(readability-identifier-naming)

namespace bn::fonts {
namespace {
template <auto Release, class T>
auto Hold(T* p) {
  return std::unique_ptr<T, decltype(Release)>(p, Release);
}

// Makes HarfBuzz allocate its Unicode and OpenType function tables, which it
// keeps, from static storage. Otherwise it would allocate them during the first
// call, from a heap that the caller then reuses.
//
// Never pass a language from a book to HarfBuzz. It keeps every language that
// it has seen for the life of the process, and would allocate the record from
// the heap of the current call.
bool Initialize() {
  alignas(16) static std::array<std::uint8_t, kShapingTables> storage{};
  core::RegionHeap heap(storage);
  active = {&heap, [](void* context, void* p, std::size_t n) -> void* {
              auto& permanent = *static_cast<core::RegionHeap*>(context);
              if (n != 0) {
                return permanent.Resize(p, n);
              }
              if (p != nullptr) {
                permanent.Free(p);
              }
              return nullptr;
            }};
  hb_unicode_funcs_get_default();
  auto* font = hb_font_create(hb_face_get_empty());
  hb_ot_font_set_funcs(font);
  hb_font_destroy(font);
  active = {};
  return !exhausted && heap.IsConsistent() && heap.MisuseCount() == 0;
}

ShapedLine Prepare(std::span<const std::uint8_t> file, unsigned pixels, std::string_view text, std::size_t begin,
                   std::size_t end, std::span<PositionedGlyph> output) {
  if (file.empty() || file.size() > std::size_t{16} * 1024 * 1024 || pixels == 0 || pixels > 256 ||
      text.size() > 4096 || begin >= end || end > text.size()) {
    return {ShapeStatus::kInvalid};
  }
  for (std::size_t i = 0; i < text.size();) {
    const auto ch = core::CharacterAt(text, i);
    const auto next = i + ch.bytes;
    if (!ch.good || (i < begin && next > begin) || (i < end && next > end)) {
      return {ShapeStatus::kInvalid};
    }
    i = next;
  }

  const SBCodepointSequence sequence{SBStringEncodingUTF8, text.data(), text.size()};
  const auto algorithm = Hold<SBAlgorithmRelease>(SBAlgorithmCreate(&sequence));
  if (!algorithm) {
    return {ShapeStatus::kNoRoom};
  }
  const auto paragraph =
      Hold<SBParagraphRelease>(SBAlgorithmCreateParagraph(algorithm.get(), 0, text.size(), SBLevelDefaultLTR));
  if (!paragraph || SBParagraphGetLength(paragraph.get()) != text.size()) {
    return {ShapeStatus::kInvalid};
  }
  const auto line = Hold<SBLineRelease>(SBParagraphCreateLine(paragraph.get(), begin, end - begin));
  const auto locator = Hold<SBScriptLocatorRelease>(SBScriptLocatorCreate());
  if (!line || !locator) {
    return {ShapeStatus::kNoRoom};
  }
  std::array<SBScriptAgent, 64> scripts{};
  std::size_t count = 0;
  SBScriptLocatorLoadCodepoints(locator.get(), &sequence);
  while (SBScriptLocatorMoveNext(locator.get()) != 0) {
    const auto& script = *SBScriptLocatorGetAgent(locator.get());
    if (script.offset >= end) {
      break;
    }
    if (script.offset + script.length <= begin) {
      continue;
    }
    if (count == scripts.size()) {
      return {ShapeStatus::kNoRoom};
    }
    scripts[count++] = script;
  }
  const auto blob = Hold<hb_blob_destroy>(hb_blob_create(reinterpret_cast<const char*>(file.data()),
                                                         static_cast<unsigned>(file.size()), HB_MEMORY_MODE_READONLY,
                                                         nullptr, nullptr));
  const auto face = Hold<hb_face_destroy>(hb_face_create(blob.get(), 0));
  if (hb_face_get_glyph_count(face.get()) == 0) {
    return {ShapeStatus::kInvalid};
  }
  const auto font = Hold<hb_font_destroy>(hb_font_create(face.get()));
  hb_ot_font_set_funcs(font.get());
  const int scale = static_cast<int>(pixels * 64);
  hb_font_set_scale(font.get(), scale, scale);
  const auto buffer = Hold<hb_buffer_destroy>(hb_buffer_create());
  ShapedLine result{ShapeStatus::kOk, 0, 0, SBParagraphGetBaseLevel(paragraph.get()) != 0};
  std::size_t covered = 0;
  const auto* runs = SBLineGetRunsPtr(line.get());
  for (std::size_t i = 0; i < SBLineGetRunCount(line.get()); ++i) {
    const auto& run = runs[i];
    const bool rtl = (run.level & 1U) != 0;
    // SheenBidi lists the direction runs in visual order, and the script runs
    // in the order of the text. Reverse the script runs in a right-to-left run.
    for (std::size_t j = 0; j < count; ++j) {
      const auto& script = scripts[rtl ? count - 1 - j : j];
      const auto first = std::max(script.offset, run.offset);
      const auto last = std::min(script.offset + script.length, run.offset + run.length);
      if (first >= last) {
        continue;
      }
      covered += last - first;
      hb_buffer_reset(buffer.get());
      hb_buffer_add_utf8(buffer.get(), text.data(), static_cast<int>(text.size()), static_cast<unsigned>(first),
                         static_cast<int>(last - first));
      hb_buffer_set_direction(buffer.get(), rtl ? HB_DIRECTION_RTL : HB_DIRECTION_LTR);
      hb_buffer_set_script(buffer.get(), hb_script_from_iso15924_tag(SBScriptGetUnicodeTag(script.script)));
      if (hb_shape_full(font.get(), buffer.get(), nullptr, 0, nullptr) == 0 ||
          hb_buffer_allocation_successful(buffer.get()) == 0) {
        return {ShapeStatus::kFailed};
      }
      unsigned n = 0;
      const auto* info = hb_buffer_get_glyph_infos(buffer.get(), &n);
      const auto* pos = hb_buffer_get_glyph_positions(buffer.get(), nullptr);
      if (n > output.size() - result.count) {
        return {ShapeStatus::kNoRoom};
      }
      if (n != 0 && (info == nullptr || pos == nullptr)) {
        return {ShapeStatus::kFailed};
      }
      for (unsigned k = 0; k < n; ++k) {
        if (info[k].codepoint == 0) {
          return {ShapeStatus::kMissingGlyph};
        }
        const auto x = static_cast<std::int64_t>(result.advance) + pos[k].x_offset;
        const auto advance = static_cast<std::int64_t>(result.advance) + pos[k].x_advance;
        if (x < INT32_MIN || x > INT32_MAX || advance < INT32_MIN || advance > INT32_MAX) {
          return {ShapeStatus::kFailed};
        }
        output[result.count++] = {info[k].codepoint, info[k].cluster, static_cast<std::int32_t>(x), pos[k].y_offset,
                                  pos[k].x_advance};
        result.advance = static_cast<std::int32_t>(advance);
      }
    }
  }
  if (covered != end - begin) {
    return {ShapeStatus::kFailed};
  }
  return result;
}
}  // namespace

bool VisualPositions(ShapeMemory memory, std::string_view text, bool rtl, std::span<std::uint16_t> positions) noexcept {
  if (active.resize != nullptr || memory.resize == nullptr || text.empty() || text.size() > 4096 ||
      text.size() > positions.size()) {
    return false;
  }
  for (std::size_t at = 0; at < text.size();) {
    const auto ch = core::CharacterAt(text, at);
    if (!ch.good) {
      return false;
    }
    at += ch.bytes;
  }
  active = memory;
  exhausted = false;
  const bool ok = [&] {
    const SBCodepointSequence sequence{SBStringEncodingUTF8, text.data(), text.size()};
    const auto algorithm = Hold<SBAlgorithmRelease>(SBAlgorithmCreate(&sequence));
    if (!algorithm) {
      return false;
    }
    const auto paragraph = Hold<SBParagraphRelease>(
        SBAlgorithmCreateParagraph(algorithm.get(), 0, text.size(), static_cast<SBLevel>(rtl ? 1 : SBLevelDefaultLTR)));
    if (!paragraph || SBParagraphGetLength(paragraph.get()) != text.size()) {
      return false;
    }
    const auto line = Hold<SBLineRelease>(SBParagraphCreateLine(paragraph.get(), 0, text.size()));
    if (!line) {
      return false;
    }
    const auto* runs = SBLineGetRunsPtr(line.get());
    std::uint16_t order = 0;
    for (std::size_t i = 0; i < SBLineGetRunCount(line.get()); ++i) {
      const auto& run = runs[i];
      if (run.offset + run.length > text.size()) {
        return false;
      }
      for (std::size_t j = 0; j < run.length; ++j) {
        positions[run.offset + ((run.level & 1U) != 0 ? run.length - j - 1 : j)] = order++;
      }
    }
    return order == text.size();
  }();
  active = {};
  const bool success = ok && !exhausted;
  exhausted = false;
  return success;
}

ShapedLine ShapeLine(ShapeMemory memory, std::span<const std::uint8_t> file, unsigned pixels, std::string_view text,
                     std::size_t begin, std::size_t end, std::span<PositionedGlyph> output) noexcept {
  if (memory.resize == nullptr || active.resize != nullptr) {
    return {ShapeStatus::kFailed};
  }
  static const bool kReady = Initialize();
  if (!kReady) {
    return {ShapeStatus::kFailed};
  }
  active = memory;
  exhausted = false;
  const auto result = Prepare(file, pixels, text, begin, end, output);
  active = {};
  return exhausted ? ShapedLine{ShapeStatus::kNoRoom} : result;
}
}  // namespace bn::fonts

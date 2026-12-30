#include "glyph_trial.h"

#ifdef BN_INTERACTIVE_FONTS
#include "reader_fonts.h"
#endif

#include <esp_heap_caps.h>
#include <esp_partition.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>
#include <ft2build.h>
#include <multi_heap.h>
#include FT_FREETYPE_H
#include FT_MODULE_H
#include FT_SYSTEM_H

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <new>
#include <span>
#include <string_view>
#include <utility>

#ifdef BN_RUNTIME_BOOK
#include <esp_attr.h>
#include <esp_rom_sys.h>

#include <expected>
#include <optional>

#include "core/byte_map.h"
#ifdef BN_RUNTIME_MIXED
#include "books/page_pictures.h"
#include "font/mixed_page.h"
#include "hw/platform.h"
#include "reader/book_viewer.h"
#endif
#include "font/runtime_face.h"
#endif
#include "core/checksum.h"
#include "core/endian.h"
#include "core/nor_flash.h"
#include "core/trace_stream.h"
#ifdef BN_BUILTIN_FONTS
#include "books/card_paths.h"
#include "books/trace_ids.h"
#include "core/trace.h"
#include "draw/builtin_face.h"
#include "font/card_glyphs.h"
#include "font/metric_cache.h"
#include "font/size_metrics.h"
#endif
#include "draw/font.h"
#include "draw/glyph_store.h"
#include "font/glyph.h"
#ifdef BN_READER_PLAN
#include "draw/face_plan.h"
#include "font/face_plan.h"
#include "font/reader_measure.h"
#include "layout/chapter_pager.h"
#endif
#include "app/screen_switcher.h"
#include "books/workspace.h"
#include "ui/glyph_panel.h"

namespace bn::firmware {
namespace {

using Placed = ui::GlyphPanel::Placed;
constexpr std::size_t kMiB = 1024 * 1024;
constexpr std::size_t kStoreAt = 13 * kMiB;
#ifdef BN_BUILTIN_FONTS
constexpr std::size_t kTrialAt = draw::BuiltinFace::kImageLimit;
static_assert(kStoreAt == draw::BuiltinFace::kStoreAt);
#else
constexpr std::size_t kTrialAt = 12 * kMiB;
constexpr std::size_t kFontBytes = 482540;
#endif
constexpr std::uint32_t kFont = 0xAEA5212AU;  // The pinned Noto Serif Regular file.
constexpr std::uint32_t kFirst = 33;
constexpr std::size_t kLetters = 94;
constexpr std::size_t kStack = 28 * 1024;
constexpr std::size_t kSizes = 5;
constexpr std::size_t kBatch = 4;

enum class Mode : std::uint8_t { kImage, kSize, kPage, kRegion, kBatch, kDefer, kCut, kCarry };
enum class Seed : std::uint8_t { kNone, kAscii, kPage };
struct Comparison {
  std::string_view command;
  const char* name;
  Mode mode;
  Seed seed = Seed::kNone;
};

#ifdef BN_READER_PLAN
// NOLINTBEGIN(portability-no-assembler): labels of the embedded plan.
#ifndef BN_BUILTIN_FONTS
extern const std::uint8_t kPlan[] asm("serif_plan");
extern const std::uint32_t kPlanBytes asm("serif_plan_length");
#endif
#ifdef BN_READER_SEED
extern const std::uint8_t kMetricSeed[] asm("serif_seed");
extern const std::uint32_t kMetricSeedBytes asm("serif_seed_length");
#endif
// NOLINTEND(portability-no-assembler)
#endif

#ifdef BN_INTERACTIVE_FONTS
constexpr bool kLive = true;
constexpr Comparison kDefault{"", "live", Mode::kRegion};
#else
[[maybe_unused]] constexpr bool kLive = false;
constexpr Comparison kDefault{"BN-STORE", "region", Mode::kRegion};
#endif
constexpr Comparison kComparisons[] = {kDefault,
#ifdef BN_READER_PLAN
#ifdef BN_RUNTIME_SIZES
#ifdef BN_BUILTIN_FONTS
                                       {"BN-GLYPHS-SD", "sd", Mode::kRegion},
                                       {"BN-GLYPHS-SD-SANS", "sd-sans", Mode::kRegion},
                                       {"BN-GLYPHS-RAM-32", "ram-32", Mode::kRegion},
                                       {"BN-GLYPHS-RAM-38", "ram-38", Mode::kRegion},
                                       {"BN-GLYPHS-RAM-SD-METRIC-FIFO-32", "fifo-32", Mode::kRegion},
                                       {"BN-GLYPHS-RAM-SD-METRIC-FIFO-38", "fifo-38", Mode::kRegion},
                                       {"BN-GLYPHS-RAM-SD-METRIC", "metrics-sd", Mode::kRegion},
                                       {"BN-GLYPHS-RAM-SD-METRIC-SANS", "metrics-sd-sans", Mode::kRegion},
                                       {"BN-GLYPHS-RAM-SD-METRIC-28", "metrics-28", Mode::kRegion},
                                       {"BN-GLYPHS-RAM-SD-METRIC-FIFO", "fifo", Mode::kRegion},
                                       {"BN-GLYPHS-RAM-SD-METRIC-FIFO-SANS", "fifo-sans", Mode::kRegion},
                                       {"BN-GLYPHS-RAM-SD-METRIC-FIFO-28", "fifo-28", Mode::kRegion},
                                       {"BN-GLYPHS-RAM-SD-METRIC-SIZE", "size-sd", Mode::kRegion},
                                       {"BN-GLYPHS-RAM-SD-METRIC-SIZE-WIDE", "size-wide", Mode::kRegion},
                                       {"BN-GLYPHS-RAM-SD-METRIC-SIZE-BATCH", "size-batch", Mode::kRegion},
                                       {"BN-GLYPHS-RAM-SD-METRIC-SIZE-KEEP", "size-keep", Mode::kRegion},
                                       {"BN-GLYPHS-RAM-SD-METRIC-SIZE-FIXED", "size-fixed", Mode::kRegion},
                                       {"BN-GLYPHS-RAM-SD-METRIC-SIZE-SPLIT", "size-split", Mode::kRegion},
                                       {"BN-GLYPHS-RAM-SD-METRIC-SIZE-SANS", "size-sd-sans", Mode::kRegion},
                                       {"BN-GLYPHS-RAM-SD-METRIC-SIZE-28", "size-sd-28", Mode::kRegion},
                                       {"BN-GLYPHS-RAM-SD-METRIC-CLOCK", "clock", Mode::kRegion},
                                       {"BN-GLYPHS-RAM-SD-METRIC-CLOCK-SANS", "clock-sans", Mode::kRegion},
                                       {"BN-GLYPHS-RAM-SD-METRIC-CLOCK-28", "clock-28", Mode::kRegion},
                                       {"BN-GLYPHS-RAM-SD-JOIN", "ram-sd-join", Mode::kRegion},
                                       {"BN-GLYPHS-RAM-SD-JOIN-SANS", "ram-sd-join-sans", Mode::kRegion},
                                       {"BN-GLYPHS-RAM-SD", "ram-sd", Mode::kRegion},
                                       {"BN-GLYPHS-RAM-SD-SANS", "ram-sd-sans", Mode::kRegion},
                                       {"BN-GLYPHS-HOT", "hot", Mode::kRegion},
                                       {"BN-GLYPHS-HOT-SANS", "hot-sans", Mode::kRegion},
                                       {"BN-GLYPHS-RAM-HOT", "ram-hot", Mode::kRegion},
                                       {"BN-GLYPHS-RAM-HOT-SANS", "ram-hot-sans", Mode::kRegion},
                                       {"BN-GLYPHS", "glyphs", Mode::kRegion},
                                       {"BN-GLYPHS-SANS", "glyphs-sans", Mode::kRegion},
                                       {"BN-GLYPHS-RAM", "glyphs-ram", Mode::kRegion},
                                       {"BN-GLYPHS-RAM-SANS", "glyphs-ram-sans", Mode::kRegion},
                                       {"BN-SCALED", "scaled", Mode::kRegion},
                                       {"BN-SCALED-SANS", "scaled-sans", Mode::kRegion},
                                       {"BN-RUNS-SD-MENU", "runs-menu", Mode::kRegion},
                                       {"BN-RUNS-SD-22", "small", Mode::kRegion},
                                       {"BN-RUNS-SD-22-SANS", "small-sans", Mode::kRegion},
                                       {"BN-RUNS-SD-38", "large", Mode::kRegion},
                                       {"BN-RUNS-SD-38-SANS", "large-sans", Mode::kRegion},
                                       {"BN-RUNS-SD", "runs-sd", Mode::kRegion},
                                       {"BN-RUNS-SD-SANS", "runs-sd-sans", Mode::kRegion},
                                       {"BN-RUNS", "runs", Mode::kRegion},
                                       {"BN-RUNS-SANS", "runs-sans", Mode::kRegion},
#endif
                                       {"BN-MENU", "menu", Mode::kRegion},
                                       {"BN-SIZES", "sizes", Mode::kRegion},
                                       {"BN-DEMAND-22", "demand-22", Mode::kRegion},
                                       {"BN-DEMAND-38", "demand-38", Mode::kRegion},
                                       {"BN-DEMAND", "demand", Mode::kRegion},
#elif defined(BN_RUNTIME_MIXED)
                                       {"BN-MIXED", "mixed", Mode::kRegion},
#elif defined(BN_RUNTIME_BOOK)
                                       {"BN-RUNTIME", "runtime", Mode::kRegion},
#endif
#ifdef BN_READER_SEED
#ifdef BN_RUNTIME_SIZES
                                       {"BN-BODY", "body", Mode::kRegion},
#else
                                       {"BN-METRICS", "metrics", Mode::kRegion},
#endif
#endif
                                       {"BN-REUSE", "reuse", Mode::kRegion},
                                       {"BN-PARAGRAPH", "paragraph", Mode::kRegion},
#endif
                                       {"BN-IMAGE", "image", Mode::kImage},
                                       {"BN-SIZE", "size", Mode::kSize},
                                       {"BN-PAGE", "page", Mode::kPage},
                                       {"BN-REGION", "region", Mode::kRegion},
                                       {"BN-BATCH", "batch", Mode::kBatch},
                                       {"BN-DEFER", "defer", Mode::kDefer},
                                       {"BN-CARRY", "carry", Mode::kCarry},
                                       {"BN-CUT", "cut", Mode::kCut},
                                       {"BN-SEED-ASCII", "seed-ascii", Mode::kRegion, Seed::kAscii},
                                       {"BN-SEED-PAGE", "seed-page", Mode::kRegion, Seed::kPage}};
const Comparison* selected = &kDefault;
bool resume = false;

#ifdef BN_BUILTIN_FONTS
constexpr std::string_view kCardPath = reader::kGlyphCachePath;
// Use the interactive cache policy on a scripted page, including
// measurements and retained RAM pictures, under the tour's card root.
bool LiveCaches() noexcept { return kLive || selected->command.starts_with("BN-RUNS-SD"); }
bool BySize() noexcept { return LiveCaches() || selected->command.starts_with("BN-GLYPHS-RAM-SD-METRIC-SIZE"); }

// The zero-size control and the per-size trial never overwrite one another.
struct MetricPath {
  explicit MetricPath(std::uint16_t body) noexcept {
    if (body == 0) {
      std::snprintf(path.data(), path.size(), "%.*s/metrics.bin", static_cast<int>(reader::kCardRoot.size()),
                    reader::kCardRoot.data());
    } else {
      std::snprintf(path.data(), path.size(), "%.*s/m%u.bin", static_cast<int>(reader::kCardRoot.size()),
                    reader::kCardRoot.data(), unsigned{body});
    }
  }
  std::array<char, reader::kCardRoot.size() + sizeof("/metrics.bin")> path{};
};
bool UsesMetrics() noexcept { return LiveCaches() || selected->command.starts_with("BN-GLYPHS-RAM-SD-METRIC"); }
bool KeepBody() noexcept { return LiveCaches() || selected->command.ends_with("-KEEP"); }
bool BatchPreviews() noexcept { return BySize() && (selected->command.ends_with("-BATCH") || KeepBody()); }
std::size_t MetricBytes() noexcept {
  if (!UsesMetrics()) {
    return 0;
  }
  return (selected->command.ends_with("-WIDE") || BatchPreviews()) ? font_tool::MetricCache::kWideBytes
                                                                   : font_tool::MetricCache::kBytes;
}
bool coldCard = false;
bool UsesCard() noexcept { return kLive || selected->command.contains("-SD"); }
#endif

// Only the trial image reserves the last MiB for writes. Never reclaim a
// group in this experiment: the panel can still be reading a previous page.
class Flash final : public core::NorFlash {
 public:
  bool Open() noexcept {
    partition_ = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_ANY, "fonts");
    std::array<std::uint8_t, 12> header{};
    if (!partition_ || partition_->size != kStoreAt + kMiB ||
        esp_partition_read(partition_, 0, header.data(), header.size()) != ESP_OK ||
        core::LoadLe32(header, 8) > kTrialAt) {
      return false;
    }
#ifndef BN_BUILTIN_FONTS
    std::array<std::uint8_t, 4> marker{};
    if (esp_partition_read(partition_, kTrialAt, marker.data(), marker.size()) != ESP_OK ||
        core::LoadLe32(marker, 0) != 0x54474E42U) {
      return false;
    }
#endif
    const void* mapped = nullptr;
    if (esp_partition_mmap(partition_, kStoreAt, kMiB, ESP_PARTITION_MMAP_DATA, &mapped, &handle_) != ESP_OK) {
      return false;
    }
    store_ = {static_cast<const std::uint8_t*>(mapped), kMiB};
    return true;
  }

#ifdef BN_BUILTIN_FONTS
  font_tool::RunFaces::FileResult OpenFile(draw::BuiltinFace& file, draw::FaceId id,
                                           font_tool::RunFaces::Access access) noexcept {
    const auto result = font_tool::RunFaces::OpenBuiltin(file, hw::SystemFonts(), id, fileChecks_, access);
    if (result && access == font_tool::RunFaces::Access::kFile) {
      verified_ = true;
    }
    return result;
  }

  // A pinned plan alone never enables writes to the glyph store.
  bool AcceptFont(const draw::BuiltinFace::MappedFont& font) noexcept {
    if (font.Bytes().empty()) {
      return false;
    }
    verified_ = true;
    return true;
  }

  bool BindPlan(draw::FacePlan& plan, draw::FaceId id = {}) noexcept {
    // The single-family controls retire every previous selection first.
    active_ = nullptr;
    verified_ = false;
    plan = {};
    const auto bound = OpenFile(control_, id, font_tool::RunFaces::Access::kFile);
    if (!bound) {
      return false;
    }
    plan = (*bound)->Plan();
    active_ = &(*bound)->Plan();
    return true;
  }

  std::span<const std::uint8_t> MapFont() const noexcept { return active_->Font(); }
#else
  // Drawing alone maps the file only on misses. Paragraph measurement
  // keeps the mapping alive because the bound plan borrows the file.
  std::span<const std::uint8_t> MapFont() noexcept {
    if (!pinned_.empty()) {
      return pinned_;
    }
    const auto bytes = MapFile();
    if (bytes.empty()) {
      return {};
    }
    if (!verified_ && core::Crc32(bytes) != kFont) {
      UnmapFont();
      return {};
    }
    verified_ = true;
    return bytes;
  }

#ifdef BN_READER_PLAN
  bool BindPlan(draw::FacePlan& plan) noexcept {
    const auto file = MapFile();
    if (file.empty()) {
      return false;
    }
    // Bind verifies the whole file. Check its verified identity against
    // the trial pack without reading the font a second time.
    if (!plan.Bind(file, {kPlan, kPlanBytes}) || plan.Checksum() != kFont) {
      plan = {};
      UnmapFont();
      return false;
    }
    verified_ = true;
    return true;
  }
  void PinFont(const draw::FacePlan& plan) noexcept { pinned_ = plan.Font(); }
#endif
  void UnmapFont() const noexcept {
    if (pinned_.empty()) {
      esp_partition_munmap(fontHandle_);
    }
  }
#endif
  std::span<const std::uint8_t> Bytes() const noexcept override { return store_; }
  bool Write(std::size_t at, std::span<const std::uint8_t> bytes) noexcept override {
    if (!verified_ || at > kMiB || bytes.size() > kMiB - at ||
        esp_partition_write(partition_, kStoreAt + at, bytes.data(), bytes.size()) != ESP_OK) {
      return false;
    }
    written_ += bytes.size();
    return true;
  }
  std::size_t Written() const noexcept { return written_; }
  bool Erase(std::size_t) noexcept override { return false; }

 private:
#ifdef BN_BUILTIN_FONTS
  // Only the separate glyph store is writable during this boot.
  draw::BuiltinFace::FileChecks fileChecks_;
  draw::BuiltinFace control_;
  const draw::FacePlan* active_ = nullptr;
#else
  std::span<const std::uint8_t> MapFile() noexcept {
    const void* mapped = nullptr;
    if (esp_partition_mmap(partition_, kTrialAt, 4 + kFontBytes, ESP_PARTITION_MMAP_DATA, &mapped, &fontHandle_) !=
        ESP_OK) {
      return {};
    }
    return std::span(static_cast<const std::uint8_t*>(mapped), 4 + kFontBytes).subspan(4);
  }

  std::span<const std::uint8_t> pinned_;
  esp_partition_mmap_handle_t fontHandle_ = 0;
#endif
  const esp_partition_t* partition_ = nullptr;
  esp_partition_mmap_handle_t handle_ = 0;
  std::span<const std::uint8_t> store_;
  std::size_t written_ = 0;
  bool verified_ = false;
};

struct Letter {
  std::uint32_t picture = 0;
  std::uint32_t stored = 0;
  std::uint8_t character = 0;
  bool needed = false;
};

// Keep just the missed characters across sizes. The picture index for
// one size fits on the viewer stack, but five copies would not.
struct Request {
  draw::Face face;
  std::array<std::uint8_t, kLetters> characters{};
  std::size_t count = 0;
};

#ifdef BN_BUILTIN_FONTS
using Preparation = font_tool::SizeMetrics::Preparation;
#endif

struct Counts {
#ifdef BN_BUILTIN_FONTS
  Preparation result = Preparation::kFailed;
#endif
  unsigned opens = 0;
  unsigned openUs = 0;
  unsigned sizes = 0;
  unsigned firstHintUs = 0;
  unsigned hintUs = 0;
  unsigned paintUs = 0;
  unsigned resetUs = 0;
  unsigned batchBytes = 0;
  unsigned fallback = 0;
  unsigned keys = 0;
  unsigned placed = 0;
  unsigned hits = 0;
  unsigned drawn = 0;
  unsigned failed = 0;
  unsigned different = 0;
  unsigned skipped = 0;
  unsigned peak = 0;
  unsigned stack = 0;
  unsigned drawUs = 0;
  unsigned firstUs = 0;
  unsigned closeUs = 0;
  unsigned putUs = 0;
};

// For this single-font trial the printable characters name the source
// glyphs unambiguously, independently of the image builder's numbering.
draw::GlyphKey Key(std::uint8_t character, std::uint16_t size) noexcept {
  return {.font = kFont, .glyph = character, .size = size, .rules = 1};
}

template <class T>
draw::StoredGlyph Metrics(const T& g) noexcept {
  return {.advance = g.advance,
          .width = g.width,
          .height = g.height,
          .left = g.left,
          .top = g.top,
          .leftMoved = g.leftMoved,
          .rightMoved = g.rightMoved,
          .picture = {}};
}

struct Allocator {
  multi_heap_handle_t heap = nullptr;
  unsigned& failed;
  bool closing = false;

  void* Resize(void* p, long bytes) noexcept {
    if (bytes == 0) {
      multi_heap_free(heap, p);
      return nullptr;
    }
    // Like realloc, a null pointer requests a new block.
    void* block = multi_heap_realloc(heap, p, static_cast<std::size_t>(bytes));
    if (!block) {
      ++failed;
    }
    return block;
  }
};

Allocator& Memory(FT_Memory memory) noexcept { return *static_cast<Allocator*>(memory->user); }

std::uint64_t Now() noexcept { return static_cast<std::uint64_t>(esp_timer_get_time()); }

// One page owns its staged pictures until Clear, even after a successful
// write. Handles below kMiB address flash. The rest address this buffer.
// Keep the decoder workspace free for pictures after the worker finishes.
class Deferred {
 public:
  static constexpr std::size_t kBytes = 4096;

  void Begin() noexcept {
    if (!bytes_ && heap_caps_get_largest_free_block(MALLOC_CAP_DEFAULT) >= kBytes) {
      bytes_.reset(new (std::nothrow) std::uint8_t[kBytes]);
    }
  }

  bool Add(std::uint8_t character, std::uint16_t size, std::span<const std::uint8_t> head,
           std::span<const std::uint8_t> picture) noexcept {
    const auto length = head.size() + picture.size();
    if (!bytes_ || kPrefix + length > kBytes - used_) {
      return false;
    }
    const auto record = std::span(bytes_.get(), kBytes).subspan(used_, kPrefix + length);
    record[0] = character;
    record[1] = static_cast<std::uint8_t>(size);
    core::StoreLe16(record, 2, static_cast<std::uint16_t>(length));
    std::ranges::copy(head, record.subspan(kPrefix).begin());
    std::ranges::copy(picture, record.last(picture.size()).begin());
    used_ += record.size();
    ++queued_;
    return true;
  }

  std::span<const std::uint8_t> Bytes() const noexcept { return {bytes_.get(), used_}; }

  std::span<const std::uint8_t> Find(const draw::GlyphKey& key) const noexcept {
    for (std::size_t at = 0; at < used_;) {
      const auto record = At(at);
      if (record.key == key) {
        return record.value;
      }
      at += kPrefix + record.value.size();
    }
    return {};
  }

  // Clear has invalidated every handle. Pack the records the next page
  // needs into the same allocation before assigning any new handles.
  template <class Needed>
  void Retain(Needed needed) noexcept {
    Deferred kept;
    for (std::size_t at = next_; at < used_;) {
      const auto record = At(at);
      const auto length = kPrefix + record.value.size();
      if (needed(record.key)) {
        if (kept.used_ != at) {
          std::memmove(bytes_.get() + kept.used_, bytes_.get() + at, length);
        }
        kept.used_ += length;
        ++kept.queued_;
      }
      at += length;
    }
    if (kept.used_ != 0) {
      kept.bytes_ = std::move(bytes_);
    }
    *this = std::move(kept);
  }

  unsigned Pending() const noexcept { return queued_ - attempted_; }
  bool Waiting() const noexcept { return next_ < used_ && (selected->mode != Mode::kCut || attempted_ < 8); }

  void Step(draw::GlyphStore& store, core::TraceStream& stream) noexcept {
    const auto record = At(next_);
    const auto start = Now();
    const auto status = store.Put(record.key, record.value);
    const auto elapsed = static_cast<unsigned>(Now() - start);
    putUs_ += elapsed;
    longestUs_ = std::max(longestUs_, elapsed);
    ++attempted_;
    if ((status == draw::GlyphStoreStatus::kOk || status == draw::GlyphStoreStatus::kAside) &&
        std::ranges::equal(store.Find(record.key), record.value)) {
      ++saved_;
    }
    next_ += kPrefix + record.value.size();
    if (!Waiting()) {
      Report(stream);
    }
  }

  void Report(core::TraceStream& stream) const noexcept {
    std::array<char, 160> line{};
    std::snprintf(line.data(), line.size(),
                  "glyph writes: queued %u saved %u failed %u left %u bytes %u put %u longest %u us", queued_, saved_,
                  attempted_ - saved_, queued_ - attempted_, static_cast<unsigned>(used_), putUs_, longestUs_);
    stream.SendText(line.data());
  }

 private:
  // The trial has one file and one rules version. Prefix each stored value
  // with the character, the pixel size and the two-byte value length.
  static constexpr std::size_t kPrefix = 4;
  struct Record {
    draw::GlyphKey key;
    std::span<const std::uint8_t> value;
  };
  Record At(std::size_t at) const noexcept {
    const auto rest = Bytes().subspan(at);
    return {Key(rest[0], rest[1]), rest.subspan(kPrefix, core::LoadLe16(rest, 2))};
  }

  std::unique_ptr<std::uint8_t[]> bytes_;
  std::size_t used_ = 0;
  std::size_t next_ = 0;
  unsigned queued_ = 0;
  unsigned attempted_ = 0;
  unsigned saved_ = 0;
  unsigned putUs_ = 0;
  unsigned longestUs_ = 0;
};

#ifndef BN_READER_PLAN
struct ParagraphJob;
#else
struct ParagraphJob {
  font_tool::ReaderMeasure& measure;
  layout::FaceMeasure& installed;
  const draw::FacePlan& plan;
  std::string_view text;
  font_tool::ParagraphTimes times{.now = Now};
  font_tool::ReaderMeasure::Work* work = nullptr;
  bool ready = false;
};
#endif

#ifdef BN_RUNTIME_BOOK
// Keep the selections out of the two contiguous blocks the viewer needs.
// Use ascending sizes so page handles match the desktop control.
#ifdef BN_RUNTIME_SIZES
constexpr auto kFaceCount = font_tool::DemandSizes::kSizes;
constexpr auto kStorageBytes = font_tool::RuntimeSizes::kThreeSizeBytes;
#else
constexpr std::size_t kFaceCount = 1;
constexpr auto kStorageBytes = font_tool::ReaderMeasure::kTableBytes;
#endif
RTC_DATA_ATTR font_tool::RuntimeSelection sample;
RTC_DATA_ATTR std::array<std::uint8_t, kStorageBytes> tableStorage;
RTC_DATA_ATTR std::array<font_tool::RuntimeFace, kFaceCount> selections;
constexpr auto kResidentBytes = sizeof(sample) + sizeof(selections) + sizeof(tableStorage);
static_assert(kResidentBytes <= 6116);
font_tool::RuntimeSizes runtime(selections);

struct Measurement {
  std::span<font_tool::RuntimeFace> faces;
  std::span<const std::uint16_t> pixels;
  std::span<std::uint8_t> storage;
  font_tool::ParagraphTimes* times = nullptr;
};
#else
struct Measurement;
#endif

#ifdef BN_RUNTIME_SIZES
bool UsesRuns() noexcept {
  return kLive || selected->command.starts_with("BN-RUNS") || selected->command.starts_with("BN-SCALED") ||
         selected->command.starts_with("BN-GLYPHS");
}
#endif

#ifdef BN_BUILTIN_FONTS
struct RunJob {
  const draw::BuiltinFace& file;
  const font_tool::RuntimeFace::Update* update = nullptr;
  font_tool::MetricCache* cache = nullptr;
  draw::LineMetrics lines{};
  font_tool::PageGlyphs* pictures = nullptr;
  const font_tool::MetricBatch* batch = nullptr;
  draw::FaceId id{};
};
#else
struct RunJob;
#endif

// One temporary task on the C3. Its stack and FreeType's region come from
// the otherwise idle picture decoder. Only the caller touches the viewer.
struct Misses {
  Flash& flash;
  draw::GlyphStore& store;
  std::span<const Request> requests;
  Counts& counts;
  std::span<std::uint8_t> memory;
  SemaphoreHandle_t done;
  Deferred* deferred;

#ifdef BN_READER_PLAN
  ParagraphJob* paragraph = nullptr;
#endif
#ifdef BN_RUNTIME_BOOK
  font_tool::RuntimeFace::Work* runtimeWork = nullptr;
#ifdef BN_BUILTIN_FONTS
  const RunJob* run = nullptr;
#endif
  const Measurement* measure = nullptr;
#endif

  void Write(const draw::Face& face, std::uint8_t character, const font_tool::Picture& picture) noexcept {
    draw::Glyph expected;
    const auto head = Metrics(picture).Head();
    if (!face.Find(character, expected) || head != Metrics(expected).Head() ||
        !std::ranges::equal(picture.bytes, expected.picture)) {
      ++counts.different;
      return;
    }
    if (deferred != nullptr) {
      if (deferred->Add(character, face.Size(), head, picture.bytes)) {
        ++counts.drawn;
      } else {
        ++counts.fallback;
      }
      return;
    }
    const auto start = esp_timer_get_time();
    const auto key = Key(character, face.Size());
    const auto status = store.Put(key, head, picture.bytes);
    counts.putUs += static_cast<unsigned>(esp_timer_get_time() - start);
    if (status == draw::GlyphStoreStatus::kOk || status == draw::GlyphStoreStatus::kAside) {
      ++counts.drawn;
    } else {
      ++counts.failed;
    }
  }

  void Draw(FT_Library library, FT_Face font, std::int64_t start) noexcept {
    bool first = true;
    const bool batched = selected->mode == Mode::kBatch;
    const std::size_t limit = batched ? kBatch : 1;
    font_tool::GlyphWork work;
    font_tool::Picture picture;
    font_tool::GlyphBatch batch;
    for (const auto& request : requests) {
      const auto& face = request.face;
      if (FT_Set_Pixel_Sizes(font, 0, face.Size()) != 0) {
        ++counts.failed;
        continue;
      }
      ++counts.sizes;
      auto remaining = std::span(request.characters).first(request.count);
      while (!remaining.empty()) {
        const auto group = remaining.first(std::min(remaining.size(), limit));
        remaining = remaining.subspan(group.size());
        // Glyph zero would draw the missing-glyph picture.
        std::array<FT_UInt, kBatch> indices{};
        for (std::size_t i = 0; i < group.size(); ++i) {
          indices[i] = FT_Get_Char_Index(font, group[i]);
        }
        if (std::ranges::any_of(std::span(indices).first(group.size()), [](FT_UInt i) { return i == 0; })) {
          counts.failed += static_cast<unsigned>(group.size());
          continue;
        }
        font_tool::DrawTimes times{.now = Now};
        if (batched) {
          batch.Clear();
          for (const auto index : std::span(indices).first(group.size())) {
            const auto before = Now();
            batch.Hint(font, index);
            const auto elapsed = static_cast<unsigned>(Now() - before);
            if (first && batch.Size() == 1) {
              counts.firstHintUs += elapsed;
            }
            times.hinting += elapsed;
          }
          const auto before = Now();
          batch.LineUpStems(work);
          times.stems = Now() - before;
        }
        for (std::size_t i = 0; i < group.size(); ++i) {
          const auto character = group[i];
          const auto status = batched ? batch.Render(library, i, picture, &times)
                                      : font_tool::DrawGlyph(font, indices[i], true, picture, work, &times);
          if (first) {
            if (!batched) {
              counts.firstHintUs += static_cast<unsigned>(times.hinting);
            }
            counts.firstUs += static_cast<unsigned>(esp_timer_get_time() - start);
            first = false;
          }
          if (status == font_tool::DrawStatus::kDrawn) {
            Write(face, character, picture);
          } else {
            ++counts.failed;
          }
        }
        counts.hintUs += static_cast<unsigned>(times.hinting);
        counts.paintUs += static_cast<unsigned>(times.stems + times.rendering + times.levels);
        counts.batchBytes = std::max(counts.batchBytes, static_cast<unsigned>(batch.Bytes()));
      }
    }
  }

  void Run() noexcept {
    const auto start = esp_timer_get_time();
#ifdef BN_READER_PLAN
    if (paragraph) {
      Render(paragraph->plan.Font(), start);
      return;
    }
#endif
#ifdef BN_BUILTIN_FONTS
    if (run) {
      const draw::BuiltinFace::MappedFont mapped(run->file);
      if (!flash.AcceptFont(mapped)) {
        ++counts.failed;
        return;
      }
      Render(mapped.Bytes(), start);
      return;
    }
#endif
    const auto file = flash.MapFont();
    if (file.empty()) {
      ++counts.failed;
      return;
    }
    Render(file, start);
#ifndef BN_BUILTIN_FONTS
    flash.UnmapFont();
#endif
  }

  void Render(std::span<const std::uint8_t> file, [[maybe_unused]] std::int64_t start) noexcept {
    // A private heap for this job only. Its bookkeeping lives in the
    // borrowed workspace too, and exhaustion never spills onto the system heap.
    const auto reset = esp_timer_get_time();
    Allocator state{.heap = multi_heap_register(memory.data(), memory.size()), .failed = counts.failed};
    counts.resetUs += static_cast<unsigned>(esp_timer_get_time() - reset);
    if (!state.heap) {
      ++counts.failed;
      return;
    }
    FT_MemoryRec_ allocator{.user = &state,
                            .alloc = [](FT_Memory m, long n) { return Memory(m).Resize(nullptr, n); },
                            .free =
                                [](FT_Memory m, void* p) {
                                  if (!Memory(m).closing) {
                                    multi_heap_free(Memory(m).heap, p);
                                  }
                                },
                            .realloc = [](FT_Memory m, long, long n, void* p) { return Memory(m).Resize(p, n); }};
    FT_Library library = nullptr;
    if (FT_New_Library(&allocator, &library) != 0) {
      ++counts.failed;
      return;
    }
    FT_Add_Default_Modules(library);
    FT_Set_Default_Properties(library);
    FT_Face font = nullptr;
    if (FT_New_Memory_Face(library, file.data(), static_cast<FT_Long>(file.size()), 0, &font) == 0) {
      ++counts.opens;
#ifdef BN_RUNTIME_BOOK
      bool ok = false;
      if (measure) {
        ok = font_tool::RuntimeSizes(measure->faces)
                 .Measure(font, sample, *runtimeWork, measure->storage, measure->pixels, measure->times);
#ifdef BN_BUILTIN_FONTS
      } else if (run && run->batch) {
        ok = run->cache != nullptr && run->batch->Measure(font, run->file.Plan(), *runtimeWork, *run->cache);
        counts.result = ok ? Preparation::kReady : Preparation::kFailed;
      } else if (run && run->update) {
        counts.result = run->update->Apply(font, *runtimeWork, run->cache);
        ok = counts.result == Preparation::kReady || counts.result == Preparation::kLimit;
      } else if (run) {
        ok = run->pictures->Draw(font, run->id, run->file.Plan(), store, *runtimeWork);
#endif
      } else {
        ok = runtime.Draw(font, store, *runtimeWork);
      }
      if (!ok) {
        ++counts.failed;
      }
#else
#ifdef BN_READER_PLAN
      if (paragraph) {
        counts.openUs += static_cast<unsigned>(esp_timer_get_time() - start);
        paragraph->ready = paragraph->measure.Prepare(font, paragraph->text, *paragraph->work, paragraph->installed,
                                                      &paragraph->times);
      } else
#endif
      {
        Draw(library, font, start);
      }
#endif
    } else {
      ++counts.failed;
    }
    // Always run FreeType's destructors. Only its allocations live in
    // this region, so at shutdown we can reclaim them all together.
    const auto closing = esp_timer_get_time();
    state.closing = selected->mode == Mode::kRegion || selected->mode == Mode::kBatch || deferred != nullptr;
    if (font != nullptr) {
      FT_Done_Face(font);
    }
    FT_Done_Library(library);
    const auto closed = esp_timer_get_time();
    counts.closeUs += static_cast<unsigned>(closed - closing);
    const auto used = memory.size() - multi_heap_minimum_free_size(state.heap);
    counts.peak = std::max(counts.peak, static_cast<unsigned>(used));
  }

#ifdef BN_BUILTIN_FONTS
  // A measurement hit needs neither FreeType nor its deep stack.
  // Keep the layout call chain off the reader task even on a hit.
  static constexpr std::size_t kProbeStack = 8192;
  static void Probe(void* argument) noexcept {
    auto& job = *static_cast<Misses*>(argument);
    const auto& request = *job.run;
    job.counts.result = request.update->Apply(nullptr, *job.runtimeWork, request.cache, request.lines);
    xSemaphoreGive(job.done);
    vTaskSuspend(nullptr);
  }
#endif

  static void Task(void* argument) noexcept {
    auto& job = *static_cast<Misses*>(argument);
    job.Run();
    job.counts.stack = std::max(job.counts.stack, static_cast<unsigned>(kStack - uxTaskGetStackHighWaterMark(nullptr)));
    xSemaphoreGive(job.done);
    vTaskSuspend(nullptr);
  }
};

#ifdef BN_RUNTIME_SIZES
class Trial final : public ui::GlyphPanel::GlyphSource,
                    public layout::ParagraphSource,
#ifdef BN_BUILTIN_FONTS
                    public font_tool::RunFaces::Worker,
#endif
                    public font_tool::DemandSizes::Worker {
#elif defined(BN_READER_PLAN)
class Trial final : public ui::GlyphPanel::GlyphSource, public layout::ParagraphSource {
#else
class Trial final : public ui::GlyphPanel::GlyphSource {
#endif
 public:
#ifdef BN_RUNTIME_BOOK
#ifdef BN_BUILTIN_FONTS
  void Load(font_tool::PageGlyphs&) noexcept override {
    if (UsesCard()) {
      CardStep(false);
    }
  }

  // Borrow the same temporary space as the worker, only for the
  // duration of a grouped transfer. Nothing on the panel refers to it.
  void CardStep(bool save) noexcept {
    using Card = font_tool::CardGlyphs;
    const auto start = Now();
    Card::Counts counts;
    if (PrepareWorker() && workspace_->Empty()) {
      const auto memory = reader::ArrayIn<std::uint8_t, 4>(workspace_, Card::kScratch);
      if (memory) {
        Card card(hw::SystemStorage(), kCardPath, {memory.get(), Card::kScratch}, Card::kDefaultLimit, &cardIndex_);
        const auto reads =
            (UsesMetrics() || selected->command.contains("-JOIN")) ? Card::Reads::kJoined : Card::Reads::kSeparate;
        auto growth = Card::Growth::kWhenFull;
        if (selected->command.ends_with("-FIXED")) {
          growth = Card::Growth::kFixed;
        } else if (selected->command.ends_with("-SPLIT")) {
          growth = Card::Growth::kOnCollision;
        }
        counts = save ? card.Save(pictures_, growth) : card.Load(pictures_, reads);
      }
    }
    const auto elapsed = static_cast<unsigned>(Now() - start);
    if (save && counts.saved == 0) {
      stopSaving_ = true;
    }
    std::array<char, 156> message{};
    std::snprintf(message.data(), message.size(),
                  "card glyphs: %s reads %u bytes %u hits %u saved %u written %u pending %u us %u",
                  save ? "save" : "load", counts.reads, counts.readBytes, counts.hits, counts.saved, counts.written,
                  pictures_.Pending(), elapsed);
    stream_->SendText(message.data());
    std::snprintf(message.data(), message.size(),
                  "card index: cached %u groups %u payload %u padding %u joined %u unused %u splits %u", counts.cached,
                  counts.groups, counts.payload, counts.padding, counts.joined, counts.unusedBytes, counts.splits);
    stream_->SendText(message.data());
  }

  font_tool::RunFaces::FileResult OpenFile(draw::BuiltinFace& file, draw::FaceId id) noexcept override {
    return flash_.OpenFile(file, id, font_tool::RunFaces::Access::kPlan);
  }

  font_tool::MetricCache BorrowMetrics() noexcept {
    using Policy = font_tool::MetricCache::Policy;
    auto policy = Policy::kOriginalLimit;
    if (selected->command.contains("-CLOCK")) {
      policy = Policy::kSecondChance;
    } else if (BySize() || selected->command.contains("-FIFO")) {
      policy = Policy::kFifo;
    }
    std::span<std::uint8_t> bytes;
    if (metricSwitcher_) {
#ifdef CONFIG_SPIRAM
      bytes = std::span(scratch_->memory).last(MetricBytes());
#else
      // Keep the worker stack, its control block, measurement scratch
      // and the full FreeType arena available on the small profile.
      constexpr auto kMinimum = kStack + sizeof(StaticTask_t) + sizeof(font_tool::RuntimeFace::Work) + 65536 + 64;
      bytes = metricSwitcher_->PageCache(MetricBytes(), kMinimum);
      if (bytes.empty() && MetricBytes() > font_tool::MetricCache::kBytes) {
        bytes = metricSwitcher_->PageCache(font_tool::MetricCache::kBytes, kMinimum);
      }
#endif
    }
    if (metricSwitcher_ && BySize()) {
      // Keep every CSS run under the reader's current body size.
      const auto body = book_->Size();
      constexpr auto kSizes = font_tool::kRuntimeBodySizes;
      if (body < kSizes.first || body > kSizes.last) {
        return font_tool::MetricCache({});
      }
      return font_tool::MetricCache(bytes, policy, body, LiveCaches() ? &store_ : nullptr);
    }
    return font_tool::MetricCache(bytes, policy);
  }

  void TransferMetrics(font_tool::MetricCache& cache, bool save) noexcept {
    const auto start = Now();
    const MetricPath file(cache.BodySize());
    const bool ok =
        save ? cache.Save(hw::SystemStorage(), file.path.data()) : cache.Load(hw::SystemStorage(), file.path.data());
    std::array<char, 112> line{};
    std::snprintf(line.data(), line.size(), "metric cache: %s ok %u glyphs %u primary %u us %u body %u",
                  save ? "save" : "load", static_cast<unsigned>(ok), static_cast<unsigned>(cache.Count()),
                  static_cast<unsigned>(workspace_->Available()), static_cast<unsigned>(Now() - start),
                  unsigned{cache.BodySize()});
    stream_->SendText(line.data());
  }

  font_tool::MetricCache MetricsFor(const draw::BuiltinFace& file) noexcept {
    auto cache = BorrowMetrics();
    if (LiveCaches()) {
      cache.UseBase(file);
    } else if (cache.NeedsLoad()) {
      TransferMetrics(cache, false);
    }
    return cache;
  }

  Preparation MeasureRun(const RunJob& job, draw::FaceRole role) noexcept {
    Counts counts;
#if BN_TRACE_LEVEL >= 3
    const auto start = BN_TRACE_NOW();
#endif
    RunWorker(workspace_, {}, counts, nullptr, nullptr, &job);
    // Only a miss in both the pack and the picture store needs the
    // card. Read it on the reader task after releasing the worker.
    if (counts.result == Preparation::kNeedFont && job.cache && job.cache->NeedsLoad()) {
      TransferMetrics(*job.cache, false);
      RunWorker(workspace_, {}, counts, nullptr, nullptr, &job);
    }
#if BN_TRACE_LEVEL >= 3
    // Nested in the reader's existing page, lookahead and count spans.
    BN_TRACE_SPAN_SINCE(counts.result == Preparation::kLimit ? reader::kSpanFontLimit : reader::kSpanFontMeasure, start,
                        counts.opens);
#endif
    runOpens_[std::to_underlying(role)] += counts.opens;
    runUs_ += counts.drawUs;
    cachedRuns_ += static_cast<unsigned>(counts.result == Preparation::kReady && counts.opens == 0);
    return counts.failed == 0 ? counts.result : Preparation::kFailed;
  }

  void Declined([[maybe_unused]] font_tool::RunFaces::Fallback why) noexcept override {
#if BN_TRACE_LEVEL >= 3
    BN_TRACE_INSTANT(reader::kInstantFontFallback, std::to_underlying(why));
#endif
  }

  void Prefetch(const draw::BuiltinFace& file, draw::FaceRole role, std::uint16_t pixels, std::string_view text,
                draw::LetterForms forms) noexcept override {
    if (!BatchPreviews() || !PrepareWorker()) {
      return;
    }
    auto cache = MetricsFor(file);
    font_tool::MetricBatch batch;
    if (!batch.Collect(file.Plan(), pixels, text, cache, forms)) {
      return;
    }
    if (cache.NeedsLoad()) {
      TransferMetrics(cache, false);
      if (cache.Count() != 0 && !batch.Collect(file.Plan(), pixels, text, cache, forms)) {
        return;
      }
    }
    const RunJob job{.file = file, .cache = &cache, .batch = &batch};
    if (MeasureRun(job, role) == Preparation::kReady) {
      batched_ += static_cast<unsigned>(batch.Count());
    }
  }

  Preparation Measure(const draw::BuiltinFace& file, const font_tool::RuntimeFace::Update& update) noexcept override {
    if (!PrepareWorker()) {
      return Preparation::kFailed;
    }
    auto cache = MetricsFor(file);
    RunJob job{.file = file, .update = &update};
    if (cache.Ready() || cache.CanProbe()) {
      job.cache = &cache;
      job.lines = file.Metrics(update.pixels);
    }
    return MeasureRun(job, update.next.Role());
  }

  bool Draw(font_tool::PageGlyphs& page, draw::FaceId id, const draw::BuiltinFace& file) noexcept override {
    if (!PrepareWorker()) {
      return false;
    }
    const RunJob job{.file = file, .pictures = &page, .id = id};
    const auto before = runCounts_->opens;
    RunWorker(workspace_, {}, *runCounts_, nullptr, nullptr, &job);
    return runCounts_->failed == 0 && runCounts_->opens > before;
  }

  bool CheckFaces() noexcept {
    if (!flash_.Open() || store_.Open(flash_) != draw::GlyphStoreStatus::kOk) {
      return false;
    }
    constexpr std::size_t kTemporary = 108 * 1024;
    const std::unique_ptr<std::byte[]> bytes(new (std::nothrow) std::byte[kTemporary]);
    if (!bytes) {
      return false;
    }
    reader::WorkspaceRegion region({bytes.get(), kTemporary});
    // CRC of each StoredGlyph head followed by its picture, in sample
    // order, from the desktop 28 px Noto raster control.
    constexpr std::array<std::uint32_t, draw::BuiltinFace::kFaces.size()> kControl{
        0x209ACCBAU, 0xE8C4A944U, 0x74D855F0U, 0x0D5345A1U, 0x7C862F92U,
        0x8C8E59F3U, 0xF2FF86DCU, 0x70B279C0U, 0x2DE9B5FDU, 0x965496EDU};
    for (std::size_t i = 0; i < kControl.size(); ++i) {
      const auto id = draw::BuiltinFace::kFaces[i];
      if (!CheckOne(region, id, kControl[i])) {
        esp_rom_printf("built-in failed role %u style %u\n", static_cast<unsigned>(id.family.kind), unsigned{id.style});
        return false;
      }
      selections.front().Reset();
      sample = {};
    }
    return true;
  }

  bool CheckOne(reader::WorkspaceRegion& region, draw::FaceId id, std::uint32_t control) noexcept {
    constexpr std::uint16_t kSize = 28;
    const auto role = id.family.kind;
    constexpr std::string_view kLettersToCheck = "AVWoffice";
    const auto start = Now();
    if (!flash_.BindPlan(plan_, id) || !sample.Select(plan_, font_tool::kRuntimeSample, id)) {
      return false;
    }
    auto& face = selections.front();
    const Measurement measure{{&face, 1}, {&kSize, 1}, tableStorage};
    Counts counts;
    RunWorker(&region, {}, counts, nullptr, &measure);
    const auto measured = face.For(kLettersToCheck, kSize);
    if (!measured.Valid() || measured.Role() != role || measured.Style() != id.style) {
      return false;
    }
    face.Begin();
    for (const char letter : kLettersToCheck) {
      draw::Glyph glyph;
      if (!measured.Find(static_cast<unsigned char>(letter), glyph) || !face.Request(glyph.index, store_)) {
        return false;
      }
    }
    if (face.misses != 0) {
      RunWorker(&region, {}, counts, nullptr);
    }
    std::uint32_t actual = 0;
    for (const char letter : kLettersToCheck) {
      draw::Glyph glyph;
      if (!measured.Find(static_cast<unsigned char>(letter), glyph)) {
        return false;
      }
      actual = core::Crc32(face.PictureAt(glyph.index), core::Crc32(Metrics(glyph).Head(), actual));
    }
    if (actual != control) {
      esp_rom_printf("built-in checksum %08x expected %08x\n", static_cast<unsigned>(actual),
                     static_cast<unsigned>(control));
      return false;
    }
    esp_rom_printf("built-in role %u style %u hit %u drew %u peak %u stack %u us %u\n", static_cast<unsigned>(role),
                   unsigned{id.style}, face.hits, face.drawn, counts.peak, counts.stack,
                   static_cast<unsigned>(Now() - start));
    return counts.failed == 0 && face.misses == face.drawn;
  }
#endif

  core::ByteMap* MeasureRuntime() noexcept {
#ifdef CONFIG_SPIRAM
    scratch_.reset(new (std::nothrow) Scratch);
    if (!scratch_) {
      return nullptr;
    }
#endif
    const auto start = Now();
#ifdef BN_BUILTIN_FONTS
    if (UsesRuns()) {
      if (coldCard) {
        const auto remove = [](std::string_view path) {
          const auto status = hw::SystemStorage().Remove(path);
          return status == core::StorageStatus::kOk || status == core::StorageStatus::kNotFound;
        };
        // The menu control isolates measurement time. Keep the pictures
        // warm and reset just the three sizes used by this script.
        if (!UsesSizeMenu() && !remove(kCardPath)) {
          return nullptr;
        }
        if (UsesSizeMenu()) {
          for (const auto size : std::array<std::uint16_t, 3>{29, 30, 31}) {
            if (!remove(MetricPath(size).path.data())) {
              return nullptr;
            }
          }
        } else if (BySize()) {
          constexpr auto kSizes = font_tool::kRuntimeBodySizes;
          for (auto size = kSizes.first; size <= kSizes.last; ++size) {
            if (!remove(MetricPath(size).path.data())) {
              return nullptr;
            }
          }
        } else if (UsesMetrics() && !remove(MetricPath(0).path.data())) {
          return nullptr;
        }
      }
      // The font files are independent of the optional glyph store.
      if (!selected->command.starts_with("BN-GLYPHS-RAM") && flash_.Open()) {
        (void)store_.Open(flash_);
      }
      return &hw::SystemFonts();
    }
#endif
    if (!flash_.Open() || !flash_.BindPlan(plan_) || !sample.Select(plan_) ||
        store_.Open(flash_) != draw::GlyphStoreStatus::kOk) {
      return nullptr;
    }
#ifndef BN_BUILTIN_FONTS
    flash_.PinFont(plan_);
#endif
#ifdef BN_RUNTIME_SIZES
    if (UsesDemandSizes()) {
#ifdef BN_READER_SEED
      if (selected->command == "BN-BODY") {
        const auto begin = Now();
        const bool loaded = demand_.Seed(pixels_[1], {kMetricSeed, kMetricSeedBytes});
        esp_rom_printf("runtime seed: px %u bytes %u loaded %u us %u\n", static_cast<unsigned>(pixels_[1]),
                       static_cast<unsigned>(kMetricSeedBytes), static_cast<unsigned>(loaded),
                       static_cast<unsigned>(Now() - begin));
      }
#endif
      esp_rom_printf("runtime face: demand startup-us %u rtc %u\n", static_cast<unsigned>(Now() - start),
                     static_cast<unsigned>(kResidentBytes));
      return &hw::SystemFonts();
    }
#endif
    // The viewer has not allocated its decoder workspace yet. Release
    // this temporary block before creating the screen switcher.
    constexpr std::size_t kTemporary = 108 * 1024;
    const std::unique_ptr<std::byte[]> bytes(new (std::nothrow) std::byte[kTemporary]);
    if (!bytes) {
      return nullptr;
    }
    Counts counts;
    reader::WorkspaceRegion region({bytes.get(), kTemporary});
    const Measurement measure{selections, pixels_, tableStorage};
    RunWorker(&region, {}, counts, nullptr, &measure);
    unsigned glyphs = 0;
    unsigned tables = 0;
    for (const auto& face : selections) {
      glyphs += static_cast<unsigned>(face.Count());
      tables += static_cast<unsigned>(face.Tables().size());
    }
    esp_rom_printf("runtime face: glyphs %u tables %u startup-us %u peak %u stack %u failed %u rtc %u\n", glyphs,
                   tables, static_cast<unsigned>(Now() - start), counts.peak, counts.stack, counts.failed,
                   static_cast<unsigned>(kResidentBytes));
    if (counts.failed != 0 || selections.back().Count() == 0) {
      return nullptr;
    }
#ifdef BN_RUNTIME_MIXED
    return &hw::SystemFonts();
#else
    static core::MemoryByteMap map(selections.front().Tables());
    return &map;
#endif
  }

#ifdef BN_RUNTIME_SIZES
#ifdef BN_INTERACTIVE_FONTS
  core::ByteMap* OpenReader() noexcept {
    auto* fonts = MeasureRuntime();
    // Reject a plain raster image or an obsolete file directory before
    // reading settings or importing anything. Other plans stay lazy.
    draw::BuiltinFace probe;
    return fonts && flash_.OpenFile(probe,
                                    {{ draw::FaceRole::kSerif }}, font_tool::RunFaces::Access::kPlan)
               ? fonts
               : nullptr;
  }
#endif

  void AttachSizeMenu(reader::ScreenSwitcher& switcher, [[maybe_unused]] std::size_t heapPsramBytes) noexcept {
#ifdef BN_BUILTIN_FONTS
    if (UsesRuns()) {
      // Reserve the same space for the shared workspace and library
      // in scripted checks as in the interactive reader.
      if (heapPsramBytes == 0) {
        switcher.LimitPlacements(font_tool::FontBudget::kSmallReaderPlacements);
      }
      runs_.Configure(heapPsramBytes);
      switcher.Book().UseRunFaces(runs_, runs_.PageBytes());
      return;
    }
#endif
    switcher.Book().UseParagraphFace(demand_);
  }

  void MeasureSize(font_tool::RuntimeFace& face, std::uint16_t pixels,
                   std::span<std::uint8_t> storage) noexcept override {
    const auto start = Now();
    Counts counts;
    font_tool::ParagraphTimes times{.now = Now};
    const bool ready = PrepareWorker();
    const auto available = workspace_->Available();
    if (ready) {
      const Measurement measure{{&face, 1}, {&pixels, 1}, storage, &times};
      RunWorker(workspace_, {}, counts, nullptr, &measure);
    }
    if (face.Count() == 0 && counts.failed == 0) {
      ++counts.failed;
    }
    std::array<char, core::kMaxTextLength> line{};
    std::snprintf(line.data(), line.size(),
                  "runtime size: px %u shown %u tables %u us %u decoder %u primary %u opens %u peak %u stack %u failed "
                  "%u loads %u first %u later %u",
                  static_cast<unsigned>(pixels), static_cast<unsigned>(book_->Shown()),
                  static_cast<unsigned>(face.Tables().size()), static_cast<unsigned>(Now() - start),
                  static_cast<unsigned>(ready), static_cast<unsigned>(available), counts.opens, counts.peak,
                  counts.stack, counts.failed, static_cast<unsigned>(times.loads),
                  static_cast<unsigned>(times.firstHint), static_cast<unsigned>(times.laterHints));
    stream_->SendText(line.data());
  }
#endif

  std::optional<std::uint32_t> Handle(const draw::Glyph& glyph) noexcept override {
#ifdef BN_RUNTIME_MIXED
#ifdef BN_BUILTIN_FONTS
    if (UsesRuns()) {
      if (!pictures_.Bound()) {
        using Retention = font_tool::PageGlyphs::Retention;
        runs_.BindPage(pictures_, book_->GlyphBytes(),
                       (UsesCard() || selected->command.contains("-HOT")) ? Retention::kAcrossPages : Retention::kPage);
      }
      return runs_.Handle(glyph, pictures_, &SpareInk());
    }
#endif
    return runtime.Handle(glyph);
#else
    return glyph.index;
#endif
  }

  void DrawSizes(std::span<const Placed> page, Counts& counts) noexcept {
    runtime.Begin();
    for (const auto& placed : page) {
#ifndef BN_RUNTIME_MIXED
      if (placed.kind == Placed::Kind::kGlyph) {
        ++counts.failed;
      }
#endif
      if (placed.kind == Placed::Kind::kStored && !runtime.Request(placed.picture, store_)) {
        ++counts.failed;
      }
    }
    if (runtime.Totals().misses != 0) {
#ifdef BN_RUNTIME_MIXED
      if (PrepareWorker()) {
        RunWorker(workspace_, {}, counts, nullptr);
      } else {
        ++counts.failed;
      }
#else
      RunWorker(workspace_, {}, counts, nullptr);
#endif
    }
  }

  void ResolveRuntime(std::span<const Placed> page) noexcept {
    const auto start = Now();
    const auto written = flash_.Written();
    Counts counts;
    font_tool::RuntimeSizes::Counts totals;
#ifdef BN_BUILTIN_FONTS
    if (UsesRuns()) {
      // Schedule at most one snapshot per page. Layout ahead can add
      // measurements during refresh. Keep those in RAM until the next
      // page instead of writing the snapshot after each miss.
      saveMetrics_ = UsesMetrics() && BorrowMetrics().Pending();
      pictures_.Begin(&SpareInk());
      if (KeepBody()) {
        pictures_.Prefer(book_->Role(), book_->Size());
      }
      for (const auto& placed : page) {
        if (placed.kind == Placed::Kind::kStored && !pictures_.Request(placed.picture)) {
          ++counts.failed;
        }
      }
      runCounts_ = &counts;
      if (!runs_.Resolve(pictures_, store_) && counts.failed == 0) {
        ++counts.failed;
      }
      runCounts_ = nullptr;
      totals = pictures_.Totals();
    } else
#endif
    {
      DrawSizes(page, counts);
      totals = runtime.Totals();
    }
    // Only the trial checks the pictures, so the time stops before the check.
    const auto us = static_cast<unsigned>(Now() - start);
#ifdef BN_INTERACTIVE_FONTS
    std::array<char, 160> line{};
    std::snprintf(
        line.data(), line.size(),
        "live fonts: unique %u reused %u hits %u drawn %u measure opens %u draw opens %u failed %u us %u written %u",
        static_cast<unsigned>(pictures_.Count()), pictures_.Reused(), totals.hits, totals.drawn,
        runOpens_[0] + runOpens_[1] + runOpens_[2] + runOpens_[3], counts.opens, counts.failed, us,
        static_cast<unsigned>(flash_.Written() - written));
    stream_->SendText(line.data());
    runOpens_.fill(0);
    batched_ = runUs_ = cachedRuns_ = 0;
#else
    std::size_t largest = 0;
    std::uint32_t sum = 0;
    for (const auto& placed : page) {
      if (placed.kind == Placed::Kind::kStored) {
        const auto picture = Picture(placed.picture);
        largest = std::max(largest, picture.size());
        if (picture.size() != draw::PictureBytes(placed.width, placed.height)) {
          ++counts.failed;
        }
        sum = core::Crc32(picture, sum);
      }
    }
#ifdef BN_BUILTIN_FONTS
    if (UsesRuns()) {
      std::array<char, 152> info{};
      const auto slot = [&](std::size_t i) { return static_cast<unsigned>(std::to_underlying(runs_.RoleAt(i))); };
      std::snprintf(info.data(), info.size(),
                    "run faces: %u/%u/%u %u/%u/%u %u/%u/%u measure opens %u us %u draw opens %u cached %u", slot(0),
                    unsigned{runs_.FaceAt(0).Size()}, static_cast<unsigned>(runs_.FaceAt(0).Count()), slot(1),
                    unsigned{runs_.FaceAt(1).Size()}, static_cast<unsigned>(runs_.FaceAt(1).Count()), slot(2),
                    unsigned{runs_.FaceAt(2).Size()}, static_cast<unsigned>(runs_.FaceAt(2).Count()),
                    runOpens_[0] + runOpens_[1] + runOpens_[2] + runOpens_[3], runUs_, counts.opens, cachedRuns_);
      stream_->SendText(info.data());
      std::snprintf(info.data(), info.size(), "measure opens: serif %u sans %u mono %u batched %u symbols %u",
                    runOpens_[0], runOpens_[1], runOpens_[2], batched_, runOpens_[3]);
      stream_->SendText(info.data());
      std::snprintf(info.data(), info.size(), "page pictures: unique %u ram %u bytes %u reused %u resident %u",
                    static_cast<unsigned>(pictures_.Count()), pictures_.RamCount(),
                    static_cast<unsigned>(pictures_.RamBytes()), pictures_.Reused(),
                    static_cast<unsigned>(pictures_.Resident()));
      stream_->SendText(info.data());
      if (pictures_.ExtraHandles() != 0) {
        std::snprintf(info.data(), info.size(), "page handles: extra %u bytes %u",
                      static_cast<unsigned>(pictures_.ExtraHandles()), static_cast<unsigned>(pictures_.HandleBytes()));
        stream_->SendText(info.data());
      }
      if (pictures_.SpillBytes() != 0) {
        std::snprintf(info.data(), info.size(), "page ink: borrowed %u", static_cast<unsigned>(pictures_.SpillBytes()));
        stream_->SendText(info.data());
      }
      runOpens_.fill(0);
      batched_ = runUs_ = cachedRuns_ = 0;
    }
#endif
    std::array<char, 180> line{};
    std::snprintf(
        line.data(), line.size(),
        "runtime page: hits %u misses %u drawn %u crc %08x us %u peak %u stack %u failed %u written %u largest %u",
        totals.hits, totals.misses, totals.drawn, static_cast<unsigned>(sum), us, counts.peak, counts.stack,
        counts.failed, static_cast<unsigned>(flash_.Written() - written), static_cast<unsigned>(largest));
    stream_->SendText(line.data());
#endif
  }
#endif

  bool Start(reader::ScreenSwitcher& switcher, core::TraceStream& stream,
             [[maybe_unused]] std::size_t heapPsramBytes) noexcept {
#ifndef BN_RUNTIME_BOOK
    if (selected->mode == Mode::kImage) {
#ifdef BN_READER_PLAN
      // Include the placement checksum in the control without mapping the store.
      stream_ = &stream;
      switcher.UseGlyphSource(*this);
#endif
      return true;
    }
    if (!flash_.Open() || store_.Open(flash_) != draw::GlyphStoreStatus::kOk) {
      return false;
    }
#ifdef BN_READER_PLAN
    if (selected->command == "BN-PARAGRAPH" || selected->command == "BN-REUSE" || selected->command == "BN-METRICS") {
      const auto start = Now();
      if (!flash_.BindPlan(plan_)) {
        return false;
      }
      bindUs_ = static_cast<unsigned>(Now() - start);
      paragraph_.reset(new (std::nothrow) font_tool::ReaderMeasure(plan_, heapPsramBytes));
      if (!paragraph_) {
        plan_ = {};
        flash_.UnmapFont();
        return false;
      }
#ifdef BN_READER_SEED
      if (selected->command == "BN-METRICS") {
        const auto before = Now();
        const auto count = paragraph_->Seed({kMetricSeed, kMetricSeedBytes});
        const auto elapsed = Now() - before;
        std::array<char, 96> line{};
        std::snprintf(line.data(), line.size(), "paragraph seed: glyphs %u bytes %u load-us %u",
                      static_cast<unsigned>(count), static_cast<unsigned>(kMetricSeedBytes),
                      static_cast<unsigned>(elapsed));
        stream.SendText(line.data());
      }
#endif
      flash_.PinFont(plan_);
      independent_ = switcher.WorkspaceBytes() == 0;
      installed_ = &switcher.Book().UseParagraphSource(*this);
    }
#endif
#elif defined(BN_RUNTIME_MIXED)
    book_ = &switcher.Book();
#ifdef BN_RUNTIME_SIZES
    if (!UsesDemandSizes()) {
      book_->UseParagraphFace(runtime);
    } else if (!UsesSizeMenu() && !UsesRuns()) {
      book_->UseParagraphFace(demand_);
    }
#else
    book_->UseParagraphFace(selections.front());
#endif
#endif  // BN_RUNTIME_BOOK
    stream_ = &stream;
#ifdef BN_BUILTIN_FONTS
    if (UsesRuns()) {
      const auto budget = runs_.Budget();
      if (UsesCard()) {
        if (UsesMetrics()) {
          metricSwitcher_ = &switcher;
        }
        cardIndex_.Configure(budget.CardIndexPages());
      }
      std::array<char, 112> line{};
      std::snprintf(
          line.data(), line.size(), "font budget: bytes %u handles %u residents %u metrics %u selection %u indexes %u",
          static_cast<unsigned>(budget.pictureBytes), unsigned{budget.pageHandles}, unsigned{budget.residents},
          unsigned{budget.metricSlots}, unsigned{budget.selection}, static_cast<unsigned>(cardIndex_.Capacity()));
      stream.SendText(line.data());
    }
#endif
    workspace_ = &switcher.UseGlyphSource(*this);
#ifdef CONFIG_SPIRAM
    workspace_ = &scratch_->region;
#endif
    return true;
  }

#ifdef BN_READER_PLAN
  layout::TextMeasure* Prepare(std::string_view text, std::uint16_t style) noexcept override {
    if (!font_tool::ReaderMeasure::Eligible(*installed_, style, text)) {
      ++ineligible_;
      ++skipped_;
      return nullptr;
    }
    const bool busy = !independent_ && !workspace_->Empty();
    if (selected->command != "BN-PARAGRAPH") {
      const auto start = Now();
      const bool hit = paragraph_->Reuse(text, *installed_);
      lookupUs_ += static_cast<unsigned>(Now() - start);
      if (hit) {
        if (busy) {
          ++busyHits_;
        }
        ++reused_;
        ++preparedParagraphs_;
        return paragraph_.get();
      }
    } else {
      paragraph_->Forget();
    }
    if (busy) {
      // A decoder still owns the shared region. Keep the installed
      // measure for this paragraph and leave the selection intact.
      ++busyMisses_;
      ++skipped_;
      return nullptr;
    }
    Counts counts;
    ParagraphJob paragraph{*paragraph_, *installed_, plan_, text};
    Fill({}, counts, &paragraph);
    const bool ready = paragraph.ready && counts.failed == 0;
    if (ready) {
      ++preparedParagraphs_;
      // Only the viewer writes to the trace, after the worker has stopped.
      const auto& t = paragraph.times;
      std::array<char, 224> line{};
      std::snprintf(line.data(), line.size(),
                    "paragraph work: loads %u open %u select %u size %u first %u later %u slowest %u at %u stems %u "
                    "tables %u total %u us",
                    static_cast<unsigned>(t.loads), counts.openUs, static_cast<unsigned>(t.selection),
                    static_cast<unsigned>(t.size), static_cast<unsigned>(t.firstHint),
                    static_cast<unsigned>(t.laterHints), static_cast<unsigned>(t.slowestHint),
                    static_cast<unsigned>(t.slowestAt), static_cast<unsigned>(t.stems), static_cast<unsigned>(t.tables),
                    counts.drawUs);
      stream_->SendText(line.data());
      measured_ += static_cast<unsigned>(paragraph_->measured);
    } else {
      ++skipped_;
    }
    if (counts.failed != 0) {
      paragraph_->Forget();
    }
    opens_ += counts.opens;
    openUs_ += counts.openUs;
    failed_ += counts.failed;
    measureUs_ += counts.drawUs;
    peak_ = std::max(peak_, counts.peak);
    stack_ = std::max(stack_, counts.stack);
    return ready ? paragraph_.get() : nullptr;
  }
#endif

  void Resolve(const draw::FontImage& fonts, std::span<Placed> page) noexcept override {
    [[maybe_unused]] const auto start = esp_timer_get_time();
#ifdef BN_READER_PLAN
#ifdef BN_RUNTIME_FONTS
    // Keep the ordinary reader's page path independent of diagnostics.
    if (std::ranges::any_of(page, [](const Placed& item) { return item.kind == Placed::Kind::kStored; })) {
      ResolveRuntime(page);
    }
    return;
#elif defined(BN_LIVE_FONTS)
    // The library and menu labels use installed pictures. Leave the cover
    // decoder and the retained reader glyphs alone on installed-only screens.
    font_tool::PageCoverage placedCounts;
    placedCounts.Count(page, PageTextCount(), fonts);
    std::array<char, core::kMaxTextLength> coverage{};
    std::snprintf(coverage.data(), coverage.size(), "live placements: runtime %u installed %u", placedCounts.runtime,
                  placedCounts.installed);
    stream_->SendText(coverage.data());
    std::snprintf(
        coverage.data(), coverage.size(),
        "live book: runtime %u regular %u bold %u italic %u bold-italic %u fallback %u unknown %u ui %u ui-runtime %u",
        placedCounts.bookRuntime, placedCounts.styles[0], placedCounts.styles[draw::kBold],
        placedCounts.styles[draw::kItalic], placedCounts.styles[draw::kBold | draw::kItalic], placedCounts.fallback,
        placedCounts.unknown, placedCounts.interface, placedCounts.runtime - placedCounts.bookRuntime);
    stream_->SendText(coverage.data());
    if (placedCounts.runtime != 0) {
      ResolveRuntime(page);
    }
    return;
#elif defined(BN_RUNTIME_MIXED)
    ResolveRuntime(page);
    // Menu rules and highlights are not glyphs. Check the preview and
    // installed labels separately when the screen becomes idle.
    if (book_->MenuOpen()) {
      return;
    }
    const font_tool::MixedPage check(page, fonts, *this);
    std::array<char, 144> report{};
    std::snprintf(report.data(), report.size(),
                  "mixed page: runtime %u installed %u placements %08x pictures %08x primary %u failed %u",
                  check.runtime, check.installed, static_cast<unsigned>(check.placements),
                  static_cast<unsigned>(check.pictures), static_cast<unsigned>(workspace_->Available()), check.failed);
    stream_->SendText(report.data());
    return;
#else
    // Compare positions and image offsets before replacing any pictures.
    std::uint32_t sum = 0;
    for (const auto& placed : page) {
      sum = core::Crc32(std::bit_cast<std::array<std::uint8_t, sizeof(Placed)> >(placed), sum);
    }
    std::array<char, 64> placements{};
    std::snprintf(placements.data(), placements.size(), "glyph placements: %u crc %08x",
                  static_cast<unsigned>(page.size()), static_cast<unsigned>(sum));
    stream_->SendText(placements.data());
#ifdef BN_RUNTIME_BOOK
    ResolveRuntime(page);
    return;
#endif
#endif  // BN_RUNTIME_MIXED
    if (selected->mode == Mode::kImage) {
      return;
    }
    if (paragraph_) {
      std::array<char, 192> line{};
      std::snprintf(
          line.data(), line.size(),
          "paragraph totals: ready %u skipped %u measured %u checks %u differ %u failed %u us %u peak %u stack %u",
          preparedParagraphs_, skipped_, measured_, static_cast<unsigned>(paragraph_->checks),
          static_cast<unsigned>(paragraph_->differences), failed_, measureUs_, peak_, stack_);
      stream_->SendText(line.data());
      std::snprintf(line.data(), line.size(),
                    "paragraph cache: slots %u reused %u opens %u bind-us %u lookup-us %u open-us %u",
                    static_cast<unsigned>(paragraph_->Slots()), reused_, opens_, bindUs_, lookupUs_, openUs_);
      stream_->SendText(line.data());
      std::snprintf(line.data(), line.size(),
                    "paragraph memory: primary %u temporary %u ineligible %u heap-low %u busy-hits %u busy-misses %u",
                    static_cast<unsigned>(workspace_->Available()), borrowed_, ineligible_,
                    static_cast<unsigned>(heap_caps_get_minimum_free_size(MALLOC_CAP_DEFAULT)), busyHits_, busyMisses_);
      stream_->SendText(line.data());
    }
#endif
    // A preparation boot gets one resolution, even if the page has no
    // eligible glyphs. Never let a page prepared ahead add to its seed.
    if (prepared_) {
      return;
    }
    prepared_ = selected->seed != Seed::kNone;
    if (carry_) {
      CarryOver(fonts, page);
    }
    Counts counts;
    std::array<Request, kSizes> requests{};
    std::size_t n = 0;
    for (std::size_t i = 0; i < fonts.Faces(); ++i) {
      const auto face = fonts.FaceAt(i);
      if (Eligible(face) && (selected->seed != Seed::kAscii || face.Size() == 30)) {
        if (n == requests.size()) {
          ++counts.skipped;
          continue;
        }
        Request& request = requests[n];
        request.face = face;
        ResolveFace(request, page, counts);
        if (request.count != 0) {
          ++n;
        }
      }
    }
    const auto pending = std::span(requests).first(n);
    if (!pending.empty()) {
      if (selected->mode == Mode::kSize) {
        for (auto& request : pending) {
          Fill(std::span(&request, 1), counts);
        }
      } else {
        Fill(pending, counts);
      }
      if (!prepared_) {
        for (const auto& request : pending) {
          Substitute(request, page, counts);
        }
      }
    }
    if (prepared_) {
      std::array<char, 192> message{};
      std::snprintf(
          message.data(), message.size(),
          "glyph seed: %s keys %u hit %u drew %u differ %u failed %u skipped %u wrote %u bytes total %u put %u us",
          selected->name, counts.keys, counts.hits, counts.drawn, counts.different, counts.failed, counts.skipped,
          static_cast<unsigned>(flash_.Written()), static_cast<unsigned>(esp_timer_get_time() - start), counts.putUs);
      stream_->SendText(message.data());
      return;
    }
    if (counts.placed != 0) {
      std::array<char, 192> message{};
      std::snprintf(message.data(), message.size(),
                    "glyph trial: placed %u hit %u drew %u differ %u failed %u skipped %u total %u draw %u put %u us "
                    "first %u close %u region %u stack %u",
                    counts.placed, counts.hits, counts.drawn, counts.different, counts.failed, counts.skipped,
                    static_cast<unsigned>(esp_timer_get_time() - start), counts.drawUs, counts.putUs, counts.firstUs,
                    counts.closeUs, counts.peak, counts.stack);
      stream_->SendText(message.data());
      if (counts.opens != 0) {
        std::snprintf(message.data(), message.size(),
                      "glyph work: opens %u sizes %u hint %u first-hint %u paint %u reset %u us batch %u heap-low %u",
                      counts.opens, counts.sizes, counts.hintUs, counts.firstHintUs, counts.paintUs, counts.resetUs,
                      counts.batchBytes, static_cast<unsigned>(heap_caps_get_minimum_free_size(MALLOC_CAP_DEFAULT)));
        stream_->SendText(message.data());
      }
    }
    if (counts.fallback != 0) {
      std::array<char, 64> line{};
      std::snprintf(line.data(), line.size(), "glyph buffer: %u fell back to image", counts.fallback);
      stream_->SendText(line.data());
    }
  }

  std::span<const std::uint8_t> Picture(std::uint32_t handle) const noexcept override {
#ifdef BN_RUNTIME_BOOK
#ifdef BN_BUILTIN_FONTS
    if (UsesRuns()) {
      return pictures_.PictureAt(handle);
    }
#endif
    return runtime.PictureAt(handle);
#else
    const bool staged = handle >= kMiB;
    const auto bytes = staged ? deferred_.Bytes() : flash_.Bytes();
    const auto at = staged ? handle - kMiB : handle;
    return at < bytes.size() ? bytes.subspan(at) : std::span<const std::uint8_t>{};
#endif
  }

  bool WorkWaiting() const noexcept override {
#ifdef BN_BUILTIN_FONTS
    if (UsesCard()) {
      return saveMetrics_ || (!stopSaving_ && pictures_.Pending() != 0);
    }
#endif
    return !carry_ && deferred_.Waiting();
  }
  void Step() noexcept override {
#ifdef BN_BUILTIN_FONTS
    if (UsesCard()) {
      if (saveMetrics_) {
        saveMetrics_ = false;
        auto cache = BorrowMetrics();
        if (cache.Pending()) {
          TransferMetrics(cache, true);
        }
      } else {
        CardStep(true);
      }
      return;
    }
#endif
    deferred_.Step(store_, *stream_);
  }

  void Clear() noexcept override {
#ifdef BN_BUILTIN_FONTS
    if (UsesRuns()) {
      stopSaving_ = false;
      pictures_.Clear();
    }
#endif
    if (carry_) {
      return;  // The viewer can clear the list several times between resolutions.
    }
    if (deferred_.Waiting()) {
      deferred_.Report(*stream_);
      if (selected->mode == Mode::kCarry) {
        carry_ = true;
        return;
      }
    }
    deferred_ = {};
  }

  void GiveBackMemory() noexcept override {
#ifdef BN_BUILTIN_FONTS
    saveMetrics_ = false;
    pictures_ = {};
#endif
    carry_ = false;
    deferred_ = {};
  }

 private:
  static bool Eligible(const draw::Face& face) noexcept {
    return face.Held() && face.Role() == draw::FaceRole::kSerif && face.Style() == 0 && face.Size() >= 22 &&
           face.Size() <= 38;
  }

  void CarryOver(const draw::FontImage& fonts, std::span<const Placed> page) noexcept {
    const auto start = Now();
    const auto pending = deferred_.Pending();
    deferred_.Retain([&](const draw::GlyphKey& key) {
      for (std::size_t i = 0; i < fonts.Faces(); ++i) {
        const auto face = fonts.FaceAt(i);
        draw::Glyph glyph;
        if (Eligible(face) && face.Size() == key.size && face.Find(key.glyph, glyph) && !glyph.picture.empty()) {
          return std::ranges::any_of(
              page, [&](const Placed& p) { return p.kind == Placed::Kind::kGlyph && p.picture == glyph.pictureAt; });
        }
      }
      return false;
    });
    carry_ = false;
    std::array<char, 104> line{};
    std::snprintf(line.data(), line.size(), "glyph carry: pending %u kept %u bytes %u filter %u us", pending,
                  deferred_.Pending(), static_cast<unsigned>(deferred_.Bytes().size()),
                  static_cast<unsigned>(Now() - start));
    stream_->SendText(line.data());
  }

  void Fill(std::span<const Request> requests, Counts& counts, ParagraphJob* paragraph = nullptr) noexcept {
#ifdef BN_READER_PLAN
    if (paragraph && independent_) {
      // The viewer can fall back to separate allocations at startup.
      // In that case borrow no more than the X4 primary block for a
      // single paragraph, and give it back before layout or decoding.
      constexpr std::size_t kTemporary = 108 * 1024;
      const std::unique_ptr<std::byte[]> bytes(new (std::nothrow) std::byte[kTemporary]);
      if (bytes) {
        reader::WorkspaceRegion region({bytes.get(), kTemporary});
        ++borrowed_;
        RunWorker(&region, requests, counts, paragraph);
      }
      return;
    }
#endif
    RunWorker(workspace_, requests, counts, paragraph);
  }

#ifdef BN_RUNTIME_MIXED
  bool PrepareWorker() noexcept {
#ifdef CONFIG_SPIRAM
    return true;
#else
    return workspace_ != nullptr && workspace_->Available() != 0 && book_->Pictures().ReleaseDecoderMemory();
#endif
  }
#endif

  void RunWorker(reader::WorkspaceRegion* region, std::span<const Request> requests, Counts& counts,
                 [[maybe_unused]] ParagraphJob* paragraph, [[maybe_unused]] const Measurement* measure = nullptr,
                 [[maybe_unused]] const RunJob* run = nullptr) noexcept {
#ifdef CONFIG_SPIRAM
    // The worker runs synchronously. ESP-IDF requires its stack and
    // task control block in internal RAM even when scratch is external.
    alignas(16) static std::array<std::byte, kStack + sizeof(StaticTask_t) + 32> internal;
    reader::WorkspaceRegion local(internal);
    auto* taskRegion = &local;
#else
    auto* taskRegion = region;
#endif
    if (!region->Empty() || region->Available() < (region == taskRegion ? kStack : 0) + 72 * 1024) {
      counts.skipped += static_cast<unsigned>(requests.size());
      return;
    }
    const auto stack = reader::ArrayIn<StackType_t, 16>(taskRegion, kStack);
    const auto task = reader::MakeIn<StaticTask_t>(taskRegion);
#ifdef BN_READER_PLAN
    reader::WorkspacePtr<font_tool::ReaderMeasure::Work> work;
#ifndef BN_RUNTIME_BOOK
    if (paragraph) {
#else
    {
#endif
      work = reader::MakeIn<font_tool::ReaderMeasure::Work>(region);
      // Keep at least 64 KiB for the pinned Latin face after allowing
      // for alignment. The standalone check uses a 65,232-byte region.
      if (!work || region->Available() < 64 * 1024 + 8) {
        return;
      }
#ifndef BN_RUNTIME_BOOK
      paragraph->work = work.get();
#endif
    }
#endif
    const std::size_t bytes = region->Available() - 8;
    const auto memory = reader::ArrayIn<std::uint8_t, 8>(region, bytes);
    if (!stack || !task || !memory) {
      ++counts.failed;
      return;
    }
    StaticSemaphore_t buffer{};
    const auto done = xSemaphoreCreateBinaryStatic(&buffer);
    const bool defer = selected->mode == Mode::kDefer || selected->mode == Mode::kCut || selected->mode == Mode::kCarry;
    if (defer) {
      deferred_.Begin();
    }
    Misses job{flash_, store_, requests, counts, {memory.get(), bytes}, done, defer ? &deferred_ : nullptr};
    const auto start = esp_timer_get_time();
#ifdef BN_READER_PLAN
#ifdef BN_RUNTIME_BOOK
    job.runtimeWork = work.get();
#ifdef BN_BUILTIN_FONTS
    job.run = run;
#endif
    job.measure = measure;
#endif
    job.paragraph = paragraph;
#endif
    const auto put = counts.putUs;
    const auto execute = [&](TaskFunction_t entry, std::size_t depth) {
      TaskHandle_t worker = xTaskCreateStaticPinnedToCore(entry, "glyphs", depth, &job, tskIDLE_PRIORITY + 1,
                                                          stack.get(), task.get(), xPortGetCoreID());
      if (worker == nullptr) {
        ++counts.failed;
        return;
      }
      xSemaphoreTake(done, portMAX_DELAY);
      vTaskDelete(worker);
    };
#ifdef BN_BUILTIN_FONTS
    if (run && run->update && run->cache && run->cache->CanProbe()) {
      execute(Misses::Probe, Misses::kProbeStack);
      if (counts.result == Preparation::kNeedFont && !run->cache->NeedsLoad()) {
        execute(Misses::Task, kStack);
      }
    } else
#endif
    {
      execute(Misses::Task, kStack);
    }
    vSemaphoreDelete(done);
    counts.drawUs += static_cast<unsigned>(esp_timer_get_time() - start) - (counts.putUs - put);
  }

  bool Find(const draw::Face& face, Letter& letter, Counts& counts) noexcept {
    const auto key = Key(letter.character, face.Size());
    const auto pending = deferred_.Find(key);
    const auto value = pending.empty() ? store_.Find(key) : pending;
    if (value.empty()) {
      return false;
    }
    draw::StoredGlyph stored;
    draw::Glyph expected;
    if (!draw::StoredGlyph::Read(value, stored) || !face.Find(letter.character, expected) ||
        stored.Head() != Metrics(expected).Head() || !std::ranges::equal(stored.picture, expected.picture)) {
      ++counts.different;
      return false;
    }
    letter.picture = expected.pictureAt;
    if (pending.empty()) {
      letter.stored = static_cast<std::uint32_t>(stored.picture.data() - flash_.Bytes().data());
    } else {
      const auto at = static_cast<std::size_t>(stored.picture.data() - deferred_.Bytes().data());
      letter.stored = static_cast<std::uint32_t>(kMiB + at);
    }
    return true;
  }

  // Only revisit missing characters. The request keeps their picture
  // order, and the first pass has already replaced every hit.
  void Substitute(const Request& request, std::span<Placed> page, Counts& counts) noexcept {
    std::array<Letter, kLetters> letters{};
    std::size_t n = 0;
    for (const auto character : std::span(request.characters).first(request.count)) {
      Letter letter{.character = character};
      if (Find(request.face, letter, counts)) {
        letters[n++] = letter;
      }
    }
    Apply(std::span(letters).first(n), page);
  }

  static Letter* Match(std::span<Letter> active, const Placed& p) noexcept {
    if (p.kind != Placed::Kind::kGlyph) {
      return nullptr;
    }
    const auto it = std::ranges::lower_bound(active, p.picture, {}, &Letter::picture);
    return it != active.end() && it->picture == p.picture ? &*it : nullptr;
  }

  static void Apply(std::span<Letter> active, std::span<Placed> page) noexcept {
    for (auto& p : page) {
      if (const auto* letter = Match(active, p); letter && letter->stored != 0) {
        p.kind = Placed::Kind::kStored;
        p.picture = letter->stored;
      }
    }
  }

  void ResolveFace(Request& request, std::span<Placed> page, Counts& counts) noexcept {
    const auto& face = request.face;
    std::array<Letter, kLetters> letters{};
    std::size_t n = 0;
    for (std::uint32_t cp = kFirst; cp < kFirst + kLetters; ++cp) {
      draw::Glyph glyph;
      if (face.Find(cp, glyph) && !glyph.picture.empty()) {
        letters[n++] = {.picture = glyph.pictureAt, .character = static_cast<std::uint8_t>(cp)};
      }
    }
    const auto active = std::span(letters).first(n);
    std::ranges::sort(active, {}, &Letter::picture);
    if (selected->seed == Seed::kAscii) {
      for (auto& letter : active) {
        letter.needed = true;
      }
    } else {
      for (const auto& p : page) {
        if (auto* letter = Match(active, p)) {
          ++counts.placed;
          letter->needed = true;
        }
      }
    }
    for (auto& letter : active) {
      if (!letter.needed) {
        continue;
      }
      ++counts.keys;
      if (Find(face, letter, counts)) {
        ++counts.hits;
      } else {
        request.characters[request.count++] = letter.character;
      }
    }
    if (!prepared_) {
      Apply(active, page);
    }
  }

#ifdef BN_READER_PLAN
  draw::FacePlan plan_;
  std::unique_ptr<font_tool::ReaderMeasure> paragraph_;
  layout::FaceMeasure* installed_ = nullptr;
  unsigned bindUs_ = 0;
  unsigned lookupUs_ = 0;
  unsigned openUs_ = 0;
  unsigned opens_ = 0;
  unsigned busyHits_ = 0;
  unsigned busyMisses_ = 0;
  unsigned reused_ = 0;
  unsigned preparedParagraphs_ = 0;
  unsigned skipped_ = 0;
  unsigned ineligible_ = 0;
  bool independent_ = false;
  unsigned borrowed_ = 0;
  unsigned measured_ = 0;
  unsigned failed_ = 0;
  unsigned measureUs_ = 0;
  unsigned peak_ = 0;
  unsigned stack_ = 0;
#endif
  bool carry_ = false;
  Deferred deferred_;
  bool prepared_ = false;
  Flash flash_;
  draw::GlyphStore store_;
#ifdef BN_RUNTIME_MIXED
  reader::BookViewer* book_ = nullptr;
#endif
#ifdef BN_RUNTIME_SIZES
#ifdef BN_BUILTIN_FONTS
  reader::ScreenSwitcher* metricSwitcher_ = nullptr;
  bool saveMetrics_ = false;
  unsigned cachedRuns_ = 0;
  font_tool::CardGlyphs::IndexCache cardIndex_;
  bool stopSaving_ = false;
  font_tool::PageGlyphs pictures_;
  Counts* runCounts_ = nullptr;
  font_tool::RunFaces runs_{*this, selections, tableStorage};
  std::array<unsigned, 4> runOpens_{};
  unsigned batched_ = 0;
  unsigned runUs_ = 0;
#endif
  // The prompt selects the size before the first call to CurrentTrial.
  const std::array<std::uint16_t, kFaceCount> pixels_{runtime.SizeFor(GlyphTrialSize(), 830), GlyphTrialSize(),
                                                      runtime.SizeFor(GlyphTrialSize(), 1230)};
  font_tool::DemandSizes demand_ = UsesSizeMenu()
                                       ? font_tool::DemandSizes(*this, sample, selections, tableStorage)
                                       : font_tool::DemandSizes(*this, sample, selections, pixels_, tableStorage);
#elif defined(BN_RUNTIME_BOOK)
  static constexpr std::array<std::uint16_t, 1> pixels_{font_tool::kRuntimeSize};
#endif
#ifdef CONFIG_SPIRAM
  // These readers have no shared decoder workspace. Reserve scratch
  // before choosing the cache profile, keeping the task stack internal.
  struct Scratch {
    static constexpr std::size_t kBytes = 80 * 1024;
    std::array<std::uint8_t, kBytes> memory{};
#ifdef BN_BUILTIN_FONTS
    // The stack lives in internal RAM. Keep scratch and 64 KiB for
    // FreeType even with the larger measurement cache.
    static_assert(kBytes >= font_tool::MetricCache::kWideBytes + sizeof(font_tool::RuntimeFace::Work) + 65536 + 64);
    reader::WorkspaceRegion region{std::as_writable_bytes(std::span(memory)).first(kBytes - MetricBytes())};
#else
    reader::WorkspaceRegion region{std::as_writable_bytes(std::span(memory))};
#endif
  };
  std::unique_ptr<Scratch> scratch_;
#endif
  reader::WorkspaceRegion* workspace_ = nullptr;
  core::TraceStream* stream_ = nullptr;
};

Trial& CurrentTrial() noexcept {
  static Trial trial;
  return trial;
}

}  // namespace

#ifdef BN_INTERACTIVE_FONTS
core::ByteMap* OpenReaderFonts() noexcept { return CurrentTrial().OpenReader(); }

void ConfigureReaderFonts(reader::ScreenSwitcher& switcher, std::size_t heapPsramBytes) noexcept {
  CurrentTrial().AttachSizeMenu(switcher, heapPsramBytes);
}

bool StartReaderFonts(reader::ScreenSwitcher& switcher, core::TraceStream& stream,
                      std::size_t heapPsramBytes) noexcept {
  // The viewer may have started with a blocked card. Its warning needs
  // only the UI faces. PrepareWorker checks the workspace on each borrow.
  return CurrentTrial().Start(switcher, stream, heapPsramBytes);
}
#endif

#ifdef BN_BUILTIN_FONTS
bool CheckBuiltinFonts() noexcept { return CurrentTrial().CheckFaces(); }
#endif

bool SelectGlyphTrial(std::string_view request) noexcept {
  constexpr std::string_view kResume = " RESUME";
  const bool saved = request.ends_with(kResume);
  if (saved) {
    request.remove_suffix(kResume.size());
  }
#ifdef BN_BUILTIN_FONTS
  constexpr std::string_view kCold = " COLD";
  const bool reset = !saved && request.ends_with(kCold);
  if (reset) {
    request.remove_suffix(kCold.size());
  }
#endif
  for (const auto& comparison : kComparisons) {
    if (request == comparison.command) {
#ifdef BN_BUILTIN_FONTS
      if (reset && !comparison.command.starts_with("BN-GLYPHS-RAM-SD") && comparison.command != "BN-RUNS-SD-MENU") {
        return false;
      }
      coldCard = reset;
#endif
      selected = &comparison;
      resume = saved;
      return true;
    }
  }
  return false;
}

std::string_view GlyphTrialCommand() noexcept { return selected->command; }

#ifdef BN_RUNTIME_SIZES
bool UsesSizeMenu() noexcept { return selected->command == "BN-MENU" || selected->command == "BN-RUNS-SD-MENU"; }

void AttachSizeMenu(reader::ScreenSwitcher& switcher, [[maybe_unused]] std::size_t heapPsramBytes) noexcept {
  if (UsesSizeMenu() || UsesRuns()) {
    CurrentTrial().AttachSizeMenu(switcher, heapPsramBytes);
  }
}

std::uint16_t GlyphTrialSize() noexcept {
  if (selected->command.starts_with("BN-RUNS-SD-22")) {
    return 22;
  }
  if (selected->command.starts_with("BN-RUNS-SD-38")) {
    return 38;
  }
  if (selected->command.ends_with("-32")) {
    return 32;
  }
  if (selected->command.ends_with("-38")) {
    return 38;
  }
  if (selected->command.ends_with("-28")) {
    return 28;
  }
  if ((UsesSizeMenu() && resume) || selected->command.starts_with("BN-SCALED") ||
      selected->command.starts_with("BN-GLYPHS")) {
    return 31;
  }
  if (selected->command == "BN-DEMAND-22") {
    return 22;
  }
  return 30;
}

bool UsesDemandSizes() noexcept {
  return UsesSizeMenu() || UsesRuns() || selected->command.starts_with("BN-DEMAND") || selected->command == "BN-BODY";
}
#endif

bool GlyphTrialResumes() noexcept { return resume; }

#ifdef BN_RUNTIME_BOOK
core::ByteMap* PrepareRuntimeFonts() noexcept { return CurrentTrial().MeasureRuntime(); }
#endif

void StartGlyphTrial(reader::ScreenSwitcher& switcher, core::TraceStream& stream, std::size_t heapPsramBytes) noexcept {
  auto& trial = CurrentTrial();
  const char* name = selected->name;
  if (resume && switcher.Library() != nullptr) {
    name = "no saved book";
  } else if (!trial.Start(switcher, stream, heapPsramBytes)) {
    name = "no trial pack";
  }
  std::array<char, 96> line{};
  std::snprintf(line.data(), line.size(), "glyph trial: %s workspace %u%s", name,
                static_cast<unsigned>(switcher.WorkspaceBytes()), resume ? " resume" : "");
  stream.SendText(line.data());
}

}  // namespace bn::firmware

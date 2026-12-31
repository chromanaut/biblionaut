#include "reader_fonts.h"
#ifdef BN_GLYPH_TRIAL
#include "glyph_trial.h"
#endif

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

#include <esp_attr.h>
#include <esp_rom_sys.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <new>
#include <optional>
#include <span>
#include <string_view>
#include <utility>

#include "core/byte_map.h"
#include "core/checksum.h"
#include "core/endian.h"
#include "core/nor_flash.h"
#include "core/trace.h"
#include "core/trace_stream.h"
#include "draw/builtin_face.h"
#include "draw/face_plan.h"
#include "draw/font.h"
#include "draw/glyph_store.h"
#include "font/card_glyphs.h"
#ifdef BN_BOOK_SHAPING
#include "font/book_fonts.h"
#endif
#include "app/screen_switcher.h"
#include "books/card_paths.h"
#include "books/page_pictures.h"
#include "books/trace_ids.h"
#include "books/workspace.h"
#include "font/file_capital.h"
#include "font/metric_cache.h"
#include "font/mixed_page.h"
#include "font/runtime_face.h"
#include "font/size_metrics.h"
#include "font_policy.h"
#include "hw/platform.h"
#include "reader/book_viewer.h"
#include "ui/glyph_panel.h"

namespace bn::firmware {
namespace {

using Placed = ui::GlyphPanel::Placed;
constexpr std::size_t kMiB = 1024 * 1024;
constexpr std::size_t kStoreAt = 13 * kMiB;
constexpr std::size_t kImageLimit = draw::BuiltinFace::kImageLimit;
static_assert(kStoreAt == draw::BuiltinFace::kStoreAt);
constexpr std::size_t kStack = 28 * 1024;

std::size_t MetricBytes() noexcept {
  const auto policy = ReaderFontPolicy();
  if (!policy.metrics) {
    return 0;
  }
  return policy.wide ? font_tool::MetricCache::kWideBytes : font_tool::MetricCache::kBytes;
}

constexpr std::string_view kCardPath = reader::kGlyphCachePath;

// Keep the file and plan mappings read-only. Never reclaim a group
// while the panel might still be reading its previous page.

class Flash final : public core::NorFlash {
 public:
  bool Open() noexcept {
    partition_ = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_ANY, "fonts");
    std::array<std::uint8_t, 12> header{};
    if (!partition_ || partition_->size != kStoreAt + kMiB ||
        esp_partition_read(partition_, 0, header.data(), header.size()) != ESP_OK ||
        core::LoadLe32(header, 8) > kImageLimit) {
      return false;
    }
    const void* mapped = nullptr;
    if (esp_partition_mmap(partition_, kStoreAt, kMiB, ESP_PARTITION_MMAP_DATA, &mapped, &handle_) != ESP_OK) {
      return false;
    }
    store_ = {static_cast<const std::uint8_t*>(mapped), kMiB};
    return true;
  }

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

#ifdef BN_GLYPH_TRIAL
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
  // This writer is confined to the separate glyph store.
  draw::BuiltinFace::FileChecks fileChecks_;
#ifdef BN_GLYPH_TRIAL
  draw::BuiltinFace control_;
  const draw::FacePlan* active_ = nullptr;
#endif

  const esp_partition_t* partition_ = nullptr;
  esp_partition_mmap_handle_t handle_ = 0;
  std::span<const std::uint8_t> store_;
  std::size_t written_ = 0;
  bool verified_ = false;
};

using Preparation = font_tool::SizeMetrics::Preparation;

struct Counts {
  Preparation result = Preparation::kFailed;
  unsigned opens = 0;
  unsigned failed = 0;
  unsigned peak = 0;
  unsigned stack = 0;
  unsigned drawUs = 0;
};
#ifdef BN_GLYPH_TRIAL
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

#endif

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

// Three resident tables on the C3. PSRAM boards can redirect these
// spans to a larger allocation at startup.
constexpr auto kFaceCount = font_tool::RunFaces::kSlots;

constexpr auto kStorageBytes = font_tool::RuntimeSizes::kThreeSizeBytes;
RTC_DATA_ATTR std::array<std::uint8_t, kStorageBytes> tableStorage;
RTC_DATA_ATTR std::array<font_tool::RuntimeFace, kFaceCount> selections;
static_assert(sizeof(selections) + sizeof(tableStorage) <= 6116);
#ifdef BN_GLYPH_TRIAL
RTC_DATA_ATTR font_tool::RuntimeSelection sample;
struct Measurement {
  std::span<font_tool::RuntimeFace> faces;
  std::span<const std::uint16_t> pixels;
  std::span<std::uint8_t> storage;
};
#else
struct Measurement;
#endif

struct RunJob {
  const draw::BuiltinFace& file;
  const font_tool::RuntimeFace::Update* update = nullptr;
  font_tool::MetricCache* cache = nullptr;
  draw::LineMetrics lines{};
  font_tool::PageGlyphs* pictures = nullptr;
  layout::CapitalJob* capital = nullptr;
  const font_tool::MetricBatch* batch = nullptr;
  draw::FaceId id{};
};

// One temporary task on the C3. Its stack and FreeType's region come from
// the otherwise idle picture decoder. Only the caller touches the viewer.
struct Misses {
  Flash& flash;
  draw::GlyphStore& store;
  Counts& counts;
  std::span<std::uint8_t> memory;
  SemaphoreHandle_t done;
  font_tool::RuntimeFace::Work* runtimeWork = nullptr;
  const RunJob* run = nullptr;
#ifdef BN_GLYPH_TRIAL
  const Measurement* measure = nullptr;
#endif

#ifdef BN_BOOK_SHAPING
  font_tool::BookFonts* shaping = nullptr;
#endif
  void Run() noexcept {
#ifdef BN_BOOK_SHAPING
    if (shaping) {
      auto heap = multi_heap_register(memory.data(), memory.size());
      if (heap) {
        shaping->Perform({heap, [](void* context, void* p, std::size_t size) -> void* {
                            auto handle = static_cast<multi_heap_handle_t>(context);
                            if (size != 0) {
                              return multi_heap_realloc(handle, p, size);
                            }
                            if (p) {
                              multi_heap_free(handle, p);
                            }
                            return nullptr;
                          }});
      } else {
        ++counts.failed;
      }
      return;
    }
#endif
#ifdef BN_GLYPH_TRIAL
    if (!run) {
      Render(flash.MapFont());
      return;
    }
#endif

    const draw::BuiltinFace::MappedFont mapped(run->file);
    if (!flash.AcceptFont(mapped)) {
      ++counts.failed;
      return;
    }
    Render(mapped.Bytes());
  }

  bool Apply(FT_Face font) noexcept {
#ifdef BN_GLYPH_TRIAL
    if (measure) {
      return font_tool::RuntimeSizes(measure->faces)
          .Measure(font, sample, *runtimeWork, measure->storage, measure->pixels, nullptr);
    }
    // The standalone check measures and draws one face without a page.
    if (!run) {
      return selections.front().Draw(font, store, *runtimeWork);
    }
#endif
    if (run->capital) {
      return font_tool::ProcessCapital(font, *run->capital);
    }
    if (run->batch) {
      const bool ok = run->cache != nullptr && run->batch->Measure(font, run->file.Plan(), *runtimeWork, *run->cache);
      counts.result = ok ? Preparation::kReady : Preparation::kFailed;
      return ok;
    }
    if (run->update) {
      counts.result = run->update->Apply(font, *runtimeWork, run->cache);
      return counts.result == Preparation::kReady || counts.result == Preparation::kLimit;
    }
    return run->pictures->Draw(font, run->id, run->file.Plan(), store, *runtimeWork);
  }

  void Render(std::span<const std::uint8_t> file) noexcept {
    // A private heap for this job only. Its bookkeeping lives in the
    // borrowed workspace too, and exhaustion never spills onto the system heap.
    Allocator state{.heap = multi_heap_register(memory.data(), memory.size()), .failed = counts.failed};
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
      if (!Apply(font)) {
        ++counts.failed;
      }
    } else {
      ++counts.failed;
    }
    // Always run FreeType's destructors. Only its allocations live in
    // this region, so at shutdown we can reclaim them all together.
    state.closing = true;
    if (font != nullptr) {
      FT_Done_Face(font);
    }
    FT_Done_Library(library);
    const auto used = memory.size() - multi_heap_minimum_free_size(state.heap);
    counts.peak = std::max(counts.peak, static_cast<unsigned>(used));
  }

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

  static void Task(void* argument) noexcept {
    auto& job = *static_cast<Misses*>(argument);
    job.Run();
    job.counts.stack = std::max(job.counts.stack, static_cast<unsigned>(kStack - uxTaskGetStackHighWaterMark(nullptr)));
    xSemaphoreGive(job.done);
    vTaskSuspend(nullptr);
  }
};

class ReaderFonts final : public ui::GlyphPanel::GlyphSource, public font_tool::RunFaces::Worker {
 public:
  void Load(font_tool::PageGlyphs&) noexcept override {
    if (ReaderFontPolicy().card) {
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
        const auto policy = ReaderFontPolicy();
        counts = save ? card.Save(pictures_, policy.growth) : card.Load(pictures_, policy.reads);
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
    const auto policy = ReaderFontPolicy().replacement;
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
    if (metricSwitcher_ && ReaderFontPolicy().bySize) {
      // Keep every CSS run under the reader's current body size.
      const auto body = book_->Size();
      constexpr auto kSizes = font_tool::kRuntimeBodySizes;
      if (body < kSizes.first || body > kSizes.last) {
        return font_tool::MetricCache({});
      }
      return font_tool::MetricCache(bytes, policy, body, ReaderFontPolicy().base ? &store_ : nullptr);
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
    if (ReaderFontPolicy().base) {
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
    RunWorker(workspace_, counts, &job);
    // Only a miss in both the pack and the picture store needs the
    // card. Read it on the reader task after releasing the worker.
    if (counts.result == Preparation::kNeedFont && job.cache && job.cache->NeedsLoad()) {
      TransferMetrics(*job.cache, false);
      RunWorker(workspace_, counts, &job);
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

  bool CapitalWork(const draw::BuiltinFace& file, layout::CapitalJob& capital) noexcept override {
    if (!PrepareWorker()) {
      return false;
    }
    Counts counts;
    const RunJob job{.file = file, .capital = &capital};
    RunWorker(workspace_, counts, &job);
    return counts.failed == 0 && counts.opens == 1;
  }

  void Declined([[maybe_unused]] font_tool::RunFaces::Fallback why) noexcept override {
#if BN_TRACE_LEVEL >= 3
    BN_TRACE_INSTANT(reader::kInstantFontFallback, std::to_underlying(why));
#endif
  }

  void Prefetch(const draw::BuiltinFace& file, draw::FaceRole role, std::uint16_t pixels, std::string_view text,
                draw::LetterForms forms) noexcept override {
    if (!ReaderFontPolicy().batch || !PrepareWorker()) {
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
    RunWorker(workspace_, *runCounts_, &job);
    return runCounts_->failed == 0 && runCounts_->opens > before;
  }

#ifdef BN_GLYPH_TRIAL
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
    RunWorker(&region, counts, nullptr, &measure);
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
      RunWorker(&region, counts, nullptr);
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

  core::ByteMap* OpenReader() noexcept {
#ifdef CONFIG_SPIRAM
    scratch_.reset(new (std::nothrow) Scratch);
    if (!scratch_) {
      esp_rom_printf("Not enough memory for the font worker.\n");
      return nullptr;
    }
#endif

    // Validate the partition before opening a writable cache or touching
    // the reader's settings. Keep the other file mappings lazy.
    draw::BuiltinFace probe;
    if (!flash_.OpenFile(probe, {{draw::FaceRole::kSerif}}, font_tool::RunFaces::Access::kPlan)) {
      esp_rom_printf("Reader fonts unavailable. Install the matching builtin/fonts.bin with fonts-flash.\n");
      return nullptr;
    }
#ifdef BN_GLYPH_TRIAL
    if (!ResetTrialCaches()) {
      esp_rom_printf("Could not reset the test font caches.\n");
      return nullptr;
    }
#endif
    if (ReaderFontPolicy().flash && flash_.Open()) {
      (void)store_.Open(flash_);
    }
    return &hw::SystemFonts();
  }

  void Configure(reader::ScreenSwitcher& switcher, std::size_t heapPsramBytes) noexcept {
    // Reserve the same space for the shared workspace and library
    // in scripted checks as in the interactive reader.
    if (heapPsramBytes == 0) {
      switcher.LimitPlacements(font_tool::FontBudget::kSmallReaderPlacements);
    }
#ifdef BN_BOOK_SHAPING
#ifdef BN_COMPACT_BOOK_FONTS
    // Exchange some placements for persistent word and line storage.
    // Pictures still grow down from the unused end of the placement list.
    embedded_.reset(new (std::nothrow) BookMemory(*this));
    if (embedded_) {
      constexpr auto kCost = (sizeof(BookMemory) + sizeof(Placed) - 1) / sizeof(Placed);
      static_assert(kCost < 512);
      switcher.LimitPlacements(font_tool::FontBudget::kSmallReaderPlacements - kCost);
      embedded_->fonts.UsePageInk(SpareInk());
      shapingSwitcher_ = &switcher;
    }
#else
    if (heapPsramBytes > sizeof(BookMemory) + 2 * kMiB) {
      embedded_.reset(new (std::nothrow) BookMemory(*this));
      if (embedded_) {
        heapPsramBytes -= sizeof(BookMemory);
      }
    }
#endif
    if (embedded_) {
      const bool flash = sources_.Open(embedded_->fonts);
      if (flash || !embedded_->files.empty()) {
        runs_.UseShaper(embedded_->fonts);
      } else {
        embedded_.reset();
      }
    }
#endif
    runs_.Configure(heapPsramBytes);
    switcher.Book().UseRunFaces(runs_, runs_.PageBytes());
  }
  std::optional<std::uint32_t> Handle(const draw::Glyph& glyph) noexcept override {
#ifdef BN_BOOK_SHAPING
    if (embedded_) {
      if (auto handle = embedded_->fonts.Handle(glyph)) {
        return handle;
      }
    }
#endif
    if (!pictures_.Bound()) {
      using Retention = font_tool::PageGlyphs::Retention;
      runs_.BindPage(pictures_, book_->GlyphBytes(),
                     ReaderFontPolicy().retain ? Retention::kAcrossPages : Retention::kPage);
    }
    return runs_.Handle(glyph, pictures_, &SpareInk());
  }
  void ResolveRuntime(std::span<const Placed> page) noexcept {
    const auto start = Now();
    const auto written = flash_.Written();
    Counts counts;
    // Schedule at most one snapshot per page. Layout ahead can add
    // measurements during refresh. Keep those in RAM until the next
    // page instead of writing the snapshot after each miss.
    saveMetrics_ = ReaderFontPolicy().metrics && BorrowMetrics().Pending();
    pictures_.Begin(&SpareInk());
    if (ReaderFontPolicy().keepBody) {
      pictures_.Prefer(book_->Role(), book_->Size());
    }
    for (const auto& placed : page) {
      if (placed.kind == Placed::Kind::kStored && !Embedded(placed.picture) && !pictures_.Request(placed.picture)) {
        ++counts.failed;
      }
    }
    runCounts_ = &counts;
    if (!runs_.Resolve(pictures_, store_) && counts.failed == 0) {
      ++counts.failed;
    }
    runCounts_ = nullptr;
    const auto totals = pictures_.Totals();
    // Only the trial checks the pictures, so the time stops before the check.
    const auto us = static_cast<unsigned>(Now() - start);
#ifndef BN_GLYPH_TRIAL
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
    std::array<char, 180> line{};
    std::snprintf(
        line.data(), line.size(),
        "runtime page: hits %u misses %u drawn %u crc %08x us %u peak %u stack %u failed %u written %u largest %u",
        totals.hits, totals.misses, totals.drawn, static_cast<unsigned>(sum), us, counts.peak, counts.stack,
        counts.failed, static_cast<unsigned>(flash_.Written() - written), static_cast<unsigned>(largest));
    stream_->SendText(line.data());
#endif
  }

  void Start(reader::ScreenSwitcher& switcher, core::TraceStream& stream) noexcept {
    book_ = &switcher.Book();
    stream_ = &stream;
#ifdef BN_BOOK_SHAPING
    stream.SendText(embedded_ ? "book shaping: ready" : "book shaping: unavailable");
#endif
    const auto budget = runs_.Budget();
    if (ReaderFontPolicy().card) {
      if (ReaderFontPolicy().metrics) {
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
    workspace_ = &switcher.UseGlyphSource(*this);
#ifdef CONFIG_SPIRAM
    workspace_ = &scratch_->region;
#endif
  }
  void Resolve([[maybe_unused]] const draw::FontImage& fonts, std::span<Placed> page) noexcept override {
#if !defined(BN_GLYPH_TRIAL) && !defined(BN_LIVE_FONTS)
#ifdef BN_BOOK_SHAPING
    if (embedded_ && (embedded_->fonts.PageGlyphs() != 0 || embedded_->fonts.Unpainted() != 0)) {
      std::array<char, 64> line{};
      std::snprintf(line.data(), line.size(), "book fonts: page glyphs %u unpainted %u",
                    static_cast<unsigned>(embedded_->fonts.PageGlyphs()),
                    static_cast<unsigned>(embedded_->fonts.Unpainted()));
      stream_->SendText(line.data());
    }
#endif
    // Keep the ordinary reader's page path independent of diagnostics.
    if (std::ranges::any_of(
            page, [](const Placed& item) { return item.kind == Placed::Kind::kStored && !Embedded(item.picture); })) {
      ResolveRuntime(page);
    }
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
#else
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
#endif
  }
  std::span<const std::uint8_t> Picture(std::uint32_t handle) const noexcept override {
#ifdef BN_BOOK_SHAPING
    if (embedded_ && Embedded(handle)) {
      return embedded_->fonts.Picture(handle);
    }
#endif
    return pictures_.PictureAt(handle);
  }
  bool WorkWaiting() const noexcept override {
    if (ReaderFontPolicy().card) {
      return saveMetrics_ || (!stopSaving_ && pictures_.Pending() != 0);
    }
    return false;
  }
  void Step() noexcept override {
    if (saveMetrics_) {
      saveMetrics_ = false;
      auto cache = BorrowMetrics();
      if (cache.Pending()) {
        TransferMetrics(cache, true);
      }
    } else {
      CardStep(true);
    }
  }
  void Clear() noexcept override {
#ifdef BN_BOOK_SHAPING
    if (embedded_) {
      embedded_->fonts.ClearPage();
    }
#endif
    stopSaving_ = false;
    pictures_.Clear();
  }
  void GiveBackMemory() noexcept override {
    saveMetrics_ = false;
    pictures_ = {};
  }

 private:
  static bool Embedded(std::uint32_t handle) noexcept {
#ifdef BN_BOOK_SHAPING
    return (handle & font_tool::BookFonts::kHandle) != 0;
#else
    (void)handle;
    return false;
#endif
  }
#ifdef BN_BOOK_SHAPING
  // OpenReader validated the built-in pack. The second writer is
  // confined to unused UI padding, even on a failed or partial write.
  class SourceFlash final : public font_tool::FontSources::Flash {
   public:
    bool Open(font_tool::BookFonts& fonts) noexcept {
      const auto* partition = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_ANY, "fonts");
      if (!partition || partition->size != draw::BuiltinFace::kPartitionBytes || partition->encrypted ||
          !fonts.UseFlash(hw::SystemFonts(), *this)) {
        return false;
      }
      partition_ = partition;
      return true;
    }
    bool Replace(std::size_t at, std::span<const std::uint8_t> bytes, bool erase) noexcept override {
      constexpr auto kSector = font_tool::FontSources::kSector;
      if (!partition_ || at % kSector != 0 || at > draw::BuiltinFace::kSourceBytes - kSector || bytes.empty() ||
          bytes.size() > kSector) {
        return false;
      }
      const auto offset = draw::BuiltinFace::kSourcesAt + at;
      return (!erase || esp_partition_erase_range(partition_, offset, kSector) == ESP_OK) &&
             esp_partition_write(partition_, offset, bytes.data(), bytes.size()) == ESP_OK;
    }

   private:
    const esp_partition_t* partition_ = nullptr;
  } sources_;
  struct BookMemory final : public font_tool::BookFonts::Worker {
    ReaderFonts& owner;
#ifdef BN_COMPACT_BOOK_FONTS
    std::span<std::uint8_t> files, pictures;
#else
    std::array<std::uint8_t, kMiB> files{};
    std::array<std::uint8_t, 256 * 1024> pictures{};
#endif
    font_tool::BookFonts fonts;
    explicit BookMemory(ReaderFonts& reader) : owner(reader), fonts(*this, hw::SystemStorage(), files, pictures) {}

    bool OpenCommon(draw::BuiltinFace& file, core::ByteMap&) noexcept override {
      return owner.flash_.OpenFile(file, {{ draw::FaceRole::kSans }}, font_tool::RunFaces::Access::kFile).has_value();
    }
    void Execute(font_tool::BookFonts& job) noexcept override {
      if (!owner.workspace_ || owner.request_ || !owner.PrepareWorker()) {
        return;
      }
      Counts counts;
      owner.request_ = &job;
      owner.RunWorker(owner.workspace_, counts, nullptr);
      owner.request_ = nullptr;
#ifdef BN_COMPACT_BOOK_FONTS
      owner.SpareInk().Offer({});
#endif
    }
#ifdef BN_COMPACT_BOOK_FONTS
    void OfferGlyphSpace(std::size_t placements) noexcept override {
      owner.shapingSwitcher_->OfferGlyphSpace(placements);
    }
#endif

    using Loader = font_tool::BookFonts::Loader;
    static_assert(sizeof(Loader) <= 64 * 1024);
    Loader* BorrowLoader() noexcept override {
      if (owner.workspace_ && owner.PrepareWorker() && owner.workspace_->Empty()) {
        openStart_ = Now();
        loading_ = reader::MakeIn<Loader>(owner.workspace_);
      }
      return loading_.get();
    }
    void ReleaseLoader() noexcept override {
      loading_.reset();
      if (owner.stream_) {
        std::array<char, 112> line{};
        std::snprintf(line.data(), line.size(), "book fonts: faces %u flash_bytes %u open_us %u",
                      static_cast<unsigned>(fonts.FaceCount()), static_cast<unsigned>(fonts.FlashBytes()),
                      static_cast<unsigned>(Now() - openStart_));
        owner.stream_->SendText(line.data());
      }
    }

   private:
    reader::WorkspacePtr<Loader> loading_;
    std::uint64_t openStart_ = 0;
  };
  std::unique_ptr<BookMemory> embedded_;
  font_tool::BookFonts* request_ = nullptr;
#ifdef BN_COMPACT_BOOK_FONTS
  reader::ScreenSwitcher* shapingSwitcher_ = nullptr;
#endif
#endif

  bool PrepareWorker() noexcept {
#ifdef CONFIG_SPIRAM
    return true;
#else
    return workspace_ != nullptr && workspace_->Available() != 0 && book_->Pictures().ReleaseDecoderMemory();
#endif
  }

  void RunWorker(reader::WorkspaceRegion* region, Counts& counts, const RunJob* run,
                 [[maybe_unused]] const Measurement* measure = nullptr) noexcept {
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
      ++counts.failed;
      return;
    }
    const auto stack = reader::ArrayIn<StackType_t, 16>(taskRegion, kStack);
    const auto task = reader::MakeIn<StaticTask_t>(taskRegion);
    const auto work = reader::MakeIn<font_tool::RuntimeFace::Work>(region);
    if (!work || region->Available() < 64 * 1024 + 8) {
      ++counts.failed;
      return;
    }
    const std::size_t bytes = region->Available() - 8;
    const auto memory = reader::ArrayIn<std::uint8_t, 8>(region, bytes);
    if (!stack || !task || !memory) {
      ++counts.failed;
      return;
    }
    StaticSemaphore_t buffer{};
    const auto done = xSemaphoreCreateBinaryStatic(&buffer);
    Misses job{flash_, store_, counts, {memory.get(), bytes}, done, work.get(), run};
#ifdef BN_BOOK_SHAPING
    job.shaping = request_;
#endif
    const auto start = esp_timer_get_time();
#ifdef BN_GLYPH_TRIAL
    job.measure = measure;
#endif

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
    if (run && run->update && run->cache && run->cache->CanProbe()) {
      execute(Misses::Probe, Misses::kProbeStack);
      if (counts.result == Preparation::kNeedFont && !run->cache->NeedsLoad()) {
        execute(Misses::Task, kStack);
      }
    } else {
      execute(Misses::Task, kStack);
    }
    vSemaphoreDelete(done);
    counts.drawUs += static_cast<unsigned>(esp_timer_get_time() - start);
  }
#ifdef BN_GLYPH_TRIAL
  draw::FacePlan plan_;
#endif

  Flash flash_;
  draw::GlyphStore store_;
  reader::BookViewer* book_ = nullptr;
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
#ifdef CONFIG_SPIRAM
  // These readers have no shared decoder workspace. Reserve scratch
  // before choosing the cache profile, keeping the task stack internal.
  struct Scratch {
    static constexpr std::size_t kBytes = 80 * 1024;
    std::array<std::uint8_t, kBytes> memory{};
    // The stack lives in internal RAM. Keep scratch and 64 KiB for
    // FreeType even with the larger measurement cache.
    static_assert(kBytes >= font_tool::MetricCache::kWideBytes + sizeof(font_tool::RuntimeFace::Work) + 65536 + 64);
    reader::WorkspaceRegion region{std::as_writable_bytes(std::span(memory)).first(kBytes - MetricBytes())};
  };
  std::unique_ptr<Scratch> scratch_;
#endif
  reader::WorkspaceRegion* workspace_ = nullptr;
  core::TraceStream* stream_ = nullptr;
};

ReaderFonts& Current() noexcept {
  static ReaderFonts fonts;
  return fonts;
}

}  // namespace

core::ByteMap* OpenReaderFonts() noexcept { return Current().OpenReader(); }
void ConfigureReaderFonts(reader::ScreenSwitcher& switcher, std::size_t heapPsramBytes) noexcept {
  Current().Configure(switcher, heapPsramBytes);
}

void StartReaderFonts(reader::ScreenSwitcher& switcher, core::TraceStream& stream) noexcept {
  Current().Start(switcher, stream);
}
#ifdef BN_GLYPH_TRIAL
bool CheckBuiltinFonts() noexcept { return Current().CheckFaces(); }
#endif

}  // namespace bn::firmware

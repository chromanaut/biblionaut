// The multilingual shaping check (docs/fonts.md), a separate firmware. Only a
// build with BN_SHAPING_PANEL starts the board and the panel. A build with
// BN_SHAPING_STRESS reads the script fonts in the font partition. No build
// mounts the card or writes to the partition.
#include <esp_rom_sys.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <multi_heap.h>

#include <algorithm>
#include <array>
#include <cstdint>

#ifdef BN_SHAPING_STRESS
#include <esp_heap_caps.h>

#include <memory>
#include <new>

#include "core/checksum.h"
#include "fonts/book_fonts.h"
#include "hw/platform.h"
#endif
#ifdef BN_SHAPING_PANEL
#include "core/display.h"
#include "hw/platform.h"
#endif
#include "font/shaping_trial.h"
#include "fonts/embedded_face.h"

namespace {
namespace font = bn::font_tool;
// NOLINTBEGIN(portability-no-assembler): labels on the embedded data.
extern const std::uint8_t kArabic[] asm("arabic_bin");
extern const std::uint32_t kArabicBytes asm("arabic_bin_length");
extern const std::uint8_t kIndic[] asm("indic_bin");
extern const std::uint32_t kIndicBytes asm("indic_bin_length");
extern const std::uint8_t kHebrew[] asm("hebrew_bin");
extern const std::uint32_t kHebrewBytes asm("hebrew_bin_length");
extern const std::uint8_t kSheet[] asm("sheet_bin");
extern const std::uint32_t kSheetBytes asm("sheet_bin_length");
// NOLINTEND(portability-no-assembler)

constexpr std::size_t kStack = 28 * 1024;
static_assert(sizeof(StackType_t) == 1);
struct Workspace {
  alignas(16) std::array<StackType_t, kStack> stack{};
  StaticTask_t task{};
  std::array<bn::fonts::PositionedGlyph, 64> output{};
#ifdef BN_SHAPING_PANEL
  std::array<std::array<std::uint8_t, 256 * 64 / 4>, 4> lines{};
  alignas(16) std::array<std::uint8_t, 48 * 1024> region{};
#else
  alignas(16) std::array<std::uint8_t, 64 * 1024> region{};
#endif
};
static_assert(sizeof(Workspace) + bn::fonts::kShapingTables <= 110612);

void* Resize(void* heap, void* p, std::size_t n) {
  auto handle = static_cast<multi_heap_handle_t>(heap);
  if (n != 0) {
    return multi_heap_realloc(handle, p, n);
  }
  if (p) {
    multi_heap_free(handle, p);
  }
  return nullptr;
}

bool Run(const font::ShapeSample& sample, Workspace& w, std::span<std::uint8_t> packed = {}) {
  auto heap = multi_heap_register(w.region.data(), w.region.size());
  if (!heap) {
    return false;
  }
  const auto available = multi_heap_free_size(heap);
  const bn::fonts::ShapeMemory memory{heap, Resize};
  const auto start = esp_timer_get_time();
  const auto line =
      bn::fonts::ShapeLine(memory, sample.file, 30, sample.text, sample.begin, sample.text.size(), w.output);
  const auto shaped = esp_timer_get_time();
  const auto peak = available - multi_heap_minimum_free_size(heap);
  const bool match = font::Matches(sample, line, w.output);
  const auto kept = available - multi_heap_free_size(heap);
  if (kept != 0 || !multi_heap_check(heap, true)) {
    esp_rom_printf("shape: %s retained=%u\n", sample.name, static_cast<unsigned>(kept));
    return false;
  }
  heap = multi_heap_register(w.region.data(), w.region.size());
  if (!heap) {
    return false;
  }
  std::uint32_t crc = 0;
  const auto paint = esp_timer_get_time();
  const bool drawn =
      match && font::RasterLine({heap, Resize}, sample.file, std::span(w.output).first(line.count), crc, packed);
  const auto done = esp_timer_get_time();
  const bool ok =
      drawn && crc == sample.expectedPixels && multi_heap_free_size(heap) == available && multi_heap_check(heap, true);
  esp_rom_printf("shape: %s status=%u count=%u match=%u shape_us=%u peak=%u paint_us=%u peak=%u crc=%08x ok=%u\n",
                 sample.name, static_cast<unsigned>(line.status), static_cast<unsigned>(line.count),
                 static_cast<unsigned>(match), static_cast<unsigned>(shaped - start), static_cast<unsigned>(peak),
                 static_cast<unsigned>(done - paint),
                 static_cast<unsigned>(available - multi_heap_minimum_free_size(heap)), static_cast<unsigned>(crc),
                 static_cast<unsigned>(ok));
  return ok;
}

#ifdef BN_SHAPING_PANEL
// The page that the panel shows. People hold the X4 and the T5 turned
// clockwise, so Strip() rotates the page, one narrow strip at a time. Strip()
// uses the workspace's region as its buffer, because shaping has finished.
class SamplePage final : public bn::core::PanelPicture {
 public:
  SamplePage(Workspace& w, bn::core::DisplaySize size) : w_(w), size_(size) {}
  std::uint32_t Levels() const noexcept override { return 4; }
  std::size_t StripCount() const noexcept override { return (size_.height + kRows - 1) / kRows; }
  bn::core::PanelRect StripRect(std::size_t i) const noexcept override {
    const auto first = i * kRows;
    return {.firstRow = static_cast<std::uint16_t>(first),
            .rows = static_cast<std::uint16_t>(std::min(kRows, size_.height - first)),
            .columns = size_.width};
  }
  std::span<const std::uint8_t> Strip(std::size_t i) noexcept override {
    const auto rect = StripRect(i);
    auto out = std::span(w_.region).first(std::size_t{rect.rows} * size_.width / 4);
    std::size_t at = 0;
    for (unsigned r = 0; r < rect.rows; ++r) {
      const unsigned x = size_.height - 1U - rect.firstRow - r;
      for (unsigned y = 0; y < size_.width; y += 4) {
        unsigned group = 0;
        for (unsigned j = 0; j < 4; ++j) group = (group << 2) | Pixel(x, y + j);
        out[at++] = static_cast<std::uint8_t>(group);
      }
    }
    return out;
  }

 private:
  unsigned Pixel(unsigned x, unsigned y) const noexcept {
    const unsigned height = size_.width / 4U;
    const unsigned row = y / height;
    const unsigned local = y % height;
    if (row && local == 0 && x > 32 && x + 32 < size_.height) return 2;
    // Center the 30 px line and a copy at twice the size.
    const unsigned top = (height - 192U) / 2;
    if (local < top || local >= top + 192U) return 3;
    const bool zoom = local >= top + 64;
    const unsigned scale = zoom ? 2 : 1;
    const unsigned sy = (local - top - (zoom ? 64 : 0)) / scale;
    const unsigned origin = (size_.height - widths_[row] * scale) / 2;
    if (x + 8 * scale < origin) return 3;
    const unsigned sx = (x + 8 * scale - origin) / scale;
    if (sx >= 256) return 3;
    return (w_.lines[row][sy * 64 + sx / 4] >> (6 - 2 * (sx % 4))) & 3U;
  }

 public:
  void Width(std::size_t row, unsigned pixels) { widths_[row] = pixels; }

 private:
  static constexpr std::size_t kRows = 16;
  Workspace& w_;
  bn::core::DisplaySize size_;
  std::array<unsigned, 4> widths_{};
};

void FinishRefresh(bn::core::Display& display) {
  // A failed controller can stay busy until its next start.
  while (display.Busy() && !display.Failed()) {
    display.Tick(bn::hw::SystemClock().NowUs() + 8000);
    vTaskDelay(1);
  }
}

bool Present(Workspace& w, std::span<const font::ShapeSample, 4> samples) {
  const std::string_view board = bn::hw::PortName();
  if (board != "x4" && board != "t5") return false;
  bn::hw::BringUpBoard();
  auto& display = bn::hw::SystemDisplay();
  const auto size = display.Size();
  if (display.ReadingTurn() != bn::core::PanelTurn::kClockwise ||
      !((size.width == 800 && size.height == 480) || (size.width == 960 && size.height == 540)))
    return false;
  SamplePage page(w, size);
  for (std::size_t i = 0; i < samples.size(); ++i) {
    int advance = 0;
    for (const auto& g : samples[i].expected) advance += g.advance;
    if (advance <= 0 || advance > 224 * 64) return false;
    page.Width(i, static_cast<unsigned>((advance + 32) / 64));
  }
  esp_rom_printf("shape: panel %s start\n", bn::hw::PortName());
  if (!display.Start()) return false;
  const bool accepted = display.Show(page, bn::core::RefreshMode::kFull, 0);
  FinishRefresh(display);
  const bool shown = accepted && !display.Failed() && !display.LastShow().givenUp;
  bool slept = display.Sleep();
  if (!slept && display.Busy() && !display.Failed()) {
    FinishRefresh(display);
    slept = display.Sleep();
  }
  esp_rom_printf("shape: panel shown=%u sleep=%u\n", static_cast<unsigned>(shown), static_cast<unsigned>(slept));
  return shown && slept;
}
#endif

#ifdef BN_SHAPING_STRESS
// Gives BookFonts only the installed script fonts. Replace() always fails, so
// the run cannot change the partition. The run never starts the card.
class Probe final : public bn::fonts::BookFonts::Worker, public bn::fonts::FontSources::Flash {
 public:
  explicit Probe(Workspace& workspace) : workspace_(workspace) {}
  bool Replace(std::size_t, std::span<const std::uint8_t>, bool) noexcept override {
    ok = false;
    return false;
  }
  bn::fonts::BookFonts::Loader* BorrowLoader() noexcept override { return nullptr; }
  void ReleaseLoader() noexcept override {}
  void Execute(bn::fonts::BookFonts& job) noexcept override {
    auto heap = multi_heap_register(workspace_.region.data(), workspace_.region.size());
    if (!heap) {
      ok = false;
      return;
    }
    ++jobs;
    const auto before = multi_heap_free_size(heap);
    job.Perform({heap, Resize});
    peak = std::max(peak, before - multi_heap_minimum_free_size(heap));
    ok &= multi_heap_free_size(heap) == before && multi_heap_check(heap, true);
  }
  std::size_t peak = 0;
  void OfferGlyphSpace(std::size_t placements) noexcept override { reserved = placements; }
  std::size_t reserved = 0;
  unsigned jobs = 0;
  bool ok = true;

 private:
  Workspace& workspace_;
};

std::uint32_t Ink(const bn::layout::ShapedWord& word) {
  std::uint32_t crc = 0;
  for (const auto& item : word.ink) {
    crc = bn::core::Crc32(item.glyph.picture, crc);
  }
  return crc;
}

bool Stress(Workspace& workspace) {
  constexpr std::array<std::string_view, 15> kWords{"פרק",     "السَّلَامُ", "किताब", "বাংলা", "ਪੰਜਾਬੀ",
                                                    "ગુજરાતી",  "தமிழ்",   "తెలుగు", "ಕನ್ನಡ",  "മലയാളം",
                                                    "ภาษาไทย", "ລາວ",    "ខ្មែរ",  "Հայ",   "ქართული"};
  static_assert(kWords.size() == bn::fonts::kScripts.size());
  constexpr std::array<std::uint16_t, 5> kSizes{18, 22, 30, 38, 47};
  constexpr unsigned kCycles = 16;
  static std::array<std::uint8_t, 12 * 1024> pictures{};
  Probe worker(workspace);
  auto fonts = std::unique_ptr<bn::fonts::BookFonts>(
      new (std::nothrow) bn::fonts::BookFonts(worker, bn::hw::SystemStorage(), {}, pictures));
  if (!fonts || !fonts->UseFlash(bn::hw::SystemFonts(), worker) || !fonts->Available()) {
    esp_rom_printf("stress: cannot open script slots\n");
    return false;
  }
  const auto mixed = fonts->Shape("פרק123.", 0, {}, 30, true);
  if (!mixed.ready || mixed.ink.size() != 7 || mixed.ink.front().cluster != 9 || mixed.ink[1].cluster != 6 ||
      mixed.ink.back().cluster != 0 || mixed.ink.back().advance != mixed.pixels || Ink(mixed) == 0) {
    esp_rom_printf("stress: mixed word failed width=%u glyphs=%u\n", unsigned{mixed.pixels},
                   static_cast<unsigned>(mixed.ink.size()));
    return false;
  }
  fonts->ClearPage();
  constexpr std::string_view kLong = "(السَّلَامُالسَّلَامُالسَّلَامُالسَّلَامُ)123";
  const auto longWord = fonts->Shape(kLong, 0, {}, 47, true);
  if (longWord.ink.empty() || longWord.ink.back().advance != longWord.pixels || Ink(longWord) == 0) {
    esp_rom_printf("stress: long word failed width=%u peak=%u\n", unsigned{longWord.pixels},
                   static_cast<unsigned>(worker.peak));
    return false;
  }
  struct Reference {
    std::uint32_t crc = 0;
    std::uint16_t width = 0;
  };
  std::array<Reference, kSizes.size() * kWords.size()> references{};
  std::size_t free = 0, largest = 0;
  for (unsigned cycle = 0; cycle < kCycles; ++cycle) {
    unsigned measure = 0, paint = 0, reuse = 0, cache = 0;
    for (std::size_t i = 0; i < references.size(); ++i) {
      const auto n = (i + cycle) % references.size();
      auto& expected = references[n];
      const auto text = kWords[n % kWords.size()];
      const auto pixels = kSizes[n / kWords.size()];
      const bn::draw::FaceId face{{pixels == 22 ? bn::draw::FaceRole::kUi : bn::draw::FaceRole::kSerif}};
      fonts->ClearPage();
      const auto start = esp_timer_get_time();
      const auto width = fonts->Shape(text, 0, face, pixels, false);
      const auto measured = esp_timer_get_time();
      const auto jobs = worker.jobs;
      const auto hit = fonts->Shape(text, 0, face, pixels, false);
      const auto cached = esp_timer_get_time();
      const bool reused = worker.jobs == jobs && hit.ready && hit.pixels == width.pixels;
      const auto word = fonts->Shape(text, 0, face, pixels, true);
      const auto drawn = esp_timer_get_time();
      const auto count = fonts->PageGlyphs();
      const auto crc = Ink(word);
      if (cycle == 0) {
        expected = {crc, width.pixels};
      }
      const auto again = esp_timer_get_time();
      const auto warm = fonts->Shape(text, 0, face, pixels, true);
      const auto done = esp_timer_get_time();
      if (!worker.ok || !width.ready || !reused || !word.ready || !warm.ready || count == 0 ||
          worker.reserved != warm.ink.size() || count != fonts->PageGlyphs() || crc == 0 || crc != expected.crc ||
          Ink(warm) != crc || expected.width != width.pixels || width.pixels != word.pixels ||
          warm.pixels != width.pixels) {
        esp_rom_printf("stress: FAIL cycle=%u sample=%u size=%u width=%u glyphs=%u peak=%u\n", cycle,
                       static_cast<unsigned>(n % kWords.size()), unsigned{pixels}, unsigned{width.pixels},
                       static_cast<unsigned>(count), static_cast<unsigned>(worker.peak));
        return false;
      }
      measure += static_cast<unsigned>(measured - start);
      cache += static_cast<unsigned>(cached - measured);
      paint += static_cast<unsigned>(drawn - cached);
      reuse += static_cast<unsigned>(done - again);
      vTaskDelay(1);
    }
    fonts->ClearPage();
    const auto now = heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    const auto block = heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (cycle == 0) {
      free = now;
      largest = block;
    }
    esp_rom_printf(
        "stress: cycle=%u words=%u measure_us=%u hit_us=%u paint_us=%u repeat_us=%u peak=%u free=%u largest=%u "
        "jobs=%u\n",
        cycle, static_cast<unsigned>(references.size()), measure, cache, paint, reuse,
        static_cast<unsigned>(worker.peak), static_cast<unsigned>(now), static_cast<unsigned>(block), worker.jobs);
    if (now < free || block < largest || uxTaskGetStackHighWaterMark(nullptr) < 4096) {
      return false;
    }
  }
  // Offer enough memory for the period but not for the whole word. The failed
  // attempt must leave no handles and no allocated bytes.
  bn::draw::PageInk loan;
  fonts->UsePageInk(loan);
  loan.Offer(std::span(pictures).last(160));
  const auto shortPage = fonts->Shape("פרק.", 0, {}, 30, true);
  if (!shortPage.ready || !shortPage.ink.empty() || fonts->Unpainted() != 1 || fonts->PageGlyphs() != 0 ||
      loan.Used() != 0) {
    esp_rom_printf("stress: failed to release partial word\n");
    return false;
  }
  loan.Offer(pictures);
  const auto retry = fonts->Shape("פרק.", 0, {}, 30, true);
  const bool recovered = retry.pixels == shortPage.pixels && retry.ink.size() == 4 && Ink(retry) != 0;
  esp_rom_printf("stress: recovered=%u bytes=%u\n", static_cast<unsigned>(recovered),
                 static_cast<unsigned>(loan.Used()));
  return recovered && worker.ok && uxTaskGetStackHighWaterMark(nullptr) >= 4096;
}
#endif

void Task(void* context) {
  auto& w = *static_cast<Workspace*>(context);
  vTaskDelay(pdMS_TO_TICKS(4000));
  bn::core::MemoryByteSource css({kSheet, kSheetBytes});
  std::array<char, 512> path{};
  bool ok = bn::fonts::EmbeddedPath(css, "OEBPS/default.css", {"DejaVu Sans"}, path) == "OEBPS/Fonts/DejaVuSans.ttf";
  esp_rom_printf("shape: css=%u workspace=%u\n", static_cast<unsigned>(ok),
                 static_cast<unsigned>(sizeof(w) + bn::fonts::kShapingTables));
  const auto samples = font::Samples({kArabic, kArabicBytes}, {kIndic, kIndicBytes}, {kHebrew, kHebrewBytes});
#ifdef BN_SHAPING_PANEL
  for (std::size_t i = 0; i < samples.size(); ++i) {
    ok &= Run(samples[i], w, w.lines[i]);
  }
  if (ok) ok = Present(w, samples);
#else
  for (unsigned i = 0; i < 3; ++i) {
    for (const auto& sample : samples) {
      ok &= Run(sample, w);
      vTaskDelay(pdMS_TO_TICKS(30));
    }
  }
#endif
#ifdef BN_SHAPING_STRESS
  if (ok) {
    ok = Stress(w);
  }
#endif
  esp_rom_printf("shape: %s stack_used=%u\n", ok ? "PASS" : "FAIL",
                 static_cast<unsigned>(kStack - uxTaskGetStackHighWaterMark(nullptr)));
  vTaskDelete(nullptr);
}
}  // namespace

extern "C" void app_main() {
  static Workspace w;
  if (!xTaskCreateStatic(Task, "shaping", kStack, &w, 2, w.stack.data(), &w.task)) {
    esp_rom_printf("shape: FAIL task\n");
  }
}

#include "render_check.h"

#include <driver/gptimer.h>
#include <esp_attr.h>
#include <esp_err.h>
#include <esp_heap_caps.h>
#include <esp_partition.h>
#include <esp_rom_sys.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <riscv/csr.h>
#include <soc/extmem_reg.h>
#include <soc/soc.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <span>

#include "font/glyph_trials.h"
#include "font/render_check.h"
#include "font/resident_face.h"

// Only compiled into a build with BN_RENDER_CHECK.

namespace bn::firmware {

namespace {

constexpr const char* kLabel = "fonts";
// The size of a flash page that the processor maps, and the two sizes that the
// flash chip erases.
constexpr std::size_t kPage = 65536;
constexpr std::size_t kSector = 4096;
constexpr std::size_t kBlock = 65536;
// The bytes at the end of the partition that the `writes` run overwrites.
constexpr std::size_t kScratch = 1048576;
// The stack of the check's task. FreeType's rasterizer and hinter keep their
// working memory on the stack, and need far more than the main task has.
constexpr std::size_t kStack = 40960;
// The sizes in pixels and the runs, from BN_RENDER_CHECK_SIZES and
// BN_RENDER_CHECK_RUNS (docs/render-check.md).
constexpr auto kSizes = std::to_array<std::uint16_t>({BN_RENDER_CHECK_SIZES});
constexpr bool kRunCheck = BN_RENDER_CHECK_RUN_CHECK != 0;      // The render check (font/render_check.h).
constexpr bool kRunSets = BN_RENDER_CHECK_RUN_SETS != 0;        // The glyph trials (font/glyph_trials.h).
constexpr bool kRunAll = BN_RENDER_CHECK_RUN_ALL != 0;          // Every glyph.
constexpr bool kRunList = BN_RENDER_CHECK_RUN_LIST != 0;        // With kRunAll, each glyph's metrics.
constexpr bool kRunSpread = BN_RENDER_CHECK_RUN_SPREAD != 0;    // Glyphs from across the font.
constexpr bool kRunProfile = BN_RENDER_CHECK_RUN_PROFILE != 0;  // Samples of the processor.
constexpr bool kRunRegion = BN_RENDER_CHECK_RUN_REGION != 0;    // One block for FreeType (font/resident_face.h).
constexpr bool kRunWrites = BN_RENDER_CHECK_RUN_WRITES != 0;    // Flash erases and writes.
// The size of FreeType's block in the `region` run.
constexpr std::size_t kRegionBytes = BN_RENDER_CHECK_REGION;
constexpr int kPasses = 3;
constexpr std::size_t kMostFonts = 8;

std::uint64_t NowUs() noexcept { return static_cast<std::uint64_t>(esp_timer_get_time()); }

// Lets the idle task run, which the watchdog monitors, and lets the console
// send its buffer.
void Rest() noexcept { vTaskDelay(1); }

void Say(const char* text) noexcept {
  esp_rom_printf("render check: %s\n", text);
  Rest();
}

class Line {
 public:
  template <typename... Args>
  explicit Line(const char* format, Args... args) noexcept {
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-vararg): formatting into our own buffer.
    std::snprintf(text_, sizeof(text_), format, args...);
    Say(text_);
  }

 private:
  char text_[224] = {};
};

unsigned U(std::uint64_t value) noexcept { return static_cast<unsigned>(value); }

void SayHeap(const char* when) noexcept {
  Line("heap %s: %u bytes free, the largest free block %u, the least ever free %u.", when,
       U(heap_caps_get_free_size(MALLOC_CAP_DEFAULT)), U(heap_caps_get_largest_free_block(MALLOC_CAP_DEFAULT)),
       U(heap_caps_get_minimum_free_size(MALLOC_CAP_DEFAULT)));
}

// --- The profile -------------------------------------------------------------

// A timer interrupts the processor every kSamplePeriodUs and records the
// address of the interrupted instruction. The check logs each address with its
// count. To find the total for each function, look up the addresses in the
// firmware's symbols.
//
// The time to fetch code or data from flash counts toward the instruction that
// needs it, because the processor waits inside that instruction.
constexpr std::size_t kMostSamples = 16384;
// A prime number, so that the samples do not fall into step with the firmware's
// periodic work.
constexpr std::uint64_t kSamplePeriodUs = 97;

struct Profile {
  gptimer_handle_t timer = nullptr;
  std::uint32_t* samples = nullptr;
  std::atomic<std::uint32_t> count{0};
  std::atomic<std::uint32_t> missed{0};
};
Profile profile;

// Runs in the timer's interrupt. `mepc` holds the interrupted address.
bool IRAM_ATTR OnSample(gptimer_handle_t /*timer*/, const gptimer_alarm_event_data_t* /*event*/, void* /*user*/) {
  const std::uint32_t at = profile.count.load(std::memory_order_relaxed);
  if (at < kMostSamples) {
    profile.samples[at] = static_cast<std::uint32_t>(RV_READ_CSR(mepc));
    profile.count.store(at + 1, std::memory_order_relaxed);
  } else {
    profile.missed.store(profile.missed.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed);
  }
  return false;
}

bool StartProfiler() noexcept {
  gptimer_config_t config{};
  config.clk_src = GPTIMER_CLK_SRC_DEFAULT;
  config.direction = GPTIMER_COUNT_UP;
  config.resolution_hz = 1000000;
  gptimer_event_callbacks_t callbacks{};
  callbacks.on_alarm = OnSample;
  gptimer_alarm_config_t alarm{};
  alarm.alarm_count = kSamplePeriodUs;
  alarm.reload_count = 0;
  alarm.flags.auto_reload_on_alarm = 1;
  return gptimer_new_timer(&config, &profile.timer) == ESP_OK &&
         gptimer_register_event_callbacks(profile.timer, &callbacks, nullptr) == ESP_OK &&
         gptimer_set_alarm_action(profile.timer, &alarm) == ESP_OK && gptimer_enable(profile.timer) == ESP_OK;
}

// Starts a profile, or stops it and logs each sampled address in order with its
// count, ten per line.
void ProfileHook(const char* name, bool start) noexcept {
  if (profile.timer == nullptr) {
    return;
  }
  if (start) {
    // Hold this memory only during a profile, because the trials need the heap.
    profile.samples =
        static_cast<std::uint32_t*>(heap_caps_malloc(kMostSamples * sizeof(std::uint32_t), MALLOC_CAP_DEFAULT));
    if (profile.samples == nullptr) {
      Line("profile of %s: no memory for its samples.", name);
      return;
    }
    profile.count.store(0, std::memory_order_relaxed);
    profile.missed.store(0, std::memory_order_relaxed);
    gptimer_set_raw_count(profile.timer, 0);
    gptimer_start(profile.timer);
    return;
  }
  if (profile.samples == nullptr) {
    return;
  }
  gptimer_stop(profile.timer);
  const std::uint32_t count = profile.count.load(std::memory_order_relaxed);
  std::sort(profile.samples, profile.samples + count);
  Line("profile of %s: %u samples, one every %u us, and %u more than there was room for.", name, U(count),
       U(kSamplePeriodUs), U(profile.missed.load(std::memory_order_relaxed)));
  char text[200] = {};
  std::size_t length = 0;
  unsigned onLine = 0;
  for (std::uint32_t i = 0; i < count;) {
    std::uint32_t same = 1;
    while (i + same < count && profile.samples[i + same] == profile.samples[i]) {
      ++same;
    }
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-vararg): formatting into our own buffer.
    length +=
        static_cast<std::size_t>(std::snprintf(text + length, sizeof(text) - length, " %08x:%u",
                                               static_cast<unsigned>(profile.samples[i]), static_cast<unsigned>(same)));
    i += same;
    if (++onLine == 10 || i >= count) {
      Line("profile of %s:%s", name, text);
      length = 0;
      onLine = 0;
      text[0] = '\0';
    }
  }
  Line("profile of %s: end.", name);
  heap_caps_free(profile.samples);
  profile.samples = nullptr;
}

// Returns the cache misses for code and data since the chip started. The
// counters wrap.
font_tool::RenderCheckHost::CacheCounts CacheHook() noexcept {
  return {.codeMisses = REG_READ(EXTMEM_IBUS_ACS_MISS_CNT_REG),
          .dataMisses = REG_READ(EXTMEM_DBUS_ACS_FLASH_MISS_CNT_REG)};
}

// --- The fonts -------------------------------------------------------------

std::uint32_t Number(const std::uint8_t* bytes) noexcept {
  return std::uint32_t{bytes[0]} | (std::uint32_t{bytes[1]} << 8U) | (std::uint32_t{bytes[2]} << 16U) |
         (std::uint32_t{bytes[3]} << 24U);
}

struct FontEntry {
  std::uint32_t offset = 0;
  std::uint32_t length = 0;
  std::array<char, 24> name{};
};

// Reads the list of fonts that render_check_fonts.py wrote at the start of the
// partition. Returns their number, or 0 if there is no list.
std::size_t ReadFonts(const esp_partition_t& partition, std::array<FontEntry, kMostFonts>& fonts) noexcept {
  std::array<std::uint8_t, 16 + (32 * kMostFonts)> header{};
  if (esp_partition_read(&partition, 0, header.data(), header.size()) != ESP_OK ||
      std::memcmp(header.data(), "BNRENDER", 8) != 0 || Number(&header[8]) != 1) {
    return 0;
  }
  const std::size_t count = Number(&header[12]) > kMostFonts ? kMostFonts : Number(&header[12]);
  for (std::size_t i = 0; i < count; ++i) {
    const std::uint8_t* entry = &header[16 + (32 * i)];
    fonts[i].offset = Number(entry);
    fonts[i].length = Number(entry + 4);
    std::memcpy(fonts[i].name.data(), entry + 8, fonts[i].name.size());
    fonts[i].name.back() = '\0';
  }
  return count;
}

// Keeps a face of `font` open at each size, with all of FreeType's memory in
// one block of kRegionBytes, and logs its memory and its times. It draws the
// ASCII characters, and then also the Latin characters beyond them. Compare the
// checksum lines with `bn-font render-check --resident`.
bool CheckRegion(const font_tool::RenderCheckFont& font) noexcept {
  auto* block = static_cast<std::uint8_t*>(heap_caps_malloc(kRegionBytes, MALLOC_CAP_DEFAULT));
  if (block == nullptr) {
    Line("%s, resident: FAILED. The heap has no block of %u bytes.", font.name, U(kRegionBytes));
    return false;
  }
  bool ok = true;
  constexpr std::size_t kBatch = 12;
  constexpr int kRounds = 2;
  for (const std::uint16_t size : kSizes) {
    for (const bool latin : {false, true}) {
      const char* set = latin ? "Latin" : "ASCII";
      font_tool::ResidentFace face;
      const std::uint64_t start = NowUs();
      if (!face.Open(font, size, latin, {block, kRegionBytes})) {
        Line("%s at %u px, resident, %s: FAILED. FreeType could not open the font and draw its set in %u bytes.",
             font.name, unsigned{size}, set, U(kRegionBytes));
        ok = false;
        continue;
      }
      const std::uint64_t opened = NowUs() - start;
      Line("%s at %u px, resident, %s: a set of %u glyphs, checksum %08x.", font.name, unsigned{size}, set,
           U(face.Glyphs()), static_cast<unsigned>(face.Checksum()));
      std::size_t batches = 0;
      std::size_t drawn = 0;
      std::size_t failed = 0;
      const std::uint64_t before = NowUs();
      for (std::size_t glyph = 0; glyph < face.Glyphs() * kRounds; glyph += kBatch) {
        const font_tool::ResidentFace::Batch batch = face.DrawNext(kBatch);
        batches += 1;
        drawn += batch.drawn;
        failed += batch.failed;
        if (batches % 8 == 0) {
          Rest();
        }
      }
      const std::uint64_t later = NowUs() - before;
      std::array<char, 176> memory{};
      font_tool::Describe(face.Memory(), memory);
      Line("%s at %u px, resident, %s: %u batches, %u glyphs drawn, %u failed.", font.name, unsigned{size}, set,
           U(batches), U(drawn), U(failed));
      Line("%.23s at %u px, resident, %s: %.160s.", font.name, unsigned{size}, set, memory.data());
      Line(
          "%s at %u px, resident, %s: opening the face and drawing its set took %u us, and a glyph later %u us; the "
          "check's task has used %u bytes of stack.",
          font.name, unsigned{size}, set, U(opened), U(later / (drawn == 0 ? 1 : drawn)),
          U(kStack - uxTaskGetStackHighWaterMark(nullptr)));
      ok = ok && failed == 0;
    }
  }
  heap_caps_free(block);
  return ok;
}

void CheckFonts(const esp_partition_t& partition) noexcept {
  std::array<FontEntry, kMostFonts> fonts{};
  const std::size_t count = ReadFonts(partition, fonts);
  if (count == 0) {
    Say("FAILED. The fonts partition does not start with the check's fonts (render_check_fonts.py).");
    return;
  }
  const font_tool::RenderCheckHost host{
      .nowUs = NowUs, .say = Say, .rest = Rest, .profile = ProfileHook, .cache = CacheHook};
  for (std::size_t i = 0; i < count; ++i) {
    const FontEntry& font = fonts[i];
    if (font.offset % kPage != 0 || font.length == 0 || font.offset > partition.size ||
        font.length > partition.size - font.offset) {
      Line("%s: FAILED. Its place in the partition is not valid.", font.name.data());
      continue;
    }
    const void* mapped = nullptr;
    esp_partition_mmap_handle_t handle = 0;
    const std::uint64_t before = NowUs();
    const esp_err_t status =
        esp_partition_mmap(&partition, font.offset, font.length, ESP_PARTITION_MMAP_DATA, &mapped, &handle);
    if (status != ESP_OK) {
      Line("%s: FAILED. Mapping its %u bytes: %s.", font.name.data(), U(font.length), esp_err_to_name(status));
      continue;
    }
    Line("%s: mapped %u pages in %u us.", font.name.data(), U((font.length + kPage - 1) / kPage), U(NowUs() - before));
    const font_tool::RenderCheckFont file{.name = font.name.data(),
                                          .bytes = {static_cast<const std::uint8_t*>(mapped), font.length}};
    bool drawn = true;
    if (kRunCheck) {
      drawn = font_tool::RunRenderCheck(host, file, kSizes, kPasses);
    }
    if (kRunSets || kRunAll || kRunProfile) {
      drawn = font_tool::RunGlyphTrials(
                  host, file, kSizes, kPasses,
                  {.sets = kRunSets, .allGlyphs = kRunAll, .profile = kRunProfile, .list = kRunAll && kRunList}) &&
              drawn;
    }
    if (kRunRegion) {
      drawn = CheckRegion(file) && drawn;
    }
    SayHeap(font.name.data());
    esp_partition_munmap(handle);
    if (!drawn) {
      Line("%s: FAILED. FreeType could not draw every character.", font.name.data());
    }
    Line("%s: the least of the heap ever free is now %u bytes; the check's task has used %u bytes of stack.",
         font.name.data(), U(heap_caps_get_minimum_free_size(MALLOC_CAP_DEFAULT)),
         U(kStack - uxTaskGetStackHighWaterMark(nullptr)));
  }
  // Run `spread` last, because it can stop the firmware. The hinter keeps
  // tables for each script and feature that it meets, and glyphs from across a
  // font can fill the heap with them.
  for (std::size_t i = 0; i < count && kRunSpread; ++i) {
    const FontEntry& font = fonts[i];
    const void* mapped = nullptr;
    esp_partition_mmap_handle_t handle = 0;
    if (font.offset % kPage != 0 || font.length == 0 || font.offset > partition.size ||
        font.length > partition.size - font.offset ||
        esp_partition_mmap(&partition, font.offset, font.length, ESP_PARTITION_MMAP_DATA, &mapped, &handle) != ESP_OK) {
      continue;
    }
    static_cast<void>(font_tool::RunGlyphTrials(
        host, {.name = font.name.data(), .bytes = {static_cast<const std::uint8_t*>(mapped), font.length}}, kSizes,
        kPasses, {.spread = true}));
    SayHeap("after the glyphs from across the font");
    esp_partition_munmap(handle);
  }
}

// --- Writing to flash ------------------------------------------------------

// Measures the longest delay of ESP-IDF's timer task, which reads the buttons.
// The task calls OnTick() every millisecond, which records the longest time
// between two calls. The task cannot run from flash while the chip erases or
// writes, so an erase or a write delays the next call.
class Gaps {
 public:
  bool Start() noexcept {
    const esp_timer_create_args_t args{.callback = OnTick,
                                       .arg = this,
                                       .dispatch_method = ESP_TIMER_TASK,
                                       .name = "render check",
                                       .skip_unhandled_events = true};
    return esp_timer_create(&args, &timer_) == ESP_OK && esp_timer_start_periodic(timer_, 1000) == ESP_OK;
  }
  void Stop() noexcept {
    if (timer_ != nullptr) {
      esp_timer_stop(timer_);
      esp_timer_delete(timer_);
      timer_ = nullptr;
    }
  }
  // Starts a new measurement.
  void Begin() noexcept {
    last_.store(static_cast<std::uint32_t>(NowUs()), std::memory_order_relaxed);
    longest_.store(0, std::memory_order_relaxed);
  }
  // Returns the longest delay since Begin(), in microseconds. Subtracts the
  // normal millisecond between two calls.
  std::uint32_t Longest() const noexcept {
    const std::uint32_t longest = longest_.load(std::memory_order_relaxed);
    return longest > 1000 ? longest - 1000 : 0;
  }

 private:
  // Runs in ESP-IDF's timer task. Begin() writes both values from the check's
  // task. If the two race, the start of the measurement moves by at most a
  // millisecond.
  static void OnTick(void* self) noexcept {
    auto* gaps = static_cast<Gaps*>(self);
    const auto now = static_cast<std::uint32_t>(NowUs());
    const std::uint32_t gap = now - gaps->last_.load(std::memory_order_relaxed);
    if (gap > gaps->longest_.load(std::memory_order_relaxed)) {
      gaps->longest_.store(gap, std::memory_order_relaxed);
    }
    gaps->last_.store(now, std::memory_order_relaxed);
  }

  esp_timer_handle_t timer_ = nullptr;
  std::atomic<std::uint32_t> last_{0};
  std::atomic<std::uint32_t> longest_{0};
};

// Returns the byte that the check writes at `offset` of the scratch region.
std::uint8_t ByteAt(std::size_t offset) noexcept {
  return static_cast<std::uint8_t>((offset * 131U) + (offset >> 8U) + 7U);
}

struct Calls {
  std::uint64_t totalUs = 0;
  std::uint64_t longestUs = 0;
  unsigned count = 0;
  bool ok = true;

  void Add(std::uint64_t us, esp_err_t status) noexcept {
    totalUs += us;
    longestUs = us > longestUs ? us : longestUs;
    count += 1;
    ok = ok && status == ESP_OK;
  }
};

// Erases `bytes` bytes of the partition, starting at `from`, in calls of `step`
// bytes.
Calls Erase(const esp_partition_t& partition, std::size_t from, std::size_t bytes, std::size_t step) noexcept {
  Calls calls;
  for (std::size_t at = 0; at < bytes; at += step) {
    const std::uint64_t before = NowUs();
    const esp_err_t status = esp_partition_erase_range(&partition, from + at, step);
    calls.Add(NowUs() - before, status);
    Rest();
  }
  return calls;
}

// Writes the pattern of ByteAt() to `bytes` bytes of the partition, starting at
// `from`, in calls of `step` bytes. `step` is at most a sector.
Calls Write(const esp_partition_t& partition, std::size_t region, std::size_t from, std::size_t bytes,
            std::size_t step) noexcept {
  static std::array<std::uint8_t, kSector> buffer;
  Calls calls;
  for (std::size_t at = 0; at < bytes; at += step) {
    for (std::size_t i = 0; i < step; ++i) {
      buffer[i] = ByteAt(from - region + at + i);
    }
    const std::uint64_t before = NowUs();
    const esp_err_t status = esp_partition_write(&partition, from + at, buffer.data(), step);
    calls.Add(NowUs() - before, status);
    if (calls.count % 16 == 0) {
      Rest();
    }
  }
  return calls;
}

void SayCalls(const char* what, const Calls& calls, std::size_t bytes, std::uint32_t gapUs) noexcept {
  const std::uint64_t totalUs = calls.totalUs == 0 ? 1 : calls.totalUs;
  Line("%s: %u calls in %u ms (%u KB a second), %u us a call, the longest %u us; the timer task waited up to %u us.%s",
       what, calls.count, U(calls.totalUs / 1000), U(std::uint64_t{bytes} * 1000000 / 1024 / totalUs),
       U(calls.totalUs / (calls.count == 0 ? 1 : calls.count)), U(calls.longestUs), U(gapUs),
       calls.ok ? "" : " FAILED.");
}

// Maps `bytes` bytes of the partition, starting at `from`, and reads them.
// Returns how many bytes differ from ByteAt(), or, if `blank`, how many are not
// erased.
std::size_t Wrong(const esp_partition_t& partition, std::size_t region, std::size_t from, std::size_t bytes,
                  bool blank) noexcept {
  const void* mapped = nullptr;
  esp_partition_mmap_handle_t handle = 0;
  if (esp_partition_mmap(&partition, from, bytes, ESP_PARTITION_MMAP_DATA, &mapped, &handle) != ESP_OK) {
    return bytes;
  }
  const auto* read = static_cast<const std::uint8_t*>(mapped);
  std::size_t wrong = 0;
  for (std::size_t i = 0; i < bytes; ++i) {
    wrong += read[i] != (blank ? 0xFF : ByteAt(from - region + i)) ? 1 : 0;
  }
  esp_partition_munmap(handle);
  return wrong;
}

void CheckWrites(const esp_partition_t& partition) noexcept {
  if (partition.size < 2 * kScratch) {
    Say("FAILED. The fonts partition is too small for the check to write to.");
    return;
  }
  const std::size_t region = partition.size - kScratch;
  Gaps gaps;
  if (!gaps.Start()) {
    Say("FAILED. The check could not start its timer.");
    return;
  }

  gaps.Begin();
  Calls calls = Erase(partition, region, kScratch, kBlock);
  SayCalls("erasing 1024 KB as found, 64 KB a call", calls, kScratch, gaps.Longest());

  gaps.Begin();
  calls = Write(partition, region, region, kScratch, kSector);
  SayCalls("writing 1024 KB, 4 KB a call", calls, kScratch, gaps.Longest());
  Line("reading the 1024 KB back through a mapping: %u bytes are not what was written.",
       U(Wrong(partition, region, region, kScratch, false)));

  gaps.Begin();
  calls = Erase(partition, region, kScratch, kBlock);
  SayCalls("erasing 1024 KB that holds data, 64 KB a call", calls, kScratch, gaps.Longest());
  Line("reading the 1024 KB back through a mapping: %u bytes are not erased.",
       U(Wrong(partition, region, region, kScratch, true)));

  gaps.Begin();
  calls = Erase(partition, region, kScratch, kBlock);
  SayCalls("erasing 1024 KB that is already erased, 64 KB a call", calls, kScratch, gaps.Longest());

  // Erase 16 sectors that hold data, and then the same sectors again.
  Write(partition, region, region, 16 * kSector, kSector);
  gaps.Begin();
  calls = Erase(partition, region, 16 * kSector, kSector);
  SayCalls("erasing 16 sectors that hold data, 4 KB a call", calls, 16 * kSector, gaps.Longest());
  gaps.Begin();
  calls = Erase(partition, region, 16 * kSector, kSector);
  SayCalls("erasing 16 sectors that are already erased, 4 KB a call", calls, 16 * kSector, gaps.Longest());

  // The glyph store makes small writes like these (draw/glyph_store.h).
  gaps.Begin();
  calls = Write(partition, region, region, 256 * 128, 128);
  SayCalls("writing 256 records of 128 bytes", calls, 256 * 128, gaps.Longest());
  Line("reading the records back through a mapping: %u bytes are not what was written.",
       U(Wrong(partition, region, region, 256 * 128, false)));

  // Leave the region erased.
  Erase(partition, region, kBlock, kBlock);
  gaps.Stop();
}

// --- The task ----------------------------------------------------------------

void Task(void* waiting) noexcept {
  SayHeap("before the fonts");
  const esp_partition_t* fonts = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_ANY, kLabel);
  if (fonts == nullptr) {
    Say("FAILED. There is no data partition named fonts.");
  } else {
    if (kRunProfile && !StartProfiler()) {
      Say("the profiler could not start, so there will be no profile.");
    }
    CheckFonts(*fonts);
    SayHeap("after the fonts");
    if (kRunWrites) {
      CheckWrites(*fonts);
    }
  }
  Line("the check's task used %u bytes of its %u bytes of stack.", U(kStack - uxTaskGetStackHighWaterMark(nullptr)),
       U(kStack));
  Say("done.");
  xTaskNotifyGive(static_cast<TaskHandle_t>(waiting));
  vTaskDelete(nullptr);
}

}  // namespace

void RunRenderCheck() noexcept {
  esp_rom_printf(
      "Render check build: the check draws glyphs from the fonts in the fonts partition, and writes to "
      "the end of that partition, at start.\n");
  SayHeap("before the check's task, whose stack comes from it");
  if (xTaskCreate(Task, "render check", kStack, xTaskGetCurrentTaskHandle(), tskIDLE_PRIORITY + 1, nullptr) != pdPASS) {
    Say("FAILED. There is no memory for the check's task.");
    return;
  }
  ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
}

}  // namespace bn::firmware

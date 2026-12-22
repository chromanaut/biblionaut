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

// FreeType opens a font file by its path with this function, which the
// device's build of FreeType leaves out along with the rest of ftsystem.c
// (third_party/freetype/device.cmake). The check opens fonts in memory only,
// so nothing calls it; FreeType's code for opening a face still names it.
// NOLINTNEXTLINE(readability-identifier-naming): the name is FreeType's.
extern "C" int FT_Stream_Open(void* /*stream*/, const char* /*path*/) {
  return 1;  // FT_Err_Cannot_Open_Resource
}

namespace bn::firmware {

namespace {

constexpr const char* kLabel = "fonts";
// The processor maps flash in pages of this size, and the flash chip erases
// it in sectors and in blocks of these sizes.
constexpr std::size_t kPage = 65536;
constexpr std::size_t kSector = 4096;
constexpr std::size_t kBlock = 65536;
// The check writes to this much at the end of the partition.
constexpr std::size_t kScratch = 1048576;
// The check draws on a task of its own, because FreeType's rasterizer and
// hinter keep their working memory on the stack, far more than the main
// task has.
constexpr std::size_t kStack = 40960;
// The sizes that the check draws at, in pixels, and what it does, both chosen
// when the build is configured (BN_RENDER_CHECK_SIZES and
// BN_RENDER_CHECK_RUNS in the project file).
constexpr auto kSizes = std::to_array<std::uint16_t>({BN_RENDER_CHECK_SIZES});
constexpr bool kRunCheck = BN_RENDER_CHECK_RUN_CHECK != 0;      // font/render_check.h, for each font.
constexpr bool kRunSets = BN_RENDER_CHECK_RUN_SETS != 0;        // font/glyph_trials.h: sets of Latin glyphs.
constexpr bool kRunAll = BN_RENDER_CHECK_RUN_ALL != 0;          // Every glyph of each font.
constexpr bool kRunList = BN_RENDER_CHECK_RUN_LIST != 0;        // With that, what each glyph is drawn as.
constexpr bool kRunSpread = BN_RENDER_CHECK_RUN_SPREAD != 0;    // Glyphs from across each font, last.
constexpr bool kRunProfile = BN_RENDER_CHECK_RUN_PROFILE != 0;  // A profile of drawing the ASCII characters.
constexpr bool kRunRegion = BN_RENDER_CHECK_RUN_REGION != 0;    // font/resident_face.h, in one block.
constexpr bool kRunWrites = BN_RENDER_CHECK_RUN_WRITES != 0;    // Erasing and writing flash.
// The bytes of the block that the region run gives FreeType
// (BN_RENDER_CHECK_REGION).
constexpr std::size_t kRegionBytes = BN_RENDER_CHECK_REGION;
constexpr int kPasses = 3;
constexpr std::size_t kMostFonts = 8;

std::uint64_t NowUs() noexcept { return static_cast<std::uint64_t>(esp_timer_get_time()); }

// Lets the idle task run, which the watchdog watches, and gives the console
// time to send what it holds.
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

// A profile: a timer interrupts the processor every kSamplePeriodUs and
// records the address of the instruction it interrupted. The check reports
// each address and how many times it was found, and a script on a desktop
// adds the counts up by function from the firmware's symbols.
//
// The processor waits for its cache to fetch code or data from flash inside
// the instruction that needs it, so the time of a fetch counts toward that
// instruction.
constexpr std::size_t kMostSamples = 16384;
// Not a divisor of anything periodic in the firmware, so that the samples do
// not fall in step with it.
constexpr std::uint64_t kSamplePeriodUs = 97;

struct Profile {
  gptimer_handle_t timer = nullptr;
  std::uint32_t* samples = nullptr;
  std::atomic<std::uint32_t> count{0};
  std::atomic<std::uint32_t> missed{0};
};
Profile profile;

// Runs in the timer's interrupt. `mepc` holds the address that the interrupt
// came in at.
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

// Starts a profile, or stops it and reports it: each address sampled and how
// often, ten to a line, in the order of the addresses.
void ProfileHook(const char* name, bool start) noexcept {
  if (profile.timer == nullptr) {
    return;
  }
  if (start) {
    // The samples have memory only while a profile runs.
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

// How often the cache has gone to flash, for code and for data, since the
// chip started (its counters wrap).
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

// Reads the list of fonts at the start of the partition, as
// render_check_fonts.py writes it. Returns how many there are.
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

// Keeps a face of `font` open with FreeType's memory in one block of
// kRegionBytes, at each size, with the ASCII characters and then with the
// Latin characters beyond them too, and reports what the face needed of the
// block and how long it took. The lines that name a checksum are the ones
// that `bn-font render-check --resident` prints.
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
  // Last, glyphs from across each font. The hinter keeps tables for each
  // script and feature that it meets in a font, and these glyphs can fill
  // the heap with them, which stops the firmware.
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

// Measures how long ESP-IDF's timer task is kept from running: a timer that
// fires every millisecond records the longest time between two of its calls.
// While the flash chip erases or writes, nothing runs from flash, so the
// call that follows comes late by that long.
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
  // Forgets the longest gap so far.
  void Begin() noexcept {
    last_.store(static_cast<std::uint32_t>(NowUs()), std::memory_order_relaxed);
    longest_.store(0, std::memory_order_relaxed);
  }
  // The longest gap since Begin(), in microseconds, less the millisecond
  // between two calls that nothing delays.
  std::uint32_t Longest() const noexcept {
    const std::uint32_t longest = longest_.load(std::memory_order_relaxed);
    return longest > 1000 ? longest - 1000 : 0;
  }

 private:
  // Runs in ESP-IDF's timer task. Only this task writes last_; the check's
  // task writes both in Begin(), where a tick it races with only moves the
  // start of the measurement by a millisecond.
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

// The byte the check writes at `offset` of the scratch region.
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

// Erases `bytes` of the partition from `from`, `step` bytes in each call.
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

// Writes the check's bytes to `bytes` of the partition from `from`, `step`
// bytes in each call, at most a sector.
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

// Reads `bytes` of the partition from `from` through a mapping. Returns how
// many differ from the check's bytes, or from an erased chip's if `blank`.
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

  // Sectors one at a time: 16 that hold data, then the same 16 erased.
  Write(partition, region, region, 16 * kSector, kSector);
  gaps.Begin();
  calls = Erase(partition, region, 16 * kSector, kSector);
  SayCalls("erasing 16 sectors that hold data, 4 KB a call", calls, 16 * kSector, gaps.Longest());
  gaps.Begin();
  calls = Erase(partition, region, 16 * kSector, kSector);
  SayCalls("erasing 16 sectors that are already erased, 4 KB a call", calls, 16 * kSector, gaps.Longest());

  // Small writes, as a store of glyphs would make them.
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

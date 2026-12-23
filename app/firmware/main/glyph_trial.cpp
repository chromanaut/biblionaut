#include "glyph_trial.h"

#include <esp_partition.h>
#include <esp_rom_sys.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>
#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_MODULE_H
#include FT_SYSTEM_H

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <span>

#include "core/checksum.h"
#include "core/endian.h"
#include "core/nor_flash.h"
#include "core/region_heap.h"
#include "core/trace_stream.h"
#include "draw/font.h"
#include "draw/glyph_store.h"
#include "font/glyph.h"
#include "reader/glyph_panel.h"
#include "reader/shell.h"
#include "reader/workspace.h"

namespace bn::firmware {
namespace {

using Placed = reader::GlyphPanel::Placed;
constexpr std::size_t kMiB = 1024 * 1024;
constexpr std::size_t kTrialAt = 12 * kMiB;
constexpr std::size_t kStoreAt = kTrialAt + kMiB;
constexpr std::size_t kFontBytes = 482540;
constexpr std::uint32_t kFont = 0xAEA5212AU;  // The pinned Noto Serif Regular file.
constexpr std::uint32_t kFirst = 33;
constexpr std::size_t kLetters = 94;
constexpr std::size_t kStack = 28 * 1024;
bool original = false;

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
    std::array<std::uint8_t, 4> marker{};
    const void* mapped = nullptr;
    if (esp_partition_read(partition_, kTrialAt, marker.data(), marker.size()) != ESP_OK ||
        core::LoadLe32(marker, 0) != 0x54474E42U ||
        esp_partition_mmap(partition_, kStoreAt, kMiB, ESP_PARTITION_MMAP_DATA, &mapped, &handle_) != ESP_OK) {
      return false;
    }
    store_ = {static_cast<const std::uint8_t*>(mapped), kMiB};
    return true;
  }

  // A warm tour need never map or checksum the source. On a miss, hold
  // the file for one batch only, and verify it before the first write.
  std::span<const std::uint8_t> MapFont() noexcept {
    const void* mapped = nullptr;
    if (esp_partition_mmap(partition_, kTrialAt, 4 + kFontBytes, ESP_PARTITION_MMAP_DATA, &mapped, &fontHandle_) !=
        ESP_OK) {
      return {};
    }
    const auto bytes = std::span(static_cast<const std::uint8_t*>(mapped), 4 + kFontBytes).subspan(4);
    if (!verified_ && core::Crc32(bytes) != kFont) {
      UnmapFont();
      return {};
    }
    verified_ = true;
    return bytes;
  }

  void UnmapFont() const noexcept { esp_partition_munmap(fontHandle_); }
  std::span<const std::uint8_t> Bytes() const noexcept override { return store_; }
  bool Write(std::size_t at, std::span<const std::uint8_t> bytes) noexcept override {
    return verified_ && at <= kMiB && bytes.size() <= kMiB - at &&
           esp_partition_write(partition_, kStoreAt + at, bytes.data(), bytes.size()) == ESP_OK;
  }
  bool Erase(std::size_t) noexcept override { return false; }

 private:
  const esp_partition_t* partition_ = nullptr;
  esp_partition_mmap_handle_t handle_ = 0;
  esp_partition_mmap_handle_t fontHandle_ = 0;
  std::span<const std::uint8_t> store_;
  bool verified_ = false;
};

struct Letter {
  std::uint32_t picture = 0;
  std::uint32_t stored = 0;
  std::uint8_t character = 0;
  bool needed = false;
};

struct Counts {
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
draw::GlyphKey Key(const Letter& letter, std::uint16_t size) noexcept {
  return {.font = kFont, .glyph = letter.character, .size = size, .rules = 1};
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

core::RegionHeap& Heap(FT_Memory memory) noexcept { return *static_cast<core::RegionHeap*>(memory->user); }

// One temporary task on the C3. Its stack and FreeType's region come from
// the otherwise idle picture decoder. Only the caller touches the viewer.
struct Misses {
  Flash& flash;
  draw::GlyphStore& store;
  const draw::Face& face;
  std::span<Letter> letters;
  Counts& counts;
  std::span<std::uint8_t> memory;
  SemaphoreHandle_t done;

  void Write(Letter& letter, const font_tool::Picture& picture) noexcept {
    draw::Glyph expected;
    const auto head = Metrics(picture).Head();
    if (!face.Find(letter.character, expected) || head != Metrics(expected).Head() ||
        !std::ranges::equal(picture.bytes, expected.picture)) {
      ++counts.different;
      return;
    }
    const auto start = esp_timer_get_time();
    const auto key = Key(letter, face.Size());
    const auto status = store.Put(key, head, picture.bytes);
    counts.putUs += static_cast<unsigned>(esp_timer_get_time() - start);
    if (status == draw::GlyphStoreStatus::kOk || status == draw::GlyphStoreStatus::kAside) {
      ++counts.drawn;
    } else {
      ++counts.failed;
    }
  }

  void Draw(FT_Face font, std::int64_t start) noexcept {
    bool first = true;
    font_tool::GlyphWork work;
    font_tool::Picture picture;
    for (auto& letter : letters) {
      if (!letter.needed || letter.stored != 0) {
        continue;
      }
      const auto index = FT_Get_Char_Index(font, letter.character);
      if (index != 0 && font_tool::DrawGlyph(font, index, true, picture, work) == font_tool::DrawStatus::kDrawn) {
        if (first) {
          counts.firstUs += static_cast<unsigned>(esp_timer_get_time() - start);
          first = false;
        }
        Write(letter, picture);
      } else {
        ++counts.failed;
      }
    }
  }

  void Run() noexcept {
    const auto start = esp_timer_get_time();
    const auto file = flash.MapFont();
    if (file.empty()) {
      ++counts.failed;
      return;
    }
    Render(file, start);
    flash.UnmapFont();
  }

  void Render(std::span<const std::uint8_t> file, std::int64_t start) noexcept {
    core::RegionHeap region(memory);
    FT_MemoryRec_ allocator{
        .user = &region,
        .alloc = [](FT_Memory m, long n) { return Heap(m).Allocate(static_cast<std::size_t>(n)); },
        .free = [](FT_Memory m, void* p) { Heap(m).Free(p); },
        .realloc = [](FT_Memory m, long, long n, void* p) { return Heap(m).Resize(p, static_cast<std::size_t>(n)); }};
    FT_Library library = nullptr;
    if (FT_New_Library(&allocator, &library) != 0) {
      ++counts.failed;
      return;
    }
    FT_Add_Default_Modules(library);
    FT_Set_Default_Properties(library);
    FT_Face font = nullptr;
    auto closing = esp_timer_get_time();
    if (FT_New_Memory_Face(library, file.data(), static_cast<FT_Long>(file.size()), 0, &font) == 0) {
      if (FT_Set_Pixel_Sizes(font, 0, face.Size()) == 0) {
        Draw(font, start);
      } else {
        ++counts.failed;
      }
      closing = esp_timer_get_time();
      FT_Done_Face(font);
    } else {
      ++counts.failed;
    }
    FT_Done_Library(library);
    counts.closeUs += static_cast<unsigned>(esp_timer_get_time() - closing);
    counts.peak = std::max(counts.peak, static_cast<unsigned>(region.HighWater()));
    counts.failed += region.FailureCount();
  }

  static void Task(void* argument) noexcept {
    auto& job = *static_cast<Misses*>(argument);
    job.Run();
    job.counts.stack = std::max(job.counts.stack, static_cast<unsigned>(kStack - uxTaskGetStackHighWaterMark(nullptr)));
    xSemaphoreGive(job.done);
    vTaskSuspend(nullptr);
  }
};

class Trial final : public reader::GlyphPanel::GlyphSource {
 public:
  bool Start(reader::Shell& shell, core::TraceStream& stream) noexcept {
    if (!flash_.Open() || store_.Open(flash_) != draw::GlyphStoreStatus::kOk) {
      return false;
    }
    stream_ = &stream;
    workspace_ = &shell.UseGlyphSource(*this);
    return true;
  }

  std::span<const std::uint8_t> Resolve(const draw::FontImage& fonts, std::span<Placed> page) noexcept override {
    const auto start = esp_timer_get_time();
    Counts counts;
    for (std::size_t i = 0; i < fonts.Faces(); ++i) {
      const auto face = fonts.FaceAt(i);
      if (face.Held() && face.Role() == draw::FaceRole::kSerif && face.Style() == 0 && face.Size() >= 22 &&
          face.Size() <= 38) {
        ResolveFace(face, page, counts);
      }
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
    }
    return flash_.Bytes();
  }

 private:
  void Fill(const draw::Face& face, std::span<Letter> active, Counts& counts) noexcept {
    if (!workspace_->Empty() || workspace_->Available() < kStack + 72 * 1024) {
      ++counts.skipped;
      return;
    }
    const auto stack = reader::ArrayIn<StackType_t, 16>(workspace_, kStack);
    const auto task = reader::MakeIn<StaticTask_t>(workspace_);
    const std::size_t bytes = workspace_->Available() - 8;
    const auto memory = reader::ArrayIn<std::uint8_t, 8>(workspace_, bytes);
    if (!stack || !task || !memory) {
      ++counts.failed;
      return;
    }
    StaticSemaphore_t buffer{};
    const auto done = xSemaphoreCreateBinaryStatic(&buffer);
    Misses job{flash_, store_, face, active, counts, {memory.get(), bytes}, done};
    const auto start = esp_timer_get_time();
    const auto put = counts.putUs;
    TaskHandle_t worker =
        xTaskCreateStatic(Misses::Task, "glyphs", kStack, &job, tskIDLE_PRIORITY + 1, stack.get(), task.get());
    if (worker == nullptr) {
      ++counts.failed;
      return;
    }
    xSemaphoreTake(done, portMAX_DELAY);
    vTaskDelete(worker);
    vSemaphoreDelete(done);
    counts.drawUs += static_cast<unsigned>(esp_timer_get_time() - start) - (counts.putUs - put);
  }

  bool Find(const draw::Face& face, Letter& letter, Counts& counts) noexcept {
    const auto value = store_.Find(Key(letter, face.Size()));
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
    letter.stored = static_cast<std::uint32_t>(stored.picture.data() - flash_.Bytes().data());
    return true;
  }

  void ResolveFace(const draw::Face& face, std::span<Placed> page, Counts& counts) noexcept {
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
    const auto match = [active](const Placed& p) -> Letter* {
      if (p.kind != Placed::Kind::kGlyph) {
        return nullptr;
      }
      const auto it = std::ranges::lower_bound(active, p.picture, {}, &Letter::picture);
      return it != active.end() && it->picture == p.picture ? &*it : nullptr;
    };
    bool missing = false;
    for (const auto& p : page) {
      if (auto* letter = match(p)) {
        ++counts.placed;
        if (!letter->needed) {
          letter->needed = true;
          if (Find(face, *letter, counts)) {
            ++counts.hits;
          } else {
            missing = true;
          }
        }
      }
    }
    if (missing) {
      Fill(face, active, counts);
      for (auto& letter : active) {
        if (letter.needed && letter.stored == 0) {
          Find(face, letter, counts);
        }
      }
    }
    for (auto& p : page) {
      if (const auto* letter = match(p); letter && letter->stored != 0) {
        p.kind = Placed::Kind::kStored;
        p.picture = letter->stored;
      }
    }
  }

  Flash flash_;
  draw::GlyphStore store_;
  reader::WorkspaceRegion* workspace_ = nullptr;
  core::TraceStream* stream_ = nullptr;
};

}  // namespace

void UseOriginalImage() noexcept { original = true; }

void StartGlyphTrial(reader::Shell& shell, core::TraceStream& stream) noexcept {
  static Trial trial;
  const char* mode = original ? "image" : trial.Start(shell, stream) ? "store" : "no trial pack";
  std::array<char, 96> line{};
  std::snprintf(line.data(), line.size(), "glyph trial: %s workspace %u", mode,
                static_cast<unsigned>(shell.WorkspaceBytes()));
  stream.SendText(line.data());
}

}  // namespace bn::firmware

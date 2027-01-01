// The X4 paragraph check (docs/render-check.md), a separate firmware. The
// application contains the font, both plans, and the expected checksums. The
// check does not start the board, the panel, or the card, and does not write to
// flash.
#include <esp_rom_sys.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_MODULE_H
#include FT_SYSTEM_H

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

#include "core/endian.h"
#include "core/region_heap.h"
#include "draw/face_plan.h"
#include "draw/font.h"
#include "font/paragraph_trial.h"

namespace {

namespace core = bn::core;
namespace draw = bn::draw;
namespace font = bn::font_tool;
using Bytes = std::span<const std::uint8_t>;
// The build names these symbols after the file that it embeds.
// NOLINTBEGIN(portability-no-assembler): a label on a declaration, not code.
extern const std::uint8_t kSample[] asm("paragraph_bin");
extern const std::uint32_t kSampleBytes asm("paragraph_bin_length");
// NOLINTEND(portability-no-assembler)
// The size of the book viewer's primary workspace on the X4
// (docs/import-memory.md). The stack, the task's control block, and all working
// memory must fit in it.
constexpr std::size_t kBudget = 110612;
constexpr std::size_t kStack = 28 * 1024;
static_assert(sizeof(StackType_t) == 1);

struct Fixed {
  alignas(16) std::array<StackType_t, kStack> stack{};
  StaticTask_t task{};
  font::ParagraphBuffers buffers;
  std::optional<font::ParagraphTrial> trial;
};
struct Workspace {
  Fixed fixed;
  std::array<std::uint8_t, (kBudget - sizeof(Fixed)) / alignof(Fixed) * alignof(Fixed)> region{};
};
static_assert(sizeof(Workspace) <= kBudget);
static_assert(sizeof(Workspace::region) >= 60 * 1024);

std::uint64_t Now() { return static_cast<std::uint64_t>(esp_timer_get_time()); }
unsigned U(std::uint64_t n) { return static_cast<unsigned>(n); }

// Removes the next part of the sample, which begins with its length, and
// returns it. Returns an empty span if the sample is too short.
Bytes Take(Bytes& source) {
  if (source.size() < 4) {
    return {};
  }
  const auto count = core::LoadLe32(source, 0);
  source = source.subspan(4);
  if (count > source.size()) {
    source = {};
    return {};
  }
  const auto result = source.first(count);
  source = source.subspan(count);
  return result;
}

// FreeType's heap, and the furthest end of any block in it. Because of
// fragmentation, a region as large as the peak use can be too small.
struct Memory {
  core::RegionHeap heap;
  std::uint8_t* base;
  std::size_t end = 0;
  void* Note(void* p, std::size_t n) {
    if (p) {
      end = std::max(end, static_cast<std::size_t>(static_cast<std::uint8_t*>(p) - base) + n);
    }
    return p;
  }
  static Memory& Get(FT_Memory m) { return *static_cast<Memory*>(m->user); }
};

bool Run(const char* name, const draw::FacePlan& plan, bool full, Bytes expected, draw::Face fallback,
         Workspace& workspace) {
  auto& trial = workspace.fixed.trial.emplace();
  workspace.fixed.buffers.Bind(trial);
  Memory memory{core::RegionHeap(workspace.region), workspace.region.data()};
  FT_MemoryRec_ allocator{.user = &memory,
                          .alloc =
                              [](FT_Memory m, long n) {
                                auto& state = Memory::Get(m);
                                return state.Note(state.heap.Allocate(n), n);
                              },
                          .free = [](FT_Memory m, void* p) { Memory::Get(m).heap.Free(p); },
                          .realloc =
                              [](FT_Memory m, long, long n, void* p) {
                                auto& state = Memory::Get(m);
                                return state.Note(state.heap.Resize(p, n), n);
                              }};
  FT_Library library = nullptr;
  FT_Face face = nullptr;
  const auto start = Now();
  if (FT_New_Library(&allocator, &library) != 0) {
    return false;
  }
  FT_Add_Default_Modules(library);
  FT_Set_Default_Properties(library);
  bool ok = FT_New_Memory_Face(library, plan.Font().data(), static_cast<FT_Long>(plan.Font().size()), 0, &face) == 0;
  const auto open = Now() - start;
  const auto opened = memory.heap.Used();
  struct Sample {
    font::PageResult page;
    std::size_t peak = 0;
    std::size_t end = 0;
  };
  std::array<Sample, font::kDefaultPages> results{};
  const auto samples = std::span(results).first(expected.size() / 4);
  for (std::size_t i = 0; ok && i < samples.size(); ++i) {
    auto& sample = samples[i];
    ok = trial.Page(face, plan, full, fallback, i, Now, sample.page) && sample.page.Matches(full, i) &&
         sample.page.checksum == core::LoadLe32(expected, i * 4);
    sample.peak = memory.heap.HighWater();
    sample.end = memory.end;
  }
  const auto closing = Now();
  if (face != nullptr) {
    FT_Done_Face(face);
  }
  FT_Done_Library(library);
  const auto close = Now() - closing;
  esp_rom_printf("paragraph: %s open_us=%u opened=%u close_us=%u refused=%u misuse=%u left=%u\n", name, U(open),
                 U(opened), U(close), U(memory.heap.FailureCount()), U(memory.heap.MisuseCount()),
                 U(memory.heap.Used()));
  for (std::size_t i = 0; i < samples.size(); ++i) {
    const auto& s = samples[i];
    const auto& p = s.page;
    esp_rom_printf(
        "paragraph: %s step=%u prepare_us=%u layout_us=%u draw_us=%u glyphs=%u measured=%u lines=%u drawn=%u "
        "scratch=%u tables=%u stems=%u picture=%u peak=%u end=%u fallback=%u crc=%08x\n",
        name, U(i), U(p.prepareUs), U(p.layoutUs), U(p.drawUs), U(p.glyphs), U(p.measured), U(p.lines), U(p.drawn),
        U(p.scratch), U(p.tables), U(p.outline), U(p.picture), U(s.peak), U(s.end), static_cast<unsigned>(p.fallback),
        U(p.checksum));
  }
  return ok && memory.heap.Used() == 0 && memory.heap.FailureCount() == 0 && memory.heap.MisuseCount() == 0;
}

bool Check(Workspace& workspace) {
  Bytes source(kSample, kSampleBytes);
  const auto file = Take(source);
  const auto small = Take(source);
  const auto large = Take(source);
  const auto image = Take(source);
  const auto expected = Take(source);
  draw::FacePlan compact;
  draw::FacePlan complete;
  draw::FontImage fallback;
  if (fallback.Open(image) != draw::FontStatus::kOk) {
    return false;
  }
  const auto start = Now();
  if (expected.size() != 4 * font::kDefaultPages || !source.empty() || !compact.Bind(file, small)) {
    return false;
  }
  const auto middle = Now();
  if (!complete.Bind(file, large)) {
    return false;
  }
  const auto finish = Now();
  esp_rom_printf(
      "paragraph: small=%u default=%u small_bind_us=%u default_bind_us=%u budget=%u stack=%u task=%u fixed=%u "
      "buffers=%u region=%u\n",
      U(compact.Glyphs()), U(complete.Glyphs()), U(middle - start), U(finish - middle), U(sizeof(Workspace)), U(kStack),
      U(sizeof(StaticTask_t)), U(sizeof(font::ParagraphTrial)), U(sizeof(font::ParagraphBuffers)),
      U(workspace.region.size()));
  const auto firstThree = expected.first(4 * font::kTrialPages);
  const auto built = fallback.FaceAt(0);
  for (unsigned pass = 0; pass < 4; ++pass) {
    const bool first = pass % 2 == 0;
    esp_rom_printf("paragraph: pass=%u\n", pass);
    if (!Run(first ? "full" : "subset", compact, first, firstThree, built, workspace) ||
        !Run(first ? "subset" : "full", compact, !first, firstThree, built, workspace) ||
        !Run("default", complete, false, expected, built, workspace)) {
      return false;
    }
    vTaskDelay(pdMS_TO_TICKS(30));
  }
  return true;
}

void Task(void* context) {
  vTaskDelay(pdMS_TO_TICKS(4000));
  esp_rom_printf("paragraph: begin\n");
  const bool ok = Check(*static_cast<Workspace*>(context));
  esp_rom_printf("paragraph: %s stack_used=%u\n", ok ? "PASS" : "FAIL",
                 U(kStack - uxTaskGetStackHighWaterMark(nullptr)));
  vTaskDelete(nullptr);
}

}  // namespace

extern "C" void app_main() {
  static Workspace workspace;
  if (!xTaskCreateStatic(Task, "paragraph", kStack, &workspace, 2, workspace.fixed.stack.data(),
                         &workspace.fixed.task)) {
    esp_rom_printf("paragraph: FAIL task\n");
  }
}

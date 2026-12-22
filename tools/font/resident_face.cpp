#include "font/resident_face.h"

#include <ft2build.h>  // IWYU pragma: keep (it defines FT_FREETYPE_H)
#include FT_FREETYPE_H
#include FT_MODULE_H
#include FT_SYSTEM_H

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>
#include <optional>
#include <vector>

#include "core/region_heap.h"
#include "font/glyph.h"

namespace bn::font_tool {

namespace {

// The characters beyond ASCII that a set may have: the Latin-1 Supplement
// and Latin Extended-A and B.
constexpr FT_ULong kLatinFirst = 0xA1;
constexpr FT_ULong kLatinLast = 0x24F;

// FreeType's memory, counted, from the C library or from a region. A
// device's build of FreeType has no memory functions of its own
// (third_party/freetype/device.cmake). Each block begins with its size.
struct Counted {
  std::size_t held = 0;
  std::size_t most = 0;
  std::size_t refused = 0;
  // With a region: its heap, where it starts, and how far from the start a
  // block has ended.
  std::optional<core::RegionHeap> region;
  const std::uint8_t* regionStart = nullptr;
  std::size_t reached = 0;
};
// Eight bytes align a block on a 32-bit device.
constexpr std::size_t kHeader = sizeof(void*) == 4 ? 8 : 16;

// NOLINTBEGIN(cppcoreguidelines-no-malloc, cppcoreguidelines-pro-bounds-pointer-arithmetic)
// NOLINTBEGIN(cppcoreguidelines-pro-type-reinterpret-cast)
void Counts(Counted& counted, const std::size_t* block, std::size_t bytes) noexcept {
  counted.held += bytes;
  counted.most = counted.held > counted.most ? counted.held : counted.most;
  if (counted.region) {
    const auto end =
        static_cast<std::size_t>(reinterpret_cast<const std::uint8_t*>(block) - counted.regionStart) + kHeader + bytes;
    counted.reached = end > counted.reached ? end : counted.reached;
  }
}

void* Allocate(FT_Memory memory, long size) noexcept {
  auto& counted = *static_cast<Counted*>(memory->user);
  const std::size_t bytes = size > 0 ? static_cast<std::size_t>(size) : 0;
  auto* block = static_cast<std::size_t*>(counted.region ? counted.region->Allocate(bytes + kHeader)
                                                         : std::malloc(bytes + kHeader));
  if (block == nullptr) {
    counted.refused += 1;
    return nullptr;
  }
  *block = bytes;
  Counts(counted, block, bytes);
  return reinterpret_cast<unsigned char*>(block) + kHeader;
}

void Free(FT_Memory memory, void* given) noexcept {
  if (given == nullptr) {
    return;
  }
  auto& counted = *static_cast<Counted*>(memory->user);
  auto* block = reinterpret_cast<std::size_t*>(static_cast<unsigned char*>(given) - kHeader);
  counted.held -= *block;
  if (counted.region) {
    counted.region->Free(block);
  } else {
    std::free(block);
  }
}

void* Reallocate(FT_Memory memory, long /*currentSize*/, long newSize, void* given) noexcept {
  if (given == nullptr) {
    return Allocate(memory, newSize);
  }
  auto& counted = *static_cast<Counted*>(memory->user);
  const std::size_t bytes = newSize > 0 ? static_cast<std::size_t>(newSize) : 0;
  auto* had = reinterpret_cast<std::size_t*>(static_cast<unsigned char*>(given) - kHeader);
  auto* block = static_cast<std::size_t*>(counted.region ? counted.region->Resize(had, bytes + kHeader)
                                                         : std::realloc(had, bytes + kHeader));
  if (block == nullptr) {
    counted.refused += 1;
    return nullptr;
  }
  counted.held -= *block;
  *block = bytes;
  Counts(counted, block, bytes);
  return reinterpret_cast<unsigned char*>(block) + kHeader;
}
// NOLINTEND(cppcoreguidelines-pro-type-reinterpret-cast)
// NOLINTEND(cppcoreguidelines-no-malloc, cppcoreguidelines-pro-bounds-pointer-arithmetic)

}  // namespace

struct ResidentFace::State {
  Counted counted;
  FT_MemoryRec_ memory{.user = &counted, .alloc = Allocate, .free = Free, .realloc = Reallocate};
  FT_Library library = nullptr;
  FT_Face face = nullptr;
  bool lineUpStems = false;
  std::vector<FT_UInt> set;
  std::size_t next = 0;
  std::uint32_t checksum = 0;
  GlyphBatch batch;
  GlyphWork work;
  Picture picture;
};

ResidentFace::ResidentFace() noexcept = default;

ResidentFace::~ResidentFace() { Close(); }

bool ResidentFace::IsOpen() const noexcept { return state_ != nullptr; }

std::size_t ResidentFace::Glyphs() const noexcept { return state_ ? state_->set.size() : 0; }

std::uint32_t ResidentFace::Checksum() const noexcept { return state_ ? state_->checksum : 0; }

bool ResidentFace::Open(const RenderCheckFont& font, std::uint16_t size, bool latinBeyondAscii,
                        std::span<std::uint8_t> region) noexcept {
  Close();
  state_.reset(new (std::nothrow) State);
  if (!state_) {
    return false;
  }
  State& state = *state_;
  if (!region.empty()) {
    state.counted.region.emplace(region);
    state.counted.regionStart = region.data();
  }
  if (FT_New_Library(&state.memory, &state.library) != 0) {
    state.library = nullptr;
    Close();
    return false;
  }
  FT_Add_Default_Modules(state.library);
  FT_Set_Default_Properties(state.library);
  if (FT_New_Memory_Face(state.library, font.bytes.data(), static_cast<FT_Long>(font.bytes.size()), 0, &state.face) !=
          0 ||
      FT_Set_Pixel_Sizes(state.face, 0, size) != 0) {
    Close();
    return false;
  }
  state.lineUpStems = !IsItalic(state.face);
  for (FT_ULong character = kRenderCheckFirst; character <= kRenderCheckLast; ++character) {
    state.set.push_back(FT_Get_Char_Index(state.face, character));
  }
  for (FT_ULong character = kLatinFirst; latinBeyondAscii && character <= kLatinLast; ++character) {
    if (const FT_UInt index = FT_Get_Char_Index(state.face, character); index != 0) {
      state.set.push_back(index);
    }
  }
  // Once around the set: the hinter examines each script the first time it
  // meets a glyph of it, and the batch grows to what the set needs.
  constexpr std::size_t kBatch = 12;
  for (std::size_t drawn = 0; drawn < state.set.size(); drawn += kBatch) {
    const std::size_t count = state.set.size() - drawn < kBatch ? state.set.size() - drawn : kBatch;
    const Batch batch = DrawNext(count);
    if (batch.failed != 0) {
      Close();
      return false;
    }
    state.checksum += batch.checksum;
  }
  return true;
}

void ResidentFace::Close() noexcept {
  if (!state_) {
    return;
  }
  if (state_->face != nullptr) {
    FT_Done_Face(state_->face);
  }
  if (state_->library != nullptr) {
    FT_Done_Library(state_->library);
  }
  state_.reset();
}

ResidentFace::Batch ResidentFace::DrawNext(std::size_t count) noexcept {
  Batch result;
  if (!state_ || state_->set.empty()) {
    return result;
  }
  State& state = *state_;
  state.batch.Clear();
  for (std::size_t i = 0; i < count; ++i) {
    state.batch.Hint(state.face, state.set[state.next]);
    state.next = state.next + 1 == state.set.size() ? 0 : state.next + 1;
  }
  if (state.lineUpStems) {
    state.batch.LineUpStems(state.work);
  }
  for (std::size_t at = 0; at < state.batch.Size(); ++at) {
    state.picture.leftMoved = 0;
    state.picture.rightMoved = 0;
    if (state.batch.Render(state.library, at, state.picture) != DrawStatus::kDrawn) {
      result.failed += 1;
      continue;
    }
    result.drawn += 1;
    result.checksum += ChecksumOf(state.picture);
  }
  return result;
}

ResidentMemory ResidentFace::Memory() const noexcept {
  ResidentMemory memory;
  if (!state_) {
    return memory;
  }
  const Counted& counted = state_->counted;
  memory.held = counted.held;
  memory.most = counted.most;
  memory.refused = counted.refused;
  if (counted.region) {
    memory.regionUsed = counted.region->Used();
    memory.regionMost = counted.region->HighWater();
    memory.regionReached = counted.reached;
    memory.regionLargestFree = counted.region->LargestFree();
  }
  memory.batch = state_->batch.Bytes();
  return memory;
}

void Describe(const ResidentMemory& memory, std::span<char> text) noexcept {
  if (text.empty()) {
    return;
  }
  const auto number = [](std::size_t value) { return static_cast<unsigned>(value); };
  // NOLINTBEGIN(cppcoreguidelines-pro-type-vararg): formatting into the caller's buffer.
  if (memory.regionMost != 0) {
    std::snprintf(text.data(), text.size(),
                  "FreeType holds %u bytes (most %u, refused %u), in a region %u (most %u, reached %u, largest free "
                  "%u), and the batch %u",
                  number(memory.held), number(memory.most), number(memory.refused), number(memory.regionUsed),
                  number(memory.regionMost), number(memory.regionReached), number(memory.regionLargestFree),
                  number(memory.batch));
  } else {
    std::snprintf(text.data(), text.size(), "FreeType holds %u bytes (most %u, refused %u), and the batch %u",
                  number(memory.held), number(memory.most), number(memory.refused), number(memory.batch));
  }
  // NOLINTEND(cppcoreguidelines-pro-type-vararg)
}

}  // namespace bn::font_tool

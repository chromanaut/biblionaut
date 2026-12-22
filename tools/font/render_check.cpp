#include "font/render_check.h"

#include <ft2build.h>  // IWYU pragma: keep (it defines FT_FREETYPE_H and the names like it)
#include FT_FREETYPE_H
#include FT_MODULE_H
#include FT_SYSTEM_H

#include <array>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

#include "core/checksum.h"
#include "font/glyph.h"

namespace bn::font_tool {

namespace {

// What FreeType has requested through its memory functions.
struct Counts {
  std::size_t held = 0;
  std::size_t peak = 0;
  std::size_t largest = 0;
  std::size_t allocations = 0;
};

// Each block starts with its size, in a header of two words, which keeps the
// block after it aligned as the C library aligned the whole: 16 bytes on a
// 64-bit computer, 8 on a 32-bit device. The header is the check's own cost,
// not FreeType's, and the heap's free figures on a device include it.
constexpr std::size_t kHeader = 2 * sizeof(std::size_t);

std::size_t SizeOf(void* block) noexcept {
  std::size_t size = 0;
  std::memcpy(&size, static_cast<unsigned char*>(block) - kHeader, sizeof(size));
  return size;
}

void* Allocate(FT_Memory memory, long size) noexcept {
  auto* counts = static_cast<Counts*>(memory->user);
  const std::size_t bytes = size > 0 ? static_cast<std::size_t>(size) : 0;
  // NOLINTNEXTLINE(cppcoreguidelines-no-malloc): FreeType's memory, counted here.
  auto* whole = static_cast<unsigned char*>(std::malloc(bytes + kHeader));
  if (whole == nullptr) {
    return nullptr;
  }
  std::memcpy(whole, &bytes, sizeof(bytes));
  counts->held += bytes;
  counts->allocations += 1;
  if (counts->held > counts->peak) {
    counts->peak = counts->held;
  }
  if (bytes > counts->largest) {
    counts->largest = bytes;
  }
  return whole + kHeader;
}

void Free(FT_Memory memory, void* block) noexcept {
  if (block == nullptr) {
    return;
  }
  auto* counts = static_cast<Counts*>(memory->user);
  counts->held -= SizeOf(block);
  // NOLINTNEXTLINE(cppcoreguidelines-no-malloc): see Allocate().
  std::free(static_cast<unsigned char*>(block) - kHeader);
}

// A new block and a copy, so the count's peak includes both blocks, as a
// heap that cannot grow a block in place would have them.
void* Reallocate(FT_Memory memory, long /*currentSize*/, long newSize, void* block) noexcept {
  void* fresh = Allocate(memory, newSize);
  if (fresh == nullptr) {
    return nullptr;
  }
  if (block != nullptr) {
    const std::size_t old = SizeOf(block);
    const std::size_t wanted = newSize > 0 ? static_cast<std::size_t>(newSize) : 0;
    std::memcpy(fresh, block, old < wanted ? old : wanted);
    Free(memory, block);
  }
  return fresh;
}

// Formats a line and reports it.
template <typename... Args>
void Say(const RenderCheckHost& host, const char* format, Args... args) noexcept {
  std::array<char, 176> line{};
  // NOLINTNEXTLINE(cppcoreguidelines-pro-type-vararg): formatting into our own buffer.
  std::snprintf(line.data(), line.size(), format, args...);
  host.say(line.data());
}

unsigned U(std::uint64_t value) noexcept { return static_cast<unsigned>(value); }

// A checksum of a glyph's measurements and its picture.
std::uint32_t ChecksumOf(const Picture& picture) noexcept {
  const std::array<std::uint8_t, 8> measurements{static_cast<std::uint8_t>(picture.advance & 0xFFU),
                                                 static_cast<std::uint8_t>(picture.advance >> 8U),
                                                 picture.width,
                                                 picture.height,
                                                 static_cast<std::uint8_t>(picture.left),
                                                 static_cast<std::uint8_t>(picture.top),
                                                 static_cast<std::uint8_t>(picture.leftMoved),
                                                 static_cast<std::uint8_t>(picture.rightMoved)};
  return core::Crc32(picture.bytes, core::Crc32(measurements));
}

constexpr std::size_t kCharacters = kRenderCheckLast - kRenderCheckFirst + 1;
// How many glyphs' checksums a line reports.
constexpr std::size_t kChecksumsALine = 8;

struct PassResult {
  bool ok = true;
  std::size_t glyphs = 0;
  std::size_t stemsLinedUp = 0;
  std::size_t pictureBytes = 0;
  std::array<std::uint32_t, kCharacters> checksums{};
  std::uint64_t us = 0;
  DrawTimes times;
};

// Draws every character once.
PassResult Pass(const RenderCheckHost& host, FT_Face face, bool lineUpStems, GlyphWork& work) noexcept {
  PassResult result;
  result.times.now = host.nowUs;
  Picture picture;
  const std::uint64_t start = host.nowUs();
  for (std::uint32_t character = kRenderCheckFirst; character <= kRenderCheckLast; ++character) {
    picture.leftMoved = 0;
    picture.rightMoved = 0;
    const FT_UInt index = FT_Get_Char_Index(face, character);
    if (DrawGlyph(face, index, lineUpStems, picture, work, &result.times) != DrawStatus::kDrawn) {
      result.ok = false;
      continue;
    }
    result.glyphs += 1;
    result.stemsLinedUp += picture.stemsLinedUp ? 1 : 0;
    result.pictureBytes += picture.bytes.size();
    result.checksums[character - kRenderCheckFirst] = ChecksumOf(picture);
  }
  result.us = host.nowUs() - start;
  return result;
}

// Draws every character once, `batchSize` at a time, a step at a time
// (font/glyph.h, GlyphBatch).
PassResult BatchPass(const RenderCheckHost& host, FT_Face face, bool lineUpStems, std::uint32_t batchSize,
                     GlyphBatch& batch, GlyphWork& work) noexcept {
  PassResult result;
  result.times.now = host.nowUs;
  Picture picture;
  const std::uint64_t start = host.nowUs();
  for (std::uint32_t first = kRenderCheckFirst; first <= kRenderCheckLast; first += batchSize) {
    batch.Clear();
    const std::uint64_t before = host.nowUs();
    for (std::uint32_t character = first; character < first + batchSize && character <= kRenderCheckLast; ++character) {
      batch.Hint(face, FT_Get_Char_Index(face, character));
    }
    const std::uint64_t hinted = host.nowUs();
    if (lineUpStems) {
      batch.LineUpStems(work);
    }
    result.times.hinting += hinted - before;
    result.times.stems += host.nowUs() - hinted;
    for (std::size_t at = 0; at < batch.Size(); ++at) {
      if (batch.Render(face->glyph->library, at, picture, &result.times) != DrawStatus::kDrawn) {
        result.ok = false;
        continue;
      }
      result.glyphs += 1;
      result.stemsLinedUp += picture.stemsLinedUp ? 1 : 0;
      result.pictureBytes += picture.bytes.size();
      result.checksums[first - kRenderCheckFirst + at] = ChecksumOf(picture);
    }
  }
  result.us = host.nowUs() - start;
  return result;
}

std::uint32_t ChecksumOfAll(const std::array<std::uint32_t, kCharacters>& checksums) noexcept {
  std::uint32_t all = 0;
  for (const std::uint32_t one : checksums) {
    const std::array<std::uint8_t, 4> bytes{static_cast<std::uint8_t>(one), static_cast<std::uint8_t>(one >> 8U),
                                            static_cast<std::uint8_t>(one >> 16U),
                                            static_cast<std::uint8_t>(one >> 24U)};
    all = core::Crc32(bytes, all);
  }
  return all;
}

// Reports a pass's time for each glyph, and how it divides among the steps.
void SayTimes(const RenderCheckHost& host, const char* name, unsigned size, const char* which, std::size_t passes,
              const PassResult& sum) noexcept {
  const std::uint64_t glyphs = sum.glyphs == 0 ? 1 : sum.glyphs;
  Say(host, "%s at %u px: %s, %u glyphs: %u us a glyph (hinting %u, stems %u, rendering %u, levels %u).", name, size,
      which, U(sum.glyphs / (passes == 0 ? 1 : passes)), U(sum.us / glyphs), U(sum.times.hinting / glyphs),
      U(sum.times.stems / glyphs), U(sum.times.rendering / glyphs), U(sum.times.levels / glyphs));
}

bool CheckSize(const RenderCheckHost& host, const char* name, FT_Face face, const Counts& counts, std::uint16_t size,
               int passes) noexcept {
  if (FT_Set_Pixel_Sizes(face, 0, size) != 0) {
    Say(host, "%s at %u px: FreeType could not set the size.", name, unsigned{size});
    return false;
  }
  const bool lineUpStems = !IsItalic(face);

  // The first glyph that FreeType hints makes its hinter examine the face,
  // and the first at a size makes it scale what it found.
  const std::uint64_t before = host.nowUs();
  const FT_Error first = FT_Load_Glyph(face, FT_Get_Char_Index(face, 'n'), FT_LOAD_TARGET_LIGHT);
  const std::uint64_t firstUs = host.nowUs() - before;
  Say(host, "%s at %u px: first glyph hinted in %u us%s; FreeType holds %u bytes, peak %u, largest block %u.", name,
      unsigned{size}, U(firstUs), first == 0 ? "" : " (failed)", U(counts.held), U(counts.peak), U(counts.largest));

  GlyphWork work;
  const PassResult firstPass = Pass(host, face, lineUpStems, work);
  SayTimes(host, name, size, "first pass", 1, firstPass);
  if (host.rest != nullptr) {
    host.rest();
  }

  bool same = true;
  PassResult later;
  for (int pass = 1; pass < passes; ++pass) {
    const PassResult again = Pass(host, face, lineUpStems, work);
    same = same && again.checksums == firstPass.checksums;
    later.glyphs += again.glyphs;
    later.us += again.us;
    later.times.hinting += again.times.hinting;
    later.times.stems += again.times.stems;
    later.times.rendering += again.times.rendering;
    later.times.levels += again.times.levels;
    if (host.rest != nullptr) {
      host.rest();
    }
  }
  if (passes > 1) {
    SayTimes(host, name, size, "later passes", static_cast<std::size_t>(passes - 1), later);
  }

  // The same passes with the glyphs drawn in batches, a step at a time, which
  // must draw the same pictures too.
  for (const std::uint32_t batchSize : {std::uint32_t{4}, std::uint32_t{12}, std::uint32_t{32}}) {
    GlyphBatch batch;
    PassResult batched;
    bool batchSame = true;
    std::size_t most = 0;
    for (int pass = 0; pass < passes; ++pass) {
      const PassResult again = BatchPass(host, face, lineUpStems, batchSize, batch, work);
      batchSame = batchSame && again.ok && again.checksums == firstPass.checksums;
      batched.glyphs += again.glyphs;
      batched.us += again.us;
      batched.times.hinting += again.times.hinting;
      batched.times.stems += again.times.stems;
      batched.times.rendering += again.times.rendering;
      batched.times.levels += again.times.levels;
      most = batch.Bytes() > most ? batch.Bytes() : most;
      if (host.rest != nullptr) {
        host.rest();
      }
    }
    std::array<char, 64> which{};
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-vararg): formatting into our own buffer.
    std::snprintf(which.data(), which.size(), "batches of %u in %u bytes, %s", U(batchSize), U(most),
                  batchSame ? "same pictures" : "OTHER PICTURES");
    SayTimes(host, name, size, which.data(), static_cast<std::size_t>(passes), batched);
    same = same && batchSame;
  }

  // How much of the hinting step is the hinter: the same glyphs loaded and
  // scaled without it.
  {
    std::size_t loaded = 0;
    const std::uint64_t start = host.nowUs();
    for (std::uint32_t character = kRenderCheckFirst; character <= kRenderCheckLast; ++character) {
      loaded += FT_Load_Glyph(face, FT_Get_Char_Index(face, character), FT_LOAD_NO_HINTING) == 0 ? 1 : 0;
    }
    const std::uint64_t us = host.nowUs() - start;
    Say(host, "%s at %u px: loading a glyph without hinting takes %u us, and with light hinting %u us.", name,
        unsigned{size}, U(us / (loaded == 0 ? 1 : loaded)),
        U(firstPass.times.hinting / (firstPass.glyphs == 0 ? 1 : firstPass.glyphs)));
  }

  Say(host, "%s at %u px: stems aligned in %u of %u glyphs; pictures %u bytes; checksum %08x%s.", name, unsigned{size},
      U(firstPass.stemsLinedUp), U(firstPass.glyphs), U(firstPass.pictureBytes),
      static_cast<unsigned>(ChecksumOfAll(firstPass.checksums)), same ? "" : " (another pass drew something else)");
  for (std::size_t at = 0; at < kCharacters; at += kChecksumsALine) {
    std::array<char, 9 * kChecksumsALine + 1> text{};
    std::size_t length = 0;
    for (std::size_t i = at; i < at + kChecksumsALine && i < kCharacters; ++i) {
      // NOLINTNEXTLINE(cppcoreguidelines-pro-type-vararg): formatting into our own buffer.
      length += static_cast<std::size_t>(std::snprintf(text.data() + length, text.size() - length, " %08x",
                                                       static_cast<unsigned>(firstPass.checksums[i])));
    }
    Say(host, "%s at %u px from U+%04X:%s", name, unsigned{size}, static_cast<unsigned>(kRenderCheckFirst + at),
        text.data());
  }
  return firstPass.ok && same;
}

}  // namespace

bool RunRenderCheck(const RenderCheckHost& host, const RenderCheckFont& font, std::span<const std::uint16_t> sizes,
                    int passes) noexcept {
  Counts counts;
  FT_MemoryRec_ memory{.user = &counts, .alloc = Allocate, .free = Free, .realloc = Reallocate};
  FT_Library library = nullptr;
  if (FT_New_Library(&memory, &library) != 0) {
    Say(host, "%s: FreeType could not start.", font.name);
    return false;
  }
  FT_Add_Default_Modules(library);
  FT_Set_Default_Properties(library);
  const std::size_t started = counts.held;

  const std::uint64_t before = host.nowUs();
  FT_Face face = nullptr;
  const FT_Error opened =
      FT_New_Memory_Face(library, font.bytes.data(), static_cast<FT_Long>(font.bytes.size()), 0, &face);
  const std::uint64_t openUs = host.nowUs() - before;
  if (opened != 0) {
    Say(host, "%s: FreeType could not open the font (error %d).", font.name, static_cast<int>(opened));
    FT_Done_Library(library);
    return false;
  }
  Say(host, "%s: %u bytes, %u glyphs, %u units to the em, %s.", font.name, U(font.bytes.size()),
      static_cast<unsigned>(face->num_glyphs), static_cast<unsigned>(face->units_per_EM),
      IsItalic(face) ? "italic (stems are not aligned)" : "upright");
  Say(host, "%s: FreeType started with %u bytes; opened the face in %u us, holding %u bytes.", font.name, U(started),
      U(openUs), U(counts.held));

  bool ok = true;
  for (const std::uint16_t size : sizes) {
    ok = CheckSize(host, font.name, face, counts, size, passes < 1 ? 1 : passes) && ok;
  }

  FT_Done_Face(face);
  FT_Done_Library(library);
  Say(host, "%s: closed; FreeType holds %u bytes; its peak was %u bytes in %u requests, the largest for %u bytes.",
      font.name, U(counts.held), U(counts.peak), U(counts.allocations), U(counts.largest));
  return ok;
}

}  // namespace bn::font_tool

#include "font/glyph_trials.h"

#include <ft2build.h>  // IWYU pragma: keep (it defines FT_FREETYPE_H)
#include FT_FREETYPE_H
#include FT_DRIVER_H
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

template <typename... Args>
void Say(const RenderCheckHost& host, const char* format, Args... args) noexcept {
  std::array<char, 200> line{};
  // NOLINTNEXTLINE(cppcoreguidelines-pro-type-vararg): formatting into our own buffer.
  std::snprintf(line.data(), line.size(), format, args...);
  host.say(line.data());
}

unsigned U(std::uint64_t value) noexcept { return static_cast<unsigned>(value); }

// FreeType's memory, from the C library, counted. A device's build of
// FreeType has no memory functions of its own
// (third_party/freetype/device.cmake). Each block begins with its size.
struct Counted {
  std::size_t now = 0;
  std::size_t most = 0;
  std::size_t refused = 0;  // Requests refused, by the C library or because of `cap`.
  std::size_t cap = 0;      // The most that FreeType may hold; 0 for no limit.
};
// Eight bytes align a block on a 32-bit device, and keep the trials' own cost
// in a small heap down.
constexpr std::size_t kHeader = sizeof(void*) == 4 ? 8 : 16;
// NOLINTBEGIN(cppcoreguidelines-no-malloc, cppcoreguidelines-pro-bounds-pointer-arithmetic)
void* Allocate(FT_Memory memory, long size) noexcept {
  auto& counted = *static_cast<Counted*>(memory->user);
  const std::size_t bytes = size > 0 ? static_cast<std::size_t>(size) : 0;
  auto* block = counted.cap != 0 && counted.now + bytes > counted.cap
                    ? nullptr
                    : static_cast<std::size_t*>(std::malloc(bytes + kHeader));
  if (block == nullptr) {
    counted.refused += 1;
    return nullptr;
  }
  *block = bytes;
  counted.now += bytes;
  counted.most = counted.now > counted.most ? counted.now : counted.most;
  return reinterpret_cast<unsigned char*>(block) + kHeader;  // NOLINT(cppcoreguidelines-pro-type-reinterpret-cast)
}
void Free(FT_Memory memory, void* given) noexcept {
  if (given == nullptr) {
    return;
  }
  auto& counted = *static_cast<Counted*>(memory->user);
  auto* block = reinterpret_cast<std::size_t*>(  // NOLINT(cppcoreguidelines-pro-type-reinterpret-cast)
      static_cast<unsigned char*>(given) - kHeader);
  counted.now -= *block;
  std::free(block);
}
void* Reallocate(FT_Memory memory, long /*currentSize*/, long newSize, void* given) noexcept {
  void* made = Allocate(memory, newSize);
  if (made == nullptr || given == nullptr) {
    return made;
  }
  const std::size_t had = *reinterpret_cast<std::size_t*>(  // NOLINT(cppcoreguidelines-pro-type-reinterpret-cast)
      static_cast<unsigned char*>(given) - kHeader);
  const std::size_t bytes = newSize > 0 ? static_cast<std::size_t>(newSize) : 0;
  std::memcpy(made, given, had < bytes ? had : bytes);
  Free(memory, given);
  return made;
}
// NOLINTEND(cppcoreguidelines-no-malloc, cppcoreguidelines-pro-bounds-pointer-arithmetic)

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

RenderCheckHost::CacheCounts CacheOf(const RenderCheckHost& host) noexcept {
  return host.cache != nullptr ? host.cache() : RenderCheckHost::CacheCounts{};
}

// What drawing a set of glyphs took, added up over passes.
struct Drawn {
  std::size_t glyphs = 0;
  std::size_t failed = 0;
  std::uint64_t us = 0;
  DrawTimes times;
  std::uint64_t codeMisses = 0;
  std::uint64_t dataMisses = 0;
  // The misses of the batch's first step, hinting, alone.
  std::uint64_t hintCodeMisses = 0;
  std::uint64_t hintDataMisses = 0;
  // The sum of the pictures' checksums in one pass, which does not depend on
  // their order.
  std::uint32_t checksum = 0;
  bool same = true;  // Whether every pass had that sum.
  int passes = 0;

  void Add(const Drawn& pass) noexcept {
    same = same && (passes == 0 || pass.checksum == checksum);
    checksum = pass.checksum;
    passes += 1;
    glyphs += pass.glyphs;
    failed += pass.failed;
    us += pass.us;
    times.hinting += pass.times.hinting;
    times.stems += pass.times.stems;
    times.rendering += pass.times.rendering;
    times.levels += pass.times.levels;
    codeMisses += pass.codeMisses;
    dataMisses += pass.dataMisses;
    hintCodeMisses += pass.hintCodeMisses;
    hintDataMisses += pass.hintDataMisses;
  }
};

// Says what each glyph of `list` is drawn as, four glyphs to a line.
void ListGlyphs(const RenderCheckHost& host, const char* name, FT_Face face, std::span<const FT_UInt> list,
                bool lineUpStems, GlyphWork& work) noexcept {
  Picture picture;
  std::array<char, 160> text{};
  std::size_t length = 0;
  std::size_t onLine = 0;
  for (std::size_t i = 0; i < list.size(); ++i) {
    picture.leftMoved = 0;
    picture.rightMoved = 0;
    const DrawStatus status = DrawGlyph(face, list[i], lineUpStems, picture, work);
    // NOLINTBEGIN(cppcoreguidelines-pro-type-vararg): formatting into our own buffer.
    if (status == DrawStatus::kDrawn) {
      length += static_cast<std::size_t>(
          std::snprintf(text.data() + length, text.size() - length, " %u:%u,%u,%u,%d,%d,%d,%d:%08x",
                        static_cast<unsigned>(list[i]), unsigned{picture.advance}, unsigned{picture.width},
                        unsigned{picture.height}, int{picture.left}, int{picture.top}, int{picture.leftMoved},
                        int{picture.rightMoved}, static_cast<unsigned>(core::Crc32(picture.bytes))));
    } else {
      length += static_cast<std::size_t>(
          std::snprintf(text.data() + length, text.size() - length, " %u:none", static_cast<unsigned>(list[i])));
    }
    // NOLINTEND(cppcoreguidelines-pro-type-vararg)
    if (++onLine == 4 || i + 1 == list.size()) {
      Say(host, "%.24s glyphs:%s", name, text.data());
      length = 0;
      onLine = 0;
      if (host.rest != nullptr && i % 100 < 5) {
        host.rest();
      }
    }
  }
}

// Draws each glyph of `list` whole before the next.
Drawn OneAtATime(const RenderCheckHost& host, FT_Face face, std::span<const FT_UInt> list, bool lineUpStems,
                 GlyphWork& work) noexcept {
  Drawn drawn;
  drawn.times.now = host.nowUs;
  Picture picture;
  const RenderCheckHost::CacheCounts cache = CacheOf(host);
  const std::uint64_t start = host.nowUs();
  for (const FT_UInt index : list) {
    picture.leftMoved = 0;
    picture.rightMoved = 0;
    if (DrawGlyph(face, index, lineUpStems, picture, work, &drawn.times) != DrawStatus::kDrawn) {
      drawn.failed += 1;
      continue;
    }
    drawn.glyphs += 1;
    drawn.checksum += ChecksumOf(picture);
  }
  drawn.us = host.nowUs() - start;
  const RenderCheckHost::CacheCounts after = CacheOf(host);
  drawn.codeMisses = after.codeMisses - cache.codeMisses;
  drawn.dataMisses = after.dataMisses - cache.dataMisses;
  return drawn;
}

// Draws the glyphs of `list` in batches of `batchSize`, a step at a time.
Drawn InBatches(const RenderCheckHost& host, FT_Face face, std::span<const FT_UInt> list, bool lineUpStems,
                std::size_t batchSize, GlyphBatch& batch, GlyphWork& work) noexcept {
  Drawn drawn;
  drawn.times.now = host.nowUs;
  Picture picture;
  const RenderCheckHost::CacheCounts cache = CacheOf(host);
  const std::uint64_t start = host.nowUs();
  for (std::size_t first = 0; first < list.size(); first += batchSize) {
    batch.Clear();
    const RenderCheckHost::CacheCounts beforeHints = CacheOf(host);
    const std::uint64_t before = host.nowUs();
    for (std::size_t i = first; i < first + batchSize && i < list.size(); ++i) {
      batch.Hint(face, list[i]);
    }
    const std::uint64_t hinted = host.nowUs();
    const RenderCheckHost::CacheCounts afterHints = CacheOf(host);
    drawn.hintCodeMisses += afterHints.codeMisses - beforeHints.codeMisses;
    drawn.hintDataMisses += afterHints.dataMisses - beforeHints.dataMisses;
    if (lineUpStems) {
      batch.LineUpStems(work);
    }
    drawn.times.hinting += hinted - before;
    drawn.times.stems += host.nowUs() - hinted;
    for (std::size_t at = 0; at < batch.Size(); ++at) {
      if (batch.Render(face->glyph->library, at, picture, &drawn.times) != DrawStatus::kDrawn) {
        drawn.failed += 1;
        continue;
      }
      drawn.glyphs += 1;
      drawn.checksum += ChecksumOf(picture);
    }
  }
  drawn.us = host.nowUs() - start;
  const RenderCheckHost::CacheCounts after = CacheOf(host);
  drawn.codeMisses = after.codeMisses - cache.codeMisses;
  drawn.dataMisses = after.dataMisses - cache.dataMisses;
  return drawn;
}

void SayDrawn(const RenderCheckHost& host, const char* name, unsigned size, const char* set, const char* way,
              const Drawn& drawn) noexcept {
  const std::uint64_t glyphs = drawn.glyphs == 0 ? 1 : drawn.glyphs;
  const std::uint64_t passes = drawn.passes == 0 ? 1 : static_cast<std::uint64_t>(drawn.passes);
  Say(host,
      "%s at %u px, %s, %s: %u glyphs (%u failed), %u us a glyph (hinting %u, stems %u, rendering %u, levels %u).",
      name, size, set, way, U(drawn.glyphs / passes), U(drawn.failed / passes), U(drawn.us / glyphs),
      U(drawn.times.hinting / glyphs), U(drawn.times.stems / glyphs), U(drawn.times.rendering / glyphs),
      U(drawn.times.levels / glyphs));
  Say(host,
      "%s at %u px, %s, %s: misses a glyph in tenths: code %u, data %u (while hinting: code %u, data %u); checksum "
      "%08x%s.",
      name, size, set, way, U(drawn.codeMisses * 10 / glyphs), U(drawn.dataMisses * 10 / glyphs),
      U(drawn.hintCodeMisses * 10 / glyphs), U(drawn.hintDataMisses * 10 / glyphs),
      static_cast<unsigned>(drawn.checksum), drawn.same ? "" : " (another pass drew something else)");
}

// Draws `list` both ways, `passes` times each, and reports. Returns the sum
// of the pictures' checksums, or 0 if the ways disagree.
void TrySet(const RenderCheckHost& host, const char* name, FT_Face face, unsigned size, const char* set,
            std::span<const FT_UInt> list, int passes, std::span<const std::size_t> batchSizes) noexcept {
  const bool lineUpStems = !IsItalic(face);
  auto& counted = *static_cast<Counted*>(face->memory->user);
  // The set's outlines: how many points they have in all, and the most that
  // one has.
  std::size_t points = 0;
  std::size_t mostPoints = 0;
  FT_UInt mostAt = 0;
  for (const FT_UInt index : list) {
    if (FT_Load_Glyph(face, index, FT_LOAD_NO_HINTING) == 0 && face->glyph->format == FT_GLYPH_FORMAT_OUTLINE) {
      const auto has = static_cast<std::size_t>(face->glyph->outline.n_points);
      points += has;
      if (has > mostPoints) {
        mostPoints = has;
        mostAt = index;
      }
    }
  }
  Say(host, "%s at %u px, %s: %u glyphs with %u points, and the most in one %u (glyph %u); FreeType holds %u bytes.",
      name, size, set, U(list.size()), U(points), U(mostPoints), static_cast<unsigned>(mostAt), U(counted.now));
  counted.most = counted.now;
  GlyphWork work;
  Drawn single;
  for (int pass = 0; pass < passes; ++pass) {
    single.Add(OneAtATime(host, face, list, lineUpStems, work));
    if (host.rest != nullptr) {
      host.rest();
    }
  }
  SayDrawn(host, name, size, set, "one at a time", single);
  Say(host, "%s at %u px, %s, one at a time: FreeType held at most %u bytes, and was refused memory %u times.", name,
      size, set, U(counted.most), U(counted.refused));
  for (const std::size_t batchSize : batchSizes) {
    counted.most = counted.now;
    GlyphBatch batch;
    Drawn batched;
    for (int pass = 0; pass < passes; ++pass) {
      batched.Add(InBatches(host, face, list, lineUpStems, batchSize, batch, work));
      if (host.rest != nullptr) {
        host.rest();
      }
    }
    std::array<char, 48> way{};
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-vararg): formatting into our own buffer.
    std::snprintf(way.data(), way.size(), "batches of %u%s", U(batchSize),
                  batched.checksum == single.checksum ? "" : ", OTHER PICTURES");
    SayDrawn(host, name, size, set, way.data(), batched);
    Say(host, "%s at %u px, %s, batches of %u: FreeType held at most %u bytes, and the batch %u for its outlines.",
        name, size, set, U(batchSize), U(counted.most), U(batch.Bytes()));
  }
}

// Shuffles `list` the same way everywhere.
void Shuffle(std::vector<FT_UInt>& list) noexcept {
  std::uint32_t state = 20261222;
  for (std::size_t i = list.size(); i > 1; --i) {
    state = (state * 1664525U) + 1013904223U;
    const std::size_t other = (state >> 8U) % i;
    const FT_UInt kept = list[i - 1];
    list[i - 1] = list[other];
    list[other] = kept;
  }
}

// Whether glyph `index` of `face` has an outline with points.
bool HasPoints(FT_Face face, FT_UInt index) noexcept {
  return FT_Load_Glyph(face, index, FT_LOAD_NO_SCALE | FT_LOAD_NO_HINTING) == 0 &&
         face->glyph->format == FT_GLYPH_FORMAT_OUTLINE && face->glyph->outline.n_points > 0;
}

constexpr std::size_t kCharacters = kRenderCheckLast - kRenderCheckFirst + 1;

void TrySize(const RenderCheckHost& host, const char* name, FT_Face face, std::uint16_t size, int passes,
             const GlyphTrials& trials, bool profile) noexcept {
  std::vector<FT_UInt> ascii;
  for (std::uint32_t character = kRenderCheckFirst; character <= kRenderCheckLast; ++character) {
    ascii.push_back(FT_Get_Char_Index(face, character));
  }
  // As many glyphs at even steps through the font, each the first with
  // points from its step on.
  std::vector<FT_UInt> spread;
  const auto count = static_cast<std::size_t>(face->num_glyphs);
  const std::size_t step = count / kCharacters;
  for (std::size_t k = 0; step > 0 && k < kCharacters; ++k) {
    for (std::size_t index = k * step; index < (k + 1) * step; ++index) {
      if (HasPoints(face, static_cast<FT_UInt>(index))) {
        spread.push_back(static_cast<FT_UInt>(index));
        break;
      }
    }
  }
  if (FT_Set_Pixel_Sizes(face, 0, size) != 0) {
    Say(host, "%s at %u px: FreeType could not set the size.", name, unsigned{size});
    return;
  }
  // The hinter examines the face at its first glyph and scales what it found
  // at the first of a size, outside what the trials time.
  static_cast<void>(FT_Load_Glyph(face, FT_Get_Char_Index(face, 'n'), FT_LOAD_TARGET_LIGHT));

  if (profile && trials.profile && host.profile != nullptr) {
    const bool lineUpStems = !IsItalic(face);
    GlyphWork work;
    GlyphBatch batch;
    constexpr int kProfilePasses = 8;
    host.profile("one at a time", true);
    for (int pass = 0; pass < kProfilePasses; ++pass) {
      static_cast<void>(OneAtATime(host, face, ascii, lineUpStems, work));
    }
    host.profile("one at a time", false);
    host.profile("batches of 12", true);
    for (int pass = 0; pass < kProfilePasses; ++pass) {
      static_cast<void>(InBatches(host, face, ascii, lineUpStems, 12, batch, work));
    }
    host.profile("batches of 12", false);
    // The hinting step alone, which is most of what a batch still takes.
    host.profile("hinting alone", true);
    for (int pass = 0; pass < kProfilePasses; ++pass) {
      for (const FT_UInt index : ascii) {
        static_cast<void>(FT_Load_Glyph(face, index, FT_LOAD_TARGET_LIGHT));
      }
    }
    host.profile("hinting alone", false);
  }

  constexpr std::array<std::size_t, 1> kTwelve = {12};
  constexpr std::array<std::size_t, 2> kTwelveAndMore = {12, 32};
  if (trials.sets) {
    TrySet(host, name, face, size, "ASCII in order", ascii, passes, kTwelve);
    std::vector<FT_UInt> shuffled = ascii;
    Shuffle(shuffled);
    TrySet(host, name, face, size, "ASCII shuffled", shuffled, passes, kTwelve);
    // As many Latin characters beyond ASCII, at even steps from U+00A1 to
    // U+024F: accented letters and marks, whose glyphs lie apart in the file
    // and which the hinter treats as it treats ASCII.
    std::vector<FT_UInt> latin;
    constexpr std::uint32_t kLatinFirst = 0xA1;
    constexpr std::uint32_t kLatinLast = 0x24F;
    constexpr std::uint32_t kLatinStep = (kLatinLast - kLatinFirst + 1) / kCharacters;
    for (std::uint32_t k = 0; k < kCharacters; ++k) {
      for (std::uint32_t character = kLatinFirst + (k * kLatinStep); character < kLatinFirst + ((k + 1) * kLatinStep);
           ++character) {
        if (const FT_UInt index = FT_Get_Char_Index(face, character); index != 0) {
          latin.push_back(index);
          break;
        }
      }
    }
    TrySet(host, name, face, size, "Latin beyond ASCII in order", latin, passes, kTwelve);
    shuffled = latin;
    Shuffle(shuffled);
    TrySet(host, name, face, size, "Latin beyond ASCII shuffled", shuffled, passes, kTwelve);
  }
  if (trials.spread) {
    TrySet(host, name, face, size, "spread in order", spread, passes, kTwelve);
    std::vector<FT_UInt> shuffled = spread;
    Shuffle(shuffled);
    TrySet(host, name, face, size, "spread shuffled", shuffled, passes, kTwelve);
    // Half of each, a glyph from one and then a glyph from the other, as a
    // page's new glyphs might come.
    std::vector<FT_UInt> mixed;
    for (std::size_t i = 0; i < ascii.size() && i < shuffled.size(); i += 2) {
      mixed.push_back(ascii[i]);
      mixed.push_back(shuffled[i]);
    }
    TrySet(host, name, face, size, "ASCII and spread mixed", mixed, passes, kTwelve);
  }
  if (trials.allGlyphs) {
    std::vector<FT_UInt> all;
    all.reserve(count);
    for (std::size_t index = 0; index < count; ++index) {
      all.push_back(static_cast<FT_UInt>(index));
    }
    TrySet(host, name, face, size, "every glyph", all, passes, kTwelveAndMore);
    // The glyphs that no character of the font has, such as small capitals,
    // ligatures and other forms of figures: as many as the ASCII characters,
    // at even steps. The hinter assigns most of them to no script, and hints
    // them with its fallback. Then half of them, each after an ASCII
    // character, as a page that uses a few of them has them.
    std::vector<bool> mapped(count, false);
    FT_UInt found = 0;
    for (FT_ULong character = FT_Get_First_Char(face, &found); found != 0;
         character = FT_Get_Next_Char(face, character, &found)) {
      if (found < count) {
        mapped[found] = true;
      }
    }
    std::vector<FT_UInt> unmapped;
    for (std::size_t index = 0; index < count; ++index) {
      if (!mapped[index] && HasPoints(face, static_cast<FT_UInt>(index))) {
        unmapped.push_back(static_cast<FT_UInt>(index));
      }
    }
    std::vector<FT_UInt> some;
    for (std::size_t k = 0; k < kCharacters && unmapped.size() >= kCharacters; ++k) {
      some.push_back(unmapped[k * unmapped.size() / kCharacters]);
    }
    if (!some.empty()) {
      // HasPoints() loaded glyphs unscaled; FreeType scales again by itself.
      Say(host, "%s: %u glyphs have points and no character.", name, U(unmapped.size()));
      TrySet(host, name, face, size, "glyphs with no character", some, passes, kTwelve);
      std::vector<FT_UInt> mixed;
      for (std::size_t i = 0; i < ascii.size() && i < some.size(); i += 2) {
        mixed.push_back(ascii[i]);
        mixed.push_back(some[i]);
      }
      TrySet(host, name, face, size, "ASCII and no character mixed", mixed, passes, kTwelve);
      std::vector<FT_UInt> half;
      for (std::size_t i = 0; i < ascii.size(); i += 2) {
        half.push_back(ascii[i]);
      }
      TrySet(host, name, face, size, "half of ASCII", half, passes, kTwelve);
    }
    if (trials.list && profile) {
      GlyphWork work;
      ListGlyphs(host, name, face, all, !IsItalic(face), work);
    }
  }
}

}  // namespace

bool RunGlyphTrials(const RenderCheckHost& host, const RenderCheckFont& font, std::span<const std::uint16_t> sizes,
                    int passes, const GlyphTrials& trials) noexcept {
  Counted counted;
  counted.cap = trials.mostMemory;
  FT_MemoryRec_ memory{.user = &counted, .alloc = Allocate, .free = Free, .realloc = Reallocate};
  FT_Library library = nullptr;
  if (FT_New_Library(&memory, &library) != 0) {
    Say(host, "%s: FreeType could not start.", font.name);
    return false;
  }
  FT_Add_Default_Modules(library);
  FT_Set_Default_Properties(library);
  if (trials.plainFallback) {
    FT_UInt none = FT_AUTOHINTER_SCRIPT_NONE;
    static_cast<void>(FT_Property_Set(library, "autofitter", "fallback-script", &none));
  }
  FT_Face face = nullptr;
  if (FT_New_Memory_Face(library, font.bytes.data(), static_cast<FT_Long>(font.bytes.size()), 0, &face) != 0) {
    Say(host, "%s: FreeType could not open the font.", font.name);
    FT_Done_Library(library);
    return false;
  }
  Say(host, "%s: trials on %u bytes, %u glyphs, %s.", font.name, U(font.bytes.size()),
      static_cast<unsigned>(face->num_glyphs), IsItalic(face) ? "italic (stems are not aligned)" : "upright");
  bool first = true;
  for (const std::uint16_t size : sizes) {
    // `first` selects what a trial does at the first size only.
    TrySize(host, font.name, face, size, passes < 1 ? 1 : passes, trials, first);
    first = false;
  }
  FT_Done_Face(face);
  FT_Done_Library(library);
  return true;
}

}  // namespace bn::font_tool

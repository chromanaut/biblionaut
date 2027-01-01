#include "fonts/book_fonts.h"

#include <ft2build.h>  // IWYU pragma: keep (defines the FreeType include macros)
#include FT_FREETYPE_H
#include FT_MODULE_H
#include FT_SYSTEM_H

#include <algorithm>
#include <memory>
#include <utility>

#include "core/block_file.h"
#include "core/endian.h"
#include "core/text.h"
#include "core/utf8.h"
#include "fonts/cjk_face.h"
#include "fonts/embedded_face.h"
#include "fonts/file_capital.h"
#include "layout/paragraph_setter.h"

namespace bn::fonts {
namespace {

// The bit in a family key that restricts the family to words that need shaping.
// epub::CssFamilyKey() uses only the other 31 bits. Body text has this bit, so
// that it stays in the face that the reader chose.
constexpr std::uint32_t kScriptOnly = 0x80000000U;
constexpr std::uint16_t kCjk = 0xff;
// The values of Saved::file for the partition's regular sans, and for the
// card's CJK file.
constexpr std::uint8_t kCommonFace = 0xfd;
constexpr std::uint8_t kCardFace = 0xfe;

bool EastAsian(std::uint32_t c) {
  return (c >= 0x2e80 && c <= 0x31ff) || (c >= 0x3200 && c <= 0x9fff) || (c >= 0xac00 && c <= 0xd7af) ||
         (c >= 0xf900 && c <= 0xfaff) || (c >= 0xfe30 && c <= 0xfe4f) || (c >= 0xff01 && c <= 0xffef) ||
         (c >= 0x20000 && c < 0x32400);
}

// Returns the width of a character in CJK text: the size itself, or half of it
// for ASCII and half-width kana. Layout therefore needs no read from the card.
unsigned Cell(std::uint32_t c, unsigned pixels) {
  return c < 128 || (c >= 0xff61 && c <= 0xff9f) ? (pixels + 1) / 2 : pixels;
}

// Returns the width of a word with an East Asian character, or zero for any
// other word.
unsigned Cells(std::string_view text, unsigned pixels) {
  unsigned width = 0;
  bool found = false;
  for (std::size_t at = 0; at < text.size();) {
    const auto ch = core::CharacterAt(text, at);
    if (!ch.good || ch.codePoint >= CjkFace::kLimit) {
      return 0;
    }
    found |= EastAsian(ch.codePoint);
    width += Cell(ch.codePoint, pixels);
    at += ch.bytes;
  }
  return found ? width : 0;
}

// Returns the slot of the built-in script font for a character, counted from
// one, or kCjk for an East Asian character. Returns zero for any other
// character, such as a Latin letter.
std::uint16_t Script(std::uint32_t c) {
  if (EastAsian(c)) {
    return kCjk;
  }
  if ((c >= 0x590 && c <= 0x5ff) || (c >= 0xfb1d && c <= 0xfb4f)) {
    return 1;
  }
  // Exclude U+FEFF (zero width no-break space). Its Unicode block is Arabic,
  // but books use it in Latin text to prevent line breaks.
  if ((c >= 0x600 && c <= 0x6ff) || (c >= 0x750 && c <= 0x77f) || (c >= 0x870 && c <= 0x8ff) ||
      (c >= 0xfb50 && c <= 0xfdff) || (c >= 0xfe70 && c <= 0xfefc)) {
    return 2;
  }
  if (c >= 0x1c90 && c <= 0x1cbf) {
    c = 0x10d0;  // Georgian capitals.
  }
  for (std::size_t i = 2; i < kScripts.size(); ++i) {
    if (c >= kScripts[i].first && c <= kScripts[i].last) {
      return static_cast<std::uint16_t>(i + 1);
    }
  }
  return 0;
}

// Returns whether a character needs a font other than the reading face. The
// range from Hebrew to Sinhala includes scripts without a built-in font, such
// as Syriac, because a book can embed a font for them.
bool Complex(std::uint32_t c) { return (c >= 0x530 && Script(c) != 0) || (c >= 0x590 && c <= 0xdff); }
bool NeedsShaping(std::string_view text) {
  for (std::size_t at = 0; at < text.size();) {
    const auto ch = core::CharacterAt(text, at);
    if (Complex(ch.codePoint)) {
      return true;
    }
    at += ch.bytes;
  }
  return false;
}

bool Space(char ch) { return layout::ParagraphSetter::IsSpace(ch) || ch == '\n'; }

void* Resize(FT_Memory m, void* p, long n) {
  const auto& memory = *static_cast<ShapeMemory*>(m->user);
  return n < 0 ? nullptr : memory.resize(memory.context, p, static_cast<std::size_t>(n));
}

FT_MemoryRec_ AllocatorFor(ShapeMemory& memory) {
  FT_MemoryRec_ allocator{.user = &memory,
                          .alloc = [](FT_Memory m, long n) { return Resize(m, nullptr, n); },
                          .free = [](FT_Memory m, void* p) { Resize(m, p, 0); },
                          .realloc = [](FT_Memory m, long, long n, void* p) { return Resize(m, p, n); }};
  return allocator;
}

bool CapitalFromFile(ShapeMemory memory, std::span<const std::uint8_t> data, layout::CapitalJob& job) {
  auto allocator = AllocatorFor(memory);
  FT_Library library = nullptr;
  if (data.empty() || FT_New_Library(&allocator, &library) != 0) {
    return false;
  }
  FT_Add_Default_Modules(library);
  FT_Face face = nullptr;
  const bool ok = FT_New_Memory_Face(library, data.data(), static_cast<FT_Long>(data.size()), 0, &face) == 0 &&
                  ProcessCapital(face, job);
  if (face) {
    FT_Done_Face(face);
  }
  FT_Done_Library(library);
  return ok;
}

// Packs FreeType's grays into a two-bit bitmap in `storage`.
bool Pack(FT_GlyphSlot slot, draw::Glyph& glyph, draw::PageInk& storage) {
  const auto& bitmap = slot->bitmap;
  if (bitmap.width == 0 || bitmap.rows == 0) {
    return true;
  }
  if (bitmap.width > 255 || bitmap.rows > 255 || bitmap.pitch < 0 || bitmap.pixel_mode != FT_PIXEL_MODE_GRAY ||
      !std::in_range<std::int8_t>(slot->bitmap_left) || !std::in_range<std::int8_t>(slot->bitmap_top)) {
    return false;
  }
  const auto n = draw::PictureBytes(bitmap.width, bitmap.rows);
  const auto bytes = storage.Take(n);
  if (bytes.empty()) {
    return false;
  }
  glyph.width = static_cast<std::uint8_t>(bitmap.width);
  glyph.height = static_cast<std::uint8_t>(bitmap.rows);
  glyph.top = static_cast<std::int8_t>(slot->bitmap_top);
  glyph.left = static_cast<std::int8_t>(slot->bitmap_left);
  std::ranges::fill(bytes, std::uint8_t{0});
  unsigned i = 0;
  for (unsigned y = 0; y < bitmap.rows; ++y) {
    for (unsigned x = 0; x < bitmap.width; ++x, ++i) {
      const unsigned sample = bitmap.buffer[y * static_cast<unsigned>(bitmap.pitch) + x];
      bytes[i / 4] |= static_cast<std::uint8_t>(((sample + 42U) / 85U) << (6U - 2U * (i % 4)));
    }
  }
  glyph.picture = bytes;
  return true;
}
}  // namespace

bool BookFonts::UseFlash(core::ByteMap& map, FontSources::Flash& flash) noexcept {
  using Pack = draw::BuiltinFace;
  if (!sources_.UseFlash(map, flash)) {
    return false;
  }
  const auto header = map.Map(0, 16);
  const bool room = !header.empty() && core::LoadLe32(header, 8) <= Pack::kScriptsAt;
  map.Unmap(header);
  if (room) {
    std::size_t at = Pack::kScriptsAt;
    for (std::size_t i = 0; i < kScripts.size(); ++i) {
      const auto end = at + FontSources::kSector * kScripts[i].sectors;
      faces_[kFiles + i].source = FontSources::Script(map, at, end, scriptChecksum_);
      at = end;
    }
  }
  return true;
}

std::span<const BookFonts::Fragment> BookFonts::InterfaceLine(std::string_view text) noexcept {
  if (scriptChecksum_ == 0 || Opening() || text.size() > text_.size() || !NeedsShaping(text)) {
    return {};
  }
  BeginLine(false);
  bool found = false;
  for (std::size_t at = 0; at < text.size();) {
    const auto ch = core::CharacterAt(text, at);
    if (!ch.good) {
      return {};
    }
    const auto script = Script(ch.codePoint);
    found |= script != 0;
    // The title's own text and the ellipsis after it can have different
    // directions, so keep the ellipsis in a separate fragment.
    const auto boundary = static_cast<std::uint8_t>(ch.codePoint == 0x2026);
    if (!Append({text.substr(at, ch.bytes), script, boundary})) {
      return {};
    }
    at += ch.bytes;
  }
  return found ? FinishLine(true) : std::span<const Fragment>{};
}

bool BookFonts::HasCjk() noexcept {
  if (!cjk_) {
    cjk_ = CjkFace::Available(card_);
  }
  return *cjk_;
}

void BookFonts::OpenBook(std::string_view path) noexcept {
  if (!path.empty()) {
    cjk_.reset();
    HasCjk();
  }
  // The panel can still show bitmaps of the old book, so keep them until
  // ClearPage(). Invalidate only their file numbers, so that no word of the new
  // book uses them.
  for (std::size_t i = 0; i < savedCount_; ++i) {
    At(i).file = UINT8_MAX;
  }
  for (auto& item : widths_) {
    item.bytes = 0;
  }
  current_.reset();
  count_ = 0;
  if (loader_) {
    worker_.ReleaseLoader();
    loader_ = nullptr;
  }
  sources_.Reset();
  if (!path.empty()) {
    loader_ = worker_.BorrowLoader();
    if (loader_) {
      loader_->scanning = loader_->file.Open(card_, path, core::OpenMode::kRead) == core::StorageStatus::kOk &&
                          loader_->zip.Open(loader_->file) == epub::ZipStatus::kOk;
    }
  }
}

bool BookFonts::StepOpen() noexcept {
  if (!loader_) {
    return false;
  }
  auto& job = *loader_;
  if (job.scanning) {
    job.scanning = job.scan.Step(job.file, job.zip, job.reader, job.candidates);
    return true;
  }
  if (job.transfer) {
    if (!job.transfer->Step()) {
      const auto source = job.transfer->Result();
      if (source.size != 0) {
        faces_[count_++] = {source, job.family, job.style};
      }
      job.transfer.reset();
    }
    return true;
  }
  if (job.candidate < job.scan.Count()) {
    const auto& candidate = job.candidates[job.candidate];
    epub::ZipEntry entry;
    const auto status = job.zip.FindStep({candidate.path.data(), candidate.length}, job.search, entry);
    if (status == epub::ZipStatus::kMore) {
      return true;
    }
    ++job.candidate;
    job.search = {};
    if (status == epub::ZipStatus::kOk) {
      job.family = candidate.family;
      job.style =
          static_cast<std::uint8_t>((candidate.bold ? draw::kBold : 0U) | (candidate.italic ? draw::kItalic : 0U));
      job.transfer.emplace(sources_, job.file, job.reader, &entry, job.scratch);
    }
    return true;
  }
  // A book cannot name these files. Its own URLs refer only to files in its
  // ZIP.
  static constexpr std::array<std::string_view, 3> kPaths{"/fonts/NotoNaskhArabic-Regular.ttf",
                                                          "/fonts/NotoSansDevanagari-Regular.ttf",
                                                          "/fonts/NotoSansHebrew-Regular.ttf"};
  if (count_ < kFiles && job.card < kPaths.size()) {
    job.zip.Close();
    job.file.Close();
    if (job.file.Open(card_, kPaths[job.card++], core::OpenMode::kRead) == core::StorageStatus::kOk) {
      job.family = job.style = 0;
      job.transfer.emplace(sources_, job.file, job.reader, nullptr, job.scratch);
    }
    return true;
  }
  worker_.ReleaseLoader();
  loader_ = nullptr;
  return false;
}

std::uint32_t BookFonts::Select(std::uint32_t key, bool body) const noexcept {
  if (key != 0 && key < kScriptOnly) {
    for (const auto& face : std::span(faces_).first(count_)) {
      if (face.family == key) {
        return body ? key | kScriptOnly : key;
      }
    }
  }
  return 0;
}

layout::ShapedWord BookFonts::Shape(std::string_view text, std::uint32_t family, draw::FaceId id, std::uint16_t pixels,
                                    bool draw) noexcept {
  if (!Available() || Opening() || text.empty() || pixels == 0 || pixels > 128 ||
      ((family == 0 || (family & kScriptOnly) != 0) && !NeedsShaping(text))) {
    return {};
  }
  interface_ = id.family.kind == draw::FaceRole::kUi;
  if (!draw && (interface_ || !Active()) && NeedsShaping(text)) {
    if (const auto width = Cells(text, pixels); width != 0 && width <= UINT16_MAX && HasCjk()) {
      return {static_cast<std::uint16_t>(width), {}, true};
    }
  }
  // No text style has this bit, so the interface's labels have separate entries
  // in widths_.
  if (interface_) {
    id.style = 0x80U;
  }
  const auto key = static_cast<std::uint32_t>(core::TextHash(text)) ^ family ^ pixels ^ id.style;
  auto& cached = widths_[key % widths_.size()];
  if (!draw && cached.bytes == text.size() && cached.family == family && cached.style == id.style &&
      cached.size == pixels && std::string_view(cached.text.data(), cached.bytes) == text) {
    return {cached.pixels, {}, true};
  }
  input_ = text;
  family_ = family & ~kScriptOnly;
  style_ = id.style;
  pixels_ = pixels;
  draw_ = draw;
  result_ = {};
  task_ = Task::kWord;
  worker_.Execute(*this);
  input_ = {};
  if (draw && result_.ready && result_.pixels != 0 && result_.ink.empty()) {
    ++unpainted_;
  }
  if (result_.ready && text.size() <= cached.text.size()) {
    std::ranges::copy(text, cached.text.begin());
    cached.bytes = static_cast<std::uint8_t>(text.size());
    cached.size = pixels;
    cached.style = id.style;
    cached.family = family;
    cached.pixels = result_.pixels;
  }
  return result_;
}

bool BookFonts::CapitalWork(layout::CapitalJob& job, std::uint32_t family) noexcept {
  if (Opening() || !Available() || capital_) {
    return false;
  }
  if (job.action == layout::CapitalJob::Action::kMeasure) {
    if (job.text.empty() || (Select(family, false) == 0 && !NeedsShaping(job.text))) {
      return false;
    }
  } else if (job.action != layout::CapitalJob::Action::kPaint || job.capital.external == 0 ||
             job.capital.external > faces_.size()) {
    return false;
  }
  capital_ = &job;
  input_ = job.text;
  family_ = family;
  style_ = job.capital.face.style;
  interface_ = false;
  task_ = Task::kWord;
  draw_ = false;
  result_ = {};
  worker_.Execute(*this);
  input_ = {};
  capital_ = nullptr;
  return result_.ready;
}

void BookFonts::Prepare(ShapeMemory memory, std::span<PositionedGlyph> glyphs) noexcept {
  if (capital_ && capital_->action == layout::CapitalJob::Action::kPaint) {
    current_.reset();
    const FontSources::View file(faces_[capital_->capital.external - 1].source);
    result_.ready = CapitalFromFile(memory, file.Bytes(), *capital_);
    return;
  }
  const bool complex = NeedsShaping(input_);
  // Priorities 0 and 1 are the named family in the word's style and in regular.
  // Priorities 2 and 3 are the other loaded fonts, for words that need shaping.
  // Priority 4 is the CJK file, and then the built-in font for the word's
  // script.
  const auto script = Script(core::CharacterAt(input_, 0).codePoint);
  for (unsigned priority = interface_ ? 4U : 0U; priority <= 4; ++priority) {
    const bool builtin = priority == 4;
    if (builtin && complex && !capital_) {
      if (const auto width = Cells(input_, pixels_); width != 0 && width <= UINT16_MAX && HasCjk()) {
        result_.pixels = static_cast<std::uint16_t>(width);
        result_.ready = true;
        if (draw_) {
          DrawCjk(memory, glyphs);
        }
        return;
      }
    }
    if (builtin && (script == 0 || script == kCjk)) {
      break;
    }
    // In CSS, the last of several rules for a family and a style applies, so
    // search a named family from the last font.
    for (std::size_t at = 0; at < (builtin ? 1U : count_); ++at) {
      const auto i = builtin ? kFiles + script - 1 : (priority < 2 ? count_ - 1 - at : at);
      const auto& face = faces_[i];
      const bool named = family_ != 0 && face.family == family_;
      if (!named && !complex) {
        continue;
      }
      if (face.style != style_ && face.style != 0) {
        continue;
      }
      if (!builtin && priority != (named ? 0U : 2U) + (face.style == style_ ? 0U : 1U)) {
        continue;
      }
      if (face.source.size == 0) {
        continue;
      }
      if (current_ && currentFile_ != i) {
        current_.reset();
      }
      if (!current_) {
        current_.emplace(face.source);
        currentFile_ = i;
      }
      const auto data = current_->Bytes();
      if (data.empty()) {
        current_.reset();
        continue;
      }
      if (capital_) {
        result_.ready = CapitalFromFile(memory, data, *capital_);
        current_.reset();
        if (result_.ready) {
          capital_->capital.external = static_cast<std::uint8_t>(i + 1);
          return;
        }
        continue;
      }
      const auto line = ShapeLine(memory, data, pixels_, input_, 0, input_.size(), glyphs);
      if (line.status != ShapeStatus::kOk || line.advance < 0 || line.advance > 16383 * 64) {
        current_.reset();
        continue;
      }
      result_.pixels = static_cast<std::uint16_t>((line.advance + 32) / 64);
      if (draw_) {
        worker_.OfferGlyphSpace(line.count);
        if (Draw(memory, i, data, glyphs.first(line.count))) {
          result_.ink = std::span(ink_).first(line.count);
        }
      }
      if (data.size() > draw::BuiltinFace::kPageBytes) {
        current_.reset();
      }
      result_.ready = true;
      return;
    }
  }
  if (complex && !capital_ && !interface_) {
    current_.reset();
    const auto before = savedCount_;
    const auto mark = *storage_;
    Mixed(memory, glyphs);
    // If Mixed() could not draw a part, free the bitmaps of the other parts.
    // The word keeps its width.
    if (result_.ink.empty()) {
      savedCount_ = before;
      *storage_ = mark;
    }
  }
}

// A script font can lack ASCII digits and punctuation, so a word can need two
// fonts. Mixed() shapes each part with the whole word as its context. A
// combining mark or a join control belongs to the part of the character before
// it.
void BookFonts::Mixed(ShapeMemory memory, std::span<PositionedGlyph> glyphs) noexcept {
  struct Part {
    std::uint16_t begin, end, script;
  };
  std::array<Part, 16> parts{};
  std::array<std::uint16_t, 4 * kWord> positions{};
  if (input_.size() > positions.size()) {
    return;
  }
  std::size_t count = 0;
  core::ByteMap* partition = nullptr;
  for (std::size_t at = 0; at < input_.size();) {
    const auto ch = core::CharacterAt(input_, at);
    const auto c = ch.codePoint;
    auto script = Script(c);
    if (!ch.good || script == kCjk) {
      return;
    }
    if (count != 0 && (c == 0x200c || c == 0x200d || (c >= 0x300 && c <= 0x36f))) {
      script = parts[count - 1].script;
    }
    if (count == 0 || script != parts[count - 1].script) {
      if (count == parts.size()) {
        return;
      }
      if (script != 0) {
        partition = faces_[kFiles + script - 1].source.partition;
        if (!partition) {
          return;
        }
      }
      parts[count++] = {static_cast<std::uint16_t>(at), 0, script};
    }
    at += ch.bytes;
    parts[count - 1].end = static_cast<std::uint16_t>(at);
  }
  if (!partition || count < 2 || !VisualPositions(memory, input_, false, positions)) {
    return;
  }
  const auto runs = std::span(parts).first(count);
  std::ranges::sort(runs, {}, [&](const Part& part) { return positions[part.begin]; });
  std::size_t used = 0;
  std::int32_t advance = 0;
  bool paint = draw_;
  if (paint) {
    // The number of glyphs is known only after the last part, so reserve space
    // for the most that a word can have.
    worker_.OfferGlyphSpace(kWord);
  }
  for (const auto& part : runs) {
    const auto append = [&](std::size_t index, std::span<const std::uint8_t> data) {
      const auto line = ShapeLine(memory, data, pixels_, input_, part.begin, part.end, glyphs.subspan(used));
      if (line.status != ShapeStatus::kOk || line.advance < 0 || line.advance > 16383 * 64 - advance) {
        return false;
      }
      if (paint) {
        paint = Draw(memory, index, data, glyphs.subspan(used, line.count), used, advance);
      }
      used += line.count;
      advance += line.advance;
      return true;
    };
    if (part.script != 0) {
      const auto index = kFiles + part.script - 1;
      const FontSources::View file(faces_[index].source);
      if (!append(index, file.Bytes())) {
        return;
      }
    } else {
      draw::BuiltinFace common;
      if (!worker_.OpenCommon(common, *partition) ||
          !append(kCommonFace, draw::BuiltinFace::MappedFont(common).Bytes())) {
        return;
      }
    }
  }
  result_.pixels = static_cast<std::uint16_t>((advance + 32) / 64);
  if (paint) {
    result_.ink = std::span(ink_).first(used);
  }
  result_.ready = true;
}

void BookFonts::DrawCjk(ShapeMemory memory, std::span<PositionedGlyph> glyphs) noexcept {
  std::size_t n = 0;
  std::int32_t advance = 0;
  for (std::size_t at = 0; at < input_.size();) {
    if (n == glyphs.size()) {
      return;
    }
    const auto ch = core::CharacterAt(input_, at);
    const auto by = static_cast<std::int32_t>(64 * Cell(ch.codePoint, pixels_));
    glyphs[n++] = {ch.codePoint, static_cast<std::uint32_t>(at), advance, 0, by};
    advance += by;
    at += ch.bytes;
  }
  worker_.OfferGlyphSpace(n);
  if (Draw(memory, kCardFace, {}, glyphs.first(n))) {
    result_.ink = std::span(ink_).first(n);
  }
}

bool BookFonts::Draw(ShapeMemory memory, std::size_t file, std::span<const std::uint8_t> data,
                     std::span<const PositionedGlyph> glyphs, std::size_t offset, std::int32_t origin) noexcept {
  auto allocator = AllocatorFor(memory);
  FT_Library library = nullptr;
  FT_Face face = nullptr;
  std::optional<CjkFace> cardFace;
  void* buffer = nullptr;
  const auto before = savedCount_;
  const auto mark = *storage_;
  const auto render = [&] {
    std::int32_t advance = 0;
    for (std::size_t i = 0; i < glyphs.size(); ++i) {
      const auto& g = glyphs[i];
      auto slot = std::size_t{0};
      while (slot < savedCount_ && (At(slot).file != file || At(slot).pixels != pixels_ || At(slot).index != g.glyph)) {
        ++slot;
      }
      if (slot == savedCount_) {
        if (slot == kPictures) {
          return false;
        }
        if (!library) {
          if (FT_New_Library(&allocator, &library) != 0) {
            return false;
          }
          FT_Add_Default_Modules(library);
          if (file == kCardFace) {
            constexpr std::size_t kBuffer = 2048;
            buffer = memory.resize(memory.context, nullptr, kBuffer);
            if (!buffer) {
              return false;
            }
            cardFace.emplace(std::span(static_cast<std::uint8_t*>(buffer), kBuffer));
          } else if (FT_New_Memory_Face(library, data.data(), static_cast<FT_Long>(data.size()), 0, &face) != 0 ||
                     FT_Set_Pixel_Sizes(face, 0, pixels_) != 0) {
            return false;
          }
        }
        if (cardFace && !cardFace->Select(card_, library, g.glyph, pixels_, face)) {
          return false;
        }
        const auto index = cardFace ? FT_Get_Char_Index(face, g.glyph) : g.glyph;
        if (FT_Load_Glyph(face, index, FT_LOAD_NO_HINTING) != 0 ||
            FT_Render_Glyph(face->glyph, FT_RENDER_MODE_LIGHT) != 0) {
          return false;
        }
        draw::Glyph picture{};
        if (slot % 4 == 0) {
          blocks_[slot / 4] = storage_->Create<Block>();
          if (!blocks_[slot / 4]) {
            return false;
          }
        }
        if (!Pack(face->glyph, picture, *storage_)) {
          return false;
        }
        At(savedCount_++) = {picture.picture.data(),
                             g.glyph,
                             picture.width,
                             picture.height,
                             picture.left,
                             picture.top,
                             static_cast<std::uint8_t>(pixels_),
                             static_cast<std::uint8_t>(file)};
      }
      const auto round = [](std::int64_t fixed) {
        return static_cast<std::int32_t>((fixed + (fixed < 0 ? -31 : 32)) / 64);
      };
      advance += g.advance;
      ink_[offset + i] = {At(slot).Glyph(slot), round(std::int64_t{origin} + g.x), round(g.y),
                          static_cast<std::uint16_t>(g.cluster), round(std::int64_t{origin} + advance)};
    }
    return true;
  };
  const bool ok = render();
  if (face) {
    FT_Done_Face(face);
  }
  if (library) {
    FT_Done_Library(library);
  }
  if (buffer) {
    cardFace.reset();
    memory.resize(memory.context, buffer, 0);
  }
  if (!ok) {
    savedCount_ = before;
    *storage_ = mark;
  }
  return ok;
}

void BookFonts::ClearPage() noexcept {
  current_.reset();
  savedCount_ = 0;
  unpainted_ = 0;
  page_ = {};
  page_.Offer(pictures_);
}
std::optional<std::uint32_t> BookFonts::Handle(const draw::Glyph& glyph) const noexcept {
  const auto slot = glyph.pictureAt ^ kHandle;
  if (slot < savedCount_ && At(slot).data == glyph.picture.data()) {
    return glyph.pictureAt;
  }
  return std::nullopt;
}
std::span<const std::uint8_t> BookFonts::Picture(std::uint32_t handle) const noexcept {
  const auto slot = handle ^ kHandle;
  if (slot < savedCount_) {
    return At(slot).Picture();
  }
  return {};
}

void BookFonts::BeginLine(bool rtl) noexcept {
  bytes_ = fragmentsUsed_ = 0;
  rtl_ = rtl;
  needsOrder_ = rtl;
}

bool BookFonts::Append(Fragment fragment) noexcept {
  if (fragment.text.size() > text_.size() - bytes_) {
    return false;
  }
  // Check first that every piece fits, so that a failure changes nothing.
  const bool continues = fragmentsUsed_ != 0 && fragments_[fragmentsUsed_ - 1].style == fragment.style &&
                         fragments_[fragmentsUsed_ - 1].marks == fragment.marks;
  std::size_t room = fragments_.size() - fragmentsUsed_;
  for (std::size_t i = 0; i < fragment.text.size(); ++i) {
    const bool split = i == 0 ? !continues || Space(fragment.text[i]) != Space(text_[bytes_ - 1])
                              : Space(fragment.text[i]) != Space(fragment.text[i - 1]);
    if (split) {
      if (room == 0) {
        return false;
      }
      --room;
    }
  }
  for (const char ch : fragment.text) {
    text_[bytes_] = ch;
    if (fragmentsUsed_ != 0 && fragments_[fragmentsUsed_ - 1].style == fragment.style &&
        fragments_[fragmentsUsed_ - 1].marks == fragment.marks && Space(ch) == Space(text_[bytes_ - 1])) {
      auto& last = fragments_[fragmentsUsed_ - 1];
      last.text = {last.text.data(), last.text.size() + 1};
    } else {
      fragments_[fragmentsUsed_++] = {{text_.data() + bytes_, 1}, fragment.style, fragment.marks};
    }
    ++bytes_;
    needsOrder_ |= static_cast<unsigned char>(ch) >= 0xd6U;
  }
  return true;
}

void BookFonts::Reorder(ShapeMemory memory) noexcept {
  std::array<std::uint16_t, kLine> positions{};
  const auto parts = std::span(fragments_).first(fragmentsUsed_);
  if (!VisualPositions(memory, {text_.data(), bytes_}, rtl_, positions)) {
    return;
  }
  std::ranges::sort(
      parts, {}, [&](const Fragment& f) { return positions[static_cast<std::size_t>(f.text.data() - text_.data())]; });
}
std::span<const BookFonts::Fragment> BookFonts::FinishLine(bool reorder) noexcept {
  if (reorder && needsOrder_ && fragmentsUsed_ > 1) {
    task_ = Task::kOrder;
    worker_.Execute(*this);
  }
  return std::span(fragments_).first(fragmentsUsed_);
}
void BookFonts::Perform(ShapeMemory memory) noexcept {
  switch (task_) {
    case Task::kWord: {
      if (capital_) {
        Prepare(memory, {});
        break;
      }
      // This array is too large for the worker's stack.
      using Word = std::array<PositionedGlyph, kWord>;
      auto* word = static_cast<Word*>(memory.resize(memory.context, nullptr, sizeof(Word)));
      if (word) {
        Prepare(memory, *std::construct_at(word));
        std::destroy_at(word);
        memory.resize(memory.context, word, 0);
      }
      break;
    }
    case Task::kOrder:
      Reorder(memory);
      break;
  }
}
}  // namespace bn::fonts

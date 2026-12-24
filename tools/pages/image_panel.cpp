#include "image_panel.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

#include "core/clock.h"
#include "core/display.h"
#include "core/trace.h"
#include "core/trace_stream.h"
#include "desktop/sim_display.h"

namespace bn::tools {

namespace {

// Records the tracer keeps; nothing reads them.
constexpr std::size_t kTraceRecords = 64;
// A face's roles and styles by name, as a preset names them (tools/font).
constexpr std::array<std::string_view, 4> kRoleNames = {"serif", "sans", "mono", "fallback"};
constexpr std::array<std::string_view, 4> kStyleNames = {"regular", "bold", "italic", "bold-italic"};
constexpr std::uint8_t kStyleBits = draw::kBold | draw::kItalic;
// The last character of the Basic Multilingual Plane, whose characters are
// the ones that a glyph can be named by.
constexpr std::uint32_t kLastOfThePlane = 0xFFFF;
// "U+" and up to six digits, and the end.
constexpr std::size_t kCharacterBytes = 9;

class SteadyClock final : public core::Clock {
 public:
  std::uint64_t NowUs() noexcept override {
    return static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch())
            .count());
  }
};

// The tool runs one task, so the lock does nothing.
class OneTask final : public core::TraceSync {
 public:
  void Lock() noexcept override {}
  void Unlock() noexcept override {}
  std::uint8_t CurrentTask() noexcept override { return 0; }
};

// The drawer's log lines go nowhere: the tool itself reports what it drew.
class Discard final : public core::ByteSink {
 public:
  bool Write(std::span<const std::uint8_t> bytes) noexcept override {
    static_cast<void>(bytes);
    return true;
  }
};

// A panel that keeps what it is shown. It is never busy: it accepts all of a
// picture's strips at its first turn, and the picture is then on the panel.
class KeepingDisplay final : public core::Display {
 public:
  explicit KeepingDisplay(const ImagePanel& panel)
      : panel_(panel), levels_(std::size_t{panel.width} * panel.height, 3) {}

  core::DisplaySize Size() const noexcept override {
    return {.width = panel_.width, .height = panel_.height, .cornerRadius = panel_.cornerRadius};
  }
  std::uint32_t Levels() const noexcept override { return panel_.levels; }
  bool Start() noexcept override { return true; }
  bool Show(core::PanelPicture& picture, core::RefreshMode mode, std::uint64_t restAfterUs) noexcept override {
    static_cast<void>(restAfterUs);
    if (picture_ != nullptr) {
      return false;
    }
    picture_ = &picture;
    report_ = {.mode = mode};
    return true;
  }
  void Tick(std::uint64_t untilUs) noexcept override {
    static_cast<void>(untilUs);
    if (picture_ == nullptr) {
      return;
    }
    core::PanelPicture& picture = *picture_;
    picture.RefreshStarted();
    for (std::size_t i = 0; i < picture.StripCount() && !failed_; ++i) {
      Keep(picture, i);
    }
    if (!failed_) {
      picture.OnThePanel();
    }
    picture_ = nullptr;
  }
  bool Busy() const noexcept override { return false; }
  bool WorkWaiting() const noexcept override { return picture_ != nullptr; }
  bool Holding() const noexcept override { return picture_ != nullptr; }
  bool Abandon() noexcept override {
    const bool held = picture_ != nullptr;
    picture_ = nullptr;
    return held;
  }
  void Hurry() noexcept override {}
  bool Failed() const noexcept override { return failed_; }
  const core::ShowReport& LastShow() const noexcept override { return report_; }
  bool Sleep() noexcept override { return true; }

  // What it shows: each pixel's level, 0 for black to 3 for white.
  const std::vector<std::uint8_t>& Shown() const noexcept { return levels_; }

 private:
  // Copies strip `index` of `picture`, with each pixel at the level the
  // panel shows it: on a panel of two levels, the darker two of the four
  // levels become black and the lighter two white.
  void Keep(core::PanelPicture& picture, std::size_t index) {
    const core::PanelRect rect = picture.StripRect(index);
    const std::uint32_t levels = picture.Levels();
    const std::uint32_t bits = core::BitsPerPixel(levels);
    const std::span<const std::uint8_t> strip = picture.Strip(index);
    const std::size_t rowBytes = core::PixelRowBytes(rect.columns, levels);
    if (bits == 0 || strip.size() < rowBytes * rect.rows || rect.firstRow + rect.rows > panel_.height ||
        rect.firstColumn + rect.columns > panel_.width) {
      failed_ = true;
      return;
    }
    const std::uint32_t most = levels - 1;
    for (std::size_t y = 0; y < rect.rows; ++y) {
      for (std::size_t x = 0; x < rect.columns; ++x) {
        const std::size_t bit = x * bits;
        const std::uint32_t byte = strip[(y * rowBytes) + (bit / 8)];
        const std::uint32_t level = (byte >> (8 - bits - (bit % 8))) & ((1U << bits) - 1);
        // Scales to four levels, then to the levels that the panel shows.
        std::uint32_t shown = (level * 3 + (most / 2)) / most;
        if (panel_.levels == 2) {
          shown = shown >= 2 ? 3 : 0;
        }
        levels_[((rect.firstRow + y) * panel_.width) + rect.firstColumn + x] = static_cast<std::uint8_t>(shown);
      }
    }
  }

  ImagePanel panel_;
  std::vector<std::uint8_t> levels_;
  core::PanelPicture* picture_ = nullptr;
  core::ShowReport report_;
  bool failed_ = false;
};

}  // namespace

// The parts of a desk, in the order in which each needs those before it.
struct ImageDesk::Parts {
  Parts(const ImagePanel& panel, const draw::FontImage& fonts)
      : imagePanel(panel), display(panel), glyphs(display, clock, fonts) {}

  ImagePanel imagePanel;
  SteadyClock clock;
  OneTask sync;
  Discard sink;
  std::array<core::TraceRecord, kTraceRecords> records{};
  core::Tracer tracer{records, clock, sync};
  core::TraceStream stream{tracer, sink};
  KeepingDisplay display;
  reader::GlyphPanel glyphs;
};

ImageDesk::ImageDesk(const ImagePanel& panel, const draw::FontImage& fonts)
    : parts_(std::make_unique<Parts>(panel, fonts)) {}

ImageDesk::~ImageDesk() = default;

bool ImageDesk::Start() { return parts_->glyphs.Start(); }

core::Clock& ImageDesk::Clock() { return parts_->clock; }

core::TraceStream& ImageDesk::Stream() { return parts_->stream; }

reader::GlyphPanel& ImageDesk::Glyphs() { return parts_->glyphs; }

bool ImageDesk::Show(PanelImage& image, std::string& error) {
  reader::GlyphPanel& glyphs = parts_->glyphs;
  glyphs.Show(reader::GlyphPanel::Change::kAnew);
  for (;;) {
    const reader::GlyphPanel::Turn turn = glyphs.Tick(parts_->clock.NowUs() + 1000000, false);
    if (turn == reader::GlyphPanel::Turn::kShown) {
      break;
    }
    if (turn == reader::GlyphPanel::Turn::kFailed || turn == reader::GlyphPanel::Turn::kIdle) {
      error = "the glyph panel could not show the page";
      return false;
    }
  }
  image.panel = parts_->imagePanel;
  image.levels = parts_->display.Shown();
  image.glyphs.assign(glyphs.Glyphs().begin(), glyphs.Glyphs().end());
  image.glyphsLeftOut = glyphs.LeftOut();
  return true;
}

std::vector<std::uint8_t> PanelPng(const PanelImage& image) {
  return hw::EncodeFourLevelPng({.width = image.panel.width, .height = image.panel.height}, image.levels);
}

namespace {

// A glyph of the image that is placed on a page: its face in words, the glyph
// itself, and the lowest character that the face draws it for, if there is one.
struct KnownGlyph {
  std::string face;
  std::uint32_t size = 0;
  draw::Glyph glyph;
  std::optional<std::uint32_t> character;
};

// Which glyph of the image each of `glyphs` is, in order; none for whatever
// else is placed, and for a glyph whose picture is not in the image.
std::vector<std::optional<KnownGlyph>> FindGlyphs(const draw::FontImage& fonts,
                                                  std::span<const reader::GlyphPanel::Placed> glyphs) {
  using Kind = reader::GlyphPanel::Placed::Kind;
  // Which glyph of which face each picture of the image belongs to, keyed
  // by where the picture begins in the image, which is what a placed glyph
  // records of its glyph.
  struct Known {
    std::size_t face = 0;
    std::uint32_t index = 0;
  };
  std::map<std::uint32_t, Known> byPicture;
  for (std::size_t face = 0; face < fonts.Faces(); ++face) {
    const draw::Face one = fonts.FaceAt(face);
    for (std::uint32_t index = 0; index < one.Glyphs(); ++index) {
      draw::Glyph glyph;
      if (one.GlyphAt(index, glyph) && !glyph.picture.empty()) {
        byPicture.try_emplace(glyph.pictureAt, Known{.face = face, .index = index});
      }
    }
  }
  // The page's glyphs that have no character yet, by face, and the lowest
  // character that each face draws each of them for. The search of a face ends
  // once each of its glyphs has one.
  std::map<std::size_t, std::set<std::uint32_t>> wanted;
  for (const reader::GlyphPanel::Placed& placed : glyphs) {
    if (const auto found = byPicture.find(placed.picture); placed.kind == Kind::kGlyph && found != byPicture.end()) {
      wanted[found->second.face].insert(found->second.index);
    }
  }
  std::map<std::pair<std::size_t, std::uint32_t>, std::uint32_t> characters;
  for (auto& [face, indices] : wanted) {
    const draw::Face one = fonts.FaceAt(face);
    for (std::uint32_t character = 0; character <= kLastOfThePlane && !indices.empty(); ++character) {
      draw::Glyph glyph;
      if (one.Find(character, glyph) && indices.erase(glyph.index) != 0) {
        characters.emplace(std::pair{face, glyph.index}, character);
      }
    }
  }
  std::vector<std::optional<KnownGlyph>> known(glyphs.size());
  for (std::size_t i = 0; i < glyphs.size(); ++i) {
    const auto found = byPicture.find(glyphs[i].picture);
    if (glyphs[i].kind != Kind::kGlyph || found == byPicture.end()) {
      continue;
    }
    const draw::Face one = fonts.FaceAt(found->second.face);
    const std::size_t role = std::to_underlying(one.Role());
    const std::size_t style = std::size_t{one.Style()} & std::size_t{kStyleBits};
    KnownGlyph& glyph = known[i].emplace();
    glyph.face = (role < kRoleNames.size() ? std::string(kRoleNames.at(role)) : "role " + std::to_string(role)) + " " +
                 std::string(kStyleNames.at(style)) + " " + std::to_string(one.Size());
    glyph.size = one.Size();
    static_cast<void>(one.GlyphAt(found->second.index, glyph.glyph));
    if (const auto character = characters.find({found->second.face, found->second.index});
        character != characters.end()) {
      glyph.character = character->second;
    }
  }
  return known;
}

// What GlyphNames() calls something placed that is not a glyph of the image.
std::string NameOfOther(const reader::GlyphPanel::Placed& placed) {
  using Kind = reader::GlyphPanel::Placed::Kind;
  switch (placed.kind) {
    case Kind::kGlyph:
      break;
    case Kind::kStored:
      return "stored";
    case Kind::kOwn:
      return "own";
    case Kind::kInk:
      return "ink " + std::to_string(placed.ink);
    case Kind::kInvert:
      return "inverted";
  }
  return "no glyph of the image";
}

// A character of the Basic Multilingual Plane in UTF-8.
std::string Utf8(std::uint32_t character) {
  const auto last = [](std::uint32_t bits) { return static_cast<char>(0x80U | (bits & 0x3FU)); };
  if (character < 0x80) {
    return {static_cast<char>(character)};
  }
  if (character < 0x800) {
    return {static_cast<char>(0xC0U | (character >> 6U)), last(character)};
  }
  return {static_cast<char>(0xE0U | (character >> 12U)), last(character >> 6U), last(character)};
}

// A piece of text, or a rectangle, of a screen.
struct Part {
  std::int32_t left = 0;
  std::int32_t top = 0;  // Of a text, its baseline, and so is `bottom`.
  std::int32_t right = 0;
  std::int32_t bottom = 0;
  std::string kind;
  bool text = false;
  std::string words;
  std::int32_t pen = 0;  // Where a text's next glyph would go.
};

// Adds `glyph`, placed as `placed`, to the piece of text that it continues,
// the last of `parts`, or begins another with it.
void AddGlyph(std::vector<Part>& parts, const reader::GlyphPanel::Placed& placed, const KnownGlyph& known) {
  const std::int32_t pen = placed.x - known.glyph.left;
  const std::int32_t baseline = placed.y + known.glyph.top;
  const std::int32_t next = pen + ((known.glyph.advance + 2) / 4);
  const std::int32_t right = placed.x + placed.width;
  const std::string word = known.character ? Utf8(*known.character) : "[#" + std::to_string(known.glyph.index) + "]";
  const auto size = static_cast<std::int32_t>(known.size);
  if (!parts.empty() && parts.back().text && parts.back().kind == known.face && parts.back().top == baseline) {
    Part& last = parts.back();
    const std::int32_t gap = pen - last.pen;
    if (gap > -size / 2 && gap <= size) {
      last.words += (gap > size / 8 ? " " : "") + word;
      last.right = std::max(last.right, right);
      last.pen = next;
      return;
    }
  }
  parts.push_back({.left = placed.x,
                   .top = baseline,
                   .right = right,
                   .bottom = baseline,
                   .kind = known.face,
                   .text = true,
                   .words = word,
                   .pen = next});
}

// Adds a piece of a rectangle, and joins it to the pieces before it that it
// makes a larger rectangle with.
void AddArea(std::vector<Part>& parts, const reader::GlyphPanel::Placed& placed) {
  parts.push_back({.left = placed.x,
                   .top = placed.y,
                   .right = placed.x + placed.width,
                   .bottom = placed.y + placed.height,
                   .kind = NameOfOther(placed),
                   .words = {}});
  while (parts.size() > 1) {
    Part& one = parts[parts.size() - 2];
    const Part& other = parts.back();
    const bool beside = one.top == other.top && one.bottom == other.bottom && one.right == other.left;
    const bool below = one.left == other.left && one.right == other.right && one.bottom == other.top;
    if (one.text || one.kind != other.kind || (!beside && !below)) {
      return;
    }
    one.right = other.right;
    one.bottom = other.bottom;
    parts.pop_back();
  }
}

}  // namespace

std::vector<std::string> GlyphNames(const draw::FontImage& fonts, std::span<const reader::GlyphPanel::Placed> glyphs) {
  const std::vector<std::optional<KnownGlyph>> known = FindGlyphs(fonts, glyphs);
  std::vector<std::string> names;
  names.reserve(glyphs.size());
  for (std::size_t i = 0; i < glyphs.size(); ++i) {
    const std::optional<KnownGlyph>& one = known[i];
    if (!one) {
      names.push_back(NameOfOther(glyphs[i]));
      continue;
    }
    std::string name = one->face + " ";
    if (one->character) {
      std::array<char, kCharacterBytes> number{};
      std::snprintf(number.data(), number.size(), "U+%04X", static_cast<unsigned>(*one->character));
      name += number.data();
    } else {
      name += "#" + std::to_string(one->glyph.index);
    }
    names.push_back(std::move(name));
  }
  return names;
}

std::vector<std::string> PlacedParts(const draw::FontImage& fonts, std::span<const reader::GlyphPanel::Placed> glyphs) {
  const std::vector<std::optional<KnownGlyph>> known = FindGlyphs(fonts, glyphs);
  std::vector<Part> parts;
  for (std::size_t i = 0; i < glyphs.size(); ++i) {
    if (const std::optional<KnownGlyph>& one = known[i]; one) {
      AddGlyph(parts, glyphs[i], *one);
    } else {
      AddArea(parts, glyphs[i]);
    }
  }
  std::ranges::stable_sort(parts, [](const Part& one, const Part& other) {
    return std::tie(one.top, one.left, one.bottom, one.right) <
           std::tie(other.top, other.left, other.bottom, other.right);
  });
  std::vector<std::string> lines;
  lines.reserve(parts.size());
  for (const Part& part : parts) {
    std::string line = (part.text ? "text " : "area ") + std::to_string(part.left) + " " + std::to_string(part.top) +
                       " " + std::to_string(part.right) + " ";
    line += part.text ? part.kind + " |" + part.words : std::to_string(part.bottom) + " " + part.kind;
    lines.push_back(std::move(line));
  }
  return lines;
}

}  // namespace bn::tools

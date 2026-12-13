#include "page_image.h"

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <map>
#include <memory>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "core/clock.h"
#include "core/display.h"
#include "core/storage.h"
#include "core/trace.h"
#include "core/trace_stream.h"
#include "desktop/folder_storage.h"
#include "desktop/sim_display.h"
#include "reader/card_paths.h"
#include "reader/page_pictures.h"

namespace bn::tools {

namespace {

// The bytes in which the drawer makes the page's capitals, markers and lines
// of ink: as many as the book viewer has (reader::BookViewer::kLetterBytes).
constexpr std::size_t kOwnBytes = 16384;
// Where the tool caches the pictures that it makes from the EPUB, under the
// bundle's folder: where the book viewer caches them on the card.
constexpr std::string_view kPictureCache = reader::kPictureCacheFolder;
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

  core::DisplaySize Size() const noexcept override { return {.width = panel_.width, .height = panel_.height}; }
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

bool DrawPage(const PageSource& source, const ImagePanel& panel, DrawnPage& drawn, std::string& error) {
  SteadyClock clock;
  OneTask sync;
  Discard sink;
  std::array<core::TraceRecord, kTraceRecords> records{};
  core::Tracer tracer(records, clock, sync);
  core::TraceStream stream(tracer, sink);

  KeepingDisplay display(panel);
  reader::GlyphPanel glyphs(display, clock, source.fonts);
  reader::PageDrawer drawer(clock, stream, source.setting, source.measure);
  std::vector<std::uint8_t> own(kOwnBytes);
  if (!glyphs.Start() || !drawer.Start()) {
    error = "not enough memory to draw the page";
    return false;
  }
  glyphs.UseOwnPictures(own);

  // PagePictures makes the book's pictures from its EPUB, which is beside
  // the bundle with .epub in place of .bundle, and caches them under the
  // bundle's folder, where the viewer caches them on the card.
  const std::filesystem::path bundlePath(source.bundlePath);
  const std::filesystem::path folder =
      bundlePath.has_parent_path() ? bundlePath.parent_path() : std::filesystem::path(".");
  hw::FolderStorage storage(folder.string());
  if (storage.Start() != core::StorageStatus::kOk) {
    error = "cannot read the folder " + folder.string();
    return false;
  }
  reader::PagePictures pictures(storage, clock, kPictureCache, panel.levels, glyphs.PageWidth());
  std::string epubName = bundlePath.filename().string();
  if (epubName.ends_with(".bundle")) {
    epubName.resize(epubName.size() - std::string_view(".bundle").size());
  }
  pictures.Book(source.bundle, "/" + epubName + ".epub");
  glyphs.UsePictureRows(&pictures);

  drawer.Begin(source.reader, source.chapter, source.lines, {.panel = glyphs, .own = own, .pictures = pictures},
               source.margin, source.margin, source.height);
  while (!drawer.Step()) {
  }
  if (pictures.Count() != 0) {
    pictures.BeginMaking();
    while (pictures.Step()) {
    }
  }

  glyphs.Show(reader::GlyphPanel::Change::kAnew);
  for (;;) {
    const reader::GlyphPanel::Turn turn = glyphs.Tick(clock.NowUs() + 1000000, false);
    if (turn == reader::GlyphPanel::Turn::kShown) {
      break;
    }
    if (turn == reader::GlyphPanel::Turn::kFailed || turn == reader::GlyphPanel::Turn::kIdle) {
      error = "the glyph panel could not show the page";
      return false;
    }
  }

  drawn.panel = panel;
  drawn.levels = display.Shown();
  drawn.glyphs.assign(glyphs.Glyphs().begin(), glyphs.Glyphs().end());
  drawn.glyphsLeftOut = glyphs.LeftOut();
  drawn.drawerLeftOut = drawer.Left();
  drawn.pictures.clear();
  for (std::uint32_t i = 0; i < pictures.Count(); ++i) {
    const char* note = pictures.Note(i);
    drawn.pictures.push_back({.number = pictures.Number(i),
                              .width = pictures.Width(i),
                              .height = pictures.Height(i),
                              .shown = pictures.StateOf(i) == reader::PagePictures::State::kKept,
                              .note = note != nullptr ? note : ""});
  }
  return true;
}

std::vector<std::uint8_t> PagePng(const DrawnPage& drawn) {
  return hw::EncodeFourLevelPng({.width = drawn.panel.width, .height = drawn.panel.height}, drawn.levels);
}

std::vector<std::string> GlyphNames(const draw::FontImage& fonts, std::span<const reader::GlyphPanel::Placed> glyphs) {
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
  // The characters of the faces that the page's glyphs belong to, by glyph.
  std::set<std::size_t> faces;
  for (const reader::GlyphPanel::Placed& placed : glyphs) {
    if (const auto found = byPicture.find(placed.picture); !placed.own && found != byPicture.end()) {
      faces.insert(found->second.face);
    }
  }
  std::map<std::pair<std::size_t, std::uint32_t>, std::uint32_t> characters;
  for (const std::size_t face : faces) {
    const draw::Face one = fonts.FaceAt(face);
    for (std::uint32_t character = 0; character <= kLastOfThePlane; ++character) {
      draw::Glyph glyph;
      if (one.Find(character, glyph)) {
        characters.try_emplace({face, glyph.index}, character);
      }
    }
  }
  std::vector<std::string> names;
  names.reserve(glyphs.size());
  for (const reader::GlyphPanel::Placed& placed : glyphs) {
    const auto found = byPicture.find(placed.picture);
    if (placed.own || found == byPicture.end()) {
      names.emplace_back(placed.own ? "own" : "no glyph of the image");
      continue;
    }
    const draw::Face one = fonts.FaceAt(found->second.face);
    const std::size_t role = std::to_underlying(one.Role());
    const std::size_t style = std::size_t{one.Style()} & std::size_t{kStyleBits};
    std::string name = (role < kRoleNames.size() ? std::string(kRoleNames.at(role)) : "role " + std::to_string(role)) +
                       " " + std::string(kStyleNames.at(style)) + " " + std::to_string(one.Size()) + " ";
    if (const auto character = characters.find({found->second.face, found->second.index});
        character != characters.end()) {
      std::array<char, kCharacterBytes> number{};
      std::snprintf(number.data(), number.size(), "U+%04X", static_cast<unsigned>(character->second));
      name += number.data();
    } else {
      name += "#" + std::to_string(found->second.index);
    }
    names.push_back(std::move(name));
  }
  return names;
}

}  // namespace bn::tools

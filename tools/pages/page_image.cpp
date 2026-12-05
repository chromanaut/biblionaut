#include "page_image.h"

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <vector>

#include "core/clock.h"
#include "core/display.h"
#include "core/storage.h"
#include "core/trace.h"
#include "core/trace_stream.h"
#include "desktop/folder_storage.h"
#include "desktop/sim_display.h"
#include "reader/page_pictures.h"

namespace bn::tools {

namespace {

// The bytes the drawer makes the page's capitals, markers and lines of ink
// in: the book viewer's (reader::BookViewer::kLetterBytes).
constexpr std::size_t kOwnBytes = 16384;
// Where the pictures made from the EPUB are kept, in the bundle's folder:
// where the book viewer keeps them on the card.
constexpr std::string_view kPictureCache = "/.picture-cache";
// Records the tracer keeps; nothing reads them.
constexpr std::size_t kTraceRecords = 64;

class SteadyClock final : public core::Clock {
 public:
  std::uint64_t NowUs() noexcept override {
    return static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch())
            .count());
  }
};

// One task, so nothing to keep apart.
class OneTask final : public core::TraceSync {
 public:
  void Lock() noexcept override {}
  void Unlock() noexcept override {}
  std::uint8_t CurrentTask() noexcept override { return 0; }
};

// The drawer's lines of log text go nowhere: what the page came to is
// said by the tool.
class Discard final : public core::ByteSink {
 public:
  bool Write(std::span<const std::uint8_t> bytes) noexcept override {
    static_cast<void>(bytes);
    return true;
  }
};

// A panel that keeps what it is shown. It is never busy: a picture's strips
// are taken at its first turn, all of them, and it is then on the panel.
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
  // Takes strip `index` of `picture`, each pixel at the level the panel
  // shows it: on a panel of two levels, the darker two of the four black
  // and the lighter two white.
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
        // To four levels, and then to what the panel shows of them.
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
    error = "no memory to draw the page in";
    return false;
  }
  glyphs.UseOwnPictures(own);

  // The book's pictures are made from its EPUB, found beside the bundle, and
  // kept in the bundle's folder as the viewer keeps them on the card.
  const std::filesystem::path bundlePath(source.bundlePath);
  const std::filesystem::path folder =
      bundlePath.has_parent_path() ? bundlePath.parent_path() : std::filesystem::path(".");
  hw::FolderStorage storage(folder.string());
  if (storage.Start() != core::StorageStatus::kOk) {
    error = "cannot read the folder " + folder.string();
    return false;
  }
  reader::PagePictures pictures(storage, clock, kPictureCache, panel.levels, glyphs.PageWidth());
  pictures.Book(source.bundle, "/" + bundlePath.filename().string());
  glyphs.UsePictureRows(&pictures);

  drawer.Begin(source.reader, source.chapter, source.lines, {.panel = glyphs, .own = own, .pictures = pictures},
               source.margin, source.height);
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
      error = "the page could not be shown";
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

}  // namespace bn::tools

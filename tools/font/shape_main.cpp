#include <array>
#include <cstdint>
#include <cstdio>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "core/region_heap.h"
#include "epub/css.h"
#include "font/shaping_trial.h"
#include "fonts/book_fonts.h"
#include "fonts/embedded_face.h"
#include "layout/line_placer.h"
#include "support/open_zip.h"
#include "support/read_file.h"

namespace {
namespace font = bn::font_tool;
using Heap = bn::core::RegionHeap;

void* Resize(void* context, void* p, std::size_t n) {
  auto& heap = *static_cast<Heap*>(context);
  if (n != 0) {
    return heap.Resize(p, n);
  }
  if (p) {
    heap.Free(p);
  }
  return nullptr;
}

namespace layout = bn::layout;
namespace draw = bn::draw;

struct Worker final : bn::fonts::BookFonts::Worker {
  std::optional<bn::fonts::BookFonts::Loader> loading;
  bn::fonts::BookFonts::Loader* BorrowLoader() noexcept override { return &loading.emplace(); }
  void ReleaseLoader() noexcept override { loading.reset(); }
  bool ok = true;
  unsigned jobs = 0;
  void Execute(bn::fonts::BookFonts& job) noexcept override {
    ++jobs;
    std::array<std::uint8_t, 64 * std::size_t{1024}> region{};
    Heap heap(region);
    job.Perform({&heap, Resize});
    ok &= heap.LivePieces() == 0 && heap.IsConsistent() && heap.MisuseCount() == 0;
  }
};

struct Faces final : layout::RunFaceSource {
  layout::BodyRange BodySizes(draw::FamilyId) const noexcept override { return {}; }
  std::uint32_t LayoutChecksum(std::uint32_t) const noexcept override { return 0; }
  std::uint32_t Unavailable() const noexcept override { return 0; }
  layout::BodyRange RunSizes() const noexcept override { return {}; }
  draw::FaceId Resolve(draw::FaceId id) const noexcept override { return id; }
  draw::LineMetrics Metrics(draw::FaceId, std::uint16_t) noexcept override { return {}; }
  bool Placeholder(draw::FaceId, std::uint16_t, draw::Glyph&) noexcept override { return false; }
  void Prefetch(draw::FaceId, std::uint16_t, std::string_view, draw::LetterForms) noexcept override {}
  draw::Face ForRun(draw::FaceId, std::uint16_t, std::string_view, draw::LetterForms, draw::Face*) noexcept override {
    return {};
  }
};

struct Sink final : layout::GlyphSink {
  bn::fonts::BookFonts& fonts;
  explicit Sink(bn::fonts::BookFonts& f) : fonts(f) {}
  std::vector<unsigned> ids;
  bool ok = true;
  std::uint32_t last = 0;
  void OnGlyph(const draw::Glyph& glyph, std::int32_t, std::int32_t) noexcept override {
    const auto handle = fonts.Handle(glyph);
    ids.push_back(glyph.index);
    last = handle.value_or(0);
    ok &= !glyph.picture.empty() && fonts.Picture(last).data() == glyph.picture.data();
  }
  void OnStep(const Step&) noexcept override {}
  void OnPicture(std::int32_t, std::uint16_t) noexcept override { ok = false; }
};

bool CheckBook(bn::core::Storage& card, const char* indicPath) {
  Worker worker;
  std::vector<std::uint8_t> files(1024 * std::size_t{1024}), pictures(256 * std::size_t{1024});
  bn::fonts::BookFonts fonts(worker, card, files, pictures);
  fonts.OpenBook("/zip");
  while (fonts.StepOpen()) {
  }
  const auto key = bn::epub::CssFamilyKey("'DejaVu Sans', serif");
  if (fonts.Select(key, false) != key || fonts.Select(1, false) != 0 || !fonts.Active() || key == 0 ||
      fonts.Shape("123", 0, {}, 30, false).ready || !fonts.Shape("פרק", 0, {}, 30, true).ready ||
      fonts.Shape("क्षि", key, {}, 30, false).ready) {
    return false;
  }
  Faces source;
  source.UseShaper(fonts);
  layout::FaceMeasure measure;
  measure.UseRunFaces(source);
  measure.SetRunFace(0, {}, 30, key);
  unsigned total = 2U * measure.SpaceStep(0);
  for (const std::string_view word : {"פרק", "123", "ראשון"}) {
    std::array<std::uint8_t, 1> ends{static_cast<std::uint8_t>(word.size())};
    std::array<std::uint16_t, 1> widths{};
    measure.Measure(word, 0, ends, widths, {}, {});
    const auto jobs = worker.jobs;
    const auto cached = measure.Shape(0, word, false);
    if (!cached.ready || jobs != worker.jobs || widths[0] != cached.pixels * 4) {
      return false;
    }
    total += cached.pixels;
  }
  Sink sink(fonts);
  layout::LinePlacer placer(measure);
  placer.Begin(sink, 0, 0, 2);
  placer.OrderLine(true);
  placer.Add("פרק 12", 0);
  placer.Add("3 ראשון", 0);
  const auto end = placer.End(false);
  std::printf("ordinary faces=%zu measured=%u placed=%d glyphs=%zu jobs=%u\n", fonts.FaceCount(), total, end,
              sink.ids.size(), worker.jobs);
  if (end != static_cast<int>(total) || total != 210 || !sink.ok ||
      sink.ids != std::vector<unsigned>{199, 189, 209, 184, 208, 20, 21, 22, 207, 208, 204}) {
    return false;
  }
  fonts.OpenBook({});
  if (fonts.Active() || fonts.Picture(sink.last).empty() || fonts.Shape("123", key, {}, 30, false).ready) {
    return false;
  }
  fonts.ClearPage();
  if (!fonts.Picture(sink.last).empty()) {
    return false;
  }
  // Without memory for bitmaps, a word must still have its width, so that the
  // text after it does not move.
  bn::fonts::BookFonts full(worker, card, files, {});
  full.OpenBook("/zip");
  while (full.StepOpen()) {
  }
  const auto missing = full.Shape("פרק", key, {}, 30, true);
  if (!missing.ready || missing.pixels != 56 || !missing.ink.empty() || full.PageGlyphs() != 0) {
    return false;
  }
  bn::tools::OneFile sd(indicPath);
  if (sd.Start() != bn::core::StorageStatus::kOk) {
    return false;
  }
  bn::fonts::BookFonts fallback(worker, sd, files, pictures);
  fallback.OpenBook("/zip");
  while (fallback.StepOpen()) {
  }
  const auto word = fallback.Shape("क्षि", 0, {}, 30, true);
  return worker.ok && word.ready && word.ink.size() == 2 && word.ink.front().glyph.index == font::kIndic[0].glyph;
}

bool CheckSources() {
  constexpr std::string_view kCss =
      "@font-face{font-family:'Text';src:url(../old.ttf)}"
      "@font-face{font-family:Text;src:url('../new%20face.ttf') format('truetype')}"
      "@font-face{font-family:Text;src:url(bold.otf);font-weight:700;font-style:italic}"
      "@font-face{font-family:Text;src:url(https://example.org/remote.ttf)}"
      "@font-face{font-family:Text;src:url(wrong.ttf);unicode-range:U+1000-10FF}"
      "@font-face{font-family:Text;src:local(Face),url(fallback.ttf)}";
  std::array<char, 512> path{};
  const auto find = [&](bn::fonts::FaceRequest request) {
    bn::core::MemoryByteSource source({reinterpret_cast<const std::uint8_t*>(kCss.data()), kCss.size()});
    return bn::fonts::EmbeddedPath(source, "book/css/default.css", request, path);
  };
  return find({"text"}) == "book/new face.ttf" && find({"TEXT", true, true}) == "book/css/bold.otf" &&
         find({"Text", true, false}).empty() && find({"Unknown"}).empty();
}

bool Check(font::FontBytes arabic, font::FontBytes indic, font::FontBytes hebrew) {
  std::array<std::uint8_t, 96 * std::size_t{1024}> region{};
  Heap heap(region);
  const bn::fonts::ShapeMemory memory{&heap, Resize};
  std::array<bn::fonts::PositionedGlyph, 64> output{};
  bool ok = true;
  for (const auto& sample : font::Samples(arabic, indic, hebrew)) {
    const auto line =
        bn::fonts::ShapeLine(memory, sample.file, 30, sample.text, sample.begin, sample.text.size(), output);
    bool match = font::Matches(sample, line, output);
    std::uint32_t crc = 0;
    if (match) {
      match = font::RasterLine(memory, sample.file, std::span(output).first(line.count), crc) &&
              crc == sample.expectedPixels;
    }
    std::printf("%s status=%u count=%zu crc=%08x live=%u peak=%zu %s\n", sample.name,
                static_cast<unsigned>(line.status), line.count, crc, heap.LivePieces(), heap.HighWaterSinceReset(),
                match ? "PASS" : "FAIL");
    if (!match) {
      for (const auto& g : std::span(output).first(line.count)) {
        std::printf("  %u=%u @%d,%d +%d\n", g.glyph, g.cluster, g.x, g.y, g.advance);
      }
    }
    ok &= match && heap.LivePieces() == 0 && heap.IsConsistent() && heap.MisuseCount() == 0;
    if (heap.LivePieces() != 0) {
      return false;
    }
    heap.Reset();
  }
  using Status = bn::fonts::ShapeStatus;
  ok &= bn::fonts::ShapeLine(memory, indic, 30, "क्षि", 0, 12, std::span(output).first(1)).status == Status::kNoRoom;
  ok &= bn::fonts::ShapeLine(memory, indic, 30, "क्षि", 1, 12, output).status == Status::kInvalid;
  ok &= bn::fonts::ShapeLine(memory, hebrew, 30, "\xc0\x80", 0, 2, output).status == Status::kInvalid;
  ok &= bn::fonts::ShapeLine(memory, hebrew, 30, "क्षि", 0, 12, output).status == Status::kMissingGlyph;
  ok &= bn::fonts::ShapeLine(memory, hebrew.first(8), 30, "A", 0, 1, output).status == Status::kInvalid;
  std::array<std::uint8_t, 256> tiny{};
  Heap shortHeap(tiny);
  ok &= bn::fonts::ShapeLine({&shortHeap, Resize}, indic, 30, "क्षि", 0, 12, output).status == Status::kNoRoom;
  ok &= shortHeap.LivePieces() == 0 && shortHeap.IsConsistent();
  return ok && heap.LivePieces() == 0 && heap.MisuseCount() == 0 && heap.IsConsistent();
}
}  // namespace

int main(int argc, char** argv) {
  if (argc == 4 && std::string_view(argv[1]) == "--font") {
    std::vector<std::uint8_t> file;
    if (!bn::tools::ReadFile(argv[0], argv[2], file)) {
      return 1;
    }
    const std::string_view text = argv[3];
    std::array<std::uint8_t, 64 * std::size_t{1024}> workspace{};
    Heap heap(workspace);
    std::array<bn::fonts::PositionedGlyph, 256> output{};
    const auto line = bn::fonts::ShapeLine({&heap, Resize}, file, 30, text, 0, text.size(), output);
    if (line.status != bn::fonts::ShapeStatus::kOk) {
      std::fprintf(stderr, "Cannot shape this line (status %u)\n", static_cast<unsigned>(line.status));
      return 1;
    }
    for (const auto& g : std::span(output).first(line.count)) {
      std::printf("glyph=%u byte=%u x=%d y=%d advance=%d\n", g.glyph, g.cluster, g.x, g.y, g.advance);
    }
    return heap.LivePieces() != 0 ? 1 : 0;
  }
  if (argc != 4) {
    std::fprintf(
        stderr, "usage: bn-shape arabic.ttf devanagari.ttf israelsailing.epub\n       bn-shape --font file.ttf text\n");
    return 2;
  }
  std::vector<std::uint8_t> arabic, indic;
  if (!bn::tools::ReadFile(argv[0], argv[1], arabic) || !bn::tools::ReadFile(argv[0], argv[2], indic)) {
    return 1;
  }
  bn::tools::OpenZip book(argv[3]);
  if (!book.Open()) {
    return 1;
  }
  std::vector<std::uint8_t> storage(256 * std::size_t{1024});
  const auto hebrew = bn::fonts::ReadEmbeddedFace(book.entries, book.archive, "OEBPS/default.css", {"DejaVu Sans"},
                                                  book.window, storage);
  if (hebrew.empty()) {
    std::fprintf(stderr, "No matching Hebrew font in the book\n");
    return 1;
  }
  if (!Check(arabic, indic, hebrew) || !CheckSources() || !CheckBook(book.storage, argv[2])) {
    std::fprintf(stderr, "Shaping or source selection regression\n");
    return 1;
  }
  if (!bn::fonts::ReadEmbeddedFace(book.entries, book.archive, "OEBPS/default.css", {"DejaVu Sans"}, book.window,
                                   std::span(storage).first(32))
           .empty()) {
    return 1;
  }
  return 0;
}

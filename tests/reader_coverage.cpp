// Measures, on the desktop, how much of the corpus the runtime faces can draw,
// and which glyphs the paragraphs need that the pager offers before a page's
// first refresh. CTest runs one of these tests, in optimized builds only.
#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <memory>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "app/viewers.h"
#include "books/workspace.h"
#include "core/byte_map.h"
#include "core/display.h"
#include "core/endian.h"
#include "core/input.h"
#include "core/nor_flash.h"
#include "core/utf8.h"
#include "draw/builtin_face.h"
#include "draw/face_plan.h"
#include "draw/font.h"
#include "draw/glyph_store.h"
#include "epub/memory_budget.h"
#include "font/reader_measure.h"
#include "font/size_metrics.h"
#include "fonts/font_work.h"
#include "fonts/glyph_cache.h"
#include "fonts/metric_cache.h"
#include "fonts/paragraph_selection.h"
#include "fonts/runtime_face.h"
#include "layout/chapter_pager.h"
#include "layout/face_measure.h"
#include "layout/paragraph_setter.h"
#include "reader/book_viewer.h"
#include "reader_eligibility.h"
#include "ui/glyph_panel.h"
#include "viewer_fixture.h"
#ifdef BN_TEST_BOOK_FONTS
#include "fonts/book_fonts.h"
#include "shaped_book_runs.h"
#else
#include "book_runs.h"
#endif

namespace {
namespace fs = std::filesystem;
namespace font = bn::font_tool;
using bn::draw::FacePlan;
using bn::reader::BookViewer;
using bn::test::Restart;
using bn::test::viewer::Fixture;
using font::ReaderMeasure;
using Glyphs = std::set<std::uint32_t>;
using Votes = std::map<std::uint32_t, std::size_t>;
using Placed = bn::ui::GlyphPanel::Placed;

std::vector<std::uint8_t> Read(const fs::path& path) {
  std::ifstream input(path, std::ios::binary);
  return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
}

std::vector<fs::path> Books() {
  std::vector<fs::path> books;
  for (const auto& entry : fs::recursive_directory_iterator(BN_TEST_CORPUS)) {
    if (entry.path().extension() == ".epub") {
      books.push_back(entry.path());
    }
  }
  std::ranges::sort(books);
  return books;
}

struct Coverage {
  std::size_t books = 0;
  std::size_t pages = 0;
  std::size_t runtime = 0;
  std::size_t fallback = 0;
  std::size_t shaped = 0;
  std::size_t unpainted = 0;
};

// Opens a book twice. The second time it keeps the files and the flash, and
// discards every borrowed table and every bitmap in RAM. The viewer must then
// restore the position and the whole screen, with the interface and any inline
// pictures.
void CheckBook(const fs::path& path, std::vector<std::uint8_t>& pack, FT_Library library, std::size_t psram,
               Coverage& total, const std::vector<std::uint8_t>& cjk = {}, [[maybe_unused]] bool separateInk = false) {
  SCOPED_TRACE(path.filename().string());
  const auto bytes = std::span(pack).subspan(bn::draw::BuiltinFace::kStoreAt);
  std::ranges::fill(bytes, 0xff);
  bn::core::MemoryNorFlash flash(bytes);
  bn::core::MemoryByteMap map(pack, bn::draw::BuiltinFace::kPageBytes, psram == 0 ? 25 : 64);
  Fixture trial;
  trial.image = pack;
  trial.display.turn = bn::core::PanelTurn::kClockwise;
  trial.budget = bn::epub::BudgetForPsram(psram);
  if (psram == 0) {
    trial.display.Resize({.width = 800, .height = 480});
    trial.placementLimit = bn::fonts::FontBudget::kSmallReaderPlacements;
    trial.giveUpMemory = true;
  } else {
    trial.display.Resize({.width = 960, .height = 540});
  }
  trial.pageChrome = true;
  trial.margin = bn::reader::kBookMargin;
  trial.layoutDuringRefresh = []() noexcept { return false; };
  const auto book = Read(path);
  ASSERT_FALSE(book.empty());
  trial.storage.Put(Fixture::EpubOf("book"), book);
  if (!cjk.empty()) {
    trial.storage.Put("/fonts/cjk.bin", cjk);
  }

  std::string saved;
  std::vector<std::uint8_t> screen;
  Coverage sample;
#ifdef BN_TEST_BOOK_FONTS
  std::size_t peakBytes = 0;
  bn::test::SourceArea area(pack);
  if (psram == 0) {
    trial.placementLimit -= 512;  // The most placements that the compact shaper costs.
  }
#endif
  for (const bool resume : {false, true}) {
    bn::draw::GlyphStore store;
    ASSERT_EQ(store.Open(flash), bn::draw::GlyphStoreStatus::kOk);
    std::array<std::uint8_t, bn::fonts::MetricCache::kWideBytes> storage{};
    bn::fonts::MetricCache metrics(storage, bn::fonts::MetricCache::Policy::kFifo, 30, &store);
    metrics.Clear();
#ifdef BN_TEST_BOOK_FONTS
    bn::test::BookWorker worker;
    std::vector<std::uint8_t> files(psram == 0 ? 0 : 1024 * 1024);
    std::vector<std::uint8_t> pictures(psram == 0 && !separateInk ? 0 : 256 * 1024);
    bn::fonts::BookFonts fonts(worker, trial.storage, files, pictures);
    ASSERT_TRUE(fonts.UseFlash(map, area));
    ASSERT_NE(fonts.ScriptChecksum(), 0U);
    bn::test::ShapedBookRuns source(map, store, library, fonts);
#else
    bn::test::BookRuns source(map, store, library);
#endif
    source.runs.Configure(psram);
    source.metrics = &metrics;
    source.preferBody = true;
    source.retention = bn::fonts::PageGlyphs::Retention::kAcrossPages;
    trial.runFaces = &source.runs;
    trial.runPictureBytes = source.runs.PageBytes();
    trial.Start();
    source.viewer = trial.viewer;
#ifdef BN_TEST_BOOK_FONTS
    auto& region = trial.switcher->UseGlyphSource(source);
    if (psram == 0) {
      if (!separateInk) {
        worker.ink = &source.Ink();
        fonts.UsePageInk(*worker.ink);
      }
      worker.switcher = trial.switcher.get();
      worker.region = &region;
    }
#else
    trial.switcher->UseGlyphSource(source);
#endif
    trial.Settle();
    if (!resume && trial.viewer->PageNote() == BookViewer::Note::kBookNotOpened &&
        trial.viewer->WhyNotOpened() == BookViewer::NotOpened::kNothingToShow) {
      EXPECT_EQ(path.filename(), "svg-in-spine.epub");
      trial.Stop();
      std::printf("no readable spine: %s\n", path.filename().string().c_str());
      return;
    }
    if (resume) {
      EXPECT_EQ(trial.Where(), saved);
      EXPECT_EQ(trial.display.shownLevels, screen);
    }
    for (int page = 0; page < (resume ? 1 : 100); ++page) {
      if (page != 0) {
        trial.Go(bn::core::Button::kDown);
        if (trial.Where() == saved) {
          break;
        }
      }
      ASSERT_TRUE(trial.viewer->HasPage()) << trial.AllLines();
      ASSERT_EQ(trial.viewer->PageNote(), BookViewer::Note::kNone);
      for (const auto& glyph : trial.viewer->Glyphs()) {
        if (glyph.kind == Placed::Kind::kStored) {
          EXPECT_FALSE(source.Picture(glyph.picture).empty());
        }
      }
      if (!resume) {
        ++sample.pages;
#ifdef BN_TEST_BOOK_FONTS
        sample.shaped += source.shapedText;
        sample.unpainted += fonts.Unpainted();
        if (!cjk.empty()) {
          // The bytes of the packed bitmaps, without their records and
          // placements.
          std::size_t pictureBytes = 0;
          for (std::uint32_t i = 0; i < fonts.PageGlyphs(); ++i) {
            pictureBytes += fonts.Picture(bn::fonts::BookFonts::kHandle | i).size();
          }
          peakBytes = std::max(peakBytes, pictureBytes);
        }
#endif
        sample.runtime += source.coverage.bookRuntime;
        sample.fallback += source.coverage.fallback;
        EXPECT_EQ(source.coverage.installed, source.coverage.interface + source.coverage.fallback);
        saved = trial.Where();
        screen = trial.display.shownLevels;
      }
    }
    EXPECT_EQ(source.runs.Unavailable(), 0U);
    trial.Wait(BookViewer::kSaveAfterUs + 20000);
    trial.Stop();
  }
  EXPECT_EQ(map.MappedBytes(), 0U);
  const auto name = path.filename();
#ifdef BN_TEST_BOOK_FONTS
  if (!cjk.empty()) {
    std::printf("CJK, PSRAM %zu, %s ink, peak %zu picture bytes\n", psram,
                psram != 0 || separateInk ? "separate" : "shared", peakBytes);
  }
  if (cjk.empty() || psram != 0 || separateInk) {
    EXPECT_EQ(sample.unpainted, 0U);
  }
  if (name == "israelsailing.epub" || name == "regime-anticancer-arabic.epub") {
    EXPECT_GT(sample.shaped, 0U);
  }
  // Only the Chinese book needs the optional font pack on the card. No other
  // text of the corpus may fall back to the installed face.
  if (name != "pg24264-images-3.epub") {
    EXPECT_EQ(sample.fallback, 0U);
  }
#else
  // Without the shaper, the default files lack Chinese, Hebrew, and Arabic.
  // Both editions of Moby-Dick have a short passage in Hebrew.
  if (name == "pg2701-images-3.epub" || name == "herman-melville_moby-dick.epub") {
    EXPECT_LE(sample.fallback, 3U);
  } else if (name != "pg24264-images-3.epub" && name != "israelsailing.epub" &&
             name != "regime-anticancer-arabic.epub") {
    EXPECT_EQ(sample.fallback, 0U);
  }
#endif
  ++total.books;
  total.pages += sample.pages;
  total.runtime += sample.runtime;
  total.fallback += sample.fallback;
  total.shaped += sample.shaped;
  total.unpainted += sample.unpainted;
  std::printf("%zu pages, %zu runtime, %zu shaped, %zu fallback, %zu unpainted: %s\n", sample.pages, sample.runtime,
              sample.shaped, sample.fallback, sample.unpainted, path.filename().string().c_str());
}

TEST(RuntimeCoverage, TurnsAndResumesWithFileFaces) {
  FT_Library library = nullptr;
  ASSERT_EQ(FT_Init_FreeType(&library), 0);
  const std::unique_ptr<FT_LibraryRec_, decltype(&FT_Done_FreeType)> close(library, FT_Done_FreeType);
  auto pack = Read(fs::path(BN_TEST_BUILD) / "builtin/fonts.bin");
  ASSERT_EQ(pack.size(), bn::draw::BuiltinFace::kPartitionBytes);
  const auto books = Books();
  for (const auto psram : {0U, 8388608U}) {
    SCOPED_TRACE(psram);
    Coverage total;
    for (const auto& path : books) {
      ASSERT_NO_FATAL_FAILURE(CheckBook(path, pack, library, psram, total));
    }
    EXPECT_GT(total.runtime, 0U);
    std::printf("PSRAM %u: %zu books, %zu pages, %zu runtime, %zu shaped, %zu fallback\n", psram, total.books,
                total.pages, total.runtime, total.shaped, total.fallback);
  }
}

#ifdef BN_TEST_BOOK_FONTS
TEST(RuntimeCoverage, TurnsAndResumesWithCardCjk) {
  const auto* file = std::getenv("BN_CJK_PACK");
  if (!file) {
    GTEST_SKIP() << "Set BN_CJK_PACK to the optional CJK image";
  }
  const auto cjk = Read(file);
  ASSERT_FALSE(cjk.empty());
  FT_Library library = nullptr;
  ASSERT_EQ(FT_Init_FreeType(&library), 0);
  const std::unique_ptr<FT_LibraryRec_, decltype(&FT_Done_FreeType)> close(library, FT_Done_FreeType);
  auto pack = Read(fs::path(BN_TEST_BUILD) / "builtin/fonts.bin");
  ASSERT_EQ(pack.size(), bn::draw::BuiltinFace::kPartitionBytes);
  const auto books = Books();
  const auto book = std::ranges::find(books, "pg24264-images-3.epub", &fs::path::filename);
  ASSERT_NE(book, books.end());
  // The control has the same resolution and number of placements, and a
  // separate area for bitmaps. The X4 does not have the RAM for that area.
  Coverage compact, control, large;
  ASSERT_NO_FATAL_FAILURE(CheckBook(*book, pack, library, 0, compact, cjk));
  ASSERT_NO_FATAL_FAILURE(CheckBook(*book, pack, library, 0, control, cjk, true));
  ASSERT_NO_FATAL_FAILURE(CheckBook(*book, pack, library, 8388608, large, cjk));
  EXPECT_GT(compact.shaped, 0U);
  EXPECT_GE(control.shaped, compact.shaped);
  EXPECT_GT(large.shaped, 0U);
}
#endif

Glyphs Required(const FacePlan& plan, std::string_view text) {
  Glyphs result;
  bn::fonts::CollectParagraph(plan, text, [&](std::uint32_t glyph) {
    result.insert(glyph);
    return true;
  });
  return result;
}

struct Page {
  Glyphs all;
  Glyphs available;
  std::size_t ineligible = 0;
  std::size_t offers = 0;
  std::size_t body = 0;
  bool resolved = false;
};

// Lays out every page with the installed face, and records the glyphs that each
// offer needs. The selection does not change until the first font worker runs.
// Only an offer made while the workspace is free can start that worker, so the
// probe also records those offers separately.
class Probe final : public bn::layout::ParagraphSource, public bn::ui::GlyphPanel::GlyphSource {
 public:
  Probe(const FacePlan& plan, ReaderMeasure& measure, const Glyphs& fixed)
      : plan_(plan), measure_(measure), fixed_(fixed) {}

  void Attach(Fixture& viewer, Restart* restart) {
    restart_ = restart;
    page = {};
    pending_ = {};
    book_ = viewer.viewer;
    installed_ = &book_->UseParagraphSource(*this);
    workspace_ = &viewer.switcher->UseGlyphSource(*this);
    ASSERT_GT(viewer.switcher->WorkspaceBytes(), 0U);
  }

  bn::layout::TextMeasure* Prepare(std::string_view text, std::uint16_t style) noexcept override {
    const auto reason = ReaderMeasure::Check(*installed_, style, text);
    if (restart_) {
      if (reason == Restart::Reason::kCharacter && !restart_->offered.contains(text)) {
        // Reports the first unsupported code point of the whole paragraph, even
        // if it is below the last visible line.
        for (std::size_t at = 0; at < text.size();) {
          const auto ch = bn::core::CharacterAt(text, at);
          if (!ch.good || ReaderMeasure::Check(*installed_, style, text.substr(at, ch.bytes)) == reason) {
            ++rejected[ch.codePoint];
            break;
          }
          at += ch.bytes;
        }
      }
      restart_->Record(reason, text);
    }
    if (reason != Restart::Reason::kEligible) {
      ++pending_.ineligible;
      return nullptr;
    }
    const auto glyphs = Required(plan_, text);
    EXPECT_EQ(measure_.Reuse(text, *installed_), std::ranges::includes(fixed_, glyphs));
    ++pending_.offers;
    pending_.all.insert(glyphs.begin(), glyphs.end());
    if (workspace_->Empty()) {
      pending_.available.insert(glyphs.begin(), glyphs.end());
    }
    return nullptr;
  }

  void Resolve(const bn::draw::FontImage&, std::span<Placed> glyphs) noexcept override {
    // The idle viewer may lay out the next page before the next button press.
    // `pending_` keeps those offers for that page's own resolution.
    restart_ = nullptr;
    page = std::exchange(pending_, Page{});
    const int room = book_->PageChromeRoom();
    for (const auto& glyph : glyphs) {
      if (glyph.kind == Placed::Kind::kGlyph && glyph.y >= room && glyph.y < book_->PageHeight() - room) {
        ++page.body;
      }
    }
    page.resolved = true;
  }

  std::span<const std::uint8_t> Picture(std::uint32_t) const noexcept override { return {}; }
  Page page;
  Votes rejected;

 private:
  Restart* restart_ = nullptr;
  Page pending_;
  const FacePlan& plan_;
  ReaderMeasure& measure_;
  const Glyphs& fixed_;
  BookViewer* book_ = nullptr;
  bn::layout::FaceMeasure* installed_ = nullptr;
  bn::reader::WorkspaceRegion* workspace_ = nullptr;
};

struct Sample {
  std::string collection;
  std::string_view kind;
  Page page;
};

std::size_t SeedBytes(const FacePlan& plan, std::string_view text);

// An optimistic bound. It assumes that the viewer knew every offer when it
// saved the position, and could store the whole selection, even for text below
// the page's end.
struct ResumeReport {
  const FacePlan& plan;
  const Glyphs& fixed;
  std::size_t budget = 0;
  bn::test::EligibilityReport visible;
  std::size_t eligible = 0;
  std::size_t fit = 0;
  std::size_t indexed = 0;
  std::size_t gained = 0;
  std::size_t lost = 0;

  void Add(Fixture& viewer, const Restart& restart, const Page& page) {
    visible.Add(viewer, restart);
    ASSERT_EQ(restart.eligibleText.empty(), page.all.empty());
    if (page.all.empty()) {
      return;
    }
    ASSERT_EQ(Required(plan, restart.eligibleText), page.all);
    ASSERT_LE(plan.Glyphs(), UINT16_MAX);
    ++eligible;
    const auto bytes = SeedBytes(plan, restart.eligibleText);
    const bool fits = bytes != 0 && bytes <= budget;
    const bool withIndices = fits && bytes + 2 * page.all.size() <= budget;
    const bool covered = std::ranges::includes(fixed, page.all);
    if (fits) {
      ++fit;
    }
    if (withIndices) {
      ++indexed;
      if (!covered) {
        ++gained;
      }
    } else if (covered) {
      ++lost;
    }
  }

  void Print() const {
    visible.Print();
    std::printf("page-specific eligible=%zu tables=%zu indexed=%zu gained=%zu lost=%zu\n", eligible, fit, indexed,
                gained, lost);
  }
};

void Walk(const fs::path& path, const std::vector<std::uint8_t>& image, Probe& probe, std::vector<Sample>& samples,
          ResumeReport& report) {
  SCOPED_TRACE(path.filename().string());
  Fixture viewer;
  viewer.image = image;
  viewer.display.turn = bn::core::PanelTurn::kClockwise;
  viewer.display.Resize({.width = 800, .height = 480});
  viewer.margin = bn::reader::kBookMargin;
  viewer.giveUpMemory = true;
  viewer.pageChrome = true;
  viewer.layoutDuringRefresh = []() noexcept { return false; };
  const auto book = Read(path);
  ASSERT_FALSE(book.empty());
  viewer.storage.Put(Fixture::EpubOf("sample"), book);
  const auto start = [&](Restart* restart = nullptr) {
    viewer.Start();
    probe.Attach(viewer, restart);
    viewer.Settle();
  };
  const auto save = [&](std::string_view kind) {
    samples.push_back({path.parent_path().filename().string(), kind, probe.page});
  };
  start();
  ASSERT_EQ(viewer.viewer->PageWidth(), 480U);
  bool text = false;
  bool dense = false;
  constexpr std::array kRestarts = {2, 5, 10, 20, 30, 40, 50, 60, 70, 80, 90, 100};
  constexpr int kEarly = 20;
  std::set<std::string> visited;
  for (int page = 1; page <= kRestarts.back(); ++page) {
    if (page > 1) {
      probe.page.resolved = false;
      viewer.Go(bn::core::Button::kDown);
    }
    if (viewer.viewer->PageNote() == BookViewer::Note::kBookNotOpened &&
        viewer.viewer->WhyNotOpened() == BookViewer::NotOpened::kNothingToShow) {
      std::printf("no readable spine: %s\n", path.filename().string().c_str());
      break;
    }
    ASSERT_TRUE(viewer.viewer->HasPage()) << viewer.AllLines();
    ASSERT_EQ(viewer.viewer->PageNote(), BookViewer::Note::kNone) << viewer.AllLines();
    if (!visited.insert(viewer.Where()).second) {
      break;
    }
    ASSERT_TRUE(probe.page.resolved);
    if (page == 1) {
      save("open");
    }
    if (!text && probe.page.body != 0) {
      save("text");
      text = true;
    }
    if (!dense && probe.page.body >= 200) {
      save("dense");
      dense = true;
    }
    if (std::ranges::contains(kRestarts, page)) {
      const auto where = viewer.Where();
      const auto next = viewer.viewer->Next();
      viewer.Wait(BookViewer::kSaveAfterUs + 20000);
      ASSERT_EQ(viewer.LeftAt("sample"), where);
      Restart restart;
      start(&restart);
      ASSERT_TRUE(viewer.viewer->HasPage());
      ASSERT_EQ(viewer.viewer->PageNote(), BookViewer::Note::kNone);
      ASSERT_EQ(viewer.Where(), where);
      ASSERT_EQ(viewer.viewer->Next(), next);
      ASSERT_TRUE(probe.page.resolved);
      ASSERT_NO_FATAL_FAILURE(report.Add(viewer, restart, probe.page));
      save(page <= kEarly ? "early" : "later");
    }
  }
}

// Returns the characters that produce a glyph. For a ligature, these are its
// letters, which the font also needs for shorter substitutions. The report and
// the training use them as the glyph's name.
std::string Token(const FacePlan& plan, std::uint32_t glyph) {
  const auto letter = [&](std::uint32_t index) {
    std::array<char, bn::core::kMostCharacterBytes> bytes{};
    const auto size = bn::core::EncodeCharacter(plan.Character(index), bytes);
    return std::string(bytes.data(), size);
  };
  for (std::size_t i = 0; i < plan.Ligatures(); ++i) {
    const auto row = plan.LigatureAt(i);
    if (row.glyph == glyph) {
      auto text = letter(row.first) + letter(row.second);
      if (row.third != 0) {
        text += letter(row.third);
      }
      return text;
    }
  }
  return letter(glyph);
}

// Returns the size of the actual image, with its kerning and the seed file's
// checksum, because the cost per glyph varies. Returns 0 if it cannot build the
// image for `text`.
std::size_t SeedBytes(const FacePlan& plan, std::string_view text) {
  ReaderMeasure::Work work;
  std::array<std::uint8_t, ReaderMeasure::kTableBytes> tables{};
  font::SizeMetrics metrics;
  if (!metrics.OpenMapped(plan, bn::draw::FaceRole::kSerif, {work.scratch, tables})) {
    ADD_FAILURE() << "Cannot open the reader plan";
    return 0;
  }
  const auto status = metrics.PrepareParagraph(ReaderMeasure::kSize, text, bn::fonts::kSelectionLimit);
  EXPECT_NE(status, font::SizeMetrics::Preparation::kFailed);
  return status == font::SizeMetrics::Preparation::kReady ? bn::core::LoadLe32(tables, 8) + 4U : 0U;
}

using Ranked = std::vector<std::pair<std::uint32_t, std::size_t>>;

Ranked Rank(const Votes& votes) {
  Ranked order(votes.begin(), votes.end());
  std::ranges::stable_sort(order, std::greater{}, &Ranked::value_type::second);
  return order;
}

Glyphs Learn(const FacePlan& plan, const std::vector<Sample>& samples, const std::string& heldOut, std::size_t budget) {
  Votes votes;
  for (const auto& sample : samples) {
    // The samples "text" and "dense" can repeat an opening page. Only the
    // samples after a start vote, and each votes once for each glyph.
    if (sample.collection != heldOut && sample.kind != "text" && sample.kind != "dense") {
      for (const auto index : sample.page.all) {
        ++votes[index];
      }
    }
  }
  std::string text = " ";
  auto chosen = Required(plan, text);
  for (const auto& entry : Rank(votes)) {
    if (chosen.contains(entry.first)) {
      continue;
    }
    const auto token = Token(plan, entry.first);
    auto candidate = text + token;
    auto glyphs = Required(plan, token);
    glyphs.insert(chosen.begin(), chosen.end());
    // A space separates two tokens only if joining them would add a
    // substitution.
    if (Required(plan, candidate) != glyphs) {
      candidate.insert(text.size(), 1, ' ');
    }
    if (glyphs.size() > bn::fonts::kSelectionLimit || candidate.size() > ReaderMeasure::kSeedText.size()) {
      continue;
    }
    const auto bytes = SeedBytes(plan, candidate);
    if (bytes != 0 && bytes <= budget) {
      text = candidate;
      chosen = std::move(glyphs);
      if (chosen.size() == bn::fonts::kSelectionLimit) {
        break;
      }
    }
  }
  std::printf("held-out=%s glyphs=%zu bytes=%zu sample-bytes=%zu\n", heldOut.c_str(), chosen.size(),
              SeedBytes(plan, text), text.size());
  EXPECT_EQ(chosen, Required(plan, text));
  return chosen;
}

struct Report {
  std::size_t pages = 0;
  std::size_t eligible = 0;
  std::size_t noOffers = 0;
  std::size_t covered = 0;
  std::size_t blocked = 0;
  std::size_t oneShort = 0;
  std::size_t ineligible = 0;
  std::size_t offers = 0;
  Votes misses;

  void Add(const Page& page, const Glyphs& seed) {
    ++pages;
    ineligible += page.ineligible;
    offers += page.offers;
    if (page.all.empty()) {
      if (page.ineligible == 0) {
        ++noOffers;
      }
      return;
    }
    ++eligible;
    if (std::ranges::includes(seed, page.all)) {
      ++covered;
    } else if (std::ranges::includes(seed, page.available)) {
      ++blocked;
    }
    std::size_t missing = 0;
    for (const auto index : page.all) {
      if (!seed.contains(index)) {
        ++missing;
        ++misses[index];
      }
    }
    if (missing == 1) {
      ++oneShort;
    }
  }

  void Print(const FacePlan& plan, const char* kind, const char* policy) const {
    std::printf(
        "%s %s pages=%zu none=%zu excluded=%zu eligible=%zu covered=%zu blocked=%zu worker=%zu offers=%zu "
        "ineligible=%zu\n",
        kind, policy, pages, noOffers, pages - eligible - noOffers, eligible, covered, blocked,
        eligible - covered - blocked, offers, ineligible);
    std::printf("  one-short=%zu missing pages:", oneShort);
    for (const auto& [index, count] : Rank(misses)) {
      std::printf(" %s=%zu", Token(plan, index).c_str(), count);
    }
    std::printf("\n");
  }
};

TEST(ReaderCoverage, DistinguishesFallbackFromCoverageAndCountsOneVotePerPage) {
  const Glyphs seed{0, 1};
  Report stats;
  stats.Add({.all = {}, .available = {}, .ineligible = 1}, seed);
  stats.Add({.all = {0, 1}, .available = {0, 1}, .offers = 1}, seed);
  stats.Add({.all = {0, 1, 2}, .available = {0, 1}, .offers = 2}, seed);
  stats.Add({.all = {0, 1, 2}, .available = {0, 2}, .offers = 3}, seed);
  EXPECT_EQ(stats.pages, 4U);
  EXPECT_EQ(stats.eligible, 3U);
  EXPECT_EQ(stats.noOffers, 0U);
  EXPECT_EQ(stats.covered, 1U);
  EXPECT_EQ(stats.blocked, 1U);
  EXPECT_EQ(stats.oneShort, 2U);
  EXPECT_EQ(stats.offers, 6U);
  EXPECT_EQ(stats.ineligible, 1U);
  EXPECT_EQ(stats.misses, (Votes{{2, 2}}));
}

TEST(ReaderCoverage, ComparesSeedsOnUnseenCollections) {
  const auto image = Read(BN_TEST_BUILD "/fonts/fonts.bnfn");
  const auto data = Read(BN_TEST_BUILD "/serif.plan");
  const auto seed = Read(BN_TEST_BUILD "/serif.seed");
  const auto bytes = Read(BN_TEST_NOTO_DIR "/NotoSerif-Regular.ttf");
  ASSERT_FALSE(image.empty());
  FacePlan plan;
  ASSERT_TRUE(plan.Bind(bytes, data));
  ReaderMeasure measure(plan);
  const auto fixed = Required(plan, ReaderMeasure::kSeedText);
  ASSERT_EQ(measure.Seed(seed), fixed.size());
  ASSERT_EQ(SeedBytes(plan, ReaderMeasure::kSeedText), seed.size());

  const auto books = Books();
  std::printf("books=%zu fixed glyphs=%zu bytes=%zu sample-bytes=%zu\n", books.size(), fixed.size(), seed.size(),
              ReaderMeasure::kSeedText.size());
  Probe probe(plan, measure, fixed);
  ResumeReport report{plan, fixed, seed.size(), {}};
  std::vector<Sample> samples;
  for (const auto& path : books) {
    ASSERT_NO_FATAL_FAILURE(Walk(path, image, probe, samples, report));
  }
  ASSERT_FALSE(HasFailure());
  for (const auto& [code, count] : probe.rejected) {
    std::printf("first-rejected U+%04X paragraphs=%zu\n", static_cast<unsigned>(code), count);
  }
  report.Print();
  std::map<std::string, Glyphs> learned;
  for (const auto& sample : samples) {
    if (!learned.contains(sample.collection)) {
      learned.emplace(sample.collection, Learn(plan, samples, sample.collection, seed.size()));
    }
  }
  ASSERT_GT(learned.size(), 1U);
  for (const auto& [source, selection] : learned) {
    std::size_t both = 0;
    std::size_t fixedOnly = 0;
    std::size_t learnedOnly = 0;
    std::size_t eligible = 0;
    for (const auto& sample : samples) {
      if (sample.collection != source || (sample.kind != "early" && sample.kind != "later") ||
          sample.page.all.empty()) {
        continue;
      }
      ++eligible;
      const bool a = std::ranges::includes(fixed, sample.page.all);
      const bool b = std::ranges::includes(selection, sample.page.all);
      if (a && b) {
        ++both;
      } else if (a) {
        ++fixedOnly;
      } else if (b) {
        ++learnedOnly;
      }
    }
    std::printf("resumes=%s eligible=%zu both=%zu fixed-only=%zu frequency-only=%zu\n", source.c_str(), eligible, both,
                fixedOnly, learnedOnly);
  }
  for (const char* kind : {"open", "text", "dense", "early", "later"}) {
    Report baseline;
    Report frequency;
    for (const auto& sample : samples) {
      if (sample.kind == kind) {
        baseline.Add(sample.page, fixed);
        frequency.Add(sample.page, learned.at(sample.collection));
      }
    }
    EXPECT_GT(baseline.pages, 0U);
    baseline.Print(plan, kind, "fixed");
    frequency.Print(plan, kind, "frequency");
  }
}
}  // namespace

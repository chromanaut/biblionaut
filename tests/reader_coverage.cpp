// Opt-in desktop measurement of paragraph offers before the first refresh.
#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "app/viewers.h"
#include "books/workspace.h"
#include "core/display.h"
#include "core/endian.h"
#include "core/input.h"
#include "core/utf8.h"
#include "draw/face_plan.h"
#include "draw/font.h"
#include "font/paragraph_selection.h"
#include "font/paragraph_trial.h"
#include "font/reader_measure.h"
#include "font/size_metrics.h"
#include "layout/chapter_pager.h"
#include "layout/face_measure.h"
#include "layout/paragraph_setter.h"
#include "reader/book_viewer.h"
#include "reader_eligibility.h"
#include "ui/glyph_panel.h"
#include "viewer_fixture.h"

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

Glyphs Required(const FacePlan& plan, std::string_view text) {
  Glyphs result;
  font::CollectParagraph(plan, text, [&](std::uint32_t glyph) {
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

// Replay the installed layout. Until the first worker runs, the selection
// never changes. A miss can start that first worker only on an offer made
// while the workspace is free. Record both sets to separate fallback.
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
        // Report the first failing code point from the whole paragraph,
        // even if that character falls beyond the last visible line.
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
    // The idle viewer can start laying out the following page before
    // the next button press. Keep those offers for its own resolution.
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

// An optimistic bound: suppose we knew every request at save time and
// could store the whole selection, even for text below the page break.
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

// A ligature needs its input letters and shorter substitutions too.
// Use the input sequence as its name in the report and in training.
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

// Measure the actual image, including kerning, instead of assigning a
// fixed byte cost per glyph. Add the same trailing CRC as the seed file.
std::size_t SeedBytes(const FacePlan& plan, std::string_view text) {
  ReaderMeasure::Work work;
  std::array<std::uint8_t, ReaderMeasure::kTableBytes> tables{};
  font::SizeMetrics metrics;
  if (!metrics.OpenMapped(plan, bn::draw::FaceRole::kSerif, {work.scratch, tables})) {
    ADD_FAILURE() << "Cannot open the reader plan";
    return 0;
  }
  const auto status = metrics.PrepareParagraph(ReaderMeasure::kSize, text, font::kTrialGlyphs);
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
    // A text or dense landmark can duplicate an opening. Only boots
    // contribute training votes, one per distinct index on each boot.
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
    // Separate tokens only if joining them adds another substitution.
    if (Required(plan, candidate) != glyphs) {
      candidate.insert(text.size(), 1, ' ');
    }
    if (glyphs.size() > font::kTrialGlyphs || candidate.size() > ReaderMeasure::kSeedText.size()) {
      continue;
    }
    const auto bytes = SeedBytes(plan, candidate);
    if (bytes != 0 && bytes <= budget) {
      text = candidate;
      chosen = std::move(glyphs);
      if (chosen.size() == font::kTrialGlyphs) {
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

  std::vector<fs::path> books;
  for (const auto& entry : fs::recursive_directory_iterator(BN_TEST_CORPUS)) {
    if (entry.path().extension() == ".epub") {
      books.push_back(entry.path());
    }
  }
  std::ranges::sort(books);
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

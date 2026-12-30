#include "checks/pages_check.h"

#include <algorithm>
#include <expected>
#include <new>
#include <utility>

#include "added.h"
#include "app/app.h"
#include "books/built_in_tables.h"
#include "books/trace_ids.h"
#include "checks/setup.h"
#include "core/log_line.h"
#include "core/metrics.h"
#include "core/trace.h"
#include "hyphenation/built_in.h"

namespace bn::checks {

namespace {

using core::StorageStatus;
using epub::BundleStatus;
using epub::ChapterState;
using epub::SegmentStatus;
using layout::ChapterLine;
using layout::ChapterPage;
using layout::ChapterPlace;
using layout::PagerStatus;

// 1 if the last pages check passed, 0 if it failed.
core::Gauge pagesCheck{"pages_check"};
// The time a page took in the last check, over every bundle, in
// microseconds: for the next page, the page above, and a page entered at a
// place.
core::Gauge pagesDownUs{"pages_down_us"};
core::Gauge pagesUpUs{"pages_up_us"};
core::Gauge pagesEnteredUs{"pages_entered_us"};
// The page that took longest, whichever way the check reached it.
core::Gauge pagesLongestUs{"pages_longest_us"};

// The lines the check logs for a bundle: three about the bundle, seven
// about each of the first three ways, two about the way that it times step
// by step, and one more where the two ways down disagree.
constexpr std::size_t kLinesOfBundle = 3;
constexpr std::size_t kLinesOfWay = 7;
constexpr std::size_t kLinesOfTimedWay = 2;
constexpr std::size_t kWaysSaidInFull = 3;

constexpr std::size_t kDown = std::to_underlying(PagesCheck::Way::kDown);
constexpr std::size_t kUp = std::to_underlying(PagesCheck::Way::kUp);
constexpr std::size_t kEntered = std::to_underlying(PagesCheck::Way::kEntered);
constexpr std::size_t kDownTimed = std::to_underlying(PagesCheck::Way::kDownTimed);

bool Before(const ChapterPlace& one, const ChapterPlace& other) noexcept {
  return one.block != other.block ? one.block < other.block : one.into < other.into;
}

std::uint64_t Each(std::uint64_t total, std::uint64_t count) noexcept { return count == 0 ? 0 : total / count; }

void AddWay(PagesCheck::WayFigures& total, const PagesCheck::WayFigures& one) noexcept {
  total.pages += one.pages;
  total.lines += one.lines;
  total.cutShort += one.cutShort;
  total.mostLines = std::max(total.mostLines, one.mostLines);
  total.steps += one.steps;
  total.readerCalls += one.readerCalls;
  total.setterCalls += one.setterCalls;
  total.linesSet += one.linesSet;
  total.blocksSet += one.blocksSet;
  total.headsRead += one.headsRead;
  total.blocksFound += one.blocksFound;
  total.blocksKnown += one.blocksKnown;
  total.blocksPassed += one.blocksPassed;
  total.charactersSet += one.charactersSet;
  total.charactersShown += one.charactersShown;
  total.bytesMeasured += one.bytesMeasured;
  total.reads += one.reads;
  total.readBytes += one.readBytes;
  total.us += one.us;
  total.cardUs += one.cardUs;
  for (std::size_t i = 0; i < total.within.size(); ++i) {
    total.within[i] += one.within[i];
  }
  if (one.longestUs > total.longestUs) {
    total.longestUs = one.longestUs;
    total.longestChapter = one.longestChapter;
    total.longestAt = one.longestAt;
    total.longestBlocksSet = one.longestBlocksSet;
    total.longestCharactersSet = one.longestCharactersSet;
    total.longestReads = one.longestReads;
  }
  if (one.longestStepUs > total.longestStepUs) {
    total.longestStepUs = one.longestStepUs;
    total.longestStepRead = one.longestStepRead;
    total.longestStepLines = one.longestStepLines;
  }
}

const char* StatusOf(const layout::ChapterPager& pager) noexcept {
  switch (pager.Status()) {
    case PagerStatus::kReadFailed:
      return epub::SegmentStatusName(pager.ReaderStatus());
    case PagerStatus::kSetFailed:
      return layout::ParagraphStatusName(pager.SetterStatus());
    default:
      return layout::PagerStatusName(pager.Status());
  }
}

}  // namespace

PagesCheck::PagesCheck(core::Storage& storage, core::Clock& clock, core::TraceStream& stream,
                       std::span<const hyphenation::Patterns> tables, std::string_view defaultLanguage) noexcept
    : meter_(storage, clock),
      clock_(clock),
      stream_(stream),
      tables_(tables),
      defaultLanguage_(defaultLanguage),
      setting_(layout::PageGeometry{.width = kWidth, .height = kHeight}),
      setter_(nodes_, records_),
      file_(fileBuffer_),
      book_(bundlePage_),
      reader_(readerPage_),
      pager_(reader_, setter_, face_, setting_, entries_, lines_) {}

const char* PagesCheck::WayName(Way way) noexcept {
  switch (way) {
    case Way::kDown:
      return "down";
    case Way::kUp:
      return "up";
    case Way::kEntered:
      return "entered";
    case Way::kDownTimed:
      return "down again";
  }
  return "unknown";
}

void PagesCheck::Begin() noexcept {
  if (state_ == State::kRunning) {
    return;
  }
  state_ = State::kRunning;
  longestStepUs_ = 0;
  longestStep_ = Step::kNone;
  if (listing_ != core::kNoDirectory) {
    meter_.CloseDirectory(listing_);
    listing_ = core::kNoDirectory;
  }
  reader_.Close();
  book_.Close();
  file_.Close();
  bundles_ = 0;
  bundlesFailed_ = 0;
  stopped_ = false;
  bundle_ = {};
  totals_ = {};
  opened_ = Opened::kNothing;
  openingUs_ = 0;
  pageBegun_ = false;
  tableOpen_ = false;
  setting_.HyphenateIn({});
  pager_.Forget();
  beganTrace_ = BN_TRACE_NOW();
  MoveTo(Step::kOpenTable);
}

const char* PagesCheck::LongestStepName() const noexcept {
  switch (longestStep_) {
    case Step::kNone:
      return "none";
    case Step::kOpenTable:
      return "opening the hyphenation tables";
    case Step::kOpenFolder:
      return "opening the folder";
    case Step::kNextBundle:
      return "listing the folder";
    case Step::kOpenBundle:
      return "opening a bundle";
    case Step::kNextChapter:
      return "reading a chapter's record";
    case Step::kOpenChapter:
      return "opening a chapter";
    case Step::kPage:
      return "laying out a page";
    case Step::kTakePage:
      return "recording a finished page";
    case Step::kSayBundle:
      return "logging a bundle's figures";
  }
  return "unknown";
}

void PagesCheck::Tick() noexcept {
  if (state_ != State::kRunning) {
    return;
  }
  std::uint64_t now = clock_.NowUs();
  const std::uint64_t sliceEnds = now + kSliceUs;
  yield_ = false;
  do {
    const Step step = step_;
    DoStep();
    const std::uint64_t after = clock_.NowUs();
    const std::uint64_t took = after - now;
    if (took > longestStepUs_) {
      longestStepUs_ = took;
      longestStep_ = step;
    }
    if (step == Step::kPage) {
      pageUs_ += took;
    } else if (step == Step::kOpenBundle || step == Step::kNextChapter || step == Step::kOpenChapter) {
      openingUs_ += took;
    }
    now = after;
  } while (state_ == State::kRunning && !yield_ && now < sliceEnds);
}

void PagesCheck::DoStep() noexcept {
  switch (step_) {
    case Step::kNone:
      break;
    case Step::kOpenTable:
      OpenTable();
      break;
    case Step::kOpenFolder:
      OpenFolder();
      break;
    case Step::kNextBundle:
      NextBundle();
      break;
    case Step::kOpenBundle:
      OpenBundle();
      break;
    case Step::kNextChapter:
      NextChapter();
      break;
    case Step::kOpenChapter:
      OpenChapter();
      break;
    case Step::kPage:
      Page();
      break;
    case Step::kTakePage:
      TakePage();
      break;
    case Step::kSayBundle:
      SayBundle();
      break;
  }
}

void PagesCheck::MoveTo(Step step) noexcept {
  step_ = step;
  count_ = 0;
}

PagesCheck::Mark PagesCheck::Now() const noexcept {
  return Mark{.card = meter_.Now(),
              .blocksSet = pager_.BlocksSet(),
              .headsRead = pager_.HeadsRead(),
              .blocksFound = pager_.BlocksFound(),
              .blocksKnown = pager_.BlocksKnown(),
              .blocksPassed = pager_.BlocksPassed(),
              .charactersSet = pager_.CharactersSet(),
              .bytesMeasured = face_.BytesMeasured()};
}

// ---- The table and the folder ----

void PagesCheck::OpenTable() noexcept {
  core::LogLine line;
  line.Text("pages check: pages ")
      .Number(kWidth)
      .Text(" quarter pixels wide and ")
      .Number(kHeight)
      .Text(" pixels high, in the made-up face; ");
  if (!hyphenators_) {
    hyphenators_.reset(new (std::nothrow) layout::Hyphenator[tables_.size()]);
    hyphenatorCount_ = hyphenators_ ? tables_.size() : 0;
  }
  std::size_t opened = 0;
  std::size_t bytes = 0;
  layout::HyphenStatus refused = layout::HyphenStatus::kOk;
  for (std::size_t i = 0; i < hyphenatorCount_; ++i) {
    const layout::HyphenStatus status = hyphenators_[i].Open(tables_[i].table);
    if (status == layout::HyphenStatus::kOk) {
      ++opened;
      bytes += tables_[i].table.size();
    } else {
      refused = status;
    }
  }
  tableOpen_ = opened != 0;
  if (tables_.empty()) {
    line.Text("words are not broken.");
  } else if (opened == 0) {
    line.Text(tables_.size() == 1 ? "the check cannot open the built-in table ("
                                  : "the check cannot open any built-in table (")
        .Text(layout::HyphenStatusName(refused))
        .Text("): words are not broken.");
  } else {
    line.Text(opened == 1 ? "words broken by the built-in table, " : "words broken by the built-in tables, ")
        .Number(bytes)
        .Text(" bytes.");
  }
  (void)stream_.SendText(line.View());
  MoveTo(Step::kOpenFolder);
}

void PagesCheck::OpenFolder() noexcept {
  const std::expected<core::DirectoryHandle, StorageStatus> opened = meter_.OpenDirectory(kFolder);
  listing_ = opened.value_or(core::kNoDirectory);
  if (!opened) {
    core::LogLine why;
    why.Text("The check cannot list ").Text(kFolder);
    Fail(why.View(), core::StorageStatusName(opened.error()));
    return;
  }
  // The path of anything the check finds there starts with the folder's
  // path.
  std::size_t length = 0;
  for (const char ch : kFolder) {
    path_[length++] = ch;
  }
  path_[length++] = '/';
  prefixLength_ = length;
  MoveTo(Step::kNextBundle);
}

void PagesCheck::NextBundle() noexcept {
  // Storage writes the next name where the path needs it, and skips any
  // entry whose name does not fit there, which is any name that would make
  // the path too long.
  const std::span<char> name = std::span(path_).subspan(prefixLength_);
  std::size_t length = 0;
  core::FileInfo info;
  const StorageStatus status = meter_.NextInDirectory(listing_, name, length, info);
  if (status != StorageStatus::kOk) {
    core::LogLine why;
    why.Text("The listing of ").Text(kFolder).Text(" stopped");
    Fail(why.View(), core::StorageStatusName(status));
    return;
  }
  if (length == 0) {
    meter_.CloseDirectory(listing_);
    listing_ = core::kNoDirectory;
    if (bundles_ == 0) {
      core::LogLine why;
      why.Text(kFolder).Text(" holds no bundle");
      Fail(why.View(), {});
      return;
    }
    Finish();
    return;
  }
  // The check skips a folder, and a file whose name begins with a dot,
  // like the `._` files that a Mac writes beside each file it copies to a
  // card.
  if (info.isDirectory || name[0] == '.') {
    return;
  }
  pathLength_ = prefixLength_ + length;
  ++bundles_;
  bundle_ = {};
  digests_ = {};
  bundleAgrees_ = true;
  bundleBeganTrace_ = BN_TRACE_NOW();
  MoveTo(Step::kOpenBundle);
}

// ---- A bundle and its chapters ----

void PagesCheck::SettleOpening() noexcept {
  const std::uint32_t reads = meter_.Now().reads - opening_.reads;
  if (opened_ == Opened::kBundle) {
    bundle_.openUs = openingUs_;
    bundle_.openReads = reads;
  } else if (opened_ == Opened::kChapter) {
    bundle_.chaptersUs += openingUs_;
    bundle_.chaptersReads += reads;
    bundle_.longestChapterUs = std::max(bundle_.longestChapterUs, openingUs_);
  }
  opened_ = Opened::kNothing;
}

void PagesCheck::OpenBundle() noexcept {
  if (count_ == 0) {
    opening_ = meter_.Now();
    openingUs_ = 0;
    opened_ = Opened::kBundle;
    const std::string_view path(path_.data(), pathLength_);
    if (const StorageStatus status = file_.Open(meter_, path, core::OpenMode::kRead); status != StorageStatus::kOk) {
      FailBundle("the check cannot open it", core::StorageStatusName(status));
      return;
    }
    if (const BundleStatus status = book_.BeginOpen(file_); status != BundleStatus::kOk) {
      FailBundle("the check cannot read it as a bundle", epub::BundleStatusName(status));
      return;
    }
    count_ = 1;
    return;
  }
  if (book_.Step()) {
    return;
  }
  if (book_.Status() != BundleStatus::kOk) {
    FailBundle("the check cannot read it as a bundle", epub::BundleStatusName(book_.Status()));
    return;
  }
  bundle_.documents = book_.Book().documents;
  // The check treats a language that it cannot read as no language named.
  bookLanguage_ = book_.ReadString(epub::BundleString::kLanguage, bookLanguageRoom_).value_or(std::string_view{});
  chapter_ = 0;
  MoveTo(Step::kNextChapter);
}

void PagesCheck::NextChapter() noexcept {
  SettleOpening();
  if (chapter_ >= bundle_.documents) {
    // The two ways down differ only in that the second is timed step by
    // step, so they should produce the same pages.
    const WayFigures& down = bundle_.ways[kDown];
    const WayFigures& again = bundle_.ways[kDownTimed];
    for (std::size_t way = 0; way < kWays; ++way) {
      bundle_.ways[way].checksum = digests_[way].Checksum();
    }
    bundleAgrees_ = down.pages == again.pages && down.lines == again.lines && down.checksum == again.checksum;
    MoveTo(Step::kSayBundle);
    return;
  }
  opening_ = meter_.Now();
  openingUs_ = 0;
  opened_ = Opened::kChapter;
  core::LogLine what;
  const std::expected<epub::BundleChapter, BundleStatus> record = book_.ReadChapter(chapter_);
  if (!record) {
    what.Text("The check cannot read the record of chapter ").Number(chapter_);
    FailBundle(what.View(), epub::BundleStatusName(record.error()));
    return;
  }
  record_ = *record;
  if (record_.state != ChapterState::kWhole && record_.state != ChapterState::kCutShort) {
    ++chapter_;  // Not imported: there is nothing in it to lay out.
    return;
  }
  if (const SegmentStatus status = reader_.BeginOpen(file_, record_); status != SegmentStatus::kOk) {
    what.Text("The check cannot open chapter ").Number(chapter_);
    FailBundle(what.View(), epub::SegmentStatusName(status));
    return;
  }
  MoveTo(Step::kOpenChapter);
}

void PagesCheck::OpenChapter() noexcept {
  if (reader_.Step()) {
    return;
  }
  if (reader_.Status() != SegmentStatus::kOk) {
    core::LogLine what;
    what.Text("The check cannot open chapter ").Number(chapter_);
    FailBundle(what.View(), epub::SegmentStatusName(reader_.Status()));
    return;
  }
  ++bundle_.chapters;
  bundle_.blocks += reader_.Blocks();
  bundle_.characters += reader_.Characters();
  setting_.HyphenateIn(
      layout::ChapterHyphenators({hyphenators_.get(), hyphenatorCount_}, defaultLanguage_, bookLanguage_, reader_));
  if (reader_.Blocks() == 0) {
    // Nothing to lay out.
    reader_.Close();
    ++chapter_;
    MoveTo(Step::kNextChapter);
    return;
  }
  BeginWay(kDown);
}

// ---- Pages ----

void PagesCheck::BeginWay(std::size_t way) noexcept {
  // Whatever the pager knew about the chapter's blocks came from another
  // way through it, or was about another chapter.
  pager_.Forget();
  if (way >= kWays) {
    reader_.Close();
    ++chapter_;
    MoveTo(Step::kNextChapter);
    return;
  }
  way_ = way;
  place_ = way == kUp ? pager_.End() : ChapterPlace{};
  pageBegun_ = false;
  MoveTo(Step::kPage);
}

void PagesCheck::BeginPage() noexcept {
  // Marks the counts before the page begins, since beginning a page may
  // go to its first block.
  pageBegan_ = Now();
  PagerStatus status = PagerStatus::kOk;
  if (way_ == kUp) {
    status = pager_.BeginUp(place_, kHeight);
  } else if (way_ == kEntered) {
    pager_.Forget();
    status = pager_.BeginAbout(place_, kHeight);
  } else {
    status = pager_.BeginDown(place_, kHeight);
  }
  pageUs_ = 0;
  pageBegun_ = true;
  if (status != PagerStatus::kOk) {
    MoveTo(Step::kTakePage);  // TakePage() logs how it failed.
  }
}

void PagesCheck::Page() noexcept {
  if (!pageBegun_) {
    SettleOpening();
    BeginPage();
    if (step_ != Step::kPage) {
      return;
    }
  }
  WayFigures& figures = Current();
  const bool timed = way_ == kDownTimed;
  for (std::size_t i = 0; i < kPagerSteps; ++i) {
    const std::uint64_t began = timed ? clock_.NowUs() : 0;
    const bool more = pager_.Step();
    const layout::ChapterPager::StepWork& work = pager_.LastStep();
    if (timed) {
      const std::uint64_t took = clock_.NowUs() - began;
      if (took >= figures.longestStepUs) {
        figures.longestStepUs = took;
        figures.longestStepRead = work.readerCalls != 0;
        figures.longestStepLines = work.lines;
      }
    }
    ++figures.steps;
    figures.readerCalls += work.readerCalls;
    figures.setterCalls += work.setterCalls;
    figures.linesSet += work.lines;
    if (!more) {
      MoveTo(Step::kTakePage);
      return;
    }
    if (work.readerCalls != 0) {
      return;  // The card may have taken a long time, so the turn checks the clock.
    }
  }
}

void PagesCheck::TakePage() noexcept {
  pageBegun_ = false;
  if (pager_.Status() != PagerStatus::kOk) {
    core::LogLine what;
    what.Text("chapter ")
        .Number(chapter_)
        .Text(", ")
        .Text(WayName(static_cast<Way>(way_)))
        .Text(", the page at ")
        .Number(place_.block)
        .Text("+")
        .Number(place_.into);
    FailBundle(what.View(), StatusOf(pager_));
    return;
  }
  WayFigures& figures = Current();
  const Mark now = Now();
  const std::uint32_t blocksSet = now.blocksSet - pageBegan_.blocksSet;
  const std::uint64_t charactersSet = now.charactersSet - pageBegan_.charactersSet;
  const std::uint32_t reads = now.card.reads - pageBegan_.card.reads;
  figures.blocksSet += blocksSet;
  figures.headsRead += now.headsRead - pageBegan_.headsRead;
  figures.blocksFound += now.blocksFound - pageBegan_.blocksFound;
  figures.blocksKnown += now.blocksKnown - pageBegan_.blocksKnown;
  figures.blocksPassed += now.blocksPassed - pageBegan_.blocksPassed;
  figures.charactersSet += charactersSet;
  figures.bytesMeasured += now.bytesMeasured - pageBegan_.bytesMeasured;
  figures.reads += reads;
  figures.readBytes += now.card.readBytes - pageBegan_.card.readBytes;
  figures.cardUs += now.card.timeUs - pageBegan_.card.timeUs;
  figures.us += pageUs_;

  const ChapterPage& page = pager_.Page();
  if (!page.found) {
    // Above a chapter's first line, or at its end: the way has ended.
    BeginWay(way_ + 1);
    return;
  }
  const std::span<const ChapterLine> lines = pager_.Lines();
  digests_[way_].Add(chapter_, page, lines);
  ++figures.pages;
  figures.lines += lines.size();
  figures.cutShort += page.cutShort ? 1U : 0U;
  figures.mostLines = std::max(figures.mostLines, static_cast<std::uint32_t>(lines.size()));
  for (const ChapterLine& line : lines) {
    figures.charactersShown += line.end - line.begin;
  }
  std::size_t band = 0;
  while (band < kWithinUs.size() && pageUs_ > kWithinUs[band]) {
    ++band;
  }
  ++figures.within[band];
  if (pageUs_ >= figures.longestUs) {
    figures.longestUs = pageUs_;
    figures.longestChapter = chapter_;
    figures.longestAt = place_;
    figures.longestBlocksSet = blocksSet;
    figures.longestCharactersSet = charactersSet;
    figures.longestReads = reads;
  }

  // The place where the check requests the next page of this way, if
  // there is one.
  const ChapterPlace next = way_ == kUp ? page.first : page.next;
  const bool over = way_ == kUp ? next == ChapterPlace{} : next == pager_.End();
  if (over) {
    BeginWay(way_ + 1);
    return;
  }
  if (way_ == kUp ? !Before(next, place_) : !Before(place_, next)) {
    core::LogLine what;
    what.Text("chapter ")
        .Number(chapter_)
        .Text(", ")
        .Text(WayName(static_cast<Way>(way_)))
        .Text(", the page at ")
        .Number(place_.block)
        .Text("+")
        .Number(place_.into);
    FailBundle(what.View(), "the next page does not advance through the chapter");
    return;
  }
  place_ = next;
  MoveTo(Step::kPage);
}

// ---- What the check logs ----

bool PagesCheck::BundleLine(std::size_t index, core::LogLine& line) const noexcept {
  line.Clear();
  if (index == 0) {
    line.Text("pages check: bundle ")
        .Number(bundles_)
        .Text(" is ")
        .Text(std::string_view(path_.data(), pathLength_))
        .Text(".");
    return true;
  }
  line.Text("pages check: bundle ").Number(bundles_).Text(": ");
  if (index == 1) {
    line.Count(bundle_.chapters, " chapter", " chapters")
        .Text(" of ")
        .Count(bundle_.documents, " document, ", " documents, ")
        .Count(bundle_.blocks, " block, ", " blocks, ")
        .Count(bundle_.characters, " character.", " characters.");
    return true;
  }
  if (index == 2) {
    line.Text("opened in ")
        .Number(bundle_.openUs)
        .Text(" us, ")
        .Count(bundle_.openReads, " read", " reads")
        .Text("; its chapters in ")
        .Number(bundle_.chaptersUs)
        .Text(" us, ")
        .Count(bundle_.chaptersReads, " read", " reads")
        .Text(", the slowest chapter ")
        .Number(bundle_.longestChapterUs)
        .Text(" us.");
    return true;
  }
  const std::size_t inWays = index - kLinesOfBundle;
  if (inWays < kWaysSaidInFull * kLinesOfWay) {
    const std::size_t way = inWays / kLinesOfWay;
    const WayFigures& figures = bundle_.ways[way];
    line.Text(WayName(static_cast<Way>(way))).Text(": ");
    switch (inWays % kLinesOfWay) {
      case 0:
        line.Count(figures.pages, " page, ", " pages, ")
            .Count(figures.lines, " line, ", " lines, ")
            .Number(figures.cutShort)
            .Text(" cut short, ")
            .Count(figures.mostLines, " line", " lines")
            .Text(" at the most; checksum ")
            .Hex8(figures.checksum)
            .Text(".");
        break;
      case 1:
        line.Number(figures.us / 1000)
            .Text(" ms, ")
            .Number(Each(figures.us, figures.pages))
            .Text(" us a page; the card took ")
            .Number(figures.cardUs / 1000)
            .Text(" ms of it, in ")
            .Count(figures.reads, " read", " reads")
            .Text(" of ")
            .Number(figures.readBytes / 1024)
            .Text(" KB.");
        break;
      case 2:
        line.Count(figures.blocksSet, " block set, ", " blocks set, ")
            .Count(figures.headsRead, " head read, ", " heads read, ")
            .Number(figures.blocksFound)
            .Text(" found by the index, ")
            .Number(figures.blocksKnown)
            .Text(" by a place kept, ")
            .Number(figures.blocksPassed)
            .Text(" read through.");
        break;
      case 3:
        line.Number(figures.charactersSet)
            .Text(" characters set for ")
            .Number(figures.charactersShown)
            .Text(" shown, ")
            .Number(figures.bytesMeasured)
            .Text(" bytes measured.");
        break;
      case 4:
        line.Count(figures.steps, " step, ", " steps, ")
            .Number(figures.readerCalls)
            .Text(" calls of the reader and ")
            .Number(figures.setterCalls)
            .Text(" of the setter, ")
            .Count(figures.linesSet, " line", " lines")
            .Text(" taken in.");
        break;
      case 5:
        line.Text("the slowest page ")
            .Number(figures.longestUs)
            .Text(" us, chapter ")
            .Number(figures.longestChapter)
            .Text(" at ")
            .Number(figures.longestAt.block)
            .Text("+")
            .Number(figures.longestAt.into)
            .Text(": ")
            .Count(figures.longestBlocksSet, " block set, ", " blocks set, ")
            .Count(figures.longestCharactersSet, " character, ", " characters, ")
            .Count(figures.longestReads, " read.", " reads.");
        break;
      default:
        line.Text("pages within");
        for (std::size_t band = 0; band < kWithinUs.size(); ++band) {
          line.Text(band == 0 ? " " : ", ").Number(kWithinUs[band] / 1000).Text(" ms ").Number(figures.within[band]);
        }
        line.Text("; longer ").Number(figures.within[kWithinUs.size()]).Text(".");
        break;
    }
    return true;
  }
  const std::size_t inTimed = inWays - (kWaysSaidInFull * kLinesOfWay);
  const WayFigures& timed = bundle_.ways[kDownTimed];
  if (inTimed == 0) {
    line.Text("down again, every step timed: ")
        .Count(timed.pages, " page, ", " pages, ")
        .Count(timed.lines, " line", " lines")
        .Text("; checksum ")
        .Hex8(timed.checksum)
        .Text("; ")
        .Number(timed.us / 1000)
        .Text(" ms.");
    return true;
  }
  if (inTimed == 1) {
    line.Text("down again, every step timed: the longest step ")
        .Number(timed.longestStepUs)
        .Text(" us, a call of the ")
        .Text(timed.longestStepRead ? "reader" : "setter")
        .Text(" that produced ")
        .Count(timed.longestStepLines, " line", " lines")
        .Text("; ")
        .Count(timed.steps, " step.", " steps.");
    return true;
  }
  if (inTimed == kLinesOfTimedWay && !bundleAgrees_) {
    line.Text("FAILED. The pages differ when every step is timed: checksum ")
        .Hex8(timed.checksum)
        .Text(", where the first way down produced ")
        .Hex8(bundle_.ways[kDown].checksum)
        .Text(".");
    return true;
  }
  return false;
}

void PagesCheck::SayBundle() noexcept {
  core::LogLine line;
  if (BundleLine(count_, line)) {
    (void)stream_.SendText(line.View());
    ++count_;
    yield_ = true;  // The serial line holds a few lines and no more.
    return;
  }
  EndBundle();
}

void PagesCheck::EndBundle() noexcept {
  totals_.documents += bundle_.documents;
  totals_.chapters += bundle_.chapters;
  totals_.blocks += bundle_.blocks;
  totals_.characters += bundle_.characters;
  totals_.openUs += bundle_.openUs;
  totals_.openReads += bundle_.openReads;
  totals_.chaptersUs += bundle_.chaptersUs;
  totals_.chaptersReads += bundle_.chaptersReads;
  totals_.longestChapterUs = std::max(totals_.longestChapterUs, bundle_.longestChapterUs);
  for (std::size_t way = 0; way < kWays; ++way) {
    AddWay(totals_.ways[way], bundle_.ways[way]);
  }
  bundlesFailed_ += bundleAgrees_ ? 0U : 1U;
  book_.Close();
  file_.Close();
  BN_TRACE_TOP_SPAN_SINCE(reader::kSpanPagesCheckBundle, bundleBeganTrace_, bundleAgrees_ ? 1 : 0);
  MoveTo(Step::kNextBundle);
}

void PagesCheck::FailBundle(std::string_view why, std::string_view status) noexcept {
  core::LogLine line;
  line.Text("pages check: bundle ").Number(bundles_).Text(": FAILED. ");
  if (step_ == Step::kOpenBundle) {
    // The check has logged nothing about it yet, not even its name.
    line.Text(std::string_view(path_.data(), pathLength_)).Text(": ");
  }
  line.Text(why).Text(": ").Text(status).Text(".");
  (void)stream_.SendText(line.View());
  ++bundlesFailed_;
  opened_ = Opened::kNothing;
  pageBegun_ = false;
  reader_.Close();
  book_.Close();
  file_.Close();
  BN_TRACE_TOP_SPAN_SINCE(reader::kSpanPagesCheckBundle, bundleBeganTrace_, 0);
  yield_ = true;
  MoveTo(Step::kNextBundle);
}

void PagesCheck::Fail(std::string_view why, std::string_view status) noexcept {
  core::LogLine line;
  line.Text("pages check: FAILED. ").Text(why);
  if (!status.empty()) {
    line.Text(": ").Text(status);
  }
  line.Text(".");
  (void)stream_.SendText(line.View());
  stopped_ = true;
  Finish();
}

void PagesCheck::Finish() noexcept {
  if (listing_ != core::kNoDirectory) {
    meter_.CloseDirectory(listing_);
    listing_ = core::kNoDirectory;
  }
  // Bundles with no imported chapter give the check nothing to lay out.
  const bool nothingLaidOut = totals_.chapters == 0;
  const bool passed = bundlesFailed_ == 0 && !stopped_ && !nothingLaidOut;
  core::LogLine line;
  if (bundles_ != 0) {
    line.Text("pages check: ")
        .Count(bundles_, " bundle, ", " bundles, ")
        .Count(totals_.chapters, " chapter, ", " chapters, ")
        .Count(totals_.blocks, " block, ", " blocks, ")
        .Count(totals_.characters, " character.", " characters.");
    (void)stream_.SendText(line.View());
    for (std::size_t way = 0; way < kWaysSaidInFull; ++way) {
      const WayFigures& figures = totals_.ways[way];
      line.Clear();
      line.Text("pages check: ")
          .Text(WayName(static_cast<Way>(way)))
          .Text(": ")
          .Count(figures.pages, " page", " pages")
          .Text(" in ")
          .Number(figures.us / 1000)
          .Text(" ms, ")
          .Number(Each(figures.us, figures.pages))
          .Text(" us a page, the card took ")
          .Number(Each(figures.cardUs, figures.pages))
          .Text(" us of it; the slowest page ")
          .Number(figures.longestUs)
          .Text(" us.");
      (void)stream_.SendText(line.View());
    }
    line.Clear();
    line.Text("pages check: the longest step of the pager ")
        .Number(totals_.ways[kDownTimed].longestStepUs)
        .Text(" us, a call of the ")
        .Text(totals_.ways[kDownTimed].longestStepRead ? "reader." : "setter.");
    (void)stream_.SendText(line.View());
  }
  if (passed) {
    (void)stream_.SendText("pages check: passed.");
  } else if (bundlesFailed_ != 0) {
    // (Fail() has logged a failure that is not a bundle's.)
    line.Clear();
    line.Text("pages check: FAILED: the check could not lay out ")
        .Number(bundlesFailed_)
        .Text(" of ")
        .Count(bundles_, " bundle", " bundles")
        .Text(", or the second way down produced different pages.");
    (void)stream_.SendText(line.View());
  } else if (!stopped_) {
    line.Clear();
    line.Text("pages check: FAILED. No bundle in ")
        .Text(kFolder)
        .Text(" has an imported chapter: import them with bn-bundle import or the import check.");
    (void)stream_.SendText(line.View());
  }
  line.Clear();
  line.Text("pages check: the longest step: ").Number(longestStepUs_).Text(" us, ").Text(LongestStepName()).Text(".");
  (void)stream_.SendText(line.View());

  std::uint64_t longest = 0;
  for (std::size_t way = 0; way < kWaysSaidInFull; ++way) {
    longest = std::max(longest, totals_.ways[way].longestUs);
  }
  pagesCheck.Set(passed ? 1 : 0);
  pagesDownUs.Set(core::Clamped(Each(totals_.ways[kDown].us, totals_.ways[kDown].pages)));
  pagesUpUs.Set(core::Clamped(Each(totals_.ways[kUp].us, totals_.ways[kUp].pages)));
  pagesEnteredUs.Set(core::Clamped(Each(totals_.ways[kEntered].us, totals_.ways[kEntered].pages)));
  pagesLongestUs.Set(core::Clamped(longest));
  BN_TRACE_TOP_SPAN_SINCE(reader::kSpanPagesCheck, beganTrace_, passed ? 1 : 0);
  state_ = passed ? State::kPassed : State::kFailed;
  step_ = Step::kNone;
}

const PagesCheck* CheckPages(reader::App& app) noexcept {
  const reader::Services& device = app.Device();
  return Added(app, new (std::nothrow) PagesCheck(device.storage, device.clock, app.Stream(), hyphenation::BuiltIn(),
                                                  reader::kDefaultLanguage));
}

}  // namespace bn::checks

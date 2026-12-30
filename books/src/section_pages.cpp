#include "books/section_pages.h"

#include <algorithm>
#include <array>
#include <expected>
#include <optional>

#include "books/book_shelf.h"
#include "books/contents_places.h"
#include "books/page_finder.h"
#include "books/page_index.h"
#include "core/log_line.h"
#include "epub/segment.h"

namespace bn::reader {

using layout::ChapterPlace;

struct SectionPages::Other {
  enum class Stage : std::uint8_t { kNext, kEdges, kOpen, kLoad, kRestore, kCount, kSave, kCut };
  explicit Other(core::Storage& storage) noexcept : index(storage) {}
  // At kNext the last document is done, and the next one uses the same memory,
  // with the file of the saved counts still open.
  Stage stage = Stage::kNext;
  epub::BundleChapter record;
  ChapterPlace cut;
  std::uint16_t cutIndex = UINT16_MAX;
  WorkspacePtr<ChapterTitles> titles;
  alignas(4) std::array<std::uint8_t, epub::kBundlePageBytes> page{};
  epub::SegmentReader reader{page};
  layout::ChapterHyphenators tables;
  struct Layout {
    PageCount count;
    std::optional<layout::ChapterPager> pager;
  };
  WorkspacePtr<Layout> layout;
  PageSummary summary;
  PageIndex index;
  PageIndexEntry entry;
  bool save = false;
  bool layingOut = false;
};

SectionPages::SectionPages(core::Storage& storage, core::TraceStream& stream) noexcept
    : storage_(storage), stream_(stream) {
  pieces_.fill(kUnknown);
}
SectionPages::~SectionPages() = default;

void SectionPages::Interrupt() noexcept {
  other_.reset();
  replay_.reset();
}

void SectionPages::Pause() noexcept {
  // A page turn borrows the setter. Keep the pages already counted in
  // a long sibling, abandoning only the one it was laying out.
  if (other_ && other_->stage == Other::Stage::kCount) {
    if (other_->layout) {
      other_->layout->pager.reset();
    }
    other_->layingOut = false;
  } else {
    Interrupt();
  }
}

void SectionPages::Imported() noexcept {
  if (state_ == State::kWaiting) {
    state_ = State::kOther;
  }
}

void SectionPages::TooLong(std::size_t document) noexcept { Keep(document, kNoCount); }

void SectionPages::Forget() noexcept {
  Interrupt();
  state_ = State::kIdle;
  totalsAt_.reset();
  pieces_.fill(kUnknown);
}

void SectionPages::Fail() noexcept {
  Interrupt();
  state_ = State::kFailed;
}

// The document at the cursor could not be read, or a page of it laid out, so
// the section has no number. The card may have failed one read, or the page
// shown may have needed too many faces for the document's to be held too, so
// the next page drawn tries once more. After that, or where the document has
// more pages than a count can have, it counts no more pages until Forget().
void SectionPages::NotCounted(bool tooLong, std::size_t page) noexcept {
  const bool last = tooLong || Kept(cursor_) == kFailedOnce;
  Keep(cursor_, last ? kNoCount : kFailedOnce);
  Fail();
  if (Kept(cursor_) != kNoCount) {
    return;
  }
  core::LogLine line;
  line.Text("book: chapter ").Number(cursor_ + 1).Text(": its pages are not counted for its section, since ");
  if (tooLong) {
    line.Text("it is too long");
  } else if (page == 0) {
    line.Text("the viewer could not read its text");
  } else {
    line.Text("the viewer could not lay out page ").Number(page);
  }
  stream_.SendText(line.View());
}

bool SectionPages::Pending(std::size_t document) const noexcept {
  return document_ == document && (state_ == State::kLocal || state_ == State::kOther);
}

std::optional<PageCount::Number> SectionPages::Number(BookShelf& shelf, std::size_t document,
                                                      std::optional<ChapterTitles::Section> section,
                                                      const PageCount& count, const layout::ChapterPage& page,
                                                      std::optional<PaginationKey> key) noexcept {
  if (!section) {
    Interrupt();
    state_ = State::kIdle;
    return std::nullopt;
  }
  if (state_ == State::kIdle || state_ == State::kFailed || document_ != document || section_ != *section ||
      key_ != key) {
    Interrupt();
    // Where a section runs on into another document, its first and last
    // documents identify it: no other section crosses the same boundary.
    if (section->first == section->last || section->first != section_.first || section->last != section_.last) {
      totalsAt_.reset();
    }
    shelf_ = &shelf;
    auto* space = shelf.Workspace();
    workspace_ = space && space->Reserved() ? space : nullptr;
    document_ = document;
    section_ = *section;
    key_ = key;
    skip_.reset();
    end_.reset();
    checked_ = false;
    state_ = State::kLocal;
    if (section_.first != section_.last) {
      Frame();
      if (Uncountable()) {
        state_ = State::kFailed;
      }
    }
  }
  const auto number = count.NumberOf(document, page);
  if (!number) {
    return std::nullopt;
  }
  if (state_ == State::kLocal) {
    Local(count);
  }
  if (state_ != State::kReady || !skip_ || !end_) {
    return std::nullopt;
  }
  // The page can run on past the next heading, into a counted page of the
  // next section. It is then the last page of its own section.
  const std::size_t last = std::min(number->page, *end_);
  // A jump to a heading between canonical page starts can show a page that
  // ends before the section's first counted start. It opens page one.
  const std::size_t within = last > *skip_ ? last - *skip_ : 1;
  return PageCount::Number{.page = before_ + within, .pages = std::max<std::size_t>(total_, 1)};
}

SectionPages::Part SectionPages::Portion(std::size_t document) const noexcept {
  if (document == section_.first && (section_.trimFirst || section_.from != ChapterPlace{})) {
    return Part::kSuffix;
  }
  if (document == section_.last && (section_.trimLast || section_.until != ChapterPlace{})) {
    return Part::kPrefix;
  }
  return Part::kWhole;
}

// Moves the run of kept documents to where it covers the section, no farther
// than it has to, so that the sections around this one keep theirs. A section
// too long for that has the documents nearest to the one shown.
void SectionPages::Frame() noexcept {
  const std::size_t end = section_.last + 1;
  std::size_t first = 0;
  if (end - section_.first <= kMostKept) {
    first = std::clamp(firstKept_, end > kMostKept ? end - kMostKept : 0, section_.first);
  } else {
    first = std::clamp(document_ > kMostKept / 2 ? document_ - kMostKept / 2 : 0, section_.first, end - kMostKept);
  }
  // Each document that leaves the run gives its place to one that enters.
  const std::size_t from = std::min(first, firstKept_);
  const std::size_t moved = std::min(std::max(first, firstKept_) - from, kMostKept);
  for (std::size_t i = 0; i < moved; ++i) {
    pieces_[(from + i) % kMostKept] = kUnknown;
  }
  firstKept_ = first;
}

SectionPages::Piece SectionPages::Kept(std::size_t document) const noexcept {
  const bool kept = document >= firstKept_ && document - firstKept_ < kMostKept;
  return kept ? pieces_[document % kMostKept] : kUnknown;
}

void SectionPages::Keep(std::size_t document, Piece piece) noexcept {
  if (document >= firstKept_ && document - firstKept_ < kMostKept) {
    pieces_[document % kMostKept] = piece;
  }
}

void SectionPages::KeepPages(std::size_t document, std::size_t pages) noexcept {
  const Piece part = Portion(document) == Part::kPrefix ? kBeginning : Piece{0};
  Keep(document, static_cast<Piece>(part | pages));
}

std::optional<std::size_t> SectionPages::PagesOf(std::size_t document) const noexcept {
  const Piece piece = Kept(document);
  const bool beginning = (piece & kBeginning) != 0;
  if (piece >= kNoCount || beginning != (Portion(document) == Part::kPrefix)) {
    return std::nullopt;
  }
  return std::size_t{piece} & ~std::size_t{kBeginning};
}

// Whether another document of the section is known to have no count. The count
// of the document shown speaks for itself.
bool SectionPages::Uncountable() const noexcept {
  const std::size_t end = std::min(section_.last + 1, firstKept_ + kMostKept);
  for (std::size_t document = std::max(section_.first, firstKept_); document < end; ++document) {
    if (document != document_ && Kept(document) == kNoCount) {
      return true;
    }
  }
  return false;
}

// Takes the totals from the document that they were for to the one shown, by
// the pages between the two. Returns false where they are not known.
bool SectionPages::Move() noexcept {
  if (!totalsAt_) {
    return false;
  }
  std::size_t between = 0;
  for (std::size_t document = std::min(*totalsAt_, document_); document < std::max(*totalsAt_, document_); ++document) {
    const auto pages = PagesOf(document);
    if (!pages) {
      return false;
    }
    between += *pages;
  }
  before_ = *totalsAt_ < document_ ? before_ + between : before_ - between;
  totalsAt_ = document_;
  return true;
}

std::optional<std::size_t> SectionPages::ReadRank(std::uint16_t index, ChapterPlace cut, PaginationKey key,
                                                  std::size_t pages) const noexcept {
  ContentsPlaces hints(storage_, *shelf_, false);
  if (hints.More(index)) {
    return std::nullopt;
  }
  return hints.Rank(cut, key, pages);
}

bool SectionPages::SaveRank(std::size_t document, std::uint16_t index, ChapterPlace cut, PaginationKey key,
                            std::size_t pages, std::size_t rank) const noexcept {
  // Only idle replay takes this path.
  auto& bundle = shelf_->Bundle();
  if (index >= bundle.Book().contents) {
    return false;
  }
  const std::expected<epub::BundleChapter, epub::BundleStatus> read = bundle.ReadChapter(document);
  if (!read || cut.block >= read->blocks) {
    return false;
  }
  const epub::BundleChapter& record = *read;
  ContentsPlaces hints(storage_, *shelf_, true);
  if (hints.More(index)) {
    return true;
  }
  const auto identity = ContentsPlaces::Key(bundle, document, record);
  if (hints.Place(identity, record.blocks) != cut) {
    hints.Keep(identity, cut);
  }
  hints.KeepRank(cut, key, pages, rank);
  hints.Flush();
  return false;
}

void SectionPages::Local(const PageCount& count) noexcept {
  // The two boundaries may occupy the same sparse slot. Keep the
  // first rank even when replaying the second evicts its starts.
  if (!skip_) {
    skip_ = count.StartsBefore(section_.from);
  }
  if (!end_) {
    end_ = section_.until == ChapterPlace{} ? std::optional(count.Pages()) : count.StartsBefore(section_.until);
  }
  if (!checked_ && key_) {
    checked_ = true;
    const auto lookup = [&](std::uint16_t index, ChapterPlace cut, std::optional<std::size_t>& value) {
      if (!value) {
        const auto rank = ReadRank(index, cut, *key_, count.Pages());
        if (rank && count.AllowsRank(cut, *rank)) {
          value = rank;
        }
      }
    };
    lookup(section_.fromEntry, section_.from, skip_);
    lookup(section_.untilEntry, section_.until, end_);
  }
  if (!skip_ || !end_) {
    return;
  }
  replay_.reset();
  if (*end_ < *skip_) {
    Fail();
    return;
  }
  const std::size_t own = *end_ - *skip_;
  if (section_.first != section_.last) {
    KeepPages(document_, own);
  }
  if (Move()) {
    state_ = State::kReady;
    return;
  }
  before_ = 0;
  total_ = own;
  totalsAt_.reset();
  cursor_ = section_.first;
  Advance();
}

void SectionPages::Add(std::size_t pages) noexcept {
  if (cursor_ < document_) {
    before_ += pages;
  }
  total_ += pages;
  ++cursor_;
}

void SectionPages::Advance() noexcept {
  // At most one pass over the pieces kept. The first miss yields.
  while (cursor_ <= section_.last) {
    if (cursor_ == document_) {
      ++cursor_;
      continue;
    }
    const auto pages = PagesOf(cursor_);
    if (!pages) {
      state_ = State::kOther;
      return;
    }
    Add(*pages);
  }
  totalsAt_ = document_;
  state_ = State::kReady;
}

bool SectionPages::RestoreStep(PageFinder& finder) noexcept {
  if (state_ != State::kOther) {
    return false;
  }
  if (other_) {
    using Stage = Other::Stage;
    if (other_->stage == Stage::kCount || other_->stage == Stage::kSave || other_->stage == Stage::kCut ||
        other_->stage == Stage::kRestore) {
      return false;
    }
  }
  ReadOther(finder, 0);
  return true;
}

void SectionPages::Step(PageFinder& finder, const PageCount& count, std::uint64_t until) noexcept {
  if (state_ == State::kLocal) {
    Local(count);
    if (state_ != State::kLocal) {
      return;
    }
    // A distant boundary in a sparse count can share a slot with the
    // pages being read. Replay it without evicting their starts.
    if (!replay_) {
      replay_ = MakeIn<PageCount>(Scratch(), count);
      if (!replay_) {
        Fail();
        return;
      }
      replay_->Resume();
    }
    const ChapterPlace cut = skip_ ? section_.until : section_.from;
    if (const auto rank = replay_->StartsBefore(cut)) {
      if (!key_ ||
          !SaveRank(document_, skip_ ? section_.untilEntry : section_.fromEntry, cut, *key_, count.Pages(), *rank)) {
        Local(*replay_);
      }
      return;
    }
    const auto next = replay_->Next(cut);
    if (!next) {
      Fail();
      return;
    }
    const auto result = finder.CountStep(next->first, until);
    if (result == PageFinder::Counted::kMore) {
      return;
    }
    if (result == PageFinder::Counted::kFailed) {
      Fail();
      return;
    }
    replay_->Add(cut, finder.CountedPage(), finder.End());
    if (!replay_->Done() || replay_->Paused()) {
      Fail();
    }
    return;
  }
  ReadOther(finder, until);
}

// Adds the pages of the document at the cursor, and goes on to the next one
// whose pages it does not know.
void SectionPages::Finish(std::size_t pages) noexcept {
  const bool whole = Portion(cursor_) == Part::kWhole;
  KeepPages(cursor_, pages);
  Add(pages);
  Advance();
  // The region can lend the memory of the titles or of a count again only once
  // all of it is free.
  if (other_ && state_ == State::kOther && whole && !other_->layout) {
    other_->stage = Other::Stage::kNext;
  } else {
    other_.reset();
  }
}

// The current document stays open while a sibling is counted. Only the
// idle pager's scratch arrays are lent, and only on an index miss or
// when a boundary falls inside a sparse stretch.
void SectionPages::ReadOther(PageFinder& finder, std::uint64_t until) noexcept {
  using Stage = Other::Stage;
  const auto part = Portion(cursor_);
  auto& bundle = shelf_->Bundle();
  if (!other_ || other_->stage == Stage::kNext) {
    if (!bundle.IsOpen()) {
      Fail();
      return;
    }
    const std::expected<epub::BundleChapter, epub::BundleStatus> read = bundle.ReadChapter(cursor_);
    if (!read) {
      Fail();
      return;
    }
    const epub::BundleChapter& record = *read;
    if (!epub::IsImported(record.state)) {
      Interrupt();
      state_ = State::kWaiting;
      return;
    }
    if (record.state == epub::ChapterState::kRefused || PageFinder::HoldsOf(record) == PageFinder::Holds::kNothing) {
      Finish(0);
      return;
    }
    if (!other_) {
      other_ = MakeIn<Other>(Scratch(), storage_);
      if (!other_) {
        Fail();
        return;
      }
    }
    other_->record = record;
    other_->cut = {};
    other_->cutIndex = UINT16_MAX;
    other_->entry = {};
    other_->save = false;
    other_->stage = Stage::kOpen;
    if (part != Part::kWhole) {
      other_->titles = MakeIn<ChapterTitles>(Scratch(), Scratch());
      if (!other_->titles) {
        Fail();
        return;
      }
      const ChapterPlace at = part == Part::kSuffix ? ChapterPlace{.block = record.blocks} : ChapterPlace{};
      other_->titles->Begin(bundle, shelf_->File(), cursor_, record, at, false);
      other_->titles->UsePlaces(storage_, *shelf_);
      other_->stage = Stage::kEdges;
    } else if (other_->reader.BeginOpen(shelf_->File(), record) != epub::SegmentStatus::kOk) {
      Fail();
    }
    return;
  }
  Other& work = *other_;
  const ChapterPlace end{.block = work.record.blocks};
  switch (work.stage) {
    case Stage::kNext:
      return;
    case Stage::kEdges: {
      if (work.titles->Step()) {
        return;
      }
      const auto edge = work.titles->Edge(part == Part::kSuffix);
      if (!edge) {
        Fail();
        return;
      }
      work.cut = edge->place;
      work.cutIndex = edge->index;
      work.titles.reset();
      if (part == Part::kPrefix && work.cut == ChapterPlace{}) {
        Finish(0);
        return;
      }
      if (work.reader.BeginOpen(shelf_->File(), work.record) != epub::SegmentStatus::kOk) {
        Fail();
        return;
      }
      work.stage = Stage::kOpen;
      return;
    }
    case Stage::kOpen: {
      if (work.reader.Step()) {
        return;
      }
      if (work.reader.Status() != epub::SegmentStatus::kOk || work.reader.Blocks() != work.record.blocks) {
        NotCounted(false, 0);
        return;
      }
      work.tables = finder.TablesFor(work.reader);
      const auto key = finder.CountKey(cursor_, work.record, work.tables);
      if (key) {
        work.entry = {.documents = bundle.Book().documents, .chapter = cursor_, .blocks = end.block, .key = *key};
        const auto status = work.index.Summarize(shelf_->EpubPath(), work.entry, work.cut, work.summary);
        if (status == PageIndexStatus::kMore) {
          work.stage = Stage::kLoad;
          return;
        }
        work.save = status == PageIndexStatus::kMiss;
      }
      work.index.Cancel();
      work.stage = Stage::kCount;
      return;
    }
    case Stage::kLoad: {
      const auto status = work.index.Step();
      if (status == PageIndexStatus::kMore) {
        return;
      }
      if (status == PageIndexStatus::kOk) {
        const auto& summary = work.summary;
        if (part == Part::kWhole) {
          Finish(summary.pages);
        } else if (summary.before) {
          Finish(part == Part::kSuffix ? summary.pages - *summary.before : *summary.before);
        } else {
          if (const auto rank = ReadRank(work.cutIndex, work.cut, work.entry.key, summary.pages);
              rank && *rank >= summary.least && *rank <= summary.most) {
            Finish(part == Part::kSuffix ? summary.pages - *rank : *rank);
            return;
          }
          // The heading falls inside a sparse stretch. Restore only on
          // this path, then replay the missing starts in idle time.
          work.stage = Stage::kRestore;
        }
      } else {
        work.save = status == PageIndexStatus::kMiss;
        work.index.Cancel();
        work.stage = Stage::kCount;
      }
      return;
    }
    case Stage::kRestore: {
      const bool begin = !work.layout;
      if (begin) {
        work.layout = MakeIn<Other::Layout>(Scratch());
        if (!work.layout) {
          Fail();
          return;
        }
      }
      const auto status =
          begin ? work.index.Load(shelf_->EpubPath(), work.entry, work.layout->count) : work.index.Step();
      if (status == PageIndexStatus::kOk) {
        work.stage = Stage::kCut;
      } else if (status != PageIndexStatus::kMore) {
        Fail();
      }
      return;
    }
    case Stage::kSave:
      if (work.index.Step() != PageIndexStatus::kMore) {
        work.stage = Stage::kCut;
      }
      return;
    case Stage::kCut: {
      if (part == Part::kWhole) {
        Finish(work.layout->count.Pages());
        return;
      }
      if (const auto before = work.layout->count.StartsBefore(work.cut)) {
        if (work.entry.documents != 0 && work.layout->count.Pages() > PageCount::kMostKept &&
            SaveRank(cursor_, work.cutIndex, work.cut, work.entry.key, work.layout->count.Pages(), *before)) {
          return;
        }
        Finish(part == Part::kSuffix ? work.layout->count.Pages() - *before : *before);
        return;
      }
      break;
    }
    case Stage::kCount:
      if (!work.layout) {
        work.layout = MakeIn<Other::Layout>(Scratch());
        if (!work.layout) {
          Fail();
          return;
        }
        work.layout->count.Begin(cursor_);
      }
      break;
  }
  const auto next = work.layout->count.Next(work.cut);
  if (!next) {
    NotCounted(work.layout->count.TooLong(), work.layout->count.Pages() + 1);
    return;
  }
  const auto result =
      finder.OtherStep(work.reader, work.tables, work.layout->pager, next->first, !work.layingOut, until);
  work.layingOut = result == PageFinder::Counted::kMore;
  if (work.layingOut) {
    return;
  }
  if (result == PageFinder::Counted::kFailed || !work.layout->pager) {
    NotCounted(false, next->number);
    return;
  }
  work.layout->count.Add(work.cut, work.layout->pager->Page(), end);
  if (work.stage == Stage::kCut && (!work.layout->count.Done() || work.layout->count.Paused())) {
    NotCounted(false, next->number);
    return;
  }
  if (work.stage == Stage::kCount && work.layout->count.Done()) {
    work.stage =
        work.save && work.index.Save(shelf_->EpubPath(), work.entry, work.layout->count) == PageIndexStatus::kMore
            ? Stage::kSave
            : Stage::kCut;
  }
}

}  // namespace bn::reader

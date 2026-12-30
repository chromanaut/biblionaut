#include "reader/chapter_titles.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <random>
#include <string>
#include <string_view>
#include <vector>

#include "bundle_builder.h"
#include "core/block_file.h"
#include "core/storage.h"
#include "core/trace_stream.h"
#include "epub/bundle.h"
#include "epub/segment.h"
#include "layout/chapter_lines.h"
#include "reader/book_shelf.h"
#include "reader/card_paths.h"
#include "reader/contents_places.h"
#include "reader/pagination_key.h"
#include "storage_fakes.h"
#include "stream_fakes.h"
#include "trace_fakes.h"

// Which entry of the contents titles each page of a chapter, and what finding
// that costs the card.

namespace {

using bn::core::StorageStatus;
using bn::epub::BundleStatus;
using bn::epub::SegmentStatus;
using bn::layout::ChapterPlace;
using bn::reader::ChapterTitles;
using bn::reader::ContentsPlaces;
using bn::test::BookAnchor;
using bn::test::BookBlock;
using bn::test::BookChapter;
using bn::test::BookContentsEntry;
using bn::test::BookParagraph;
using bn::test::BookText;

constexpr std::string_view kPath = "/book.bundle";

// What finding the titles does with the places saved on the card: nothing; as
// the viewer, uses them; or, as the importer, saves those it finds.
enum class Places : std::uint8_t { kNone, kUse, kSave };

// A bundle of `chapters` and `contents`, open, and a shelf that names the file
// of the saved places. The shelf itself opens nothing.
struct Book {
  Book(const std::vector<BookChapter>& chapters, const std::vector<BookContentsEntry>& entries) : contents(entries) {
    EXPECT_EQ(storage.Start(), StorageStatus::kOk);
    EXPECT_TRUE(
        bn::test::WriteBundle(storage, kPath, chapters, 700, {}, {}, {}, {.title = "a book", .contents = entries}));
    EXPECT_EQ(file.Open(storage, kPath, bn::core::OpenMode::kRead), StorageStatus::kOk);
    EXPECT_EQ(bundle.Open(file), BundleStatus::kOk);
    EXPECT_EQ(bn::core::MakeDirectories(storage, bn::reader::kBundleFolder), StorageStatus::kOk);
  }

  // Finds the titles around the page that begins at `place` in `chapter`.
  // Returns how many reads of the card that took, and the most that one step
  // took in `mostInStep`. After `readsBeforeFailure` more reads, one read
  // fails; -1: none does.
  std::size_t Find(ChapterTitles& titles, std::size_t chapter, ChapterPlace place, int readsBeforeFailure = -1,
                   Places places = Places::kNone) {
    const std::expected<bn::epub::BundleChapter, BundleStatus> record = bundle.ReadChapter(chapter);
    if (!record) {
      ADD_FAILURE() << "the chapter's record could not be read";
      return 0;
    }
    // The count begins with the bundle's first block in the file's buffer, so
    // it does not depend on the block that the call before this one read last.
    std::array<std::uint8_t, 1> first{};
    if (!file.Seek(0) || file.Read(first) != 1) {
      ADD_FAILURE() << "the bundle's first byte could not be read";
      return 0;
    }
    storage.failReadAfter = readsBeforeFailure;
    const std::size_t before = storage.reads.size();
    titles.Begin(bundle, file, chapter, *record, place, places != Places::kSave);
    if (places != Places::kNone) {
      titles.UsePlaces(storage, shelf, places == Places::kSave);
    }
    mostInStep = 0;
    bool more = true;
    while (more) {
      const std::size_t reads = storage.reads.size();
      more = titles.Step();
      mostInStep = std::max(mostInStep, storage.reads.size() - reads);
    }
    return storage.reads.size() - before;
  }

  // The place saved for an entry of `chapter`, if one is.
  std::optional<ChapterPlace> Saved(std::size_t chapter, std::size_t entry) {
    const std::expected<bn::epub::BundleChapter, BundleStatus> record = bundle.ReadChapter(chapter);
    if (!record) {
      ADD_FAILURE() << "the chapter's record could not be read";
      return std::nullopt;
    }
    ContentsPlaces places(storage, shelf, false);
    EXPECT_FALSE(places.More(entry));
    return places.Place(ContentsPlaces::Key(bundle, chapter, *record), record->blocks);
  }

  // Has every read of the first byte of `text` in the bundle return a wrong
  // byte.
  void Spoil(std::string_view text) {
    const auto& bytes = storage.entries.at(std::string(kPath)).data;
    const auto found =
        std::ranges::search(bytes, text, {}, {}, [](char letter) { return static_cast<std::uint8_t>(letter); });
    ASSERT_FALSE(found.empty());
    storage.spoiledByte = static_cast<std::uint32_t>(found.begin() - bytes.begin());
  }

  std::vector<BookContentsEntry> contents;
  bn::test::FakeStorage storage;
  bn::test::FakeClock clock;
  bn::test::TraceFixture<64> trace;
  bn::test::FakeSink sink;
  bn::core::TraceStream stream{trace.tracer, sink};
  bn::reader::BookShelf shelf{storage, clock, stream};
  alignas(4) std::array<std::uint8_t, bn::epub::kBundlePageBytes> page{};
  std::array<std::uint8_t, 4096> buffer{};
  bn::core::BlockFile file{buffer};
  bn::epub::Bundle bundle{page};
  std::size_t mostInStep = 0;
};

// Finds the same titles in the plainest way: it searches for each entry's id
// by itself, and keeps every entry.
class PlainTitles {
 public:
  PlainTitles(Book& book, std::size_t chapter) {
    entries_ = EntriesOf(book, chapter, pages_);
    // For a page before them all, the entry placed latest in the nearest
    // earlier document that has entries.
    for (std::size_t before = chapter; before-- > 0 && !previous_;) {
      std::size_t pages = 0;
      previous_ = Latest(EntriesOf(book, before, pages), {.block = UINT32_MAX});
    }
  }

  // The entry that titles the page that begins at `place`: the latest placed
  // at or before it, or else the entry for a page before them all.
  std::optional<std::size_t> EntryAt(ChapterPlace place) const {
    const std::optional<std::size_t> title = Latest(entries_, place);
    return title ? title : previous_;
  }

  // Where the entry of that number is, if the chapter has its id before its
  // end.
  std::optional<ChapterPlace> PlaceOf(std::size_t index, std::uint32_t blocks) const {
    const auto entry = std::ranges::find(entries_, index, &Placed::index);
    return entry != entries_.end() && entry->placed && entry->place.block < blocks ? std::optional(entry->place)
                                                                                   : std::nullopt;
  }

  std::size_t AnchorPages() const { return pages_; }
  std::size_t Missing() const {
    return static_cast<std::size_t>(std::ranges::count_if(entries_, [](const Placed& entry) { return !entry.placed; }));
  }
  bool OutOfOrder() const {
    return std::ranges::adjacent_find(entries_, [](const Placed& one, const Placed& next) {
             return one.placed && next.placed && Before(next.place, one.place);
           }) != entries_.end();
  }

 private:
  struct Placed {
    std::size_t index = 0;
    bool placed = false;
    ChapterPlace place;
  };

  static std::vector<Placed> EntriesOf(Book& book, std::size_t chapter, std::size_t& pages) {
    const std::expected<bn::epub::BundleChapter, BundleStatus> record = book.bundle.ReadChapter(chapter);
    if (!record) {
      ADD_FAILURE() << "the chapter's record could not be read";
      return {};
    }
    alignas(4) std::array<std::uint8_t, bn::epub::kBundlePageBytes> page{};
    bn::epub::SegmentReader reader(page);
    const bool open = reader.Open(book.file, *record) == SegmentStatus::kOk;
    pages = reader.AnchorPages();
    std::vector<Placed> entries;
    for (std::size_t i = 0; i < book.contents.size(); ++i) {
      const BookContentsEntry& entry = book.contents[i];
      if (entry.document != chapter) {
        continue;
      }
      Placed placed{.index = i, .placed = entry.id.empty(), .place = {}};
      if (open && !entry.id.empty() && reader.FindAnchor(entry.id) == SegmentStatus::kOk && reader.Place().found) {
        placed.placed = true;
        placed.place = {.block = reader.Place().block, .into = reader.Place().into};
      }
      entries.push_back(placed);
    }
    return entries;
  }
  static std::optional<std::size_t> Latest(const std::vector<Placed>& entries, ChapterPlace place) {
    const Placed* title = nullptr;
    for (const Placed& entry : entries) {
      if (!Before(place, entry.place) && (title == nullptr || Later(entry, *title))) {
        title = &entry;
      }
    }
    return title != nullptr ? std::optional<std::size_t>(title->index) : std::nullopt;
  }
  static bool Before(ChapterPlace one, ChapterPlace other) {
    return one.block < other.block || (one.block == other.block && one.into < other.into);
  }
  // Whether `one` titles a page that both are at or before.
  static bool Later(const Placed& one, const Placed& other) {
    if (one.place != other.place) {
      return Before(other.place, one.place);
    }
    if (one.placed != other.placed) {
      return one.placed;
    }
    return one.placed ? one.index > other.index : one.index < other.index;
  }

  std::vector<Placed> entries_;
  std::optional<std::size_t> previous_;
  std::size_t pages_ = 0;
};

// A chapter of `blocks` paragraphs, each with an id at its start: "p0" and on.
BookChapter WithIds(std::size_t blocks) {
  BookChapter chapter;
  for (std::size_t i = 0; i < blocks; ++i) {
    BookBlock block;
    block.pieces = {BookAnchor("p" + std::to_string(i)), BookText("some text")};
    chapter.blocks.push_back(block);
  }
  return chapter;
}

// An entry for each of the first `count` ids of that chapter, `apart` ids
// apart.
std::vector<BookContentsEntry> EntriesFor(std::size_t count, std::size_t apart = 1) {
  std::vector<BookContentsEntry> entries;
  entries.reserve(count);
  for (std::size_t i = 0; i < count; ++i) {
    entries.push_back(
        {.depth = 0, .document = 0, .id = "p" + std::to_string(i * apart), .label = "part " + std::to_string(i)});
  }
  return entries;
}

class Random {
 public:
  explicit Random(std::uint32_t seed) : generator_(seed) {}
  // A number below `end`.
  std::size_t Below(std::size_t end) { return static_cast<std::size_t>(generator_()) % end; }

 private:
  std::mt19937 generator_;
};

// The name of the id of that number: `bytes` long or longer.
std::string IdName(std::size_t number, std::size_t bytes) {
  std::string name = "id" + std::to_string(number) + "-";
  if (name.size() < bytes) {
    name.append(bytes - name.size(), 'x');
  }
  return name;
}

// A chapter, and contents whose entries point into it and into the chapters
// before and after it. The chapter before has ids "p0" to "p9".
struct Made {
  BookChapter chapter;
  std::vector<BookContentsEntry> contents;
};

// Makes a chapter whose ids repeat, and fill up to several anchor pages, and
// contents whose entries have an id of the chapter's, none, one that the
// chapter lacks, or the id of another entry, in the chapter's order or in any.
Made Make(Random& random) {
  Made made;
  const std::size_t idBytes = std::array<std::size_t, 4>{4, 20, 120, 255}[random.Below(4)];
  const std::size_t names = 1 + random.Below(90);
  const std::size_t blocks = 1 + random.Below(60);
  std::size_t number = 0;
  for (std::size_t i = 0; i < blocks; ++i) {
    BookBlock block;
    const std::size_t ids = random.Below(5);
    for (std::size_t j = 0; j < ids; ++j) {
      // One id in four is any of the names, which the chapter may have
      // already or may have again.
      const bool any = random.Below(4) == 0;
      const std::size_t name = random.Below(names);
      block.pieces.push_back(BookAnchor(IdName(any ? name : number++ % names, idBytes)));
      block.pieces.push_back(BookText(std::string(random.Below(9), 'x')));
    }
    made.chapter.blocks.push_back(block);
  }
  made.chapter.idsAtEnd.push_back(IdName(names, idBytes));

  const std::size_t entries = random.Below(110);
  const bool ordered = random.Below(2) == 0;
  for (std::size_t i = 0; i < entries; ++i) {
    BookContentsEntry entry;
    const std::size_t kind = random.Below(12);
    const std::size_t name = random.Below(names + 1);
    const std::size_t longer = random.Below(20);
    entry.document = 1;
    if (kind == 0) {
      entry.document = 0;
    } else if (kind == 1) {
      entry.document = 2;
    }
    if (kind == 0) {
      entry.id = longer % 3 == 0 ? std::string() : "p" + std::to_string(longer / 2);
    } else if (kind == 2) {
      entry.id = "missing" + std::to_string(i);
    } else if (kind != 3) {
      entry.id = IdName(ordered ? i * (names + 1) / entries : name, idBytes);
    }
    entry.label = "part " + std::to_string(i) + std::string(longer == 0 ? 3000 : longer, '.');
    made.contents.push_back(entry);
  }
  return made;
}

std::vector<BookChapter> BetweenOthers(const BookChapter& chapter) {
  BookChapter after;
  after.blocks.push_back(BookParagraph("text"));
  return {WithIds(10), chapter, after};
}

TEST(ChapterTitles, TitlesEveryPageAsASearchForEachIdByItselfDoes) {
  std::size_t severalPages = 0;
  std::size_t missing = 0;
  std::size_t outOfOrder = 0;
  std::size_t manyEntries = 0;
  for (std::uint32_t seed = 1; seed <= 100; ++seed) {
    Random random(seed);
    const Made made = Make(random);
    Book book(BetweenOthers(made.chapter), made.contents);
    const PlainTitles plain(book, 1);
    severalPages += plain.AnchorPages() > 1 ? 1U : 0U;
    missing += plain.Missing() != 0 ? 1U : 0U;
    outOfOrder += plain.OutOfOrder() ? 1U : 0U;
    manyEntries += made.contents.size() > 80 ? 1U : 0U;

    // The titles found around a page anywhere in the chapter, for every page
    // that they serve.
    const std::size_t blocks = made.chapter.blocks.size();
    for (int target = 0; target < 3; ++target) {
      const std::size_t block = random.Below(blocks);
      const std::size_t into = random.Below(2) * 5;
      const ChapterPlace around = {.block = static_cast<std::uint32_t>(block),
                                   .into = static_cast<std::uint32_t>(into)};
      ChapterTitles titles;
      book.Find(titles, 1, around);
      ASSERT_TRUE(titles.Serves(1, around)) << "seed " << seed;
      for (std::uint32_t at = 0; at <= blocks; ++at) {
        for (const std::uint32_t characters : {0U, 5U, 1000U}) {
          const ChapterPlace place = {.block = at, .into = characters};
          if (!titles.Serves(1, place)) {
            continue;
          }
          const std::optional<std::size_t> wanted = plain.EntryAt(place);
          ASSERT_EQ(titles.EntryAt(place), wanted) << "seed " << seed << ", block " << at << ", into " << characters;
          const std::string label = wanted ? made.contents[*wanted].label : std::string();
          ASSERT_EQ(titles.TitleAt(place), std::string_view(label).substr(0, ChapterTitles::kMostTitleBytes))
              << "seed " << seed;
        }
      }
    }
  }
  EXPECT_GT(severalPages, 20U);
  EXPECT_GT(missing, 20U);
  EXPECT_GT(outOfOrder, 20U);
  EXPECT_GT(manyEntries, 10U);
}

TEST(ChapterTitles, ReadsTheCardAsOftenForManyEntriesAsForOne) {
  // The contents and the anchor page each fit in a block of the file, so the
  // number of entries makes no difference to the reads.
  std::vector<std::size_t> reads;
  for (const std::size_t entries : {1U, 2U, 12U, 36U}) {
    Book book({WithIds(36)}, EntriesFor(entries));
    ChapterTitles titles;
    reads.push_back(book.Find(titles, 0, {}));
    EXPECT_LE(book.mostInStep, 2U) << entries;
    for (std::uint32_t block = 0; block < entries; ++block) {
      if (titles.Serves(0, {.block = block})) {
        EXPECT_EQ(titles.EntryAt({.block = block}), std::size_t{block}) << entries;
      }
    }
  }
  EXPECT_LE(reads[0], 5U);
  EXPECT_EQ(reads, std::vector<std::size_t>(4, reads[0]));
}

TEST(ChapterTitles, ReadsNoAnchorPagePastTheLastIdItLooksFor) {
  // Two thousand ids fill several anchor pages, and both entries point into
  // the first.
  Book book({WithIds(2000)}, EntriesFor(2));
  ASSERT_GT(PlainTitles(book, 0).AnchorPages(), 4U);
  ChapterTitles titles;
  EXPECT_LE(book.Find(titles, 0, {}), 6U);
  EXPECT_EQ(titles.EntryAt({.block = 1}), std::size_t{1});
}

TEST(ChapterTitles, ReadsEachAnchorPageOnceForEntriesSpreadOverAllOfThem) {
  constexpr std::size_t kIds = 2000;
  constexpr std::size_t kEntries = 20;
  Book book({WithIds(kIds)}, EntriesFor(kEntries, kIds / kEntries));
  const std::size_t pages = PlainTitles(book, 0).AnchorPages();
  ASSERT_GT(pages, 4U);
  ChapterTitles titles;
  // An anchor page can lie across two blocks of the file.
  EXPECT_LE(book.Find(titles, 0, {}), 5U + (2 * pages));
  EXPECT_LE(book.mostInStep, 2U);
  EXPECT_EQ(titles.EntryAt({.block = kIds - 1}), kEntries - 1);
}

TEST(ChapterTitles, ServesNoPageWhereTheCardFailsAReadAndFindsTheTitlesOnceTheFileIsOpenAgain) {
  constexpr std::size_t kIds = 2000;
  constexpr std::size_t kEntries = 12;
  std::size_t reads = 0;
  {
    Book book({WithIds(kIds)}, EntriesFor(kEntries));
    ChapterTitles titles;
    reads = book.Find(titles, 0, {});
  }
  // Whichever read fails: of the contents, of the segment's directory or of an
  // anchor page.
  ASSERT_GT(reads, 1U);
  for (std::size_t failing = 0; failing < reads; ++failing) {
    Book book({WithIds(kIds)}, EntriesFor(kEntries));
    ChapterTitles titles;
    book.Find(titles, 0, {}, static_cast<int>(failing));
    EXPECT_EQ(book.storage.readsFailed, 1) << failing;
    EXPECT_FALSE(titles.Serves(0, {})) << failing;

    ASSERT_EQ(book.file.Reopen(book.storage, kPath), StorageStatus::kOk);
    book.Find(titles, 0, {});
    EXPECT_TRUE(titles.Serves(0, {})) << failing;
    for (std::uint32_t block = 0; block < kEntries; ++block) {
      EXPECT_EQ(titles.EntryAt({.block = block}), std::size_t{block}) << failing;
    }
  }
}

TEST(ChapterTitles, ServesNoPageWhereTheCardFailsTheReadOfAnId) {
  // The label of an entry of the second chapter puts the head of the entry
  // after it at the end of a block of the file, and that entry's id in the
  // next block.
  std::vector<BookContentsEntry> contents = {{.depth = 0, .document = 1, .id = "", .label = ""},
                                             {.depth = 0, .document = 0, .id = "p1", .label = "part"}};
  const std::vector<BookChapter> chapters(2, WithIds(3));
  constexpr std::size_t kHead = 6;
  constexpr std::size_t kBlock = 4096;
  {
    const Book book(chapters, contents);
    const std::size_t second = book.bundle.Table(bn::epub::BundleTable::kContents).offset + (2 * kHead);
    contents[0].label.assign(kBlock - (second % kBlock), 'x');
  }
  for (const int failing : {-1, 1}) {
    Book book(chapters, contents);
    ASSERT_EQ(
        (book.bundle.Table(bn::epub::BundleTable::kContents).offset + (2 * kHead) + contents[0].label.size()) % kBlock,
        0U);
    ChapterTitles titles;
    book.Find(titles, 0, {.block = 1}, failing);
    EXPECT_EQ(book.storage.readsFailed, failing < 0 ? 0 : 1);
    EXPECT_EQ(titles.Serves(0, {.block = 1}), failing < 0);
  }
}

TEST(ChapterTitles, PlacesTheEntriesBeforeAnAnchorPageThatIsDamaged) {
  // A byte of the last anchor page reads wrongly every time, so an entry
  // whose id is there stays at the chapter's start.
  constexpr std::size_t kIds = 2000;
  constexpr std::size_t kEntries = 20;
  Book book({WithIds(kIds)}, EntriesFor(kEntries, kIds / kEntries));
  book.Spoil("p" + std::to_string(kIds - 1));
  const PlainTitles plain(book, 0);
  ASSERT_GT(plain.Missing(), 0U);
  ASSERT_LT(plain.Missing(), kEntries);
  for (std::uint32_t around = 0; around < kIds; around += 100) {
    ChapterTitles titles;
    book.Find(titles, 0, {.block = around});
    EXPECT_EQ(titles.EntryAt({.block = around}), plain.EntryAt({.block = around})) << around;
    EXPECT_FALSE(titles.Serves(0, {.block = around})) << around;
  }
}

// Contents that need more than one reading of the ids, and saved places in
// several groups: an entry for every tenth id of 1,200, one whose id the
// chapter lacks, and one whose id is after the chapter's last block.
struct ManyEntries {
  ManyEntries() : chapter(WithIds(kIds)), contents(EntriesFor(kEntries, kIds / kEntries)) {
    static_assert(kEntries > 2 * ChapterTitles::kMostGathered);
    chapter.idsAtEnd.emplace_back("end");
    contents[kMissing].id = "missing";
    contents[kAtEnd].id = "end";
  }
  static constexpr std::size_t kIds = 1200;
  static constexpr std::size_t kEntries = 120;
  static constexpr std::size_t kMissing = 30;
  static constexpr std::size_t kAtEnd = 70;
  BookChapter chapter;
  std::vector<BookContentsEntry> contents;
};

TEST(ChapterTitles, SavesThePlaceOfEveryIdItFindsForTheImporter) {
  const ManyEntries many;
  Book book({many.chapter}, many.contents);
  const PlainTitles plain(book, 0);
  ASSERT_GT(plain.AnchorPages(), 2U);
  ChapterTitles titles;
  const std::size_t reads = book.Find(titles, 0, {}, -1, Places::kSave);
  // Three readings of the ids, an anchor page across two blocks each time.
  EXPECT_LE(reads, 10U + (6 * plain.AnchorPages()));
  EXPECT_LE(book.mostInStep, 2U);
  for (std::size_t entry = 0; entry < many.contents.size(); ++entry) {
    EXPECT_EQ(book.Saved(0, entry), plain.PlaceOf(entry, ManyEntries::kIds)) << entry;
  }
  EXPECT_FALSE(book.Saved(0, ManyEntries::kMissing));
  EXPECT_FALSE(book.Saved(0, ManyEntries::kAtEnd));
}

TEST(ChapterTitles, TitlesNoPageOfAChaptersStartByAnEntryWhoseIdTheStartDoesNotHave) {
  BookChapter chapter;
  for (int i = 0; i < 6; ++i) {
    chapter.blocks.push_back(BookParagraph("text"));
  }
  chapter.blocks[3].pieces.insert(chapter.blocks[3].pieces.begin(), BookAnchor("in"));
  const std::vector<BookContentsEntry> contents = {{.document = 0, .id = "", .label = "The chapter"},
                                                   {.document = 0, .id = "in", .label = "In the start"},
                                                   {.document = 0, .id = "after", .label = "After it"}};
  for (const auto state : {bn::epub::ChapterState::kWhole, bn::epub::ChapterState::kStarted}) {
    chapter.state = state;
    Book book({chapter}, contents);
    ChapterTitles titles;
    book.Find(titles, 0, {});
    const bool started = state == bn::epub::ChapterState::kStarted;
    EXPECT_EQ(titles.OfStart(), started);
    // Page 1, and a page after the id. In a whole chapter that lacks an id, the
    // entry is placed at the chapter's beginning, after the others there.
    ASSERT_TRUE(titles.Serves(0, {}));
    EXPECT_EQ(titles.EntryAt({}), std::optional<std::size_t>{0});
    book.Find(titles, 0, {.block = 4, .into = 0});
    EXPECT_EQ(titles.EntryAt({.block = 4, .into = 0}), std::optional<std::size_t>{1});
    titles.Forget();
    EXPECT_FALSE(titles.OfStart());
  }
  // Only entries that the start does not have: none of them titles it.
  chapter.state = bn::epub::ChapterState::kStarted;
  Book book({chapter}, {{.document = 0, .id = "after", .label = "After it"}});
  ChapterTitles titles;
  book.Find(titles, 0, {});
  EXPECT_EQ(titles.EntryAt({}), std::nullopt);
}

TEST(ChapterTitles, WritesNothingForTheImporterWhereNoPlaceCanBeSaved) {
  BookChapter chapter = WithIds(3);
  chapter.idsAtEnd.emplace_back("end");
  Book book({chapter}, {{.depth = 0, .document = 0, .id = "end", .label = "the end"},
                        {.depth = 0, .document = 0, .id = "missing", .label = "nowhere"}});
  const int writes = book.storage.writes;
  ChapterTitles titles;
  book.Find(titles, 0, {}, -1, Places::kSave);
  EXPECT_EQ(titles.EntryAt({.block = 3}), 0U);
  EXPECT_EQ(book.storage.writes, writes);
}

TEST(ChapterTitles, LooksInTheChapterOnlyForTheIdsWithNoSavedPlace) {
  ManyEntries many;
  many.contents[ManyEntries::kMissing].id.clear();
  many.contents[ManyEntries::kAtEnd].id.clear();
  Book book({many.chapter}, many.contents);
  const PlainTitles plain(book, 0);
  {
    ChapterTitles titles;
    book.Find(titles, 0, {}, -1, Places::kSave);
  }
  const auto same = [&](std::uint32_t around) {
    ChapterTitles titles;
    const std::size_t reads = book.Find(titles, 0, {.block = around}, -1, Places::kUse);
    EXPECT_TRUE(titles.Serves(0, {.block = around})) << around;
    EXPECT_EQ(titles.EntryAt({.block = around}), plain.EntryAt({.block = around})) << around;
    return reads;
  };
  const std::size_t saved = same(700);
  // A group of saved places that is damaged: its entries are found in the
  // chapter again.
  auto& bytes = book.storage.entries.at(book.shelf.BundlePath() + ".toc").data;
  ASSERT_EQ(bytes.size(), 6U * 512);
  bytes[(3 * 512) + 100] ^= 1U;
  EXPECT_GT(same(700), saved);
  EXPECT_LE(same(700), saved + 2 + (2 * plain.AnchorPages()));
  bytes[(3 * 512) + 100] ^= 1U;

  // With every place saved, no anchor page is read: the last one, damaged,
  // costs nothing.
  book.Spoil("p1199");
  {
    ChapterTitles titles;
    book.Find(titles, 0, {});
    ASSERT_FALSE(titles.Serves(0, {}));
  }
  for (const std::uint32_t around : {0U, 700U, 1199U}) {
    EXPECT_EQ(same(around), saved) << around;
  }
}

TEST(ChapterTitles, KeepsThePageCountSavedForAnEntryWhereThePlaceIsTheSame) {
  // The importer has imported the chapter again, with the same result.
  Book book({WithIds(30)}, EntriesFor(30));
  constexpr bn::reader::PaginationKey kKey{.layout = 11, .chapter = 7};
  constexpr std::size_t kEntry = 25;
  constexpr ChapterPlace kPlace{.block = kEntry};
  const auto rank = [&] {
    ContentsPlaces places(book.storage, book.shelf, false);
    EXPECT_FALSE(places.More(kEntry));
    return places.Rank(kPlace, kKey, 40);
  };
  ChapterTitles titles;
  book.Find(titles, 0, {}, -1, Places::kSave);
  ASSERT_EQ(book.Saved(0, kEntry), kPlace);
  {
    ContentsPlaces places(book.storage, book.shelf, true);
    ASSERT_FALSE(places.More(kEntry));
    places.KeepRank(kPlace, kKey, 40, 17);
    places.Flush();
  }
  ASSERT_EQ(rank(), 17U);
  book.Find(titles, 0, {}, -1, Places::kSave);
  EXPECT_EQ(book.Saved(0, kEntry), kPlace);
  EXPECT_EQ(rank(), 17U);
}

}  // namespace

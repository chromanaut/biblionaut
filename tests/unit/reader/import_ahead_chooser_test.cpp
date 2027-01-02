#include "books/import_ahead_chooser.h"

#include <gtest/gtest.h>

#include <cstddef>
#include <optional>
#include <utility>
#include <vector>

#include "books/page_finder.h"
#include "books/shelf_importer.h"

namespace bn::reader {
namespace {

using Finding = ImportAheadChooser::Finding;
using Holds = PageFinder::Holds;
using NotImported = ShelfImporter::NotImported;
using Reach = ImportAheadChooser::Reach;

// A book whose chapters are in the states `holds`, which passes the states to
// the chooser as ImportAhead does. kNotImported for the chapter shown means
// that only its start is imported.
struct Book {
  explicit Book(std::vector<Holds> chapters) : holds(std::move(chapters)) {}

  void Begin(ImportAheadChooser& chooser, std::size_t chapter) const {
    chooser.Begin({.chapter = chapter}, holds.size());
  }

  // Returns the chapter that the chooser chooses next, or nothing. Adds each
  // chapter whose record the chooser requests to `read`.
  std::optional<std::size_t> Choose(ImportAheadChooser& chooser) {
    while (const std::optional<std::size_t> chapter = chooser.Next()) {
      read.push_back(*chapter);
      if (*chapter >= holds.size()) {
        ADD_FAILURE() << "chapter " << *chapter << " of " << holds.size();
        return std::nullopt;
      }
      const Finding finding = chooser.Add(holds[*chapter]);
      if (finding == Finding::kImport) {
        return chapter;
      }
      if (finding == Finding::kNothing) {
        break;
      }
    }
    chooser.Finish();
    return std::nullopt;
  }

  // Imports each chapter that the chooser chooses from `chapter`. Returns the
  // chapters in order.
  std::vector<std::size_t> ImportFrom(ImportAheadChooser& chooser, std::size_t chapter) {
    std::vector<std::size_t> chosen;
    Begin(chooser, chapter);
    while (const std::optional<std::size_t> next = Choose(chooser)) {
      chosen.push_back(*next);
      holds[*next] = Holds::kSomething;
    }
    return chosen;
  }

  std::vector<Holds> holds;
  std::vector<std::size_t> read;
};

using Chapters = std::vector<std::size_t>;

TEST(ImportAheadChooser, ChoosesTheChaptersAfterTheOneShownAndThenThoseBeforeItNearestFirst) {
  ImportAheadChooser chooser(Reach::kRestOfBook);
  Book book(std::vector<Holds>(6, Holds::kNotImported));
  book.holds[2] = Holds::kSomething;
  EXPECT_EQ(book.ImportFrom(chooser, 2), (Chapters{3, 4, 5, 1, 0}));
  EXPECT_TRUE(chooser.FinishedFrom(2));
}

TEST(ImportAheadChooser, ChoosesTheChapterShownFirstWhereOnlyItsStartIsImported) {
  for (const Reach reach : {Reach::kNextChapter, Reach::kRestOfBook}) {
    ImportAheadChooser chooser(reach);
    Book book({Holds::kNotImported, Holds::kNotImported, Holds::kNotImported});
    EXPECT_EQ(book.ImportFrom(chooser, 1), reach == Reach::kNextChapter ? (Chapters{1, 2}) : (Chapters{1, 2, 0}));
    // Down reaches the next chapter, even if only the start of the chapter
    // shown is imported.
    EXPECT_EQ(chooser.DownTo(), std::optional<std::size_t>{2});
  }
}

TEST(ImportAheadChooser, ChoosesEveryChapterNotImportedOnceFromAnyChapterOfABook) {
  std::size_t books = 0;
  for (std::size_t chapters = 1, combinations = 3; chapters <= 5; ++chapters, combinations *= 3) {
    for (std::size_t combination = 0; combination < combinations; ++combination) {
      std::vector<Holds> holds;
      holds.reserve(chapters);
      for (std::size_t chapter = 0, left = combination; chapter < chapters; ++chapter, left /= 3) {
        constexpr Holds kKinds[] = {Holds::kSomething, Holds::kNotImported, Holds::kNothing};
        holds.push_back(kKinds[left % 3]);
      }
      for (std::size_t from = 0; from < chapters; ++from) {
        Chapters expected;
        if (holds[from] == Holds::kNotImported) {
          expected.push_back(from);
        }
        std::optional<std::size_t> down;
        for (std::size_t chapter = from + 1; chapter < chapters; ++chapter) {
          if (holds[chapter] == Holds::kNotImported) {
            expected.push_back(chapter);
          }
          if (!down && holds[chapter] != Holds::kNothing) {
            down = chapter;
          }
        }
        for (std::size_t chapter = from; chapter-- > 0;) {
          if (holds[chapter] == Holds::kNotImported) {
            expected.push_back(chapter);
          }
        }
        ImportAheadChooser chooser(Reach::kRestOfBook);
        Book book(holds);
        ASSERT_EQ(book.ImportFrom(chooser, from), expected)
            << chapters << " chapters, combination " << combination << ", from " << from;
        ASSERT_EQ(chooser.DownTo(), down) << chapters << " chapters, combination " << combination << ", from " << from;
        ++books;
      }
    }
  }
  // The number of books of each length, times their chapters: 3 + 2 * 9 + 3 *
  // 27 + 4 * 81 + 5 * 243.
  EXPECT_EQ(books, 1641U);
}

TEST(ImportAheadChooser, WaitsWithoutPsramUnlessDownNeedsTheChapter) {
  const ImportAheadChooser chooser(Reach::kRestOfBook);
  EXPECT_TRUE(chooser.NeedsRest({.chapter = 1}));
  EXPECT_TRUE(chooser.NeedsRest({.chapter = 1, .endsChapter = true}));
  EXPECT_FALSE(chooser.NeedsRest({.chapter = 1, .startOnly = true}));
  EXPECT_FALSE(chooser.NeedsRest({.chapter = 1, .endsChapter = true, .missing = 2}));
  // Chapter 3 is the one after the page, because chapter 2 has nothing to show.
  EXPECT_FALSE(chooser.NeedsRest({.chapter = 1, .endsChapter = true, .missing = 3}));
}

TEST(ImportAheadChooser, WaitsWhereTheChapterThatDownNeedsHasFailed) {
  for (const bool keepsPages : {false, true}) {
    ImportAheadChooser chooser(Reach::kRestOfBook);
    chooser.Failed(2, NotImported::kFailed);
    EXPECT_TRUE(chooser.NeedsRest({.chapter = 1, .endsChapter = true, .missing = 2, .keepsPages = keepsPages}));
    EXPECT_TRUE(chooser.NeedsRest({.chapter = 2, .startOnly = true, .keepsPages = keepsPages}));
    EXPECT_FALSE(chooser.NeedsRest({.chapter = 2, .endsChapter = true, .missing = 3, .keepsPages = keepsPages}));
  }
}

// Returns the state of the nearest chapter with something to show or to import
// that `step` leads to from `from`, and that chapter, or nothing.
std::optional<std::size_t> Reached(const std::vector<Holds>& holds, std::size_t from, std::ptrdiff_t step) {
  for (std::ptrdiff_t at = static_cast<std::ptrdiff_t>(from) + step; at >= 0 && at < std::ssize(holds); at += step) {
    if (holds[static_cast<std::size_t>(at)] != Holds::kNothing) {
      return static_cast<std::size_t>(at);
    }
  }
  return std::nullopt;
}

TEST(ImportAheadChooser, WaitsWithPsramOnlyWhereUpOrDownNeedsAnotherImport) {
  // Each book of up to four chapters, from each chapter, with no failed chapter
  // or with one. The chooser imports every chapter that it chooses.
  std::size_t waits = 0;
  std::size_t begins = 0;
  for (std::size_t chapters = 1, combinations = 3; chapters <= 4; ++chapters, combinations *= 3) {
    for (std::size_t combination = 0; combination < combinations; ++combination) {
      std::vector<Holds> holds;
      for (std::size_t chapter = 0, left = combination; chapter < chapters; ++chapter, left /= 3) {
        constexpr Holds kKinds[] = {Holds::kSomething, Holds::kNotImported, Holds::kNothing};
        holds.push_back(kKinds[left % 3]);
      }
      for (std::size_t from = 0; from < chapters; ++from) {
        for (std::size_t failed = 0; failed <= chapters; ++failed) {
          ImportAheadChooser chooser(Reach::kRestOfBook);
          if (failed < chapters) {
            if (holds[failed] != Holds::kNotImported) {
              continue;
            }
            chooser.Failed(failed, NotImported::kFailed);
          }
          const ImportAheadChooser::Shown shown{
              .chapter = from, .startOnly = holds[from] == Holds::kNotImported, .keepsPages = true};
          Book book(holds);
          chooser.Begin(shown, chapters);
          while (const std::optional<std::size_t> chosen = book.Choose(chooser)) {
            const std::optional<std::size_t> up = Reached(book.holds, from, -1);
            const std::optional<std::size_t> down =
                book.holds[from] == Holds::kNotImported ? std::optional(from) : Reached(book.holds, from, 1);
            const auto ends = [&](std::optional<std::size_t> reached) {
              return reached && *reached != *chosen && book.holds[*reached] == Holds::kNotImported;
            };
            // Down continues the import of the rest of the chapter shown, which
            // does not wait, even if Up could end it.
            const bool expected = ends(down) || (ends(up) && *chosen != from);
            const ImportAheadChooser::Shown now{
                .chapter = from, .startOnly = book.holds[from] == Holds::kNotImported, .keepsPages = true};
            ASSERT_EQ(chooser.NeedsRest(now), expected)
                << chapters << " chapters, combination " << combination << ", from " << from << ", failed " << failed
                << ", chosen " << *chosen;
            ++(expected ? waits : begins);
            book.holds[*chosen] = Holds::kSomething;
          }
        }
      }
    }
  }
  EXPECT_GT(waits, 100U);
  EXPECT_GT(begins, 100U);
}

TEST(ImportAheadChooser, ReadsTheChapterThatUpReachesOnlyWithPsram) {
  const std::vector<Holds> holds{Holds::kSomething, Holds::kNothing, Holds::kSomething, Holds::kNotImported};
  for (const bool keepsPages : {false, true}) {
    ImportAheadChooser chooser(Reach::kRestOfBook);
    Book book(holds);
    chooser.Begin({.chapter = 2, .keepsPages = keepsPages}, holds.size());
    EXPECT_EQ(book.Choose(chooser), std::optional<std::size_t>{3});
    EXPECT_EQ(book.read, keepsPages ? (Chapters{1, 0, 2, 3}) : (Chapters{2, 3}));
  }
}

TEST(ImportAheadChooser, GoesOnWhereItStoppedOnceAChapterIsImported) {
  ImportAheadChooser chooser(Reach::kRestOfBook);
  Book book({Holds::kNotImported, Holds::kSomething, Holds::kSomething, Holds::kNotImported});
  book.Begin(chooser, 1);
  EXPECT_EQ(book.Choose(chooser), std::optional<std::size_t>{3});
  book.holds[3] = Holds::kSomething;
  EXPECT_EQ(book.Choose(chooser), std::optional<std::size_t>{0});
  // The chooser requests the record of the imported chapter again, but no
  // earlier record.
  EXPECT_EQ(book.read, (Chapters{1, 2, 3, 3, 0}));
  EXPECT_EQ(chooser.From(), 1U);
  EXPECT_FALSE(chooser.FinishedFrom(1));
}

TEST(ImportAheadChooser, GoesOnlyAsFarAsTheChapterThatDownReaches) {
  ImportAheadChooser chooser(Reach::kNextChapter);
  Book book({Holds::kNotImported, Holds::kSomething, Holds::kNothing, Holds::kNotImported, Holds::kNotImported});
  EXPECT_EQ(book.ImportFrom(chooser, 1), (Chapters{3}));
  EXPECT_EQ(chooser.DownTo(), std::optional<std::size_t>{3});
  EXPECT_EQ(book.read, (Chapters{1, 2, 3, 3}));
  book.holds[4] = Holds::kSomething;
  // Down reaches nothing from the last chapter.
  EXPECT_EQ(book.ImportFrom(chooser, 4), Chapters{});
  EXPECT_FALSE(chooser.DownTo().has_value());
}

TEST(ImportAheadChooser, DoesNotGoPastAChapterThatFailedWhereItGoesOnlyToTheNext) {
  ImportAheadChooser chooser(Reach::kNextChapter);
  Book book({Holds::kSomething, Holds::kNotImported, Holds::kNotImported});
  chooser.Failed(1, NotImported::kFailed);
  EXPECT_EQ(book.ImportFrom(chooser, 0), Chapters{});
  EXPECT_EQ(chooser.DownTo(), std::optional<std::size_t>{1});
}

TEST(ImportAheadChooser, PassesOverAChapterThatFailedUntilABookIsOpened) {
  ImportAheadChooser chooser(Reach::kRestOfBook);
  for (const NotImported why : {NotImported::kFailed, NotImported::kCardFailed}) {
    const std::vector<Holds> holds{Holds::kSomething, Holds::kNotImported, Holds::kNotImported};
    chooser.Failed(1, why);
    EXPECT_TRUE(chooser.MayImport());
    Book book(holds);
    EXPECT_EQ(book.ImportFrom(chooser, 0), (Chapters{2}));
    // Down still reaches the failed chapter.
    EXPECT_EQ(chooser.DownTo(), std::optional<std::size_t>{1});
    EXPECT_TRUE(chooser.FinishedFrom(0));
    EXPECT_FALSE(chooser.FinishedFrom(1));
    chooser.BookOpened();
    EXPECT_FALSE(chooser.FinishedFrom(0));
    Book again(holds);
    EXPECT_EQ(again.ImportFrom(chooser, 0), (Chapters{1, 2}));
  }
}

TEST(ImportAheadChooser, StopsInTheBookForAReasonThatHoldsForEveryChapter) {
  for (const NotImported why : {NotImported::kNoEpub, NotImported::kNoMemory, NotImported::kCardFull,
                                NotImported::kTooLarge, NotImported::kOtherRules}) {
    ImportAheadChooser chooser(Reach::kRestOfBook);
    EXPECT_TRUE(chooser.MayImport());
    chooser.Failed(1, why);
    EXPECT_FALSE(chooser.MayImport()) << ShelfImporter::NotImportedName(why);
    Book book({Holds::kSomething, Holds::kNotImported, Holds::kNotImported});
    EXPECT_EQ(book.ImportFrom(chooser, 0), Chapters{}) << ShelfImporter::NotImportedName(why);
    chooser.BookOpened();
    EXPECT_TRUE(chooser.MayImport());
    EXPECT_EQ(book.ImportFrom(chooser, 0), (Chapters{1, 2}));
  }
}

TEST(ImportAheadChooser, StopsInTheBookOnceMoreChaptersFailThanItRecords) {
  ImportAheadChooser chooser(Reach::kRestOfBook);
  for (std::size_t chapter = 0; chapter < ImportAheadChooser::kMostFailed; ++chapter) {
    chooser.Failed(chapter, NotImported::kFailed);
    // A chapter that fails twice counts once.
    chooser.Failed(chapter, NotImported::kFailed);
  }
  EXPECT_TRUE(chooser.MayImport());
  chooser.Failed(ImportAheadChooser::kMostFailed, NotImported::kFailed);
  EXPECT_FALSE(chooser.MayImport());
}

TEST(ImportAheadChooser, ImportsNothingWhereItsReachIsNothing) {
  ImportAheadChooser chooser(Reach::kNothing);
  EXPECT_FALSE(chooser.MayImport());
  Book book({Holds::kSomething, Holds::kNotImported, Holds::kNotImported});
  EXPECT_EQ(book.ImportFrom(chooser, 0), Chapters{});
  chooser.SetReach(Reach::kNextChapter);
  EXPECT_TRUE(chooser.MayImport());
  EXPECT_EQ(book.ImportFrom(chooser, 0), (Chapters{1}));
}

}  // namespace
}  // namespace bn::reader

#include "checks/book_walk.h"

#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "core/log_line.h"
#include "core/storage.h"
#include "core/trace_stream.h"
#include "storage_fakes.h"
#include "stream_fakes.h"
#include "trace_fakes.h"

namespace {

using bn::checks::BookWalk;
using bn::core::StorageStatus;
using Found = BookWalk::Found;
using Work = BookWalk::Work;

struct Walked {
  std::string path;
  std::uint32_t size = 0;
  std::uint32_t modified = 0;
  std::uint32_t position = 0;
  bool operator==(const Walked&) const = default;
};

struct WalkFixture {
  WalkFixture() { EXPECT_EQ(storage.Start(), StorageStatus::kOk); }

  // Stores a file of `size` bytes.
  void Put(const std::string& path, std::size_t size = 1) { storage.Put(path, std::vector<std::uint8_t>(size)); }

  // Steps the walk until it is over, and keeps the books it found. Returns the
  // result of its last step.
  Found Run() {
    walk->Begin();
    books.clear();
    for (int step = 0; step < 1'000; ++step) {
      const Found found = walk->Step();
      if (found == Found::kBook) {
        books.push_back({std::string(walk->Path()), walk->Size(), walk->Modified(), walk->Position()});
      } else if (found != Found::kNothing) {
        return found;
      }
    }
    ADD_FAILURE() << "the walk does not end";
    return Found::kNothing;
  }

  std::vector<std::string> Paths() const {
    std::vector<std::string> paths;
    paths.reserve(books.size());
    for (const Walked& book : books) {
      paths.push_back(book.path);
    }
    return paths;
  }
  std::vector<std::string> Lines() const {
    std::vector<std::string> lines;
    for (const bn::test::StreamItem& item : bn::test::ParseStream(sink.received)) {
      if (item.isFrame && item.type == bn::core::FrameType::kText) {
        lines.push_back(item.Text());
      }
    }
    return lines;
  }
  std::string Failure() const {
    bn::core::LogLine line;
    walk->AddFailure(line);
    return std::string(line.View());
  }

  bn::test::TraceFixture<64> trace;
  bn::test::FakeSink sink;
  bn::core::TraceStream stream{trace.tracer, sink};
  bn::test::FakeStorage storage;
  std::unique_ptr<BookWalk> walk = std::make_unique<BookWalk>(storage, stream, "some check");
  std::vector<Walked> books;
};

using Strings = std::vector<std::string>;

TEST(BookWalk, FindsTheBooksInBooksAndItsFoldersWithWhatStorageReportsOfThem) {
  WalkFixture fixture;
  fixture.Put("/books/a note.txt");
  fixture.Put("/books/b.epub", 20);
  fixture.Put("/books/more/c.EPUB", 30);
  fixture.Put("/books/z.epub", 40);
  fixture.Put("/top.epub");
  EXPECT_EQ(fixture.Run(), Found::kNoMore);
  // The fake numbers the files in the order in which the test wrote them, and
  // lists them by name.
  const std::vector<Walked> expected = {
      {"/books/b.epub", 20, 2, 2}, {"/books/more/c.EPUB", 30, 3, 1}, {"/books/z.epub", 40, 4, 4}};
  EXPECT_EQ(fixture.books, expected);
  EXPECT_EQ(fixture.Lines(), Strings{});
  EXPECT_EQ(fixture.storage.ListedCount(), 0);
}

TEST(BookWalk, SkipsHiddenNamesAndFoldersWhoseNamesLeaveNoRoomForABook) {
  WalkFixture fixture;
  fixture.Put("/books/._a.epub");
  fixture.Put("/books/.cache/hidden.epub");
  fixture.Put("/books/a.epub");
  // "/books/", a folder's name, "/" and "a.epub" are as long as a path may be
  // with a name of 241 bytes.
  const std::string longest(bn::core::Storage::kMaxPath - 14, 'f');
  fixture.Put("/books/" + longest + "/a.epub");
  fixture.Put("/books/" + longest + "f/a.epub");
  EXPECT_EQ(fixture.Run(), Found::kNoMore);
  EXPECT_EQ(fixture.Paths(), (Strings{"/books/a.epub", "/books/" + longest + "/a.epub"}));
  EXPECT_EQ(fixture.storage.directoryOpens, 2) << "/books and the folder with room for a book's name";
  EXPECT_EQ(fixture.Lines(), Strings{});
}

TEST(BookWalk, LooksInTheTopDirectoryWhereBooksIsMissingOrHasNoBook) {
  WalkFixture missing;
  missing.Put("/a.epub");
  missing.Put("/series/b.epub");
  EXPECT_EQ(missing.Run(), Found::kNoMore);
  EXPECT_EQ(missing.Paths(), (Strings{"/a.epub", "/series/b.epub"}));
  EXPECT_EQ(missing.Lines(), Strings{"some check: there is no /books. Looking in the top directory."});

  WalkFixture empty;
  empty.Put("/books/note.txt");
  empty.Put("/a.epub");
  EXPECT_EQ(empty.Run(), Found::kNoMore);
  EXPECT_EQ(empty.Paths(), Strings{"/a.epub"});
  EXPECT_EQ(empty.Lines(), Strings{"some check: no book in /books. Looking in the top directory."});

  // A book in a folder of /books is a book in /books.
  WalkFixture inFolder;
  inFolder.Put("/books/series/a.epub");
  inFolder.Put("/b.epub");
  EXPECT_EQ(inFolder.Run(), Found::kNoMore);
  EXPECT_EQ(inFolder.Paths(), Strings{"/books/series/a.epub"});

  WalkFixture nothing;
  EXPECT_EQ(nothing.Run(), Found::kNoMore);
  EXPECT_EQ(nothing.Paths(), Strings{});
}

TEST(BookWalk, LooksOneLevelDownAndLogsHowManyFoldersItSkippedForThat) {
  WalkFixture fixture;
  fixture.Put("/books/series/a.epub");
  fixture.Put("/books/series/extras/b.epub");
  fixture.Put("/books/series/more/c.epub");
  EXPECT_EQ(fixture.Run(), Found::kNoMore);
  EXPECT_EQ(fixture.Paths(), Strings{"/books/series/a.epub"});
  const Strings expected{"some check: skipped 2 folders inside a folder: the check looks only one level down."};
  EXPECT_EQ(fixture.Lines(), expected);
}

TEST(BookWalk, OpensOneDirectoryOrReadsOneEntryInEachStep) {
  WalkFixture fixture;
  fixture.Put("/books/series/a.epub");
  fixture.walk->Begin();
  // /books, the folder in it, the folder itself, its book, its end, and the
  // end of /books.
  const std::array<Work, 6> work = {Work::kOpenDirectory, Work::kList, Work::kOpenFolder,
                                    Work::kList,          Work::kList, Work::kList};
  const std::array<Found, 6> found = {Found::kNothing, Found::kNothing, Found::kNothing,
                                      Found::kBook,    Found::kNothing, Found::kNoMore};
  for (std::size_t step = 0; step < work.size(); ++step) {
    const int opens = fixture.storage.directoryOpens;
    EXPECT_EQ(fixture.walk->Next(), work.at(step)) << step;
    EXPECT_EQ(fixture.walk->Step(), found.at(step)) << step;
    EXPECT_EQ(fixture.storage.directoryOpens - opens, work.at(step) == Work::kList ? 0 : 1) << step;
  }
}

TEST(BookWalk, EndsWhereStorageFailsAndNamesWhatFailed) {
  WalkFixture unlistable;
  unlistable.Put("/books/a.epub");
  unlistable.storage.failListing = true;
  EXPECT_EQ(unlistable.Run(), Found::kFailed);
  EXPECT_EQ(unlistable.Failure(), "The check cannot list /books: failed");

  WalkFixture stops;
  stops.Put("/books/a.epub");
  stops.Put("/books/b.epub");
  stops.storage.failListingAfter = 1;
  EXPECT_EQ(stops.Run(), Found::kFailed);
  EXPECT_EQ(stops.Paths(), Strings{"/books/a.epub"});
  EXPECT_EQ(stops.Failure(), "The listing stopped: failed");

  // Something else holds open every file but one, so there is no room to list
  // the folder.
  WalkFixture folder;
  folder.Put("/books/series/a.epub");
  folder.Put("/other");
  std::array<bn::core::FileHandle, bn::core::Storage::kMaxOpen - 1> held{};
  for (bn::core::FileHandle& file : held) {
    file = folder.storage.Open("/other", bn::core::OpenMode::kRead).value_or(bn::core::kNoFile);
    ASSERT_NE(file, bn::core::kNoFile);
  }
  EXPECT_EQ(folder.Run(), Found::kFailed);
  EXPECT_EQ(folder.Failure(), "The check cannot list /books/series: too many open");
  folder.walk->Close();
  EXPECT_EQ(folder.storage.ListedCount(), 0);
}

TEST(BookWalk, BeginsAgainInBooksWithNothingKeptOfTheRunBefore) {
  WalkFixture fixture;
  fixture.Put("/a.epub");
  EXPECT_EQ(fixture.Run(), Found::kNoMore);
  EXPECT_EQ(fixture.Paths(), Strings{"/a.epub"});
  fixture.Put("/books/note.txt");
  fixture.Put("/books/series/b.epub");
  EXPECT_EQ(fixture.Run(), Found::kNoMore);
  EXPECT_EQ(fixture.Paths(), Strings{"/books/series/b.epub"});
  // /books has lost its book since the run before found one there.
  ASSERT_EQ(fixture.storage.Remove("/books/series/b.epub"), StorageStatus::kOk);
  EXPECT_EQ(fixture.Run(), Found::kNoMore);
  EXPECT_EQ(fixture.Paths(), Strings{"/a.epub"});

  // Each run counts only the folders that it skipped itself.
  WalkFixture nested;
  nested.Put("/books/series/a.epub");
  nested.Put("/books/series/extras/b.epub");
  EXPECT_EQ(nested.Run(), Found::kNoMore);
  EXPECT_EQ(nested.Run(), Found::kNoMore);
  const std::string skipped = "some check: skipped 1 folder inside a folder: the check looks only one level down.";
  EXPECT_EQ(nested.Lines(), (Strings{skipped, skipped}));
}

TEST(BookWalk, ClosesItsDirectoriesWhenBegunAgainClosedOrDestroyedPartway) {
  WalkFixture fixture;
  fixture.Put("/books/series/a.epub");
  const auto inTheFolder = [&fixture] {
    fixture.walk->Begin();
    while (fixture.walk->Step() != Found::kBook) {
    }
    EXPECT_EQ(fixture.storage.ListedCount(), 2);
  };
  inTheFolder();
  fixture.walk->Begin();
  EXPECT_EQ(fixture.storage.ListedCount(), 0);
  inTheFolder();
  fixture.walk->Close();
  EXPECT_EQ(fixture.storage.ListedCount(), 0);
  inTheFolder();
  fixture.walk.reset();
  EXPECT_EQ(fixture.storage.ListedCount(), 0);
}

}  // namespace

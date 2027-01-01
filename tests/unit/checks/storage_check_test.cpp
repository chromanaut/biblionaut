#include "checks/storage_check.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "books/trace_ids.h"
#include "storage_fakes.h"
#include "trace_fakes.h"

namespace {

using bn::checks::StorageCheck;
using bn::core::StorageStatus;
using bn::test::FakeStorage;
using State = bn::checks::StorageCheck::State;
using Step = bn::checks::StorageCheck::Step;

struct CheckFixture {
  CheckFixture() { EXPECT_EQ(storage.Start(), StorageStatus::kOk); }

  // Runs turns until the check ends, and returns how many it ran.
  int RunToTheEnd() {
    int turns = 0;
    while (check.CurrentState() == State::kRunning && turns < 1'000) {
      check.Tick();
      ++turns;
    }
    return turns;
  }

  // Creates the directory and the file, one in each turn. The next turn writes
  // the first block.
  void RunUntilWriting() {
    for (int turn = 0; turn < 2; ++turn) {
      check.Tick();
    }
  }

  // Runs the turns that create the directory and the file, write 64 blocks,
  // sync, reopen the file, read 64 blocks, and read 16 scattered pieces. The
  // next turn opens the file to change it.
  void RunUntilChanging() {
    for (int turn = 0; turn < 2 + 64 + 1 + 1 + 64 + 16; ++turn) {
      check.Tick();
    }
  }

  // Returns the values that the trace has for `id`, in order.
  std::vector<std::uint32_t> Recorded(bn::core::SpanId id) { return bn::test::ArgsOf(trace, id); }

  bn::test::TraceFixture<64> trace;
  FakeStorage storage;
  StorageCheck check{storage};
};

TEST(StorageCheck, DoesNothingUntilItIsBegun) {
  CheckFixture fixture;
  EXPECT_EQ(fixture.check.CurrentState(), State::kIdle);
  fixture.check.Tick();
  fixture.check.Tick();
  EXPECT_EQ(fixture.check.CurrentState(), State::kIdle);
  EXPECT_EQ(fixture.storage.changes, 0);
  EXPECT_EQ(fixture.storage.opens, 0);
}

TEST(StorageCheck, PassesWithStorageThatWorksAndLeavesNothingBehind) {
  CheckFixture fixture;
  fixture.check.Begin();
  EXPECT_EQ(fixture.check.CurrentState(), State::kRunning);
  EXPECT_EQ(fixture.storage.changes, 0) << "nothing happens until a turn";
  fixture.RunToTheEnd();
  EXPECT_EQ(fixture.check.CurrentState(), State::kPassed);
  EXPECT_EQ(fixture.check.FailedStep(), Step::kNone);

  // Only the top directory is left, and no file is open.
  EXPECT_EQ(fixture.storage.entries.size(), 1u);
  EXPECT_EQ(fixture.storage.OpenCount(), 0);

  // The check writes each of the 64 blocks with one write. It reads the file in
  // 64 reads, and then reads 16 scattered pieces.
  EXPECT_EQ(fixture.storage.writes, 64 + 2 + 2) << "one block overwritten, one appended, and the two small files";
  std::size_t wholeBlocks = 0;
  for (const FakeStorage::ReadCall& call : fixture.storage.reads) {
    wholeBlocks += call.size == StorageCheck::kBlockBytes ? 1 : 0;
  }
  EXPECT_GE(wholeBlocks, 64u);
  EXPECT_GE(fixture.storage.syncs, 4) << "the file, the file once changed, and each replacement";

  EXPECT_EQ(fixture.Recorded(bn::reader::kSpanStorageCheck), (std::vector<std::uint32_t>{1}));
}

TEST(StorageCheck, DoesOnePieceEachTurn) {
  CheckFixture fixture;
  fixture.check.Begin();
  fixture.RunUntilWriting();
  ASSERT_TRUE(fixture.storage.Has("/biblionaut-check/data.bin"));
  EXPECT_EQ(fixture.storage.writes, 0);
  for (int block = 1; block <= 64; ++block) {
    fixture.check.Tick();
    EXPECT_EQ(fixture.storage.writes, block);
  }
  EXPECT_EQ(fixture.storage.Contents("/biblionaut-check/data.bin").size(), 64u * 4096u);
  fixture.check.Tick();  // Syncs.
  EXPECT_EQ(fixture.storage.syncs, 1);
  fixture.check.Tick();  // Reopens the file.
  const std::size_t readsBefore = fixture.storage.reads.size();
  fixture.check.Tick();
  EXPECT_EQ(fixture.storage.reads.size(), readsBefore + 1) << "a block a turn";
}

TEST(StorageCheck, OverwritesPartOfTheFileInPlaceAndAppendsToIt) {
  CheckFixture fixture;
  fixture.check.Begin();
  fixture.RunUntilChanging();
  ASSERT_EQ(fixture.storage.writes, 64);
  ASSERT_EQ(fixture.storage.OpenCount(), 0);
  const FakeStorage::Bytes written = fixture.storage.Contents("/biblionaut-check/data.bin");
  ASSERT_EQ(written.size(), 64u * 4096u);

  fixture.check.Tick();  // Opens the file to change it, and overwrites one block.
  EXPECT_EQ(fixture.storage.OpenCount(), 1);
  EXPECT_EQ(fixture.storage.writes, 65);
  fixture.check.Tick();  // Appends one block, and syncs.
  EXPECT_EQ(fixture.storage.writes, 66);
  EXPECT_EQ(fixture.storage.syncs, 2);
  EXPECT_EQ(fixture.storage.OpenCount(), 0);

  const FakeStorage::Bytes& changed = fixture.storage.Contents("/biblionaut-check/data.bin");
  ASSERT_EQ(changed.size(), 65u * 4096u);
  const std::size_t from = StorageCheck::kChangedBlock * StorageCheck::kBlockBytes;
  for (std::size_t i = 0; i < written.size(); ++i) {
    const bool over = i >= from && i < from + StorageCheck::kBlockBytes;
    ASSERT_EQ(changed[i], over ? static_cast<std::uint8_t>(~written[i]) : written[i]) << "at " << i;
  }

  // The check reads four blocks, one in each turn.
  const std::size_t readsBefore = fixture.storage.reads.size();
  for (int block = 0; block < 4; ++block) {
    fixture.check.Tick();
  }
  EXPECT_EQ(fixture.storage.reads.size(), readsBefore + 4);
  EXPECT_EQ(fixture.storage.OpenCount(), 0);
  EXPECT_EQ(fixture.check.CurrentState(), State::kRunning);
}

TEST(StorageCheck, HasAsManyFilesOpenAtOnceAsStorageAllows) {
  CheckFixture fixture;
  fixture.check.Begin();
  fixture.RunUntilChanging();
  for (int turn = 0; turn < 2 + 4; ++turn) {
    fixture.check.Tick();  // Changes the file, and reads the blocks.
  }
  ASSERT_EQ(fixture.storage.OpenCount(), 0);
  const int most = static_cast<int>(bn::core::Storage::kMaxOpen);
  for (int open = 1; open < most; ++open) {
    fixture.check.Tick();
    EXPECT_EQ(fixture.storage.OpenCount(), open) << "one more a turn";
  }
  const int opensBefore = fixture.storage.opens;
  fixture.check.Tick();  // Opens the last file that storage allows, tries one more, and closes them all.
  EXPECT_EQ(fixture.storage.opens, opensBefore + 1) << "the one too many was not opened";
  EXPECT_EQ(fixture.storage.OpenCount(), 0);
  EXPECT_EQ(fixture.check.CurrentState(), State::kRunning);
}

TEST(StorageCheck, RemovesWhatItCreatedOneFileATurnAlsoAfterAFailure) {
  // Runs the check to its end, and returns how many files it removed in the
  // turns at the end of the run.
  const auto run = [](CheckFixture& fixture) {
    const auto removals = [&fixture] {
      return std::count_if(fixture.storage.log.begin(), fixture.storage.log.end(),
                           [](const std::string& call) { return call.starts_with("remove "); });
    };
    fixture.check.Begin();
    std::ptrdiff_t inARow = 0;
    for (int turn = 0; fixture.check.CurrentState() == State::kRunning && turn < 1'000; ++turn) {
      const std::ptrdiff_t before = removals();
      fixture.check.Tick();
      const std::ptrdiff_t removed = removals() - before;
      EXPECT_LE(removed, 1) << "in turn " << turn;
      inARow = removed == 0 ? 0 : inARow + removed;
    }
    return inARow;
  };
  // The data file, the replaced file, seven other files, and the directory.
  constexpr std::ptrdiff_t kCreated = 10;

  CheckFixture passes;
  EXPECT_EQ(run(passes), kCreated);
  EXPECT_EQ(passes.check.CurrentState(), State::kPassed);
  EXPECT_EQ(passes.storage.entries.size(), 1U);

  // This storage opens one file too many, so the check fails after it has
  // created every file.
  CheckFixture fails;
  fails.storage.moreOpen = 1;
  EXPECT_EQ(run(fails), kCreated);
  EXPECT_EQ(fails.check.CurrentState(), State::kFailed);
  EXPECT_EQ(fails.check.FailedStep(), Step::kOpenMany);
  EXPECT_EQ(fails.storage.entries.size(), 1U);
}

TEST(StorageCheck, FailsAndEndsWhenItCannotRemoveWhatItCreated) {
  CheckFixture fixture;
  fixture.check.Begin();
  fixture.RunUntilChanging();
  // The check changes the file, reads four blocks, opens many files, replaces
  // the small file twice, and reads it.
  for (int turn = 0; turn < 2 + 4 + 8 + 2 + 1; ++turn) {
    fixture.check.Tick();
  }
  ASSERT_EQ(fixture.check.CurrentState(), State::kRunning);
  fixture.storage.failRemoves = true;
  EXPECT_LE(fixture.RunToTheEnd(), 20);
  EXPECT_EQ(fixture.check.CurrentState(), State::kFailed);
  EXPECT_EQ(fixture.check.FailedStep(), Step::kCleanUp);
  EXPECT_EQ(fixture.check.FailedStatus(), StorageStatus::kFailed);
  EXPECT_EQ(fixture.Recorded(bn::reader::kInstantStorageCheckFailed), (std::vector<std::uint32_t>{1108}));
}

TEST(StorageCheck, KeepsTheLoopsPauseBetweenItsTurns) {
  // The pauses leave time for someone to use the panel and the buttons during
  // the run.
  CheckFixture fixture;
  fixture.check.Begin();
  while (fixture.check.CurrentState() == State::kRunning) {
    ASSERT_FALSE(fixture.check.WorkWaiting());
    fixture.check.Tick();
  }
}

TEST(StorageCheck, CanBeRunAgainButNotWhileItIsRunning) {
  CheckFixture fixture;
  fixture.check.Begin();
  fixture.RunUntilWriting();
  fixture.check.Tick();
  fixture.check.Tick();
  ASSERT_EQ(fixture.storage.writes, 2);
  fixture.check.Begin();  // The check is running, so this has no effect.
  fixture.check.Tick();
  EXPECT_EQ(fixture.storage.writes, 3);
  const int first = 5 + fixture.RunToTheEnd();
  ASSERT_EQ(fixture.check.CurrentState(), State::kPassed);

  fixture.check.Begin();
  EXPECT_EQ(fixture.check.CurrentState(), State::kRunning);
  EXPECT_EQ(fixture.RunToTheEnd(), first);
  EXPECT_EQ(fixture.check.CurrentState(), State::kPassed);
  EXPECT_EQ(fixture.storage.entries.size(), 1u);
}

TEST(StorageCheck, PassesWhenAnEarlierRunLeftFilesBehind) {
  CheckFixture fixture;
  fixture.storage.Put("/biblionaut-check/data.bin", FakeStorage::Bytes(10, 0x77));
  fixture.storage.Put("/biblionaut-check/settings", FakeStorage::Bytes(10, 0x77));
  fixture.storage.Put("/biblionaut-check/settings.tmp", FakeStorage::Bytes(10, 0x77));
  fixture.storage.Put("/biblionaut-check/open-3", FakeStorage::Bytes(10, 0x77));
  fixture.check.Begin();
  fixture.RunToTheEnd();
  EXPECT_EQ(fixture.check.CurrentState(), State::kPassed);
  EXPECT_EQ(fixture.storage.entries.size(), 1u);
}

TEST(StorageCheck, FailsWhenStorageFailsAndReportsTheStepAndStatus) {
  // There is no card.
  {
    CheckFixture fixture;
    fixture.storage.present = false;
    fixture.storage.started = false;
    fixture.check.Begin();
    fixture.RunToTheEnd();
    EXPECT_EQ(fixture.check.CurrentState(), State::kFailed);
    EXPECT_EQ(fixture.check.FailedStep(), Step::kMakeDirectory);
    EXPECT_EQ(fixture.check.FailedStatus(), StorageStatus::kAbsent);
    EXPECT_EQ(fixture.Recorded(bn::reader::kInstantStorageCheckFailed), (std::vector<std::uint32_t>{101}));
  }
  // The card is full.
  {
    CheckFixture fixture;
    fixture.storage.failWrites = StorageStatus::kNoSpace;
    fixture.check.Begin();
    fixture.RunToTheEnd();
    EXPECT_EQ(fixture.check.CurrentState(), State::kFailed);
    EXPECT_EQ(fixture.check.FailedStep(), Step::kWrite);
    EXPECT_EQ(fixture.check.FailedStatus(), StorageStatus::kNoSpace);
    EXPECT_EQ(fixture.storage.OpenCount(), 0);
    EXPECT_EQ(fixture.storage.entries.size(), 1u) << "it still cleans up";
    std::array<bn::core::TraceRecord, 64> records{};
    const std::size_t count = fixture.trace.tracer.Drain(records);
    bool failed = false;
    bool finished = false;
    for (std::size_t i = 0; i < count; ++i) {
      failed = failed || (records[i].id == bn::reader::kInstantStorageCheckFailed && records[i].arg == 307);
      finished = finished || (records[i].id == bn::reader::kSpanStorageCheck && records[i].arg == 0);
    }
    EXPECT_TRUE(failed);
    EXPECT_TRUE(finished);
  }
  // A sync, a read, or a rename fails.
  {
    CheckFixture fixture;
    fixture.storage.failSyncs = true;
    fixture.check.Begin();
    fixture.RunToTheEnd();
    EXPECT_EQ(fixture.check.FailedStep(), Step::kSync);
    EXPECT_EQ(fixture.check.FailedStatus(), StorageStatus::kFailed);
  }
  {
    CheckFixture fixture;
    fixture.check.Begin();
    fixture.RunUntilWriting();
    for (int turn = 0; turn < 66; ++turn) {
      fixture.check.Tick();  // Writes the blocks, syncs, and reopens the file.
    }
    fixture.storage.failReads = true;
    fixture.RunToTheEnd();
    EXPECT_EQ(fixture.check.CurrentState(), State::kFailed);
    EXPECT_EQ(fixture.check.FailedStep(), Step::kRead);
    EXPECT_EQ(fixture.check.FailedStatus(), StorageStatus::kFailed);
  }
  {
    CheckFixture fixture;
    fixture.storage.failRenames = true;
    fixture.check.Begin();
    fixture.RunToTheEnd();
    EXPECT_EQ(fixture.check.CurrentState(), State::kFailed);
    EXPECT_EQ(fixture.check.FailedStep(), Step::kReplace);
  }
}

TEST(StorageCheck, FailsOnStorageThatBreaksTheRulesForOpenFiles) {
  // This storage lets the check open a file that is already open for writing.
  {
    CheckFixture fixture;
    fixture.storage.sharesWriters = true;
    fixture.check.Begin();
    fixture.RunToTheEnd();
    EXPECT_EQ(fixture.check.CurrentState(), State::kFailed);
    EXPECT_EQ(fixture.check.FailedStep(), Step::kUpdate);
    EXPECT_EQ(fixture.check.FailedStatus(), StorageStatus::kOk) << "it opened, and should not have";
    EXPECT_EQ(fixture.storage.OpenCount(), 0);
    EXPECT_EQ(fixture.storage.entries.size(), 1u) << "it still cleans up";
    EXPECT_EQ(fixture.Recorded(bn::reader::kInstantStorageCheckFailed), (std::vector<std::uint32_t>{1200}));
  }
  // This storage allows one open file more than the interface states.
  {
    CheckFixture fixture;
    fixture.storage.moreOpen = 1;
    fixture.check.Begin();
    fixture.RunToTheEnd();
    EXPECT_EQ(fixture.check.CurrentState(), State::kFailed);
    EXPECT_EQ(fixture.check.FailedStep(), Step::kOpenMany);
    EXPECT_EQ(fixture.check.FailedStatus(), StorageStatus::kOk);
    EXPECT_EQ(fixture.storage.OpenCount(), 0);
    EXPECT_EQ(fixture.storage.entries.size(), 1u);
  }
  // The check can open one file fewer, because another file is open.
  {
    CheckFixture fixture;
    fixture.storage.Put("/other", FakeStorage::Bytes(1, 0x77));
    const bn::core::FileHandle held =
        fixture.storage.Open("/other", bn::core::OpenMode::kRead).value_or(bn::core::kNoFile);
    ASSERT_NE(held, bn::core::kNoFile);
    fixture.check.Begin();
    fixture.RunToTheEnd();
    EXPECT_EQ(fixture.check.CurrentState(), State::kFailed);
    EXPECT_EQ(fixture.check.FailedStep(), Step::kOpenMany);
    EXPECT_EQ(fixture.check.FailedStatus(), StorageStatus::kTooManyOpen);
    EXPECT_EQ(fixture.storage.OpenCount(), 1) << "only what was held";
    EXPECT_EQ(fixture.storage.entries.size(), 2u);
  }
}

TEST(StorageCheck, FailsIfTheFileIsGoneBeforeItIsChangedOrWrongAfterward) {
  // The file disappears just before the check changes it.
  {
    CheckFixture fixture;
    fixture.check.Begin();
    fixture.RunUntilChanging();
    fixture.storage.entries.erase("/biblionaut-check/data.bin");
    fixture.RunToTheEnd();
    EXPECT_EQ(fixture.check.CurrentState(), State::kFailed);
    EXPECT_EQ(fixture.check.FailedStep(), Step::kUpdate);
    EXPECT_EQ(fixture.check.FailedStatus(), StorageStatus::kNotFound);
  }
  // The faults are, in order: the overwritten block has its old contents, a
  // block beside it is different, the appended block is wrong, and the file has
  // the wrong length.
  for (const int fault : {0, 1, 2, 3}) {
    CheckFixture fixture;
    fixture.check.Begin();
    fixture.RunUntilChanging();
    fixture.check.Tick();
    fixture.check.Tick();  // Overwrites one block and appends one.
    FakeStorage::Bytes& data = fixture.storage.entries.at("/biblionaut-check/data.bin").data;
    ASSERT_EQ(data.size(), 65u * 4096u);
    const std::size_t from = StorageCheck::kChangedBlock * StorageCheck::kBlockBytes;
    if (fault == 0) {
      for (std::size_t i = from; i < from + StorageCheck::kBlockBytes; ++i) {
        data[i] = static_cast<std::uint8_t>(~data[i]);
      }
    } else if (fault == 1) {
      data[from + StorageCheck::kBlockBytes] ^= 0x01U;
    } else if (fault == 2) {
      data.back() ^= 0x01U;
    } else {
      data.resize(data.size() - 1);
    }
    fixture.RunToTheEnd();
    EXPECT_EQ(fixture.check.CurrentState(), State::kFailed) << fault;
    EXPECT_EQ(fixture.check.FailedStep(), Step::kReadUpdated) << fault;
    EXPECT_EQ(fixture.check.FailedStatus(), StorageStatus::kOk) << fault;
    EXPECT_EQ(fixture.storage.entries.size(), 1u) << fault;
  }
}

TEST(StorageCheck, FailsIfWhatItReadsBackIsNotWhatItWrote) {
  // One byte late in the file is wrong, and the read from start to end finds
  // it.
  {
    CheckFixture fixture;
    fixture.check.Begin();
    fixture.RunUntilWriting();
    for (int turn = 0; turn < 66; ++turn) {
      fixture.check.Tick();
    }
    fixture.storage.entries.at("/biblionaut-check/data.bin").data[200'000] ^= 0x01U;
    fixture.RunToTheEnd();
    EXPECT_EQ(fixture.check.CurrentState(), State::kFailed);
    EXPECT_EQ(fixture.check.FailedStep(), Step::kRead);
    EXPECT_EQ(fixture.check.FailedStatus(), StorageStatus::kOk) << "storage answered; the bytes were wrong";
    EXPECT_EQ(fixture.Recorded(bn::reader::kInstantStorageCheckFailed), (std::vector<std::uint32_t>{600}));
  }
  // The file changes after the check has read all of it, and the scattered
  // reads find that.
  {
    CheckFixture fixture;
    fixture.check.Begin();
    fixture.RunUntilWriting();
    for (int turn = 0; turn < 66 + 64; ++turn) {
      fixture.check.Tick();
    }
    FakeStorage::Bytes& data = fixture.storage.entries.at("/biblionaut-check/data.bin").data;
    std::ranges::fill(data, std::uint8_t{0});
    fixture.RunToTheEnd();
    EXPECT_EQ(fixture.check.CurrentState(), State::kFailed);
    EXPECT_EQ(fixture.check.FailedStep(), Step::kReadScattered);
  }
  // The file is shorter than the check wrote it.
  {
    CheckFixture fixture;
    fixture.check.Begin();
    fixture.RunUntilWriting();
    for (int turn = 0; turn < 65; ++turn) {
      fixture.check.Tick();  // Writes the blocks and syncs. The next turn reopens the file.
    }
    fixture.storage.entries.at("/biblionaut-check/data.bin").data.resize(1000);
    fixture.RunToTheEnd();
    EXPECT_EQ(fixture.check.CurrentState(), State::kFailed);
    EXPECT_EQ(fixture.check.FailedStep(), Step::kReopen);
  }
}

}  // namespace

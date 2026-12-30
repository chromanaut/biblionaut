#include "checks/storage_check.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "reader/trace_ids.h"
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

  // Runs turns until the check is no longer running. Returns how many it ran.
  int RunToTheEnd() {
    int turns = 0;
    while (check.CurrentState() == State::kRunning && turns < 1'000) {
      check.Tick();
      ++turns;
    }
    return turns;
  }

  // Turns until it is at `step`, about to do its first piece of it.
  void RunUntilWriting() {
    for (int turn = 0; turn < 2; ++turn) {
      check.Tick();
    }
  }

  // Turns until the check has written the file, read it back from end to end
  // and from all over, and is about to open it to change it: it makes the
  // directory and the file, writes 64 blocks, syncs, opens the file again,
  // reads 64 blocks, and reads 16 pieces.
  void RunUntilChanging() {
    for (int turn = 0; turn < 2 + 64 + 1 + 1 + 64 + 16; ++turn) {
      check.Tick();
    }
  }

  // What the trace holds under `id`, in order.
  std::vector<std::uint32_t> Recorded(bn::core::SpanId id) {
    std::array<bn::core::TraceRecord, 64> records{};
    const std::size_t count = trace.tracer.Drain(records);
    std::vector<std::uint32_t> numbers;
    for (std::size_t i = 0; i < count; ++i) {
      if (records[i].id == id) {
        numbers.push_back(records[i].arg);
      }
    }
    return numbers;
  }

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

  // Only the top directory is left, and nothing is open.
  EXPECT_EQ(fixture.storage.entries.size(), 1u);
  EXPECT_EQ(fixture.storage.OpenCount(), 0);

  // What it did on the way: 64 blocks written, one write of storage each;
  // the file read back in 64 reads, then 16 more all over it.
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
  fixture.RunUntilWriting();  // Creates the directory and the file.
  ASSERT_TRUE(fixture.storage.Has("/biblionaut-check/data.bin"));
  EXPECT_EQ(fixture.storage.writes, 0);
  for (int block = 1; block <= 64; ++block) {
    fixture.check.Tick();
    EXPECT_EQ(fixture.storage.writes, block);
  }
  EXPECT_EQ(fixture.storage.Contents("/biblionaut-check/data.bin").size(), 64u * 4096u);
  fixture.check.Tick();  // The sync.
  EXPECT_EQ(fixture.storage.syncs, 1);
  fixture.check.Tick();  // Opened again.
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

  fixture.check.Tick();  // Opens the file to change it, and writes over one block.
  EXPECT_EQ(fixture.storage.OpenCount(), 1);
  EXPECT_EQ(fixture.storage.writes, 65);
  fixture.check.Tick();  // Adds one block, and syncs.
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

  // Read back: four blocks, a turn each.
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
    fixture.check.Tick();  // Changed, added to, read back.
  }
  ASSERT_EQ(fixture.storage.OpenCount(), 0);
  const int most = static_cast<int>(bn::core::Storage::kMaxOpen);
  for (int open = 1; open < most; ++open) {
    fixture.check.Tick();
    EXPECT_EQ(fixture.storage.OpenCount(), open) << "one more a turn";
  }
  const int opensBefore = fixture.storage.opens;
  fixture.check.Tick();  // Opens the last file it may, requests one more, and closes them all.
  EXPECT_EQ(fixture.storage.opens, opensBefore + 1) << "the one too many was not opened";
  EXPECT_EQ(fixture.storage.OpenCount(), 0);
  EXPECT_EQ(fixture.check.CurrentState(), State::kRunning);
}

TEST(StorageCheck, RemovesWhatItCreatedOneFileATurnAlsoAfterAFailure) {
  // Runs the check to its end, and returns how many files it removed after it
  // began to remove everything it created.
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
  // The file of blocks, the small file, the seven others that it held open,
  // and the directory.
  constexpr std::ptrdiff_t kCreated = 10;

  CheckFixture passes;
  EXPECT_EQ(run(passes), kCreated);
  EXPECT_EQ(passes.check.CurrentState(), State::kPassed);
  EXPECT_EQ(passes.storage.entries.size(), 1U);

  // Storage opens one file too many: the check fails with all of them made.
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
  // Changed, added to, read back, held open together, replaced twice, read.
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
  // So that a run lasts long enough for someone to use the panel and the
  // buttons while the check uses the card.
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
  fixture.check.Begin();  // Does nothing: the check carries on.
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
  // No card.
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
  // A full card.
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
  // A sync, a read, a rename that fail.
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
      fixture.check.Tick();  // Written, synced, opened again.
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
  // A file that is open to be written can be opened again.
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
  // One more file can be open than the interface states.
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
  // Fewer can: something else holds one open.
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
  // The file is gone when the check is about to change it.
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
  // The block written over is as it was; a block beside it is not; the
  // block added is wrong; the file is not the length it should be.
  for (const int fault : {0, 1, 2, 3}) {
    CheckFixture fixture;
    fixture.check.Begin();
    fixture.RunUntilChanging();
    fixture.check.Tick();
    fixture.check.Tick();  // Changed and added to.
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
  // One byte wrong, late in the file: the read from end to end finds it.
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
  // Wrong only after the check has read the whole file: the scattered reads go
  // back over it.
  {
    CheckFixture fixture;
    fixture.check.Begin();
    fixture.RunUntilWriting();
    for (int turn = 0; turn < 66 + 64; ++turn) {
      fixture.check.Tick();
    }
    FakeStorage::Bytes& data = fixture.storage.entries.at("/biblionaut-check/data.bin").data;
    std::fill(data.begin(), data.end(), std::uint8_t{0});
    fixture.RunToTheEnd();
    EXPECT_EQ(fixture.check.CurrentState(), State::kFailed);
    EXPECT_EQ(fixture.check.FailedStep(), Step::kReadScattered);
  }
  // A file shorter than the check wrote.
  {
    CheckFixture fixture;
    fixture.check.Begin();
    fixture.RunUntilWriting();
    for (int turn = 0; turn < 65; ++turn) {
      fixture.check.Tick();  // Written and synced, not yet opened again.
    }
    fixture.storage.entries.at("/biblionaut-check/data.bin").data.resize(1000);
    fixture.RunToTheEnd();
    EXPECT_EQ(fixture.check.CurrentState(), State::kFailed);
    EXPECT_EQ(fixture.check.FailedStep(), Step::kReopen);
  }
}

}  // namespace

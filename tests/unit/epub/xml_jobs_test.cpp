#include "epub/xml_jobs.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <random>
#include <span>
#include <string>
#include <string_view>
#include <thread>

#include "clock_fakes.h"
#include "core/block_file.h"
#include "core/cooperative_jobs.h"
#include "core/inflate.h"
#include "core/work_slice.h"
#include "desktop/job_worker.h"
#include "draw/dither.h"
#include "draw/dither_jobs.h"
#include "draw/row_sink.h"
#include "epub/xml.h"
#include "job_fakes.h"
#include "storage_fakes.h"
#include "zip_builder.h"

namespace {

using bn::epub::XmlJobs;
using bn::epub::ZipStatus;

struct Sink final : bn::epub::XmlHandler {
  std::thread::id owner = std::this_thread::get_id();
  std::string text;
  std::size_t starts = 0;
  std::size_t ends = 0;
  XmlJobs* jobs = nullptr;
  void OnStartElement(std::string_view, const bn::epub::XmlAttributes&) noexcept override {
    EXPECT_EQ(owner, std::this_thread::get_id());
    ++starts;
    if (jobs) {
      jobs->Pause();
    }
  }
  void OnEndElement(std::string_view) noexcept override {
    EXPECT_EQ(owner, std::this_thread::get_id());
    ++ends;
  }
  void OnText(std::string_view value) noexcept override {
    EXPECT_EQ(owner, std::this_thread::get_id());
    text += value;
  }
  void OnEntity(std::string_view) noexcept override { FAIL(); }
};

struct Book {
  std::string expected;
  Sink sink;
  std::array<std::uint8_t, 65536> heap{};
  std::array<std::uint8_t, 4096> events{};
  bn::epub::XmlParser parser{heap};
  bn::test::FakeStorage storage;
  std::array<std::uint8_t, 2048> buffer{};
  bn::core::BlockFile file{buffer};
  bn::epub::ZipArchive archive;
  std::array<std::uint8_t, bn::core::Inflater::kWindowBytes> window{};
  bn::epub::ZipEntryReader reader{window};

  void Open(bool deflate, bool badCrc = false) {
    std::mt19937 random(123);  // NOLINT(bugprone-random-generator-seed): reproducible compressed input.
    std::string document = "<html><body>";
    for (int i = 0; i < 1000; ++i) {
      std::string text;
      for (int j = 0; j < 100; ++j) {
        text += static_cast<char>('a' + random() % 26);
      }
      document += "<p>" + text + "</p>";
      expected += text;
    }
    document += "</body></html>";
    bn::test::ZipBuilder zip;
    zip.Add("a", {document.begin(), document.end()}, {.deflate = deflate});
    storage.Put("/book", zip.Finish());
    ASSERT_EQ(storage.Start(), bn::core::StorageStatus::kOk);
    ASSERT_EQ(file.Open(storage, "/book", bn::core::OpenMode::kRead), bn::core::StorageStatus::kOk);
    ASSERT_EQ(archive.Open(file), ZipStatus::kOk);
    auto entry = archive.Find("a");
    ASSERT_TRUE(entry);
    if (badCrc) {
      entry->crc32 ^= 1U;
    }
    ASSERT_EQ(reader.Open(file, *entry), ZipStatus::kOk);
    ASSERT_EQ(parser.Begin(reader, sink, 16, bn::epub::XmlRepairs::kHtml, events), bn::epub::XmlStatus::kOk);
  }

  void Read(bn::core::JobExecutor& worker, bool badCrc = false, bool split = false,
            const bn::core::Deadline* deadline = nullptr) {
    XmlJobs jobs(worker);
    ASSERT_TRUE(jobs.Start(reader, parser));
    sink.jobs = split ? nullptr : &jobs;
    for (;;) {
      const auto next = jobs.Prepare();
      ASSERT_NE(next, XmlJobs::Next::kReplay);
      if (next != XmlJobs::Next::kReady) {
        std::this_thread::yield();
        continue;
      }
      const auto before = sink.starts + sink.ends;
      const auto previousBytes = sink.text.size();
      const bool more = jobs.Report(sink, split, deadline);
      if (deadline) {
        EXPECT_LE(sink.starts + sink.ends - before, 1U);
        if (sink.text.size() != previousBytes) {
          EXPECT_EQ(sink.starts + sink.ends, before);
        }
      }
      if (split) {
        EXPECT_LE(sink.starts + sink.ends - before, XmlJobs::kDeliveryTags);
      }
      if (!more) {
        break;
      }
    }
    jobs.Stop();
    EXPECT_EQ(sink.starts, 1002U);
    EXPECT_EQ(sink.ends, sink.starts);
    EXPECT_EQ(sink.text, expected);
    EXPECT_EQ(reader.Status(), badCrc ? ZipStatus::kBadChecksum : ZipStatus::kOk);
    EXPECT_EQ(parser.Status(), badCrc ? bn::epub::XmlStatus::kSourceFailed : bn::epub::XmlStatus::kOk);
  }
};

TEST(XmlJobs, OverlapsFragmentedReadsAndRefillsAcrossWindows) {
  bn::hw::DesktopJobWorker worker;
  Book book;
  book.Open(true);
  book.Read(worker);
}

TEST(XmlJobs, SplitsDeliveryAtTagBoundariesWithoutLosingEvents) {
  bn::hw::DesktopJobWorker worker;
  Book book;
  book.Open(true);
  book.Read(worker, false, true);
}

TEST(XmlJobs, ResumesAfterEveryEventWithAnExpiredDeadline) {
  bn::hw::DesktopJobWorker worker;
  bn::test::SteppingClock clock;
  const bn::core::Deadline deadline{clock, 0};
  Book book;
  book.Open(true);
  book.Read(worker, false, true, &deadline);
}

TEST(XmlJobs, ReportsBadChecksumAfterDeliveringFinalBytes) {
  bn::hw::DesktopJobWorker worker;
  Book book;
  book.Open(true, true);
  book.Read(worker, true);
}

TEST(XmlJobs, AStoredEntryUsesTheReaderDirectly) {
  Book book;
  book.Open(false);
  bn::core::CooperativeJobs worker;
  XmlJobs jobs(worker);
  EXPECT_FALSE(jobs.Start(book.reader, book.parser));
}

TEST(XmlJobs, WaitingDoesNotPollAgainOrReadTheCard) {
  bn::test::ControlledJobs worker;
  worker.held = true;
  worker.wakes = true;
  Book book;
  book.Open(true);
  {
    XmlJobs jobs(worker);
    ASSERT_TRUE(jobs.Start(book.reader, book.parser));
    for (unsigned calls = 0; calls < 8; ++calls) {
      const auto next = jobs.Prepare();
      if (next == XmlJobs::Next::kWaiting) {
        break;
      }
      ASSERT_EQ(next, XmlJobs::Next::kMore);
    }
    EXPECT_EQ(worker.polls, 1U);
    EXPECT_TRUE(jobs.WillWake());
    book.storage.failReads = true;
    EXPECT_EQ(jobs.Prepare(), XmlJobs::Next::kWaiting);
    EXPECT_EQ(worker.polls, 2U);
    EXPECT_FALSE(book.file.Failed());
  }
  EXPECT_EQ(worker.canceled, 1U);
}

// Keeps a real job in the slot, even after the worker has finished it. The
// other client must not wait for that job, collect it, or cancel it.
class SharedWorker final : public bn::core::JobExecutor {
 public:
  bool Submit(bn::core::Job& job) noexcept override {
    if (!worker_.Submit(job)) {
      ++refused;
      return false;
    }
    ++accepted;
    return true;
  }
  bool Advance() noexcept override { return worker_.Advance(); }
  void Cancel() noexcept override {
    ++canceled;
    worker_.Cancel();
  }
  unsigned accepted = 0;
  unsigned refused = 0;
  unsigned canceled = 0;

 private:
  bn::hw::DesktopJobWorker worker_;
};

struct Rows final : bn::draw::RowSink {
  static constexpr std::size_t kWidth = 512;
  static constexpr std::size_t kHeight = 16;
  std::array<std::array<std::uint8_t, kWidth>, kHeight> expected{};
  unsigned count = 0;

  void Row(std::uint32_t y, std::span<const std::uint8_t> gray) noexcept override {
    ASSERT_EQ(y, count);
    ASSERT_LT(y, expected.size());
    EXPECT_TRUE(std::ranges::equal(gray, expected[y]));
    ++count;
  }
};

TEST(XmlJobs, SharesOneWorkerWithPicturesThroughRejectionCancellationAndReuse) {
  SharedWorker worker;
  std::mt19937 random(127);  // NOLINT(bugprone-random-generator-seed): replay the same interruptions.
  for (unsigned round = 0; round < 24; ++round) {
    SCOPED_TRACE(round);
    Book book;
    const bool bad = round % 6 == 0;
    book.Open(true, bad);
    const auto accepted = worker.accepted;
    const auto refused = worker.refused;
    const auto canceled = worker.canceled;
    bn::draw::Ditherer serial;
    bn::draw::Ditherer parallel;
    std::array<std::int16_t, bn::draw::Ditherer::ErrorsFor(Rows::kWidth)> a{};
    auto b = a;
    Rows rows;
    bn::draw::DitherJobs picture(worker);
    ASSERT_TRUE(serial.Begin(Rows::kWidth, 4, a));
    ASSERT_TRUE(parallel.Begin(Rows::kWidth, 4, b));
    ASSERT_TRUE(picture.Begin(parallel, Rows::kWidth, Rows::kHeight));
    const auto fill = [&] {
      for (auto& row : rows.expected) {
        for (auto& pixel : row) {
          pixel = static_cast<std::uint8_t>(random());
        }
        picture.Push(row);
        ASSERT_TRUE(serial.Row(row));
      }
    };

    if (round % 3 == 0) {
      // The pictures have the slot, so every batch must run on this task, even
      // the one with the bad checksum.
      fill();
      book.Read(worker, bad, true);
      ASSERT_GT(worker.refused, refused);
      ASSERT_EQ(worker.accepted, accepted + 1);
      ASSERT_EQ(worker.canceled, canceled);
    } else {
      XmlJobs xml(worker);
      ASSERT_TRUE(xml.Start(book.reader, book.parser));
      // Stop after the submission, because another poll could release the slot.
      for (unsigned calls = 0; calls < 8 && worker.accepted == accepted; ++calls) {
        ASSERT_EQ(xml.Prepare(), XmlJobs::Next::kMore);
      }
      ASSERT_EQ(worker.accepted, accepted + 1);
      fill();
      ASSERT_EQ(worker.refused, refused + 1);
      const auto steps = static_cast<unsigned>(random() % Rows::kHeight);
      for (unsigned i = 0; i < steps; ++i) {
        ASSERT_TRUE(picture.Advance(true, rows));
      }
      if (round % 3 == 1) {
        picture.Cancel();
        ASSERT_EQ(worker.canceled, canceled);
        xml.Stop();
        ASSERT_EQ(worker.canceled, canceled + 1);
        continue;
      }
      xml.Stop();
      ASSERT_EQ(worker.canceled, canceled + 1);
    }
    while (picture.Advance(true, rows)) {
      std::this_thread::yield();
    }
    EXPECT_EQ(rows.count, Rows::kHeight);
  }
}

TEST(XmlJobs, BusyWorkerKeepsItsOtherJob) {
  struct Other final : bn::core::Job {
    bool Step() noexcept override {
      ran = true;
      return false;
    }
    bool ran = false;
  } other;
  bn::core::CooperativeJobs worker;
  ASSERT_TRUE(worker.Submit(other));
  Book book;
  book.Open(true);
  book.Read(worker);
  EXPECT_FALSE(other.ran);
  EXPECT_FALSE(worker.Advance());
  EXPECT_TRUE(other.ran);
}

}  // namespace

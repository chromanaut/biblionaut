// The fuzz target for the files that store a chapter's page count and where its
// pages start (books/page_index.h).
//
// Bit 0 of byte 0 selects whether the target repairs the checksum of each
// sector. The other bits select the place for which the target requests a
// summary. The rest is the file for one book and one layout, of at most 8,192
// bytes.
//
// The target decodes the file with its own code (ReadPlainly()), from the
// format in docs/page-index.md. It checks that:
//
//   - a step makes at most one read, one write, or one sync, and transfers at
//     most two sectors (tests/support/page_index_step.h);
//   - a load writes nothing. If ReadPlainly() finds a count, the load returns
//     the same pages and starts, and otherwise it ends with kMiss;
//   - a summary writes nothing, and ends with the same status as the load. It
//     states how many pages the chapter has, and how many of them begin before
//     the place. The file may keep the starts of only some pages. If these do not
//     determine the second number, the summary has bounds on it instead. After a
//     miss, the summary is empty;
//   - a second summary, from the file that the first one left open, is the
//     same, and does not read the directory again;
//   - saving the count that was loaded writes nothing;
//   - even after a bad file, a new count can be saved, and loads after a loss
//     of power.
#include <zlib.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

#include "books/card_paths.h"
#include "books/page_count.h"
#include "books/page_index.h"
#include "core/endian.h"
#include "core/storage.h"
#include "fuzz_support.h"
#include "layout/chapter_lines.h"
#include "page_index_step.h"
#include "storage_fakes.h"

namespace {

using bn::core::LoadLe16;
using bn::core::LoadLe32;
using bn::layout::ChapterPlace;
using bn::reader::PageCount;
using bn::reader::PageIndex;
using bn::reader::PageIndexStatus;
using bn::reader::PageSummary;
using bn::test::FakeStorage;

constexpr std::string_view kBook = "/books/Fuzz.epub";
constexpr bn::reader::PageIndexEntry kEntry{.documents = 1, .blocks = 16000, .key = {.layout = 7, .chapter = 11}};

PageIndexStatus Complete(PageIndex& index, PageIndexStatus status, FakeStorage& card, int left = 0) {
  for (int i = 0; status == PageIndexStatus::kMore; ++i) {
    BN_FUZZ_CHECK(i < 24, "too many steps");
    bool held = false;
    status = bn::test::StepPageIndex(index, card, held);
    BN_FUZZ_CHECK(held, "a step did more than one transfer or sync, or moved more than two sectors");
  }
  BN_FUZZ_CHECK(card.OpenCount() == left, "file left open, or closed");
  return status;
}

// The count that a file holds for the entry: how many pages it has, how many
// pages apart the kept starts are, and those starts.
struct PlainCount {
  std::size_t pages = 0;
  std::size_t apart = 1;
  std::vector<ChapterPlace> starts;
};

// Returns whether the sector at `at` is of the kind `kind`, has the format's
// version, and passes its checksum.
bool SectorIsWhole(std::span<const std::uint8_t> file, std::size_t at, std::string_view kind) {
  const std::span<const std::uint8_t> sector = file.subspan(at, 512);
  return std::equal(kind.begin(), kind.end(), sector.begin()) && LoadLe16(sector, 4) == bn::reader::kPageIndexFormat &&
         LoadLe32(sector, 508) == static_cast<std::uint32_t>(crc32(0, sector.data(), 508));
}

// Reads the count for the entry, the only chapter of its book, from the whole
// file. Returns nothing if the file has no valid count.
std::optional<PlainCount> ReadPlainly(FakeStorage::Bytes file) {
  // PageIndex reads a file that ends within the directory as if zeros followed.
  file.resize(std::max<std::size_t>(file.size(), 1024));
  std::optional<std::size_t> directory;
  for (const std::size_t at : {std::size_t{0}, std::size_t{512}}) {
    if (!SectorIsWhole(file, at, "BNPD") || LoadLe16(file, at + 6) != 0) {
      continue;
    }
    // If both copies are whole, the second is current only if its number is
    // ahead of the first copy's by less than half the range, because the
    // numbers wrap around.
    if (!directory || LoadLe32(file, at + 8) - LoadLe32(file, *directory + 8) - 1U < 0x7FFFFFFFU) {
      directory = at;
    }
  }
  const std::size_t record = directory ? LoadLe32(file, *directory + 12) : 0;
  if (record < 1024 || record % 512 != 0) {
    return std::nullopt;
  }
  PlainCount count;
  std::size_t kept = 1;
  for (std::size_t part = 0; count.starts.size() < kept; ++part) {
    const std::size_t at = record + (part * 512);
    if (at + 512 > file.size() || !SectorIsWhole(file, at, "BNPC") || LoadLe16(file, at + 6) != part ||
        LoadLe32(file, at + 8) != record || LoadLe32(file, at + 12) != kEntry.key.layout ||
        LoadLe32(file, at + 16) != kEntry.key.chapter || LoadLe32(file, at + 20) != kEntry.blocks ||
        LoadLe16(file, at + 24) != kEntry.chapter) {
      return std::nullopt;
    }
    const std::size_t pages = LoadLe16(file, at + 26);
    if (pages == 0 || pages > 15360 || (part > 0 && pages != count.pages)) {
      return std::nullopt;
    }
    count.pages = pages;
    if (pages > 1024) {
      while (pages > 960 * count.apart) {
        count.apart *= 2;
      }
    }
    kept = (pages + count.apart - 1) / count.apart;
    for (std::size_t i = 0; i < 120 && count.starts.size() < kept; ++i) {
      const std::uint32_t start = LoadLe32(file, at + 28 + (4 * i));
      count.starts.push_back({.block = start >> 14U, .into = start & 0x3FFFU});
    }
  }
  // The text from each kept start to the next, or to the chapter's end, must
  // have at least one character for each page.
  for (std::size_t i = 0; i < kept; ++i) {
    const auto character = [](ChapterPlace place) { return (std::uint64_t{place.block} * 8192) + place.into; };
    const std::uint64_t next = i + 1 < kept ? character(count.starts[i + 1]) : character({.block = kEntry.blocks});
    const std::size_t pages = std::min(count.apart, count.pages - (i * count.apart));
    if (count.starts[i].into >= 8192 || character(count.starts[i]) + pages > next) {
      return std::nullopt;
    }
  }
  return count;
}

// Requests a summary of the count up to a place, and compares the summary with
// `plain`, which ReadPlainly() read from the same file. `choice` selects the
// place among the kept starts: 0 is the first, and 126 is the last. An odd
// `choice` selects the place one character after a start.
void CheckSummary(PageIndex& index, FakeStorage& card, const std::optional<PlainCount>& plain, unsigned choice) {
  ChapterPlace cut{.block = choice};
  if (plain) {
    cut = plain->starts[(choice / 2) * (plain->starts.size() - 1) / 63];
    cut.into += choice % 2;
  }
  PageSummary summary{.pages = 1, .before = 1, .least = 1, .most = 1};
  card.reads.clear();
  const auto result = Complete(index, index.Summarize(kBook, kEntry, cut, summary), card, 1);
  const std::size_t reads = card.reads.size();
  PageSummary again{.pages = 1, .before = 1, .least = 1, .most = 1};
  card.reads.clear();
  BN_FUZZ_CHECK(Complete(index, index.Summarize(kBook, kEntry, cut, again), card, 1) == result &&
                    again.pages == summary.pages && again.before == summary.before && again.least == summary.least &&
                    again.most == summary.most,
                "a summary from the open file differs");
  // The first summary also reads the directory, unless the file is empty.
  BN_FUZZ_CHECK(card.reads.size() + 1 == std::max<std::size_t>(reads, 1), "a second summary read the directory");
  BN_FUZZ_CHECK(card.written.empty(), "a summary wrote");
  if (!plain) {
    BN_FUZZ_CHECK(result == PageIndexStatus::kMiss && summary.pages == 0 && !summary.before && summary.least == 0 &&
                      summary.most == 0,
                  "a summary of a count that is not sound");
    return;
  }
  BN_FUZZ_CHECK(result == PageIndexStatus::kOk && summary.pages == plain->pages, "a summary has other pages");
  const auto at = std::ranges::lower_bound(plain->starts, cut);
  const auto below = static_cast<std::size_t>(at - plain->starts.begin());
  if (below == 0 || (at != plain->starts.end() && *at == cut)) {
    BN_FUZZ_CHECK(summary.before == below * plain->apart, "a summary counts other pages before a start");
    return;
  }
  // The place is between two kept starts, so the pages after the first of those
  // starts may begin before or after the place.
  const std::size_t least = ((below - 1) * plain->apart) + 1;
  const std::size_t most = std::min(below * plain->apart, plain->pages);
  if (least == most) {
    BN_FUZZ_CHECK(summary.before == least, "a summary counts other pages before a place");
  } else {
    BN_FUZZ_CHECK(!summary.before && summary.least == least && summary.most == most, "a summary has other bounds");
  }
}

}  // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  bn::fuzz::Input input(data, size);
  const unsigned choices = input.Byte();
  const bool repair = (choices & 1U) != 0;
  const auto bytes = input.Take(8192);
  FakeStorage::Bytes file(bytes.begin(), bytes.end());
  if (repair) {
    for (std::size_t at = 0; at + 512 <= file.size(); at += 512) {
      bn::core::StoreLe32(file, at + 508, static_cast<std::uint32_t>(crc32(0, file.data() + at, 508)));
    }
  }
  FakeStorage card;
  BN_FUZZ_CHECK(card.Start() == bn::core::StorageStatus::kOk, "start failed");
  card.Put(bn::reader::PageIndexPath(kBook, 1, 7), file);
  PageIndex index(card);
  PageCount count;
  const auto result = Complete(index, index.Load(kBook, kEntry, count), card);
  BN_FUZZ_CHECK(card.written.empty() && card.reads.size() <= 10, "load wrote or read too much");
  for (const auto& read : card.reads) {
    BN_FUZZ_CHECK(read.size <= 1024 && read.offset % 512 == 0, "bad read size or alignment");
  }
  const std::optional<PlainCount> plain = ReadPlainly(file);
  BN_FUZZ_CHECK((result == PageIndexStatus::kOk) == plain.has_value(),
                "a sound count was missed, or a count was loaded that is not sound");
  if (plain) {
    BN_FUZZ_CHECK(count.Pages() == plain->pages, "a count was loaded with other pages than the file's");
    for (std::size_t i = 0; i < plain->starts.size(); ++i) {
      BN_FUZZ_CHECK(count.StartAt(plain->starts[i]) == plain->starts[i] &&
                        count.StartsBefore(plain->starts[i]) == i * plain->apart,
                    "a page begins elsewhere than the file says");
    }
  }
  CheckSummary(index, card, plain, choices >> 1U);
  if (result == PageIndexStatus::kOk) {
    BN_FUZZ_CHECK(count.Done() && count.Chapter() == 0 && count.Pages() > 0 && count.Pages() <= PageCount::kMostPages,
                  "invalid count");
    // The last block can begin before the first page that the file records.
    // NumberOf() then returns nothing.
    const auto last = count.NumberOf(0, {.first = {.block = kEntry.blocks - 1}, .next = {.block = kEntry.blocks}});
    if (last) {
      BN_FUZZ_CHECK(last->page == count.Pages(), "the chapter's last page has another number");
    }
    BN_FUZZ_CHECK(
        Complete(index, index.Save(kBook, kEntry, count), card) == PageIndexStatus::kOk && card.written.empty(),
        "identical count rewritten");
  } else {
    BN_FUZZ_CHECK(result == PageIndexStatus::kMiss && !count.Chapter() && !count.Done(), "partly loaded count");
  }
  count.Begin(0);
  const bn::layout::ChapterPage whole{.found = true, .first = {}, .next = {.block = kEntry.blocks}, .lines = 1};
  count.Add({}, whole, whole.next);
  BN_FUZZ_CHECK(Complete(index, index.Save(kBook, kEntry, count), card) == PageIndexStatus::kOk, "save failed");
  card.PowerOff();
  card.PowerOn();
  count.Reset();
  BN_FUZZ_CHECK(Complete(index, index.Load(kBook, kEntry, count), card) == PageIndexStatus::kOk, "lost count");
  BN_FUZZ_CHECK(count.Done() && count.Pages() == 1 && count.NumberOf(0, whole), "wrong count");
  return 0;
}

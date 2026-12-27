// Byte zero selects whether to repair sector checksums. The rest is a file
// for one book and layout. Even after a bad file the reader must be able
// to save and recover a fresh count.
#include <zlib.h>

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "core/endian.h"
#include "core/storage.h"
#include "fuzz_support.h"
#include "layout/chapter_lines.h"
#include "reader/card_paths.h"
#include "reader/page_count.h"
#include "reader/page_index.h"
#include "storage_fakes.h"

namespace {

using bn::reader::PageCount;
using bn::reader::PageIndex;
using bn::reader::PageIndexStatus;
using bn::test::FakeStorage;

constexpr std::string_view kBook = "/books/Fuzz.epub";
constexpr bn::reader::PageIndexEntry kEntry{.documents = 1, .blocks = 16000, .key = {.layout = 7, .chapter = 11}};

PageIndexStatus Complete(PageIndex& index, PageIndexStatus status, FakeStorage& card) {
  for (int i = 0; status == PageIndexStatus::kMore; ++i) {
    BN_FUZZ_CHECK(i < 24, "too many steps");
    const auto before = card.reads.size() + card.written.size();
    status = index.Step();
    BN_FUZZ_CHECK(card.reads.size() + card.written.size() <= before + 1, "too many transfers");
  }
  BN_FUZZ_CHECK(card.OpenCount() == 0, "file left open");
  return status;
}

}  // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  bn::fuzz::Input input(data, size);
  const bool repair = (input.Byte() & 1U) != 0;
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
  if (result == PageIndexStatus::kOk) {
    BN_FUZZ_CHECK(count.Done() && count.Chapter() == 0 && count.Pages() > 0 && count.Pages() <= PageCount::kMostPages,
                  "invalid count");
    // The last block can begin before the first page that the file holds.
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

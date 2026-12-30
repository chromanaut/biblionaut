#include "books/contents_places.h"

#include <string>

#include "books/book_shelf.h"
#include "core/checksum.h"
#include "core/endian.h"
#include "epub/segment.h"

namespace bn::reader {
namespace {
constexpr core::SlotKind kKind{.magic = {'B', 'N', 'T', 'P'}, .version = 1};
constexpr std::size_t kRow = 24;
constexpr std::size_t kRows = (core::kSlotAtChecksum - 12) / kRow;
using core::LoadLe32;
using core::StoreLe32;
using layout::ChapterPlace;
}  // namespace

ContentsPlaces::ContentsPlaces(core::Storage& storage, const BookShelf& shelf, bool update) noexcept : update_(update) {
  const std::string path = shelf.BundlePath() + ".toc";
  const auto status = file_.Open(storage, path, update ? core::OpenMode::kUpdate : core::OpenMode::kRead);
  if (update && status == core::StorageStatus::kNotFound) {
    static_cast<void>(file_.Open(storage, path, core::OpenMode::kCreate));
  }
}

std::uint32_t ContentsPlaces::Key(const epub::Bundle& bundle, std::size_t document,
                                  const epub::BundleChapter& record) noexcept {
  std::array<std::uint8_t, 28> bytes{};
  const auto& book = bundle.Book();
  StoreLe32(bytes, 0, book.epubDirectoryChecksum);
  StoreLe32(bytes, 4, book.packageChecksum);
  StoreLe32(bytes, 8, bundle.Table(epub::BundleTable::kContents).checksum);
  StoreLe32(bytes, 12, static_cast<std::uint32_t>(document));
  StoreLe32(bytes, 16, record.directoryChecksum);
  StoreLe32(bytes, 20, record.blocks);
  core::StoreLe16(bytes, 24, book.textRules);
  core::StoreLe16(bytes, 26, book.importer);
  return core::Crc32(bytes);
}

void ContentsPlaces::Flush() noexcept {
  if (!dirty_) {
    return;
  }
  dirty_ = false;
  core::SealSlot(kKind, group_, bytes_);
  if (!file_.Seek(static_cast<std::uint32_t>(group_ * core::kSlotBytes)) || !file_.Write(bytes_)) {
    file_.Close();
  }
}

bool ContentsPlaces::More(std::size_t index) noexcept {
  at_ = 0;
  if (!file_.IsOpen() || index >= UINT16_MAX) {
    return false;
  }
  const auto group = static_cast<std::uint32_t>(index / kRows);
  const auto offset = static_cast<std::uint32_t>(group * core::kSlotBytes);
  if (group != group_) {
    if (dirty_) {
      Flush();
      return true;
    }
    group_ = UINT32_MAX;
    if (file_.Size() < offset) {
      if (!update_) {
        return false;
      }
      bytes_.fill(0);
      const auto start = static_cast<std::uint32_t>(file_.Size() / core::kSlotBytes * core::kSlotBytes);
      if (!file_.Seek(start) || !file_.Write(bytes_)) {
        file_.Close();
      }
      return file_.IsOpen();
    }
    std::uint32_t stored = 0;
    if (file_.Size() >= offset + core::kSlotBytes && !file_.ReadAt(offset, bytes_)) {
      file_.Close();
      return false;
    }
    if (file_.Size() < offset + core::kSlotBytes || !core::SlotIsWhole(kKind, bytes_, stored) || stored != group) {
      bytes_.fill(0);
    }
    group_ = group;
  }
  at_ = 12 + index % kRows * kRow;
  return false;
}

std::optional<ChapterPlace> ContentsPlaces::Place(std::uint32_t key, std::uint32_t blocks) const noexcept {
  if (at_ == 0 || LoadLe32(bytes_, at_) != key) {
    return std::nullopt;
  }
  const auto block = LoadLe32(bytes_, at_ + 4);
  const auto into = LoadLe32(bytes_, at_ + 8);
  if (block == 0 || block > blocks || into >= epub::kSegmentMostBlockCharacters) {
    return std::nullopt;
  }
  return ChapterPlace{.block = block - 1, .into = into};
}

void ContentsPlaces::Keep(std::uint32_t key, ChapterPlace place) noexcept {
  if (!update_ || at_ == 0 || place.block == UINT32_MAX || place.into >= epub::kSegmentMostBlockCharacters) {
    return;
  }
  StoreLe32(bytes_, at_, key);
  StoreLe32(bytes_, at_ + 4, place.block + 1);
  StoreLe32(bytes_, at_ + 8, place.into);
  StoreLe32(bytes_, at_ + 20, 0);
  dirty_ = true;
}

std::optional<std::size_t> ContentsPlaces::Rank(ChapterPlace place, PaginationKey key,
                                                std::size_t pages) const noexcept {
  if (at_ == 0 || LoadLe32(bytes_, at_ + 4) != place.block + 1 || LoadLe32(bytes_, at_ + 8) != place.into ||
      LoadLe32(bytes_, at_ + 12) != key.layout || LoadLe32(bytes_, at_ + 16) != key.chapter ||
      core::LoadLe16(bytes_, at_ + 20) != pages) {
    return std::nullopt;
  }
  const auto rank = core::LoadLe16(bytes_, at_ + 22);
  return rank <= pages ? std::optional<std::size_t>(rank) : std::nullopt;
}

void ContentsPlaces::KeepRank(ChapterPlace place, PaginationKey key, std::size_t pages, std::size_t rank) noexcept {
  if (!update_ || at_ == 0 || LoadLe32(bytes_, at_ + 4) != place.block + 1 || LoadLe32(bytes_, at_ + 8) != place.into ||
      rank > pages || pages > UINT16_MAX || Rank(place, key, pages) == rank) {
    return;
  }
  StoreLe32(bytes_, at_ + 12, key.layout);
  StoreLe32(bytes_, at_ + 16, key.chapter);
  core::StoreLe16(bytes_, at_ + 20, static_cast<std::uint16_t>(pages));
  core::StoreLe16(bytes_, at_ + 22, static_cast<std::uint16_t>(rank));
  dirty_ = true;
}

}  // namespace bn::reader

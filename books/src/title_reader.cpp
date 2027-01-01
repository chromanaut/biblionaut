#include "books/title_reader.h"

#include <array>
#include <cstdint>
#include <limits>
#include <span>
#include <utility>

#include "books/card_paths.h"
#include "core/block_file.h"
#include "core/inflate.h"
#include "epub/book_bundle.h"
#include "epub/memory_budget.h"
#include "epub/package.h"
#include "epub/xml.h"
#include "epub/zip.h"

namespace bn::reader {

struct TitleReader::Window {
  std::array<std::uint8_t, core::Inflater::kWindowBytes> bytes{};
  epub::ZipEntryReader reader{bytes};
};

struct TitleReader::Work {
  // This file serves both the ZIP directory and the entries.
  std::array<std::uint8_t, 4096> block{};
  core::BlockFile file{block};
  epub::ZipArchive archive;
  epub::Package package{{}};
  epub::ZipDirectorySum sum;
  // Without PSRAM, the importer gives its parser the same amount, so both can
  // parse the same package files.
  std::array<std::uint8_t, epub::kBudgetWithoutPsram.xmlBytes> xmlMemory{};
  epub::XmlParser xml{xmlMemory};
};

TitleReader::TitleReader(core::Storage& storage, ReaderWorkspace* workspace) noexcept
    : storage_(storage), workspace_(workspace) {}

TitleReader::~TitleReader() = default;

bool TitleReader::Take() noexcept {
  if (window_ && work_) {
    return true;
  }
  const bool shared = workspace_ != nullptr && workspace_->Reserved();
  window_ = MakeIn<Window>(shared ? &workspace_->Scratch() : nullptr);
  work_ = MakeIn<Work>(shared ? &workspace_->Primary() : nullptr);
  if (!window_ || !work_) {
    Release();
    return false;
  }
  return true;
}

void TitleReader::Release() noexcept {
  stage_ = Stage::kIdle;
  cover_ = {};
  work_.reset();
  window_.reset();
}

void TitleReader::Begin(std::string_view name) noexcept {
  path_ = BookPath(name);
  cover_ = {};
  work_->archive.Close();
  work_->file.Close();
  stage_ = Stage::kOpen;
}

bool TitleReader::End(Result result) noexcept {
  if (result != Result::kRead) {
    cover_ = {};
  }
  work_->file.Close();
  stage_ = Stage::kIdle;
  result_ = result;
  return false;
}

bool TitleReader::Step() noexcept {
  switch (stage_) {
    case Stage::kIdle:
      return false;
    case Stage::kOpen:
      if (work_->file.Open(storage_, path_, core::OpenMode::kRead) != core::StorageStatus::kOk) {
        return End(Result::kCardFailed);
      }
      stage_ = Stage::kFind;
      return true;
    case Stage::kFind: {
      const auto opened = work_->archive.OpenStep(work_->file);
      if (opened == epub::ZipStatus::kMore) {
        return true;
      }
      if (opened != epub::ZipStatus::kOk) {
        return End(work_->file.Failed() ? Result::kCardFailed : Result::kUnreadable);
      }
      if (work_->package.Begin(work_->archive, work_->file, window_->reader, work_->xml,
                               epub::PackageExtent::kNamesAndCover) != epub::PackageStatus::kOk) {
        return End(Result::kUnreadable);
      }
      stage_ = Stage::kRead;
      return true;
    }
    case Stage::kRead:
      if (work_->package.Step()) {
        return true;
      }
      if (work_->file.Failed()) {
        return End(Result::kCardFailed);
      }
      if (work_->package.Status() != epub::PackageStatus::kOk) {
        return End(Result::kUnreadable);
      }
      if (!KeepCover()) {
        return End(Result::kRead);
      }
      // The package reader no longer needs the ZIP window.
      work_->sum.Begin(work_->archive, work_->file, std::span(window_->bytes).first<sizeof(Work::block)>());
      stage_ = Stage::kSum;
      return true;
    case Stage::kSum:
      if (work_->sum.Step()) {
        return true;
      }
      // ZipArchive::Open() checked that the whole directory is in the file, so
      // only the card can fail here.
      if (work_->sum.Status() != epub::ZipStatus::kOk) {
        return End(Result::kCardFailed);
      }
      cover_.directoryChecksum = work_->sum.Checksum();
      return End(Result::kRead);
  }
  return false;
}

bool TitleReader::KeepCover() noexcept {
  const epub::Package& package = work_->package;
  constexpr std::size_t kMost = std::numeric_limits<std::uint16_t>::max();
  if (package.Cover() == nullptr || package.CoverPicture() >= kMost || package.Pictures() > kMost) {
    return false;
  }
  cover_ = {.file = {.entry = *package.Cover(),
                     .kind = std::to_underlying(package.CoverType()),
                     .flags = epub::kBundleFilePresent | epub::kBundleFileCover},
            .number = static_cast<std::uint16_t>(package.CoverPicture()),
            .pictures = static_cast<std::uint16_t>(package.Pictures()),
            .epubBytes = work_->file.Size(),
            .directoryChecksum = 0};
  if (!cover_.Shown()) {
    cover_ = {};
  }
  return cover_.Shown();
}

std::string_view TitleReader::Title() const noexcept {
  return work_ && result_ == Result::kRead ? work_->package.Title() : std::string_view();
}

std::string_view TitleReader::Author() const noexcept {
  return work_ && result_ == Result::kRead ? work_->package.Author() : std::string_view();
}

}  // namespace bn::reader

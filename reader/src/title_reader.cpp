#include "reader/title_reader.h"

#include <array>
#include <cstdint>

#include "core/block_file.h"
#include "core/inflate.h"
#include "epub/memory_budget.h"
#include "epub/package.h"
#include "epub/xml.h"
#include "epub/zip.h"
#include "reader/card_paths.h"

namespace bn::reader {

struct TitleReader::Window {
  std::array<std::uint8_t, core::Inflater::kWindowBytes> bytes{};
  epub::ZipEntryReader reader{bytes};
};

struct TitleReader::Work {
  // One file, for the ZIP file's directory and for the entries.
  std::array<std::uint8_t, 4096> block{};
  core::BlockFile file{block};
  epub::ZipArchive archive;
  epub::Package package{{}};
  // As much as the importer gives the parser, so that both read the same.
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
  work_.reset();
  window_.reset();
}

void TitleReader::Begin(std::string_view name) noexcept {
  path_ = kBooksFolder;
  path_ += '/';
  path_ += name;
  work_->file.Close();
  stage_ = Stage::kOpen;
}

bool TitleReader::End(Result result) noexcept {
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
    case Stage::kFind:
      if (work_->archive.Open(work_->file) != epub::ZipStatus::kOk) {
        return End(work_->file.Failed() ? Result::kCardFailed : Result::kUnreadable);
      }
      if (work_->package.Begin(work_->archive, work_->file, window_->reader, work_->xml, epub::PackageExtent::kNames) !=
          epub::PackageStatus::kOk) {
        return End(Result::kUnreadable);
      }
      stage_ = Stage::kRead;
      return true;
    case Stage::kRead:
      if (work_->package.Step()) {
        return true;
      }
      if (work_->file.Failed()) {
        return End(Result::kCardFailed);
      }
      return End(work_->package.Status() == epub::PackageStatus::kOk ? Result::kRead : Result::kUnreadable);
  }
  return false;
}

std::string_view TitleReader::Title() const noexcept {
  return work_ && result_ == Result::kRead ? work_->package.Title() : std::string_view();
}

std::string_view TitleReader::Author() const noexcept {
  return work_ && result_ == Result::kRead ? work_->package.Author() : std::string_view();
}

}  // namespace bn::reader

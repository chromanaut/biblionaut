#include "epub/book_bundle.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <string_view>
#include <utility>

#include "core/endian.h"
#include "core/text.h"
#include "epub/book_path.h"
#include "epub/import_sources.h"

namespace bn::epub {

namespace {

// The longest string of the strings table, and the longest label of the
// contents, in bytes.
constexpr std::size_t kMostString = 256;
constexpr std::size_t kContentsEntryBytes = 6;

}  // namespace

const char* BookBundleStatusName(BookBundleStatus status) noexcept {
  switch (status) {
    case BookBundleStatus::kOk:
      return "ok";
    case BookBundleStatus::kNoBook:
      return "no book";
    case BookBundleStatus::kUnreadable:
      return "unreadable";
    case BookBundleStatus::kStoreFailed:
      return "store failed";
    case BookBundleStatus::kTooBig:
      return "too big";
    case BookBundleStatus::kMisused:
      return "misused";
  }
  return "?";
}

BookBundler::BookBundler(std::span<std::uint8_t> page, std::span<std::uint8_t> records) noexcept
    : records_(records), maker_(page) {}

bool BookBundler::End(BookBundleStatus status) noexcept {
  status_ = status;
  stage_ = Stage::kIdle;
  return false;
}

bool BookBundler::Wrote(BundleStatus status) noexcept {
  switch (status) {
    case BundleStatus::kOk:
      return true;
    case BundleStatus::kTooBig:
      End(BookBundleStatus::kTooBig);
      break;
    case BundleStatus::kMisused:
      End(BookBundleStatus::kMisused);
      break;
    default:
      End(BookBundleStatus::kStoreFailed);
      break;
  }
  return false;
}

BookBundleStatus BookBundler::Begin(const Package& package, ZipArchive& archive, core::BlockFile& entries,
                                    ZipEntryReader& reader, XmlParser& xml, core::BlockFile& bundle,
                                    const BundleBook& about) noexcept {
  stage_ = Stage::kIdle;
  status_ = BookBundleStatus::kMisused;
  if (records_.size() != kBundlePageBytes) {
    return status_;
  }
  if (package.Status() != PackageStatus::kOk || package.Spine().empty() || !archive.IsOpen() || !entries.IsOpen()) {
    status_ = BookBundleStatus::kNoBook;
    return status_;
  }
  if (package.Spine().size() > kBundleMostOfEach || package.Pictures() > kBundleMostOfEach) {
    status_ = BookBundleStatus::kTooBig;
    return status_;
  }
  package_ = &package;
  archive_ = &archive;
  entries_ = &entries;
  reader_ = &reader;
  xml_ = &xml;
  book_ = about;
  book_.epubBytes = entries.Size();
  book_.epubDirectoryChecksum = 0;
  book_.packageChecksum = 0;
  book_.documents = static_cast<std::uint16_t>(package.Spine().size());
  book_.pictures = static_cast<std::uint16_t>(package.Pictures());
  book_.contents = 0;
  book_.amiss = package.CutShort() ? kBundlePackageCutShort : std::uint16_t{0};
  packageDigest_.Begin(package);
  passFirst_ = 0;
  passCount_ = 0;
  picturesPresent_ = 0;
  passes_ = 0;
  tocBegun_ = false;
  writeFailed_ = false;
  contents_ = 0;
  status_ = BookBundleStatus::kOk;
  if (!Wrote(maker_.Begin(bundle))) {
    return status_;
  }
  stage_ = Stage::kStrings;
  return status_;
}

BookBundleStatus BookBundler::Make(const Package& package, ZipArchive& archive, core::BlockFile& entries,
                                   ZipEntryReader& reader, XmlParser& xml, core::BlockFile& bundle,
                                   const BundleBook& about) noexcept {
  if (Begin(package, archive, entries, reader, xml, bundle, about) == BookBundleStatus::kOk) {
    while (Step()) {
    }
  }
  return status_;
}

bool BookBundler::Step() noexcept {
  switch (stage_) {
    case Stage::kIdle:
      return false;
    case Stage::kStrings:
      WriteStrings();
      break;
    case Stage::kSpine:
      ReadSpineEntries();
      break;
    case Stage::kPictures:
      GoThroughDirectory();
      break;
    case Stage::kDirectory:
      SumDirectory();
      break;
    case Stage::kBeginContents:
      BeginContents();
      break;
    case Stage::kContents:
      ReadContents();
      break;
    case Stage::kPaths:
      WritePaths();
      break;
    case Stage::kFinish:
      if (!maker_.Step()) {
        if (Wrote(maker_.Status())) {
          End(BookBundleStatus::kOk);
        }
      }
      break;
  }
  return stage_ != Stage::kIdle;
}

void BookBundler::WriteStrings() noexcept {
  if (!Wrote(maker_.BeginTable(BundleTable::kStrings))) {
    return;
  }
  for (const std::string_view text :
       {package_->Title(), package_->Author(), package_->Language(), package_->Identifier()}) {
    const std::string_view kept = core::First(text, kMostString);
    std::array<std::uint8_t, 2> length{};
    core::StoreLe16(length, static_cast<std::uint16_t>(kept.size()));
    if (!Wrote(maker_.Write(length)) || !Wrote(maker_.Write(core::BytesOf(kept)))) {
      return;
    }
  }
  if (Wrote(maker_.BeginTable(BundleTable::kSpine))) {
    BeginSpinePage();
  }
}

void BookBundler::BeginSpinePage() noexcept {
  const std::span<const SpineItem> spine = package_->Spine();
  passFirst_ += passCount_;
  passCount_ = std::min(spine.size() - passFirst_, kDocumentsPerPage);
  if (passCount_ == 0) {
    book_.packageChecksum = packageDigest_.Finish(*package_);
    if (Wrote(maker_.BeginTable(BundleTable::kPictures))) {
      passFirst_ = 0;
      BeginPass();
    }
    return;
  }
  // The records have no entries until ReadSpineEntries() adds them.
  for (std::size_t i = 0; i < passCount_; ++i) {
    const SpineItem& document = spine[passFirst_ + i];
    BundleFile file;
    file.kind = std::to_underlying(document.type);
    file.flags = static_cast<std::uint8_t>((document.linear ? kBundleFileInRun : 0U) |
                                           (document.present ? kBundleFilePresent : 0U));
    StoreBundleFile(file, RecordAt(i));
  }
  nextRecord_ = 0;
  stage_ = Stage::kSpine;
}

void BookBundler::ReadSpineEntries() noexcept {
  // The package stores the position of each document's record in the ZIP
  // directory, but not the document's entry. Read the entries in the
  // directory's order, not the spine's, so that a page costs at most one pass
  // over the directory.
  constexpr std::uint32_t kNone = 0xFFFFFFFFU;  // No record begins there: its 46 bytes would not fit in the file.
  const std::span<const SpineItem> page = package_->Spine().subspan(passFirst_, passCount_);
  for (std::uint32_t read = 0; read < kEntriesPerStep; ++read) {
    std::uint32_t next = kNone;
    for (const SpineItem& document : page) {
      if (document.present && document.record >= nextRecord_) {
        next = std::min(next, document.record);
      }
    }
    if (next == kNone) {
      // If the records would fill a page, let the next step write it
      // without reading any entries. The last record is already in hand.
      if (read == 0 || !maker_.FillsPage(passCount_ * kBundleFileBytes)) {
        WriteSpinePage();
      }
      return;
    }
    if (read != 0 && !archive_->EntryIsBuffered(next)) {
      return;
    }
    const std::expected<ZipEntry, ZipStatus> entry = archive_->ReadEntry(next);
    if (!entry) {
      End(BookBundleStatus::kUnreadable);
      return;
    }
    BundleFile file;
    file.entry = *entry;
    // The spine can list a file more than once.
    for (std::size_t i = 0; i < page.size(); ++i) {
      if (page[i].present && page[i].record == next) {
        const BundleFile listed = LoadBundleFile(RecordAt(i));
        file.kind = listed.kind;
        file.flags = listed.flags;
        StoreBundleFile(file, RecordAt(i));
      }
    }
    nextRecord_ = next + 1;
  }
}

void BookBundler::WriteSpinePage() noexcept {
  const std::span<const SpineItem> page = package_->Spine().subspan(passFirst_, passCount_);
  for (std::size_t i = 0; i < page.size(); ++i) {
    packageDigest_.Add(page[i], LoadBundleFile(RecordAt(i)).entry);
  }
  if (Wrote(maker_.Write(records_.first(passCount_ * kBundleFileBytes)))) {
    BeginSpinePage();
  }
}

void BookBundler::BeginPass() noexcept {
  passFirst_ += passCount_;
  passCount_ = std::min<std::size_t>(package_->Pictures() - passFirst_, kPicturesPerPass);
  if (passCount_ == 0) {
    // No pictures are left, so compute the checksum of the directory's bytes.
    sum_.Begin(*archive_, *entries_, records_);
    stage_ = Stage::kDirectory;
    return;
  }
  // Every picture of this pass has an empty record until the pass finds the
  // picture's file.
  std::ranges::fill(records_, std::uint8_t{0});
  cursor_ = {};
  ++passes_;
  stage_ = Stage::kPictures;
}

void BookBundler::GoThroughDirectory() noexcept {
  std::array<char, kMaxBookPath> name{};
  const auto first = cursor_;
  std::uint32_t compares = 0;
  while (compares < kComparesPerStep && archive_->CanReadInStep(first, cursor_, name.size())) {
    ZipEntry entry;
    const ZipStatus status = archive_->Next(cursor_, entry, name);
    if (status == ZipStatus::kEnd) {
      // Defer a full page write to the next step. Next() will return
      // kEnd again without reading storage.
      if (cursor_.index != first.index && maker_.FillsPage(passCount_ * kBundleFileBytes)) {
        return;
      }
      if (Wrote(maker_.Write(records_.first(passCount_ * kBundleFileBytes)))) {
        BeginPass();
      }
      return;
    }
    if (status != ZipStatus::kOk && status != ZipStatus::kUnsupported) {
      End(BookBundleStatus::kUnreadable);
      return;
    }
    if (status == ZipStatus::kUnsupported || entry.nameLength > name.size()) {
      continue;  // An entry that cannot be read, or whose name is longer than any manifest path the package keeps.
    }
    compares += package_->ManifestItems();
    const Package::Picture picture = package_->PictureOf(std::string_view(name.data(), entry.nameLength));
    if (picture.index < passFirst_ || picture.index >= passFirst_ + passCount_) {
      continue;  // Not a picture, or a picture of another pass.
    }
    const std::span<std::uint8_t, kBundleFileBytes> record = RecordAt(picture.index - passFirst_);
    if ((LoadBundleFile(record).flags & kBundleFilePresent) != 0) {
      continue;  // The ZIP file has two entries with this name. Keep the first.
    }
    BundleFile file;
    file.entry = entry;
    file.kind = std::to_underlying(picture.type);
    file.flags = static_cast<std::uint8_t>(kBundleFilePresent | (picture.isCover ? kBundleFileCover : 0U));
    StoreBundleFile(file, record);
    ++picturesPresent_;
  }
}

void BookBundler::SumDirectory() noexcept {
  if (sum_.Step()) {
    return;
  }
  if (sum_.Status() != ZipStatus::kOk) {
    End(BookBundleStatus::kUnreadable);
    return;
  }
  book_.epubDirectoryChecksum = sum_.Checksum();
  if (Wrote(maker_.BeginTable(BundleTable::kContents))) {
    stage_ = Stage::kBeginContents;
  }
}

void BookBundler::BeginContents() noexcept {
  stage_ = Stage::kContents;
  entriesWereSound_ = entries_->LastStatus() == core::StorageStatus::kOk;
  const TocStatus status = toc_.Begin(*package_, *entries_, *reader_, *xml_, *this);
  tocBegun_ = status == TocStatus::kOk;
  if (!tocBegun_ && status != TocStatus::kNoToc) {
    book_.amiss |= kBundleContentsNotWhole;  // The book has a table of contents that `toc_` could not open.
  }
}

bool BookBundler::OnEntry(const TocEntry& entry) noexcept {
  if (contents_ == kBundleMostOfEach) {
    book_.amiss |= kBundleContentsNotWhole;
    return false;
  }
  std::array<std::uint8_t, kContentsEntryBytes> start{};
  const std::string_view fragment = core::First(entry.fragment, 255);
  const std::string_view label = core::First(entry.label, kMostString);
  start[0] = static_cast<std::uint8_t>(std::min<std::uint32_t>(entry.depth, 255));
  start[1] = static_cast<std::uint8_t>(fragment.size());
  const std::uint16_t chapter =
      entry.document < kBundleNoChapter ? static_cast<std::uint16_t>(entry.document) : kBundleNoChapter;
  core::StoreLe16(std::span(start).subspan<2, 2>(), chapter);
  core::StoreLe16(std::span(start).subspan<4, 2>(), static_cast<std::uint16_t>(label.size()));
  if (maker_.Write(start) != BundleStatus::kOk || maker_.Write(core::BytesOf(fragment)) != BundleStatus::kOk ||
      maker_.Write(core::BytesOf(label)) != BundleStatus::kOk) {
    writeFailed_ = true;
    return false;
  }
  ++contents_;
  return true;
}

void BookBundler::ReadContents() noexcept {
  if (tocBegun_ && toc_.Step()) {
    return;
  }
  if (writeFailed_) {
    Wrote(maker_.Status() == BundleStatus::kOk ? BundleStatus::kStoreFailed : maker_.Status());
    return;
  }
  // A storage failure is not the book's fault, and another attempt may read all
  // of the contents, so BookBundler fails instead of leaving entries out.
  if (entriesWereSound_ && entries_->LastStatus() != core::StorageStatus::kOk) {
    End(BookBundleStatus::kUnreadable);
    return;
  }
  // If `toc_` stopped early for another reason, the bundle keeps the entries
  // before that point.
  if (tocBegun_ && (toc_.Status() != TocStatus::kOk || toc_.CutShort())) {
    book_.amiss |= kBundleContentsNotWhole;
  }
  book_.contents = static_cast<std::uint16_t>(contents_);
  if (Wrote(maker_.BeginTable(BundleTable::kPaths))) {
    pathsWritten_ = 0;
    stage_ = Stage::kPaths;
  }
}

void BookBundler::WritePaths() noexcept {
  // At this stage, `records_` holds no files' records, so use it for one part
  // of the table at a time.
  const std::size_t part = BookPaths::CopyTable(*package_, pathsWritten_, records_);
  if (part != 0) {
    pathsWritten_ += part;
    Wrote(maker_.Write(records_.first(part)));
    return;
  }
  if (Wrote(maker_.Finish(book_))) {
    stage_ = Stage::kFinish;
  }
}

}  // namespace bn::epub

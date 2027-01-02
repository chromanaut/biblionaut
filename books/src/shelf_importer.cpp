#include "books/shelf_importer.h"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <string_view>
#include <utility>

#include "books/book_progress.h"
#include "books/wanted_start.h"
#include "core/log_line.h"
#include "core/storage.h"
#include "epub/bundle.h"

namespace bn::reader {

namespace {

// Returns whether `status` means that the card failed. If so, the file may still
// be on the card.
bool CardFailed(core::StorageStatus status) noexcept {
  return status == core::StorageStatus::kAbsent || status == core::StorageStatus::kFailed;
}

}  // namespace

ShelfImporter::ShelfImporter(core::Storage& storage, core::Clock& clock, core::TraceStream& stream, BookShelf& shelf,
                             const epub::MemoryBudget& budget, BookProgress* progress) noexcept
    : storage_(storage), clock_(clock), stream_(stream), shelf_(shelf), progress_(progress), budget_(budget) {}

const char* ShelfImporter::NotImportedName(NotImported why) noexcept {
  switch (why) {
    case NotImported::kNoEpub:
      return "its EPUB is not on the card";
    case NotImported::kNoMemory:
      return "no memory for the importer";
    case NotImported::kCardFailed:
      return "the card failed to read the book";
    case NotImported::kCardFull:
      return "the card is full";
    case NotImported::kTooLarge:
      return "the book is too large for the importer's memory";
    case NotImported::kOtherRules:
      return "its bundle was made under other import rules";
    case NotImported::kFailed:
      break;
  }
  return "the import failed";
}

void ShelfImporter::BeginChapter(std::size_t chapter, std::uint64_t nowUs, WantedStart start) noexcept {
  making_ = false;
  chapter_ = chapter;
  start_ = std::move(start);
  book_ = shelf_.Bundle().Book();
  epubPath_.clear();
  beganUs_ = nowUs;
  state_ = State::kLooking;
}

void ShelfImporter::StopAfter(const WantedStart& start) noexcept {
  if (making_ || !start.id.empty()) {
    return;
  }
  // If the chapter's import has not begun yet, PathsStep() passes this to it.
  start_ = start;
  if (state_ == State::kChapter) {
    importer_->StopAfter({.characters = start_.characters, .documentBytes = 0, .id = {}});
  }
}

void ShelfImporter::BeginBundle(std::string_view madeBy, std::uint64_t nowUs) noexcept {
  making_ = true;
  begun_ = false;
  epubPath_.clear();
  madeBy_ = madeBy;
  beganUs_ = nowUs;
  state_ = State::kFinding;
}

bool ShelfImporter::Allocate() noexcept {
  ReaderWorkspace* workspace = shelf_.Workspace();
  if (workspace && !workspace->Reserved()) {
    workspace = nullptr;
  }
  if (workspace && !workspace->SwitchTo(ReaderWorkspace::Use::kImport)) {
    return false;
  }
  importer_ = MakeIn<BookImporter>(workspace ? &workspace->Primary() : nullptr, storage_, budget_, workspace);
  if (importer_ && importer_->HasMemory()) {
    importer_->SplitBatches();
#ifdef BN_IMPORT_JOBS
    if (jobs_) {
      importer_->UseJobs(*jobs_);
    }
#endif
    return true;
  }
  importer_.reset();
  return false;
}

ShelfImporter::Result ShelfImporter::Step(const core::Deadline* deadline) noexcept {
  switch (state_) {
    case State::kLooking:
      return LookStep();
    case State::kOpening:
      return OpenStep();
    case State::kChecking:
      return CheckStep();
    case State::kVerified:
      return VerifiedStep();
    case State::kLending:
      return LendStep();
    case State::kLanguage:
      return LanguageStep();
    case State::kPaths:
      return PathsStep();
    case State::kStarting:
      return StartStep();
    case State::kChapter:
      return ChapterStep(deadline);
    case State::kHeadings:
      if (titles_->Step()) {
        return Result::kWorking;
      }
      titles_.reset();
      window_.reset();
      state_ = State::kImported;
      // Yield after closing the cache. The viewer can reopen the bundle on kDone.
      return Result::kWorking;
    case State::kFinding:
      return FindStep();
    case State::kReading:
      return ReadStep();
    case State::kFolder:
      return FolderStep();
    case State::kCreating:
      return CreateStep();
    case State::kMaking:
      return MakeStep();
    case State::kImported:
    case State::kMade:
      return Result::kDone;
    case State::kIdle:
    case State::kFailed:
      break;
  }
  return Result::kFailed;
}

ShelfImporter::Result ShelfImporter::LookStep() noexcept {
  if (!importer_) {
    return Result::kNeedsImporter;
  }
  // Use the EPUB that the shelf listed, if it still has the length that the
  // bundle records.
  epubPath_ = shelf_.EpubPath();
  const std::expected<core::FileInfo, core::StorageStatus> found = storage_.Stat(epubPath_);
  if (!found && CardFailed(found.error())) {
    return Failed(NotImported::kCardFailed);
  }
  if (!found || found->isDirectory || found->size != book_.epubBytes) {
    return Failed(NotImported::kNoEpub);
  }
  // If the card failed while the shelf looked for the EPUB, the shelf may have
  // kept a bundle with other import rules. The viewer makes such a bundle again
  // only when it opens the book again.
  if (!shelf_.HasCurrentRules()) {
    return Failed(NotImported::kOtherRules);
  }
  state_ = State::kOpening;
  return Result::kWorking;
}

ShelfImporter::Result ShelfImporter::OpenStep() noexcept {
  // If the shelf has already checked the EPUB's directory, compare only the
  // length. The card cannot have changed since that check: if someone takes the
  // card out and puts it back, it does not answer until storage starts again. The
  // viewer starts storage only before it opens a book.
  if (!importer_->OpenBookOf(
          epubPath_, book_,
          shelf_.EpubChecked() ? BookImporter::Check::kLengthOnly : BookImporter::Check::kDirectory)) {
    return Failed(WhyNotRead());
  }
  state_ = State::kChecking;
  return Result::kWorking;
}

ShelfImporter::Result ShelfImporter::CheckStep() noexcept {
  if (importer_->Step()) {
    return Result::kWorking;
  }
  if (importer_->CurrentState() != BookImporter::State::kBookOpen) {
    return Failed(WhyNotRead());
  }
  // Yield after the final EPUB read. The caller can lend the file on kLending.
  state_ = State::kVerified;
  return Result::kWorking;
}

ShelfImporter::Result ShelfImporter::VerifiedStep() noexcept {
  core::LogLine line;
  line.Text("book: chapter ").Number(chapter_ + 1).Text(": the viewer imports it from ").Text(epubPath_);
  stream_.SendText(line.View());
  state_ = State::kLending;
  return Result::kLending;
}

ShelfImporter::Result ShelfImporter::LendStep() noexcept {
  // The importer uses the shelf's open bundle and its file, so that it does not
  // have to read the bundle's header and chapter records again.
  if (const core::StorageStatus opened = shelf_.OpenFileAgain(core::OpenMode::kUpdate);
      opened != core::StorageStatus::kOk) {
    // The shelf has closed the bundle, so the caller must open it again.
    closed_ = true;
    core::LogLine cannot;
    cannot.Text("book: chapter ")
        .Number(chapter_ + 1)
        .Text(": the viewer cannot open its bundle to add to it (")
        .Text(core::StorageStatusName(opened))
        .Text(")");
    stream_.SendText(cannot.View());
    return Failed(NotImported::kFailed);
  }
  // Reopening the file can take most of a slice. End() must return it
  // even if a press cancels the import before the first read.
  lent_ = true;
  state_ = State::kLanguage;
  return Result::kWorking;
}

ShelfImporter::Result ShelfImporter::LanguageStep() noexcept {
  bundlePath_ = shelf_.BundlePath();
  if (!importer_->BeginAddingTo(shelf_.Bundle(), shelf_.File(), bundlePath_)) {
    return Failed(WhyNotRead());
  }
  state_ = State::kPaths;
  return Result::kWorking;
}

ShelfImporter::Result ShelfImporter::PathsStep() noexcept {
  if (importer_->Step()) {
    return Result::kWorking;
  }
  if (importer_->CurrentState() != BookImporter::State::kAdding) {
    return Failed(WhyNotRead());
  }
  state_ = State::kStarting;
  return Result::kWorking;
}

ShelfImporter::Result ShelfImporter::StartStep() noexcept {
  if (!importer_->BeginChapter(chapter_, {.characters = start_.characters, .documentBytes = 0, .id = start_.id})) {
    return Failed(WhyNotRead());
  }
  state_ = State::kChapter;
  return Result::kWorking;
}

ShelfImporter::Result ShelfImporter::ChapterStep(const core::Deadline* deadline) noexcept {
  if (importer_->Step(deadline)) {
    return Result::kWorking;
  }
  if (importer_->CurrentState() != BookImporter::State::kAdding) {
    // If the card failed a read, the bundle records nothing about the chapter,
    // so a later import can try it again.
    return Failed(WhyNotRead());
  }
  const epub::BundleChapter& record = importer_->Record();
  const bool whole = epub::IsImported(record.state);
  ++(whole ? imported_ : started_);
  if (progress_ != nullptr) {
    progress_->Imported(shelf_.Bundle(), chapter_, record, importer_->DocumentBytes());
  }
  if (importer_->ChapterBegunAgain()) {
    core::LogLine again;
    again.Text("book: chapter ")
        .Number(chapter_ + 1)
        .Text(": the card failed a read, and the importer began the chapter again");
    stream_.SendText(again.View());
  }
  core::LogLine line;
  line.Text("book: chapter ")
      .Number(chapter_ + 1)
      .Text(whole ? " imported in " : ": its start imported in ")
      .Number((clock_.NowUs() - beganUs_) / 1000)
      .Text(" ms: ")
      .Text(epub::ChapterStateName(record.state))
      .Text(", ")
      .Count(record.blocks, " block", " blocks");
  stream_.SendText(line.View());
  if (whole && book_.contents != 0 && record.blocks != 0 && importer_->Importer().Writer().HasAnchors()) {
    auto& scratch = window_.emplace(importer_->AfterCommit());
    titles_ = MakeIn<ChapterTitles>(&scratch, &scratch);
    if (titles_) {
      titles_->Begin(shelf_.Bundle(), shelf_.File(), chapter_, record, {}, false);
      titles_->UsePlaces(storage_, shelf_, true);
      state_ = State::kHeadings;
      return Result::kWorking;
    }
    window_.reset();
  }
  state_ = State::kImported;
  return Result::kDone;
}

bool ShelfImporter::ImportNext(std::size_t chapter, std::uint64_t nowUs) noexcept {
  if (state_ != State::kImported || !importer_) {
    return false;
  }
  chapter_ = chapter;
  start_ = {};
  beganUs_ = nowUs;
  state_ = State::kStarting;
  return true;
}

ShelfImporter::Result ShelfImporter::FindStep() noexcept {
  // Use the EPUB that the shelf listed, if it is still on the card.
  if (epubPath_.empty()) {
    epubPath_ = shelf_.EpubPath();
    const std::expected<core::FileInfo, core::StorageStatus> found = storage_.Stat(epubPath_);
    if (!found || found->isDirectory) {
      return Failed(!found && CardFailed(found.error()) ? NotImported::kCardFailed : NotImported::kNoEpub);
    }
    epubModified_ = found->modified;
    core::LogLine line;
    line.Text("book: ").Text(shelf_.Name()).Text(": the viewer makes its bundle from ").Text(epubPath_);
    stream_.SendText(line.View());
  }
  // The caller allocates the importer only after this step has found the EPUB.
  if (!importer_) {
    return Result::kNeedsImporter;
  }
  if (!importer_->OpenBook(epubPath_)) {
    return Failed(WhyNotRead());
  }
  state_ = State::kReading;
  return Result::kWorking;
}

ShelfImporter::Result ShelfImporter::ReadStep() noexcept {
  if (importer_->Step()) {
    return Result::kWorking;
  }
  if (importer_->CurrentState() != BookImporter::State::kBookOpen) {
    return Failed(WhyNotRead());
  }
  state_ = State::kFolder;
  return Result::kWorking;
}

ShelfImporter::Result ShelfImporter::FolderStep() noexcept {
  if (const core::StorageStatus made = core::MakeDirectories(storage_, BookShelf::kBundles);
      made != core::StorageStatus::kOk && made != core::StorageStatus::kExists) {
    core::LogLine line;
    line.Text("book: the viewer could not create ")
        .Text(BookShelf::kBundles)
        .Text(" (")
        .Text(core::StorageStatusName(made))
        .Text(")");
    stream_.SendText(line.View());
    // The note for a full card tells the reader to delete files from it.
    return Failed(made == core::StorageStatus::kNoSpace ? NotImported::kCardFull : NotImported::kFailed);
  }
  state_ = State::kCreating;
  return Result::kWorking;
}

ShelfImporter::Result ShelfImporter::CreateStep() noexcept {
  // End() must leave any previous bundle alone until creation replaces it.
  if (!importer_->BeginBundle(shelf_.BundlePath(), epubModified_, madeBy_)) {
    begun_ = importer_->Failed() != BookImporter::Failure::kBundleNotCreated;
    return Failed(WhyNotRead());
  }
  begun_ = true;
  state_ = State::kMaking;
  return Result::kWorking;
}

ShelfImporter::Result ShelfImporter::MakeStep() noexcept {
  if (importer_->Step()) {
    return Result::kWorking;
  }
  if (importer_->CurrentState() != BookImporter::State::kBookOpen) {
    return Failed(WhyNotRead());
  }
  begun_ = false;
  ++made_;
  core::LogLine line;
  line.Text("book: ")
      .Text(shelf_.Name())
      .Text(": its bundle made in ")
      .Number((clock_.NowUs() - beganUs_) / 1000)
      .Text(" ms, of ")
      .Count(importer_->Package().Spine().size(), " document", " documents")
      .Text(", none imported yet");
  stream_.SendText(line.View());
  state_ = State::kMade;
  return Result::kDone;
}

void ShelfImporter::Fail(NotImported why) noexcept {
  if (why == NotImported::kFailed && importer_ && importer_->CardFull()) {
    // The note for a full card tells the reader to delete files from it.
    why = NotImported::kCardFull;
  } else if (why == NotImported::kFailed && importer_ && importer_->OutOfMemory()) {
    // Every later try would fail in the same way, so the viewer has a separate
    // note for this reason.
    why = NotImported::kTooLarge;
  }
  why_ = why;
  notZip_ = making_ && importer_ && importer_->Failed() == BookImporter::Failure::kNotZip;
  state_ = State::kFailed;
  core::LogLine line;
  if (making_) {
    line.Text("book: ").Text(shelf_.Name()).Text(": the viewer could not make its bundle (");
  } else {
    line.Text("book: chapter ").Number(chapter_ + 1).Text(": the viewer could not import it (");
  }
  line.Text(NotImportedName(why));
  if ((why == NotImported::kFailed || why == NotImported::kCardFull || why == NotImported::kTooLarge) && importer_ &&
      importer_->Failed() != BookImporter::Failure::kNone) {
    line.Text(": ").Text(BookImporter::FailureName(importer_->Failed())).Text(", ").Text(importer_->FailedStatus());
  } else if (why == NotImported::kCardFailed && importer_ && importer_->Failed() != BookImporter::Failure::kNone) {
    line.Text(": ").Text(importer_->FailedStatus());
  }
  line.Text(")");
  stream_.SendText(line.View());
}

ShelfImporter::NotImported ShelfImporter::WhyNotRead() const noexcept {
  const BookImporter::Failure failed = importer_->Failed();
  if (failed == BookImporter::Failure::kCardNotRead) {
    // The bundle records nothing about the chapter, so a later import can try
    // it again.
    return NotImported::kCardFailed;
  }
  if (!making_ && (failed == BookImporter::Failure::kNotTheBook || failed == BookImporter::Failure::kNotZip)) {
    // The bundle was made from another EPUB of the same length.
    return NotImported::kNoEpub;
  }
  return NotImported::kFailed;
}

ShelfImporter::Result ShelfImporter::Failed(NotImported why) noexcept {
  Fail(why);
  return Result::kFailed;
}

bool ShelfImporter::Committing() const noexcept {
  return importer_ && importer_->CurrentState() == BookImporter::State::kCommitting;
}

bool ShelfImporter::End() noexcept {
  // The shelf's copy of the bundle's header and records stays correct unless a
  // commit fails or is interrupted, because the importer otherwise writes only
  // behind the committed data. A failed commit closes the bundle.
  const bool intact = !Committing() && shelf_.Bundle().IsOpen();
  Discard();
  if (lent_) {
    lent_ = false;
    if (!intact || shelf_.OpenFileAgain(core::OpenMode::kRead) != core::StorageStatus::kOk) {
      shelf_.CloseBundle();
      closed_ = true;
    }
  }
  if (begun_) {
    begun_ = false;
    const core::StorageStatus removed = storage_.Remove(shelf_.BundlePath());
    core::LogLine line;
    line.Text("book: ")
        .Text(shelf_.Name())
        .Text(": the viewer removes the unfinished bundle (")
        .Text(core::StorageStatusName(removed))
        .Text(")");
    stream_.SendText(line.View());
  }
  state_ = State::kIdle;
  const bool closed = closed_;
  closed_ = false;
  return closed;
}

std::string_view ShelfImporter::Title() const noexcept {
  return importer_ && state_ == State::kMaking ? importer_->Package().Title() : std::string_view();
}

}  // namespace bn::reader

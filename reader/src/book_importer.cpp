#include "reader/book_importer.h"

#include <algorithm>
#include <expected>
#include <new>  // IWYU pragma: keep (placement new)
#include <span>
#include <type_traits>

#include "core/checksum.h"
#include "core/region_heap.h"

namespace bn::reader {

namespace {

using core::StorageStatus;
using epub::BookBundleStatus;
using epub::BundleStatus;
using epub::ImportStatus;
using epub::PackageStatus;
using epub::ZipStatus;

}  // namespace

const char* BookImporter::FailureName(Failure failure) noexcept {
  switch (failure) {
    case Failure::kNone:
      return "nothing failed";
    case Failure::kOutOfTurn:
      return "the caller asked the importer for something out of turn";
    case Failure::kBookNotOpened:
      return "the importer cannot open the EPUB";
    case Failure::kNotZip:
      return "the importer cannot read the EPUB as a ZIP file";
    case Failure::kPackage:
      return "the importer cannot read the book's package";
    case Failure::kBundleNotCreated:
      return "the importer cannot create its bundle's file";
    case Failure::kBundleNotMade:
      return "the importer cannot build its bundle";
    case Failure::kNotAddedTo:
      return "the importer cannot open its bundle to add chapters";
    case Failure::kSpine:
      return "the importer cannot read a document's record";
    case Failure::kNotImported:
      return "the importer could not import a chapter";
    case Failure::kNotCommitted:
      return "the importer could not commit a chapter";
    case Failure::kNotRead:
      return "the importer cannot open its bundle to read it";
    case Failure::kNotTheBook:
      return "the EPUB is not the one its bundle was made from";
    case Failure::kCardNotRead:
      return "the card failed to read the book";
  }
  return "unknown";
}

std::span<std::uint8_t> BookImporter::TakeBytes(WorkspacePtr<std::uint64_t[]>& words, std::size_t bytes,
                                                WorkspaceRegion* region) noexcept {
  const std::size_t count = bytes / sizeof(std::uint64_t) + (bytes % sizeof(std::uint64_t) != 0 ? 1U : 0U);
  words = ArrayIn<std::uint64_t>(region, count);
  if (!words) {
    return {};
  }
  std::fill_n(words.get(), count, std::uint64_t{});
  return {reinterpret_cast<std::uint8_t*>(words.get()), bytes};
}

BookImporter::BookImporter(core::Storage& storage, const epub::MemoryBudget& budget,
                           ReaderWorkspace* workspace) noexcept
    : storage_(storage),
      budget_(budget),
      window_(Take<core::Inflater::kWindowBytes>(workspace ? &workspace->Secondary() : nullptr)),
      xmlMemory_(TakeBytes(xmlWords_, budget.xmlBytes, workspace ? &workspace->Primary() : nullptr)),
      sharedMemory_(TakeBytes(sharedWords_, std::max(budget.packageBytes, budget.rulesBytes),
                              workspace ? &workspace->Secondary() : nullptr)),
      rulesMemory_(sharedMemory_.first(std::min(budget.rulesBytes, sharedMemory_.size()))),
      pathSpace_(workspace ? &workspace->Paths() : nullptr),
      work_(Take<epub::ChapterImporter::kWorkBytes>(workspace ? &workspace->Primary() : nullptr)),
      characters_(Take<epub::kCharacterSetBytes>(workspace ? &workspace->Auxiliary() : nullptr)),
      directoryFile_(directoryBuffer_),
      entriesFile_(entriesBuffer_),
      entryReader_(BytesOf(window_)),
      files_(archive_, entriesFile_, entryReader_),
      xml_(xmlMemory_),
      package_(sharedMemory_, BytesOf(work_)),
      sizer_(workspace ? WorkspacePtr<draw::PictureSizes>{} : MakeIn<draw::PictureSizes>(nullptr)),
      bundler_(page_, records_),
      bundleFile_(bundleBuffer_),
      bundle_(page_),
      rules_(rulesMemory_),
      sheets_(files_, xml_, css_, rules_, names_, style_),
      importer_(rules_, BytesOf(work_), BytesOf(characters_)) {}

#ifdef BN_IMPORT_JOBS
void BookImporter::UseJobs(core::JobExecutor& executor) noexcept {
  if (!jobs_) {
    jobs_.reset(new (std::nothrow) epub::XmlJobs(executor));
  }
}

void BookImporter::StopJobs() noexcept {
  if (readingAhead_) {
    jobs_->Stop();
    importer_.UseJobs(nullptr);
    readingAhead_ = false;
  }
  waiting_ = false;
}
#endif

void BookImporter::Fail(Failure failure, const char* status) noexcept {
#ifdef BN_IMPORT_JOBS
  StopJobs();
#endif
  failure_ = failure;
  failedStatus_ = status;
  // Every write to the bundle goes through its file, which keeps the status
  // of the call that failed.
  cardFull_ = bundleFileUsed_->LastStatus() == StorageStatus::kNoSpace;
  // The callers that fail for memory say so after this.
  outOfMemory_ = false;
  state_ = State::kFailed;
}

void BookImporter::FailForCard() noexcept {
  StorageStatus status = StorageStatus::kFailed;
  for (const core::BlockFile* file : {&entriesFile_, &directoryFile_, bundleFileUsed_}) {
    if (file->Failed()) {
      status = file->LastStatus();
      break;
    }
  }
  Fail(Failure::kCardNotRead, core::StorageStatusName(status));
}

void BookImporter::FailBook(Failure failure, const char* status) noexcept {
  if (directoryFile_.Failed() || entriesFile_.Failed()) {
    FailForCard();
  } else {
    Fail(failure, status);
  }
}

bool BookImporter::OpenFailedAgain() noexcept {
  const auto again = [this](core::BlockFile& file, std::string_view path) {
    return !file.Failed() || file.Reopen(storage_, path) == StorageStatus::kOk;
  };
  if (again(directoryFile_, epubPath_) && again(entriesFile_, epubPath_) && again(*bundleFileUsed_, bundlePath_)) {
    return true;
  }
  FailForCard();
  return false;
}

// ---- The book ----

bool BookImporter::OpenFiles(std::string_view path) noexcept {
  Close();
  failure_ = Failure::kNone;
  failedStatus_ = "";
  cardFull_ = false;
  outOfMemory_ = false;
  StorageStatus status = directoryFile_.Open(storage_, path, core::OpenMode::kRead);
  if (status == StorageStatus::kOk) {
    status = entriesFile_.Open(storage_, path, core::OpenMode::kRead);
  }
  if (status != StorageStatus::kOk) {
    const bool card = status == StorageStatus::kAbsent || status == StorageStatus::kFailed;
    Fail(card ? Failure::kCardNotRead : Failure::kBookNotOpened, core::StorageStatusName(status));
    return false;
  }
  epubPath_ = path;
  if (const ZipStatus zip = archive_.Open(directoryFile_); zip != ZipStatus::kOk) {
    FailBook(Failure::kNotZip, epub::ZipStatusName(zip));
    return false;
  }
  return true;
}

bool BookImporter::OpenBook(std::string_view path) noexcept {
  if (!OpenFiles(path)) {
    return false;
  }
  if (const PackageStatus began = package_.Begin(archive_, entriesFile_, entryReader_, xml_);
      began != PackageStatus::kOk) {
    FailBook(Failure::kPackage, epub::PackageStatusName(began));
    outOfMemory_ = began == PackageStatus::kNoMemory;
    return false;
  }
  state_ = State::kReadingPackage;
  return true;
}

void BookImporter::HaveBook() noexcept {
  bookOpen_ = true;
  state_ = State::kBookOpen;
}

bool BookImporter::OpenBookOf(std::string_view path, const epub::BundleBook& book, Check check) noexcept {
  if (!OpenFiles(path)) {
    return false;
  }
  if (directoryFile_.Size() != book.epubBytes) {
    Fail(Failure::kNotTheBook, "its length is not the one its bundle records");
    return false;
  }
  if (check == Check::kLengthOnly) {
    HaveBook();
    return true;
  }
  // Computes the checksum in the page where the bundle builder gathers
  // records: no bundle is being built while a book is being opened.
  directoryChecksum_ = book.epubDirectoryChecksum;
  sum_.Begin(archive_, entriesFile_, records_);
  state_ = State::kSumming;
  return true;
}

bool BookImporter::SumDirectory() noexcept {
  if (sum_.Step()) {
    return true;
  }
  if (sum_.Status() != ZipStatus::kOk) {
    FailBook(Failure::kNotZip, epub::ZipStatusName(sum_.Status()));
    return false;
  }
  if (sum_.Checksum() != directoryChecksum_) {
    Fail(Failure::kNotTheBook, "its directory's checksum is not the one its bundle records");
    return false;
  }
  HaveBook();
  return false;
}

bool BookImporter::ReadPackage() noexcept {
  if (package_.Step()) {
    return true;
  }
  if (package_.Status() != PackageStatus::kOk) {
    FailBook(Failure::kPackage, epub::PackageStatusName(package_.Status()));
    outOfMemory_ = package_.Status() == PackageStatus::kNoMemory;
    return false;
  }
  HaveBook();
  return false;
}

// ---- Building its bundle ----

bool BookImporter::BeginBundle(std::string_view path, std::uint32_t epubModified, std::string_view madeBy) noexcept {
  if (state_ != State::kBookOpen || package_.Spine().empty()) {  // Never read, or forgotten since.
    Fail(Failure::kOutOfTurn, "");
    return false;
  }
  if (const StorageStatus status = bundleFile_.Open(storage_, path, core::OpenMode::kCreate);
      status != StorageStatus::kOk) {
    Fail(Failure::kBundleNotCreated, core::StorageStatusName(status));
    cardFull_ = status == StorageStatus::kNoSpace;
    return false;
  }
  epub::BundleBook about;
  about.textRules = epub::kImportTextRules;
  about.importer = epub::kImportVersion;
  about.epubModified = epubModified;
  std::copy_n(madeBy.begin(), std::min(madeBy.size(), about.madeBy.size()), about.madeBy.begin());
  if (const BookBundleStatus began =
          bundler_.Begin(package_, archive_, entriesFile_, entryReader_, xml_, bundleFile_, about);
      began != BookBundleStatus::kOk) {
    FailBook(Failure::kBundleNotMade, epub::BookBundleStatusName(began));
    return false;
  }
  state_ = State::kMakingBundle;
  return true;
}

bool BookImporter::MakeBundle() noexcept {
  if (bundler_.Step()) {
    return true;
  }
  if (bundler_.Status() != BookBundleStatus::kOk) {
    FailBook(Failure::kBundleNotMade, epub::BookBundleStatusName(bundler_.Status()));
    return false;
  }
  // Building the bundle and adding chapters to it open the file separately,
  // as `bn-bundle make` and `bn-bundle import` do.
  bundleFile_.Close();
  state_ = State::kBookOpen;
  return false;
}

// ---- Opening the bundle ----

bool BookImporter::BeginAdding(std::string_view path) noexcept {
  if (state_ != State::kBookOpen) {
    Fail(Failure::kOutOfTurn, "");
    return false;
  }
  if (const StorageStatus status = bundleFile_.Open(storage_, path, core::OpenMode::kUpdate);
      status != StorageStatus::kOk) {
    Fail(Failure::kNotAddedTo, core::StorageStatusName(status));
    return false;
  }
  bundlePath_ = path;
  if (const BundleStatus status = bundle_.BeginOpen(bundleFile_); status != BundleStatus::kOk) {
    Fail(Failure::kNotAddedTo, epub::BundleStatusName(status));
    return false;
  }
  state_ = State::kOpeningToAdd;
  return true;
}

bool BookImporter::BeginAddingTo(epub::Bundle& bundle, core::BlockFile& file, std::string_view path) noexcept {
  if (state_ != State::kBookOpen || !bundle.IsOpen() || !file.IsOpen()) {
    Fail(Failure::kOutOfTurn, "");
    return false;
  }
  bundleUsed_ = &bundle;
  bundleFileUsed_ = &file;
  bundlePath_ = path;
  return BeginPaths() || state_ == State::kAdding;
}

void BookImporter::FailToAdd(BundleStatus status) noexcept {
  if (bundleFileUsed_->Failed()) {
    FailForCard();
  } else {
    Fail(Failure::kNotAddedTo, epub::BundleStatusName(status));
  }
}

bool BookImporter::BeginPaths() noexcept {
  // A package that was read wrote over the table of rules, which the importer
  // clears again whenever it opens a bundle (DocumentSheets::BeginBook()),
  // before any chapter uses it. It also wrote over the chapter importer's
  // memory, of which every chapter begins with nothing
  // (ChapterImporter::Begin()).
  package_.ForgetFiles();
  const std::expected<std::string_view, BundleStatus> language =
      bundleUsed_->ReadString(epub::BundleString::kLanguage, languageRoom_);
  language_ = language.value_or(std::string_view{});
  if (!language) {
    FailToAdd(language.error());
    return false;
  }
  if (pathWords_) {  // Kept since another bundle of the book was open for adding.
    BeginAddingChapters();
    return false;
  }
  pathTable_ = TakeBytes(pathWords_, bundleUsed_->Table(epub::BundleTable::kPaths).bytes, pathSpace_);
  if (pathTable_.empty()) {
    Fail(Failure::kNotAddedTo, "no memory to keep the book's paths");
    outOfMemory_ = true;
    return false;
  }
  pathsRead_ = 0;
  pathsSum_ = 0;
  state_ = State::kReadingPaths;
  return true;
}

bool BookImporter::ReadPaths() noexcept {
  // Up to the end of a page of the file, so that a step is one read of storage.
  const epub::Bundle::Place table = bundleUsed_->Table(epub::BundleTable::kPaths);
  const auto at = static_cast<std::uint32_t>(pathsRead_);
  const std::size_t toPageEnd = epub::kBundlePageBytes - ((table.offset + at) % epub::kBundlePageBytes);
  const std::span<std::uint8_t> part = pathTable_.subspan(at, std::min<std::size_t>(pathTable_.size() - at, toPageEnd));
  if (const BundleStatus status = bundleUsed_->ReadTable(epub::BundleTable::kPaths, at, part);
      status != BundleStatus::kOk) {
    FailToAdd(status);
    return false;
  }
  pathsSum_ = core::Crc32(part, pathsSum_);
  pathsRead_ += part.size();
  if (pathsRead_ < pathTable_.size()) {
    return true;
  }
  const epub::BundleBook& book = bundleUsed_->Book();
  if (pathsSum_ != table.checksum || !paths_.Use(book.documents, book.pictures, pathTable_)) {
    FailToAdd(BundleStatus::kDamaged);
    return false;
  }
  if (pathSpace_) {
    sizer_ = MakeIn<draw::PictureSizes>(pathSpace_);
  }
  BeginAddingChapters();
  return false;
}

void BookImporter::ForgetPaths() noexcept {
  paths_.Clear();
  if (pathSpace_) {
    sizer_.reset();
  }
  pathTable_ = {};
  pathWords_.reset();
}

void BookImporter::BeginAddingChapters() noexcept {
  pictures_.emplace(paths_, *bundleUsed_, files_);
  // DocumentSheets reads the sheets a document names again for each book.
  sheets_.BeginBook();
  state_ = State::kAdding;
}

bool BookImporter::BeginReading(std::string_view path) noexcept {
  if (state_ != State::kBookOpen && state_ != State::kNothing) {
    Fail(Failure::kOutOfTurn, "");
    return false;
  }
  if (const StorageStatus status = bundleFile_.Open(storage_, path, core::OpenMode::kRead);
      status != StorageStatus::kOk) {
    Fail(Failure::kNotRead, core::StorageStatusName(status));
    return false;
  }
  if (const BundleStatus status = bundle_.BeginOpen(bundleFile_); status != BundleStatus::kOk) {
    Fail(Failure::kNotRead, epub::BundleStatusName(status));
    return false;
  }
  state_ = State::kOpeningToRead;
  return true;
}

bool BookImporter::OpenBundle() noexcept {
  if (bundle_.Step()) {
    return true;
  }
  const bool toAdd = state_ == State::kOpeningToAdd;
  if (bundle_.Status() != BundleStatus::kOk) {
    Fail(toAdd ? Failure::kNotAddedTo : Failure::kNotRead, epub::BundleStatusName(bundle_.Status()));
    return false;
  }
  if (toAdd) {
    return BeginPaths();
  }
  state_ = State::kReading;
  return false;
}

// ---- Importing a chapter, and committing it ----

bool BookImporter::BeginChapter(std::size_t chapter, const epub::ChapterStart& start) noexcept {
  if (state_ != State::kAdding) {
    Fail(Failure::kOutOfTurn, "");
    return false;
  }
  chapter_ = chapter;
  start_ = start;
  record_ = {};
  hadDocument_ = false;
  chapterSteps_ = 0;
  begunAgain_ = false;
#ifdef BN_IMPORT_JOBS
  replay_ = false;
#endif
  document_.reset();
  // Whatever storage failed before this chapter has nothing to do with it.
  if (!OpenFailedAgain()) {
    return false;
  }
  failedReads_ = FailedReads();
  const std::expected<epub::BundleFile, BundleStatus> read = bundleUsed_->ReadSpine(chapter);
  if (!read) {
    Fail(Failure::kSpine, epub::BundleStatusName(read.error()));
    return false;
  }
  const epub::BundleFile& spine = *read;
  documentBytes_ = spine.entry.size;
  start_.documentBytes = documentBytes_;
  if (epub::ChapterWithoutDocument(spine, record_)) {
    return BeginCommit();
  }
  hadDocument_ = true;
  document_.emplace(files_, spine.entry);
  return BeginDocument();
}

bool BookImporter::BeginDocument() noexcept {
  if (!document_ || !pictures_) {
    Fail(Failure::kOutOfTurn, "");
    return false;
  }
  if (const ImportStatus began = importer_.Begin(*document_, sheets_, xml_, *bundleFileUsed_, bundleUsed_->DataEnd(),
                                                 language_, &*pictures_, sizer_.get(), &paths_);
      began != ImportStatus::kOk) {
    Fail(Failure::kNotImported, epub::ImportStatusName(began));
    return false;
  }
  importer_.StopAfter(start_);
  state_ = State::kImporting;
  return true;
}

void BookImporter::StopAfter(const epub::ChapterStart& start) noexcept {
  if (state_ != State::kImporting) {
    return;
  }
  start_ = start;
  start_.documentBytes = documentBytes_;
  importer_.StopAfter(start_);
}

std::uint32_t BookImporter::FailedReads() const noexcept {
  return directoryFile_.FailedReads() + entriesFile_.FailedReads() + bundleFileUsed_->FailedReads();
}

bool BookImporter::Import(const core::Deadline* deadline) noexcept {
  if (pathSpace_ && importer_.NeedsPictureSizer()) {
    // A large table of paths can occupy the usual place of the sizer.
    // The parser has finished the document and needs only its saved offset.
    // Beginning another document reclaims the scratch space in one step.
    static_assert(std::is_trivially_destructible_v<draw::PictureSizes>);
    static_assert(alignof(draw::PictureSizes) <= core::RegionHeap::kAlignment);
    static_assert(sizeof(draw::PictureSizes) + core::RegionHeap::kOverhead <= epub::kBudgetWithoutPsram.xmlBytes);
    void* const scratch = xml_.ScratchAfterDocument(sizeof(draw::PictureSizes));
    if (!scratch) {
      Fail(Failure::kNotImported, "no memory to read picture sizes");
      outOfMemory_ = true;
      return false;
    }
    importer_.UsePictureSizer(*::new (scratch) draw::PictureSizes());
  }
#ifdef BN_IMPORT_JOBS
  const bool reading = importer_.ReadingText();
  waiting_ = false;
  if (readingAhead_) {
    using Next = epub::XmlJobs::Next;
    switch (jobs_->Prepare()) {
      case Next::kMore:
        return true;
      case Next::kWaiting:
        waiting_ = true;
        return true;
      case Next::kReplay:
        // Some tokens need the parser's direct callbacks. Restart the
        // uncommitted chapter on this task. Preserve the card retry below.
        StopJobs();
        replay_ = true;
        chapterSteps_ = 0;
        if (FailedReads() == failedReads_) {
          return BeginDocument();
        }
        break;
      case Next::kReady:
        break;
    }
  }
  const bool more = FailedReads() == failedReads_ && importer_.Step(deadline);
  if (!importer_.ReadingText()) {
    StopJobs();
  } else if (!reading && jobs_ && !replay_ && jobs_->Start(entryReader_, xml_)) {
    importer_.UseJobs(jobs_.get());
    readingAhead_ = true;
  }
#else
  const bool more = importer_.Step(deadline);
#endif
  if (const std::uint32_t failed = FailedReads(); failed != failedReads_) {
    // The card failed a read, so what the chapter importer has made of the
    // chapter is not what the book holds, and the importer does not commit it.
    if (begunAgain_) {
      FailForCard();
      return false;
    }
    // The importer begins the chapter again, and writes its segment again from
    // where it began, since what it has written and not synced may be lost. The
    // sheet finder keeps the book's sheets from one chapter to the next, and it
    // keeps a sheet that the card failed to read as read or as missing, so it
    // forgets them all.
#ifdef BN_IMPORT_JOBS
    StopJobs();
#endif
    begunAgain_ = true;
    failedReads_ = failed;
    chapterSteps_ = 0;
    sheets_.BeginBook();
    return OpenFailedAgain() && BeginDocument();
  }
  if (more) {
    ++chapterSteps_;
    return true;
  }
  if (importer_.Status() != ImportStatus::kOk) {
    Fail(Failure::kNotImported, epub::ImportStatusName(importer_.Status()));
    return false;
  }
  record_ = importer_.Chapter();
  return BeginCommit();
}

bool BookImporter::BeginCommit() noexcept {
  if (const BundleStatus status = bundleUsed_->BeginCommit(chapter_, record_); status != BundleStatus::kOk) {
    Fail(Failure::kNotCommitted, epub::BundleStatusName(status));
    return false;
  }
  state_ = State::kCommitting;
  return true;
}

bool BookImporter::Commit() noexcept {
  if (bundleUsed_->Step()) {
    return true;
  }
  if (bundleUsed_->Status() != BundleStatus::kOk) {
    Fail(Failure::kNotCommitted, epub::BundleStatusName(bundleUsed_->Status()));
    return false;
  }
  state_ = State::kAdding;
  return false;
}

// ---- Steps, and closing ----

bool BookImporter::Step(const core::Deadline* deadline) noexcept {
  switch (state_) {
    case State::kSumming:
      return SumDirectory();
    case State::kReadingPackage:
      return ReadPackage();
    case State::kMakingBundle:
      return MakeBundle();
    case State::kOpeningToAdd:
    case State::kOpeningToRead:
      return OpenBundle();
    case State::kReadingPaths:
      return ReadPaths();
    case State::kImporting:
      return Import(deadline);
    case State::kCommitting:
      return Commit();
    case State::kNothing:
    case State::kBookOpen:
    case State::kAdding:
    case State::kReading:
    case State::kFailed:
      return false;
  }
  return false;
}

void BookImporter::CloseBundle() noexcept {
#ifdef BN_IMPORT_JOBS
  StopJobs();
#endif
  // A bundle that the caller opened stays open, as the caller left it.
  bundle_.Close();
  bundleFile_.Close();
  bundleUsed_ = &bundle_;
  bundleFileUsed_ = &bundleFile_;
  bundlePath_ = {};
  pictures_.reset();
  document_.reset();
  if (state_ == State::kReadingPaths) {
    ForgetPaths();  // Only part of them was read.
  }
  if (state_ != State::kFailed) {
    state_ = bookOpen_ ? State::kBookOpen : State::kNothing;
  }
}

void BookImporter::Close() noexcept {
  CloseBundle();
  archive_.Close();
  directoryFile_.Close();
  entriesFile_.Close();
  epubPath_ = {};
  // The package reader reads the next book into the shared piece and the
  // chapter importer's again, and the paths of this one are freed.
  package_.UseMemory(sharedMemory_, BytesOf(work_));
  ForgetPaths();
  language_ = {};
  bookOpen_ = false;
  state_ = State::kNothing;
}

}  // namespace bn::reader

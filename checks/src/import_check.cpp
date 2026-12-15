#include "checks/import_check.h"

#include <algorithm>
#include <new>
#include <span>
#include <string>
#include <string_view>
#include <utility>

#include "added.h"
#include "checks/setup.h"
#include "core/checksum.h"
#include "core/metrics.h"
#include "core/trace.h"
#include "epub/memory_budget.h"
#include "reader/app.h"
#include "reader/card_paths.h"
#include "reader/log_line.h"
#include "reader/trace_ids.h"

namespace bn::checks {

namespace {

using core::StorageStatus;
using epub::BundleChapter;
using epub::BundleStatus;
using epub::ChapterState;
using Importing = reader::BookImporter::State;

// 1 if the last import check passed, 0 if it failed.
core::Gauge importCheck{"import_check"};
// The time an imported chapter took in the last check, over every book,
// in microseconds, and the longest step of the importer.
core::Gauge importChapterUs{"import_chapter_us"};
core::Gauge importLongestStepUs{"import_longest_step_us"};

// A row's bits before the check reads any.
constexpr std::array<std::uint8_t, epub::kCharacterRowBits> kNoBits{};
constexpr std::string_view kTopDirectory = "/";

// The lines the check logs for a book once it has built the book's
// bundle, and once it has read the bundle back.
constexpr std::size_t kLinesOfMaking = 4;

constexpr std::size_t kWhole = std::to_underlying(ChapterState::kWhole);
constexpr std::size_t kCutShort = std::to_underlying(ChapterState::kCutShort);
constexpr std::size_t kNotDocument = std::to_underlying(ChapterState::kNotDocument);
constexpr std::size_t kRefused = std::to_underlying(ChapterState::kRefused);

constexpr std::array<epub::BundleTable, epub::kBundleTables> kTables = {
    epub::BundleTable::kStrings, epub::BundleTable::kSpine, epub::BundleTable::kPictures, epub::BundleTable::kContents};

std::uint64_t Each(std::uint64_t total, std::uint64_t count) noexcept { return count == 0 ? 0 : total / count; }

// Adds to `cost` a piece of work that took `us`, with the card's counts
// before it and after.
void AddWork(ImportCheck::Cost& cost, std::uint64_t us, const reader::StorageMeter::Counts& before,
             const reader::StorageMeter::Counts& after) noexcept {
  cost.us += us;
  cost.reads += after.reads - before.reads;
  cost.readBytes += after.readBytes - before.readBytes;
  cost.readUs += after.timeUs - before.timeUs;
  cost.writes += after.writes - before.writes;
  cost.writeBytes += after.writeBytes - before.writeBytes;
  cost.writeUs += after.writeUs - before.writeUs;
  cost.syncs += after.syncs - before.syncs;
  cost.syncUs += after.syncUs - before.syncUs;
}

void AddCost(ImportCheck::Cost& total, const ImportCheck::Cost& one) noexcept {
  total.us += one.us;
  total.reads += one.reads;
  total.readBytes += one.readBytes;
  total.readUs += one.readUs;
  total.writes += one.writes;
  total.writeBytes += one.writeBytes;
  total.writeUs += one.writeUs;
  total.syncs += one.syncs;
  total.syncUs += one.syncUs;
}

// What the card did in a part of the work: "reading 12 ms in 3 reads of 9
// KB, writing 40 ms in 5 writes of 20 KB, 8 ms in 2 syncs".
void AddCard(reader::LogLine& line, const ImportCheck::Cost& cost) noexcept {
  line.Text("reading ")
      .Number(cost.readUs / 1000)
      .Text(" ms in ")
      .Count(cost.reads, " read of ", " reads of ")
      .Number(cost.readBytes / 1024)
      .Text(" KB, writing ")
      .Number(cost.writeUs / 1000)
      .Text(" ms in ")
      .Count(cost.writes, " write of ", " writes of ")
      .Number(cost.writeBytes / 1024)
      .Text(" KB, ")
      .Number(cost.syncUs / 1000)
      .Text(" ms in ")
      .Count(cost.syncs, " sync", " syncs");
}

// A chapter's state, as `bn-bundle figures` prints it: "whole",
// "cut short (not XML)", "refused (no file)", "no document".
void AddState(reader::LogLine& line, const BundleChapter& record) noexcept {
  line.Text(epub::ChapterStateName(record.state));
  if (record.state == ChapterState::kCutShort || record.state == ChapterState::kRefused) {
    line.Text(" (").Text(epub::ImportReasonName(static_cast<epub::ImportReason>(record.reason))).Text(")");
  }
}

// How many chapters are in each state, as `bn-bundle figures` prints it:
// "15 whole, 0 cut short, 0 refused, 0 no document".
void AddStates(reader::LogLine& line, std::span<const std::uint32_t, 5> states) noexcept {
  const char* between = "";
  for (const std::size_t state : {kWhole, kCutShort, kRefused, kNotDocument}) {
    line.Text(between).Number(states[state]).Text(" ").Text(epub::ChapterStateName(static_cast<ChapterState>(state)));
    between = ", ";
  }
}

}  // namespace

ImportCheck::ImportCheck(core::Storage& storage, core::Clock& clock, core::TraceStream& stream, std::string_view folder,
                         const epub::MemoryBudget& budget, core::ByteMap* fonts) noexcept
    : meter_(storage, clock),
      clock_(clock),
      stream_(stream),
      importer_(meter_, budget),
      fontMap_(fonts),
      characters_(importer_.SpareCharacters()),
      segment_(importer_.SparePage()) {
  const std::string_view into = folder.empty() || folder.size() > kMostFolder ? kFolder : folder;
  std::copy(into.begin(), into.end(), folder_.begin());
  folderLength_ = into.size();
}

void ImportCheck::Begin() noexcept {
  if (state_ == State::kRunning) {
    return;
  }
  state_ = State::kRunning;
  longestStepUs_ = 0;
  longestStep_ = Step::kNone;
  CloseListings();
  CloseBook();
  inTopDirectory_ = false;
  foldersPassedOver_ = 0;
  books_ = 0;
  failedBooks_ = 0;
  book_ = {};
  totals_ = {};
  bundleMade_ = false;
  fonts_.Close();
  hasFonts_ = fontMap_ != nullptr && fontMap_->Size() > 0 && fonts_.Open(*fontMap_) == draw::FontStatus::kOk;
  beganTrace_ = BN_TRACE_NOW();
  MoveTo(Step::kMakeFolder);
}

const char* ImportCheck::LongestStepName() const noexcept {
  switch (longestStep_) {
    case Step::kNone:
      return "none";
    case Step::kMakeFolder:
      return "creating the folder";
    case Step::kOpenDirectory:
    case Step::kOpenFolder:
      return "opening a directory";
    case Step::kNextBook:
      return "listing a directory";
    case Step::kOpenBook:
      return "opening a book";
    case Step::kReadPackage:
      return "reading a package";
    case Step::kBeginBundle:
      return "creating a bundle's file";
    case Step::kMakeBundle:
      return "building a bundle";
    case Step::kOpenBundle:
    case Step::kReopen:
      return "opening a bundle";
    case Step::kNextChapter:
      return "beginning a chapter";
    case Step::kImport:
      return "importing";
    case Step::kCommit:
      return "committing a chapter";
    case Step::kCheckTables:
      return "checking a table";
    case Step::kReadRecords:
      return "reading chapters' records back";
    case Step::kReadBack:
      return "reading a bundle back";
    case Step::kReadCharacters:
      return "reading a book's characters";
    case Step::kLookInFonts:
      return "searching the fonts for a book's characters";
    case Step::kSayMade:
    case Step::kSayChapter:
    case Step::kSayBook:
      return "logging what the check found";
  }
  return "unknown";
}

ImportCheck::Cost* ImportCheck::CostOf(Step step) noexcept {
  switch (step) {
    case Step::kOpenBook:
    case Step::kReadPackage:
      return &book_.open;
    case Step::kBeginBundle:
    case Step::kMakeBundle:
      return &book_.make;
    case Step::kOpenBundle:
    case Step::kNextChapter:
    case Step::kImport:
    case Step::kCommit:
      return &book_.import;
    case Step::kReopen:
    case Step::kCheckTables:
    case Step::kReadRecords:
    case Step::kReadBack:
    case Step::kReadCharacters:
      return &book_.readBack;
    default:
      return nullptr;
  }
}

void ImportCheck::Tick() noexcept {
  if (state_ != State::kRunning) {
    return;
  }
  std::uint64_t now = clock_.NowUs();
  const std::uint64_t sliceEnds = now + kSliceUs;
  yield_ = false;
  do {
    const Step step = step_;
    const reader::StorageMeter::Counts before = meter_.Now();
    DoStep();
    const std::uint64_t after = clock_.NowUs();
    const std::uint64_t took = after - now;
    if (took > longestStepUs_) {
      longestStepUs_ = took;
      longestStep_ = step;
    }
    // A step is counted in the part of the book's work it belongs to, and
    // one of a chapter in the chapter's as well.
    if (Cost* const cost = CostOf(step); cost != nullptr) {
      AddWork(*cost, took, before, meter_.Now());
    }
    if (step == Step::kNextChapter || step == Step::kImport || step == Step::kCommit) {
      AddWork(chapterCost_, took, before, meter_.Now());
    }
    if (step == Step::kImport) {
      book_.longestStepUs = std::max(book_.longestStepUs, took);
    }
    now = after;
  } while (state_ == State::kRunning && !yield_ && now < sliceEnds);
}

void ImportCheck::DoStep() noexcept {
  switch (step_) {
    case Step::kNone:
      break;
    case Step::kMakeFolder:
      MakeFolder();
      break;
    case Step::kOpenDirectory:
      OpenDirectory();
      break;
    case Step::kOpenFolder:
      OpenFolder();
      break;
    case Step::kNextBook:
      NextBook();
      break;
    case Step::kOpenBook:
      OpenBook();
      break;
    case Step::kReadPackage:
      ReadPackage();
      break;
    case Step::kBeginBundle:
      BeginBundle();
      break;
    case Step::kMakeBundle:
      MakeBundle();
      break;
    case Step::kSayMade:
      SayMade();
      break;
    case Step::kOpenBundle:
      OpenBundle();
      break;
    case Step::kNextChapter:
      NextChapter();
      break;
    case Step::kImport:
      Import();
      break;
    case Step::kCommit:
      Commit();
      break;
    case Step::kSayChapter:
      SayChapter();
      break;
    case Step::kReopen:
      Reopen();
      break;
    case Step::kCheckTables:
      CheckTables();
      break;
    case Step::kReadRecords:
      ReadRecords();
      break;
    case Step::kReadBack:
      ReadBack();
      break;
    case Step::kReadCharacters:
      ReadCharacters();
      break;
    case Step::kLookInFonts:
      LookInFonts();
      break;
    case Step::kSayBook:
      SayBook();
      break;
  }
}

void ImportCheck::MoveTo(Step step) noexcept {
  step_ = step;
  count_ = 0;
}

// ---- The folder the bundles go in, and the books ----

void ImportCheck::MakeFolder() noexcept {
  reader::LogLine line;
  line.Text("import check: builds a bundle in ")
      .Text(Folder())
      .Text(" of every EPUB under ")
      .Text(reader::kBooksFolder)
      .Text(" and imports every chapter; the parser has ")
      .Number(importer_.Budget().xmlBytes)
      .Text(" bytes, the table of rules ")
      .Number(importer_.Budget().rulesBytes)
      .Text(", the package reader ")
      .Number(importer_.Budget().packageBytes)
      .Text(".");
  (void)stream_.SendText(line.View());
  core::FileInfo info;
  StorageStatus status = meter_.Stat(Folder(), info);
  if (status == StorageStatus::kNotFound) {
    status = core::MakeDirectories(meter_, Folder());
  } else if (status == StorageStatus::kOk && !info.isDirectory) {
    Fail("There is a file where the folder for the bundles should be", core::StorageStatusName(StorageStatus::kExists));
    return;
  }
  if (status != StorageStatus::kOk) {
    Fail("The check cannot create the folder for the bundles", core::StorageStatusName(status));
    return;
  }
  MoveTo(Step::kOpenDirectory);
}

void ImportCheck::OpenDirectory() noexcept {
  const std::string_view directory = inTopDirectory_ ? kTopDirectory : reader::kBooksFolder;
  const StorageStatus status = meter_.OpenDirectory(directory, listings_[0]);
  if (status == StorageStatus::kNotFound && !inTopDirectory_) {
    (void)stream_.SendText("import check: there is no /books. Looking in the top directory.");
    listings_[0] = core::kNoDirectory;
    inTopDirectory_ = true;
    return;
  }
  if (status != StorageStatus::kOk) {
    listings_[0] = core::kNoDirectory;
    reader::LogLine why;
    why.Text("The check cannot list ").Text(directory);
    Fail(why.View(), core::StorageStatusName(status));
    return;
  }
  // The path of anything the check finds there starts with the
  // directory's path.
  std::size_t length = 0;
  if (!inTopDirectory_) {
    for (const char ch : directory) {
      path_[length++] = ch;
    }
  }
  path_[length++] = '/';
  prefixLengths_[0] = length;
  depth_ = 0;
  booksHere_ = 0;
  MoveTo(Step::kNextBook);
}

void ImportCheck::OpenFolder() noexcept {
  // The folder's path is already in place, followed by its '/'.
  const std::string_view folder(path_.data(), prefixLengths_[1] - 1);
  const StorageStatus status = meter_.OpenDirectory(folder, listings_[1]);
  if (status != StorageStatus::kOk) {
    listings_[1] = core::kNoDirectory;
    reader::LogLine why;
    why.Text("The check cannot list ").Text(folder);
    Fail(why.View(), core::StorageStatusName(status));
    return;
  }
  depth_ = 1;
  MoveTo(Step::kNextBook);
}

void ImportCheck::NextBook() noexcept {
  // Storage writes the next name where the path needs it, and skips any
  // entry whose name does not fit there, which is any name that would make
  // the path too long.
  const std::size_t prefixLength = prefixLengths_[depth_];
  const std::span<char> name = std::span(path_).subspan(prefixLength);
  std::size_t length = 0;
  core::FileInfo info;
  const StorageStatus status = meter_.NextInDirectory(listings_[depth_], name, length, info);
  if (status != StorageStatus::kOk) {
    Fail("The listing stopped", core::StorageStatusName(status));
    return;
  }
  if (length == 0) {
    meter_.CloseDirectory(listings_[depth_]);
    listings_[depth_] = core::kNoDirectory;
    if (depth_ == 1) {
      depth_ = 0;  // Back to the directory the folder is in.
      return;
    }
    LookInTopDirectoryOrFinish();
    return;
  }
  const std::string_view found(name.data(), length);
  if (info.isDirectory) {
    // The check looks in a folder unless one of three things holds: its
    // name begins with a dot; it is itself inside a folder; or its name
    // leaves no room in a path for the shortest name a book could have.
    constexpr std::size_t kShortestBookName = 6;
    if (found.front() == '.' || prefixLength + length + 1 + kShortestBookName > path_.size()) {
      return;
    }
    if (depth_ == 1) {
      ++foldersPassedOver_;
      return;
    }
    path_[prefixLength + length] = '/';
    prefixLengths_[1] = prefixLength + length + 1;
    MoveTo(Step::kOpenFolder);
    return;
  }
  if (!reader::IsBookName(found)) {
    return;
  }
  pathLength_ = prefixLength + length;
  bookSize_ = info.size;
  bookModified_ = info.modified;
  ++booksHere_;
  ++books_;
  book_ = {};
  bundleMade_ = false;
  bundlePathLength_ = 0;
  picturesPresent_ = 0;
  passes_ = 0;
  committedChecksum_ = 0;
  bookBeganTrace_ = BN_TRACE_NOW();
  reader::LogLine line;
  line.Text("book ").Number(books_).Text(": ").Number(bookSize_).Text(" bytes, ").Text(Path());
  (void)stream_.SendText(line.View());
  yield_ = true;
  MoveTo(Step::kOpenBook);
}

void ImportCheck::LookInTopDirectoryOrFinish() noexcept {
  if (booksHere_ == 0 && !inTopDirectory_) {
    (void)stream_.SendText("import check: no book in /books. Looking in the top directory.");
    inTopDirectory_ = true;
    MoveTo(Step::kOpenDirectory);
    return;
  }
  if (foldersPassedOver_ != 0) {
    reader::LogLine passedOver;
    passedOver.Text("import check: skipped ")
        .Count(foldersPassedOver_, " folder", " folders")
        .Text(" inside a folder: the check looks only one level down.");
    (void)stream_.SendText(passedOver.View());
  }
  if (books_ == 0) {
    Fail("No book found", "put a file ending in .epub in /books");
    return;
  }
  Finish();
}

// ---- A book: its package, and building its bundle ----

void ImportCheck::OpenBook() noexcept {
  if (!importer_.OpenBook(Path())) {
    FailImporting();
    return;
  }
  MoveTo(Step::kReadPackage);
}

void ImportCheck::ReadPackage() noexcept {
  if (importer_.Step()) {
    return;
  }
  if (importer_.CurrentState() == Importing::kFailed) {
    FailImporting();
    return;
  }
  book_.packageBytes = static_cast<std::uint32_t>(importer_.Package().MemoryUsed());
  MoveTo(Step::kBeginBundle);
}

bool ImportCheck::NameBundle() noexcept {
  // The name the book viewer gives the bundle of the book's EPUB.
  const std::string name = reader::BundleName(Path());
  if (folderLength_ + 1 + name.size() > bundlePath_.size()) {
    return false;
  }
  std::size_t length = 0;
  for (const char ch : Folder()) {
    bundlePath_[length++] = ch;
  }
  bundlePath_[length++] = '/';
  for (const char ch : name) {
    bundlePath_[length++] = ch;
  }
  bundlePathLength_ = length;
  return true;
}

void ImportCheck::BeginBundle() noexcept {
  if (!NameBundle()) {
    FailBook("its bundle's name would be too long", core::StorageStatusName(StorageStatus::kBadPath));
    return;
  }
  const bool began = importer_.BeginBundle(BundlePath(), bookModified_, kMadeBy);
  // The importer has created the bundle's file, unless creating it is
  // what failed.
  bundleMade_ = began || importer_.Failed() != reader::BookImporter::Failure::kBundleNotCreated;
  if (!began) {
    FailImporting();
    return;
  }
  MoveTo(Step::kMakeBundle);
}

void ImportCheck::MakeBundle() noexcept {
  if (importer_.Step()) {
    return;
  }
  if (importer_.CurrentState() == Importing::kFailed) {
    FailImporting();
    return;
  }
  const epub::BookBundler& bundler = importer_.Bundler();
  const epub::BundleBook& made = bundler.Book();
  book_.documents = made.documents;
  book_.pictures = made.pictures;
  book_.contents = made.contents;
  book_.amiss = made.amiss;
  book_.packageChecksum = made.packageChecksum;
  book_.directoryChecksum = made.epubDirectoryChecksum;
  picturesPresent_ = bundler.PicturesPresent();
  passes_ = bundler.Passes();
  MoveTo(Step::kSayMade);
}

void ImportCheck::SayMade() noexcept {
  reader::LogLine line;
  line.Text("book ").Number(books_).Text(": ");
  switch (count_) {
    case 0:
      line.Text("bundle: ")
          .Count(book_.documents, " document, ", " documents, ")
          .Count(book_.pictures, " picture, ", " pictures, ")
          .Count(book_.contents, " entry", " entries")
          .Text(" of the contents; package ")
          .Hex8(book_.packageChecksum)
          .Text(", directory ")
          .Hex8(book_.directoryChecksum)
          .Text(".");
      if (book_.amiss != 0) {
        line.Text(" Amiss: ").Number(book_.amiss).Text(".");
      }
      break;
    case 1:
      line.Text("opened in ")
          .Number(book_.open.us / 1000)
          .Text(" ms, reading ")
          .Number(book_.open.readUs / 1000)
          .Text(" ms in ")
          .Count(book_.open.reads, " read of ", " reads of ")
          .Number(book_.open.readBytes / 1024)
          .Text(" KB; the package reader used ")
          .Number(book_.packageBytes)
          .Text(" bytes.");
      break;
    case 2:
      line.Text("made in ").Number(book_.make.us / 1000).Text(" ms, ");
      AddCard(line, book_.make);
      line.Text("; ")
          .Number(picturesPresent_)
          .Text(" of its pictures in the book, found in ")
          .Count(passes_, " pass.", " passes.");
      break;
    default:
      line.Text("its bundle is ").Text(BundlePath());
      break;
  }
  (void)stream_.SendText(line.View());
  yield_ = true;  // The serial line holds a few lines and no more.
  if (++count_ == kLinesOfMaking) {
    MoveTo(Step::kOpenBundle);
  }
}

// ---- Importing its chapters ----

void ImportCheck::OpenBundle() noexcept {
  if (count_ == 0) {
    if (!importer_.BeginAdding(BundlePath())) {
      FailImporting();
      return;
    }
    count_ = 1;
    return;
  }
  if (importer_.Step()) {
    return;
  }
  if (importer_.CurrentState() == Importing::kFailed) {
    FailImporting();
    return;
  }
  chapter_ = 0;
  MoveTo(Step::kNextChapter);
}

void ImportCheck::NextChapter() noexcept {
  if (chapter_ >= book_.documents) {
    book_.rulesBytes = static_cast<std::uint32_t>(importer_.Rules().Bytes());
    book_.rulesLeftOut = importer_.Rules().LeftOutForRoom() + importer_.Rules().LeftOutForNodes();
    book_.namesBytes = static_cast<std::uint32_t>(importer_.Sheets().NamesBytes());
    importer_.CloseBundle();
    MoveTo(Step::kReopen);
    return;
  }
  chapterCost_ = {};
  chapterDropped_ = 0;
  chapterPictures_ = 0;
  chapterPicturesUnknown_ = 0;
  chapterPicturesAlone_ = 0;
  chapterPicturesSized_ = 0;
  if (!importer_.BeginChapter(chapter_)) {
    FailImporting();
    return;
  }
  // A spine item that is not a document, or that has no file, goes
  // straight to its commit.
  MoveTo(importer_.CurrentState() == Importing::kImporting ? Step::kImport : Step::kCommit);
}

void ImportCheck::Import() noexcept {
  if (!importer_.Step()) {
    FailImporting();
    return;
  }
  if (importer_.CurrentState() == Importing::kImporting) {
    return;
  }
  // The importer has imported the chapter and begun its commit.
  TakeChapter();
  MoveTo(Step::kCommit);
}

void ImportCheck::TakeChapter() noexcept {
  const BundleChapter& record = importer_.Record();
  if (record.state == ChapterState::kWhole || record.state == ChapterState::kCutShort) {
    const epub::ChapterImporter& made = importer_.Importer();
    chapterDropped_ = made.Dropped();
    chapterPictures_ = made.PicturesWritten();
    chapterPicturesUnknown_ = made.PicturesUnknown();
    chapterPicturesAlone_ = made.PicturesAlone();
    chapterPicturesSized_ = made.PicturesSized();
  }
  book_.parserBytes =
      std::max(book_.parserBytes, static_cast<std::uint32_t>(importer_.Parser().Memory().HighWaterSinceReset()));
}

void ImportCheck::Commit() noexcept {
  if (importer_.Step()) {
    return;
  }
  if (importer_.CurrentState() == Importing::kFailed) {
    FailImporting();
    return;
  }
  const BundleChapter& record = importer_.Record();
  ++book_.states[std::to_underlying(record.state)];
  book_.blocks += record.blocks;
  book_.characters += record.characters;
  book_.leftOut += record.leftOut;
  book_.segmentBytes += record.segmentBytes;
  book_.dropped += chapterDropped_;
  book_.steps += importer_.ChapterSteps();
  book_.picturesWritten += chapterPictures_;
  book_.picturesUnknown += chapterPicturesUnknown_;
  book_.picturesAlone += chapterPicturesAlone_;
  book_.picturesSized += chapterPicturesSized_;
  std::array<std::uint8_t, epub::kBundleChapterBytes> stored{};
  epub::StoreBundleChapter(record, stored);
  committedChecksum_ = core::Crc32(stored, committedChecksum_);
  MoveTo(Step::kSayChapter);
}

void ImportCheck::SayChapter() noexcept {
  if (chapterCost_.us > book_.longestChapterUs) {
    book_.longestChapterUs = chapterCost_.us;
    book_.longestChapter = chapter_;
  }
  reader::LogLine line;
  line.Text("book ").Number(books_).Text(": chapter ").Number(chapter_).Text(": ");
  const BundleChapter& record = importer_.Record();
  AddState(line, record);
  if (record.state == ChapterState::kWhole || record.state == ChapterState::kCutShort) {
    line.Text(", ")
        .Count(record.blocks, " block, ", " blocks, ")
        .Count(record.characters, " character, ", " characters, ")
        .Number(record.segmentBytes)
        .Text(" bytes, ")
        .Number(record.leftOut)
        .Text(" left out, directory ")
        .Hex8(record.directoryChecksum);
  }
  line.Text("; ")
      .Number(chapterDropped_)
      .Text(" dropped, ")
      .Count(importer_.ChapterSteps(), " step, ", " steps, ")
      .Number(chapterCost_.us / 1000)
      .Text(" ms, the card ")
      .Number((chapterCost_.readUs + chapterCost_.writeUs + chapterCost_.syncUs) / 1000)
      .Text(" ms of it.");
  (void)stream_.SendText(line.View());
  yield_ = true;
  ++chapter_;
  MoveTo(Step::kNextChapter);
}

// ---- Reading its bundle back ----

void ImportCheck::Reopen() noexcept {
  if (count_ == 0) {
    if (!importer_.BeginReading(BundlePath())) {
      FailBook("the check cannot open its bundle again", importer_.FailedStatus());
      return;
    }
    count_ = 1;
    return;
  }
  if (importer_.Step()) {
    return;
  }
  if (importer_.CurrentState() == Importing::kFailed) {
    FailBook("the check cannot open its bundle again", importer_.FailedStatus());
    return;
  }
  book_.bundleBytes = importer_.BundleFile().Size();
  table_ = 0;
  MoveTo(Step::kCheckTables);
}

void ImportCheck::CheckTables() noexcept {
  if (count_ == 0) {
    if (const BundleStatus status = importer_.Bundle().BeginCheck(kTables[table_]); status != BundleStatus::kOk) {
      FailBook("the check cannot read back a table of its bundle", epub::BundleStatusName(status));
      return;
    }
    count_ = 1;
    return;
  }
  epub::Bundle& bundle = importer_.Bundle();
  if (bundle.Step()) {
    return;
  }
  if (bundle.Status() != BundleStatus::kOk) {
    FailBook("a table of its bundle does not read back as written", epub::BundleStatusName(bundle.Status()));
    return;
  }
  count_ = 0;
  if (++table_ == kTables.size()) {
    chapter_ = 0;
    book_.recordsChecksum = 0;
    MoveTo(Step::kReadRecords);
  }
}

void ImportCheck::ReadRecords() noexcept {
  for (std::size_t done = 0; done < kRecordsPerStep && chapter_ < book_.documents; ++done, ++chapter_) {
    BundleChapter record;
    if (const BundleStatus status = importer_.Bundle().ReadChapter(chapter_, record); status != BundleStatus::kOk) {
      FailBook("the check cannot read back a chapter's record", epub::BundleStatusName(status));
      return;
    }
    std::array<std::uint8_t, epub::kBundleChapterBytes> stored{};
    epub::StoreBundleChapter(record, stored);
    book_.recordsChecksum = core::Crc32(stored, book_.recordsChecksum);
  }
  if (chapter_ < book_.documents) {
    return;
  }
  if (book_.recordsChecksum != committedChecksum_) {
    FailBook("its chapters' records do not read back as committed", epub::BundleStatusName(BundleStatus::kDamaged));
    return;
  }
  readBackAt_ = static_cast<std::uint32_t>(epub::kBundlePageBytes);
  book_.bundleChecksum = 0;
  MoveTo(Step::kReadBack);
}

void ImportCheck::ReadBack() noexcept {
  core::BlockFile& file = importer_.BundleFile();
  const std::uint32_t size = file.Size();
  if (readBackAt_ < size) {
    const std::size_t wanted = std::min<std::size_t>(kReadBackBytes, size - readBackAt_);
    const std::span<std::uint8_t> piece = importer_.SparePage().first(wanted);
    if (!file.ReadAt(readBackAt_, piece)) {
      FailBook("the check cannot read back its bundle", core::StorageStatusName(file.LastStatus()));
      return;
    }
    book_.bundleChecksum = core::Crc32(piece, book_.bundleChecksum);
    readBackAt_ += static_cast<std::uint32_t>(wanted);
    return;
  }
  characters_.Clear();
  charactersChapter_ = 0;
  charactersStage_ = Characters::kRecord;
  MoveTo(Step::kReadCharacters);
}

void ImportCheck::ReadCharacters() noexcept {
  switch (charactersStage_) {
    case Characters::kRecord: {
      if (charactersChapter_ == book_.documents) {
        importer_.CloseBundle();
        found_ = {.count = characters_.Count(),
                  .rows = characters_.Rows(),
                  .whole = characters_.Whole(),
                  .fonts = false,
                  .counted = 0,
                  .lacking = 0,
                  .facesUnread = false};
        if (hasFonts_) {
          coverage_.Begin(characters_, fonts_);
        }
        MoveTo(Step::kLookInFonts);
        return;
      }
      epub::BundleChapter record;
      if (const epub::BundleStatus status = importer_.Bundle().ReadChapter(charactersChapter_, record);
          status != epub::BundleStatus::kOk) {
        FailBook("the check cannot read a chapter's record", epub::BundleStatusName(status));
        return;
      }
      if (record.state != epub::ChapterState::kWhole && record.state != epub::ChapterState::kCutShort) {
        ++charactersChapter_;
        return;
      }
      if (const epub::SegmentStatus status = segment_.BeginOpen(importer_.BundleFile(), record);
          status != epub::SegmentStatus::kOk) {
        FailBook("the check cannot read a chapter", epub::SegmentStatusName(status));
        return;
      }
      charactersStage_ = Characters::kOpen;
      return;
    }
    case Characters::kOpen:
      if (segment_.Step()) {
        return;
      }
      if (segment_.Status() != epub::SegmentStatus::kOk || segment_.BeginReadCharacters() != epub::SegmentStatus::kOk) {
        FailBook("the check cannot read a chapter", epub::SegmentStatusName(segment_.Status()));
        return;
      }
      charactersStage_ = Characters::kRead;
      return;
    case Characters::kRead: {
      if (segment_.Step()) {
        return;
      }
      if (segment_.Status() != epub::SegmentStatus::kOk) {
        FailBook("the check cannot read a chapter's characters", epub::SegmentStatusName(segment_.Status()));
        return;
      }
      std::uint32_t row = 0;
      std::span<const std::uint8_t, epub::kCharacterRowBits> bits = kNoBits;
      for (std::size_t i = 0; segment_.CharacterRowAt(i, row, bits); ++i) {
        characters_.AddRow(row, bits);
      }
      if (!segment_.CharactersWhole()) {
        characters_.MarkNotWhole();
      }
      segment_.Close();
      ++charactersChapter_;
      charactersStage_ = Characters::kRecord;
      return;
    }
  }
}

void ImportCheck::LookInFonts() noexcept {
  if (hasFonts_ && coverage_.Step()) {
    return;
  }
  if (hasFonts_) {
    found_.fonts = true;
    found_.counted = coverage_.Counted();
    found_.lacking = coverage_.Lacking();
    found_.facesUnread = coverage_.FacesUnread();
  }
  MoveTo(Step::kSayBook);
}

bool ImportCheck::BookLine(std::size_t index, reader::LogLine& line) const noexcept {
  line.Text("book ").Number(books_).Text(": ");
  switch (index) {
    case 0:
      line.Text("chapters: ");
      AddStates(line, book_.states);
      line.Text("; ")
          .Count(book_.blocks, " block, ", " blocks, ")
          .Count(book_.characters, " character, ", " characters, ")
          .Number(book_.leftOut)
          .Text(" left out; segments of ")
          .Number(book_.segmentBytes)
          .Text(" bytes.");
      return true;
    case 1:
      line.Count(book_.dropped, " block begins", " blocks begin")
          .Text(" with a drop cap; the importer took ")
          .Count(book_.steps, " step; ", " steps; ")
          .Count(book_.picturesWritten, " picture, ", " pictures, ")
          .Number(book_.picturesUnknown)
          .Text(" of them none of the book's, ")
          .Number(book_.picturesAlone)
          .Text(" standing by themselves; ")
          .Count(book_.picturesSized, " size read.", " sizes read.");
      return true;
    case 2:
      line.Text("imported in ").Number(book_.import.us / 1000).Text(" ms, ");
      AddCard(line, book_.import);
      line.Text(".");
      return true;
    case 3:
      line.Text("the slowest chapter, ")
          .Number(book_.longestChapter)
          .Text(", took ")
          .Number(book_.longestChapterUs / 1000)
          .Text(" ms; the longest step of the importer ")
          .Number(book_.longestStepUs)
          .Text(" us.");
      return true;
    case 4:
      line.Text("memory: the parser ")
          .Number(book_.parserBytes)
          .Text(" bytes at the most, the table of rules ")
          .Number(book_.rulesBytes)
          .Text(" (")
          .Count(book_.rulesLeftOut, " rule", " rules")
          .Text(" left out), the names of its sheets ")
          .Number(book_.namesBytes)
          .Text(".");
      return true;
    case 5:
      line.Text("read back: ")
          .Number(book_.bundleBytes)
          .Text(" bytes; records ")
          .Hex8(book_.recordsChecksum)
          .Text(", bundle ")
          .Hex8(book_.bundleChecksum)
          .Text(".");
      return true;
    case 6:
      line.Text("read back in ")
          .Number(book_.readBack.us / 1000)
          .Text(" ms, reading ")
          .Number(book_.readBack.readUs / 1000)
          .Text(" ms in ")
          .Count(book_.readBack.reads, " read of ", " reads of ")
          .Number(book_.readBack.readBytes / 1024)
          .Text(" KB.");
      return true;
    case 7: {
      std::array<char, layout::kMostCharactersSaid> said{};
      line.Text(layout::SayCharacters(found_, said));
      return true;
    }
    default:
      return false;
  }
}

void ImportCheck::SayBook() noexcept {
  reader::LogLine line;
  if (BookLine(count_, line)) {
    (void)stream_.SendText(line.View());
    ++count_;
    yield_ = true;
    return;
  }
  EndBook();
}

// ---- Ends ----

void ImportCheck::EndBook() noexcept {
  totals_.documents += book_.documents;
  totals_.pictures += book_.pictures;
  totals_.contents += book_.contents;
  for (std::size_t state = 0; state < totals_.states.size(); ++state) {
    totals_.states[state] += book_.states[state];
  }
  totals_.blocks += book_.blocks;
  totals_.characters += book_.characters;
  totals_.leftOut += book_.leftOut;
  totals_.dropped += book_.dropped;
  totals_.segmentBytes += book_.segmentBytes;
  totals_.steps += book_.steps;
  totals_.picturesWritten += book_.picturesWritten;
  totals_.picturesUnknown += book_.picturesUnknown;
  totals_.picturesAlone += book_.picturesAlone;
  totals_.picturesSized += book_.picturesSized;
  totals_.bundleBytes += book_.bundleBytes;
  AddCost(totals_.open, book_.open);
  AddCost(totals_.make, book_.make);
  AddCost(totals_.import, book_.import);
  AddCost(totals_.readBack, book_.readBack);
  totals_.longestChapterUs = std::max(totals_.longestChapterUs, book_.longestChapterUs);
  totals_.longestStepUs = std::max(totals_.longestStepUs, book_.longestStepUs);
  totals_.parserBytes = std::max(totals_.parserBytes, book_.parserBytes);
  totals_.rulesBytes = std::max(totals_.rulesBytes, book_.rulesBytes);
  totals_.rulesLeftOut += book_.rulesLeftOut;
  totals_.namesBytes = std::max(totals_.namesBytes, book_.namesBytes);
  totals_.packageBytes = std::max(totals_.packageBytes, book_.packageBytes);
  CloseBook();
  BN_TRACE_TOP_SPAN_SINCE(reader::kSpanImportCheckBook, bookBeganTrace_, 1);
  MoveTo(Step::kNextBook);
}

void ImportCheck::CloseBook() noexcept { importer_.Close(); }

void ImportCheck::CloseListings() noexcept {
  for (core::DirectoryHandle& listing : listings_) {
    if (listing != core::kNoDirectory) {
      meter_.CloseDirectory(listing);
      listing = core::kNoDirectory;
    }
  }
}

void ImportCheck::FailBook(std::string_view why, std::string_view status) noexcept {
  reader::LogLine line;
  line.Text("book ").Number(books_).Text(": FAILED. ");
  if (step_ == Step::kNextChapter || step_ == Step::kImport || step_ == Step::kCommit) {
    line.Text("Chapter ").Number(chapter_).Text(": ");
  }
  line.Text(why).Text(": ").Text(status).Text(".");
  (void)stream_.SendText(line.View());
  ++failedBooks_;
  CloseBook();
  // Whatever the check has written of its bundle is not a bundle that
  // can be read, so the check removes it.
  if (bundleMade_) {
    (void)meter_.Remove(BundlePath());
    bundleMade_ = false;
  }
  BN_TRACE_TOP_SPAN_SINCE(reader::kSpanImportCheckBook, bookBeganTrace_, 0);
  yield_ = true;
  MoveTo(Step::kNextBook);
}

void ImportCheck::FailImporting() noexcept {
  FailBook(reader::BookImporter::FailureName(importer_.Failed()), importer_.FailedStatus());
}

void ImportCheck::Fail(std::string_view why, std::string_view status) noexcept {
  reader::LogLine line;
  line.Text("import check: FAILED. ").Text(why).Text(": ").Text(status).Text(".");
  (void)stream_.SendText(line.View());
  ++failedBooks_;
  Finish();
}

void ImportCheck::Finish() noexcept {
  CloseListings();
  CloseBook();
  // With no book at all, the check failed the run before it got here.
  const bool passed = failedBooks_ == 0;
  const std::uint64_t imported = std::uint64_t{totals_.states[kWhole]} + totals_.states[kCutShort];
  reader::LogLine line;
  if (books_ != 0) {
    line.Text("import check: ")
        .Count(books_, " book, ", " books, ")
        .Count(totals_.documents, " document: ", " documents: ");
    AddStates(line, totals_.states);
    line.Text("; ")
        .Count(totals_.blocks, " block, ", " blocks, ")
        .Count(totals_.characters, " character.", " characters.");
    (void)stream_.SendText(line.View());
    line.Clear();
    line.Text("import check: opened in ")
        .Number(totals_.open.us / 1000)
        .Text(" ms, made in ")
        .Number(totals_.make.us / 1000)
        .Text(" ms, imported in ")
        .Number(totals_.import.us / 1000)
        .Text(" ms, ")
        .Number(Each(totals_.import.us, imported))
        .Text(" us a chapter imported, the slowest chapter ")
        .Number(totals_.longestChapterUs / 1000)
        .Text(" ms; read back in ")
        .Number(totals_.readBack.us / 1000)
        .Text(" ms.");
    (void)stream_.SendText(line.View());
    line.Clear();
    line.Text("import check: the card's share of importing: ");
    AddCard(line, totals_.import);
    line.Text(".");
    (void)stream_.SendText(line.View());
    line.Clear();
    line.Text("import check: memory: the parser ")
        .Number(totals_.parserBytes)
        .Text(" bytes at the most, the table of rules ")
        .Number(totals_.rulesBytes)
        .Text(" (")
        .Count(totals_.rulesLeftOut, " rule", " rules")
        .Text(" left out), the package reader ")
        .Number(totals_.packageBytes)
        .Text("; bundles of ")
        .Number(totals_.bundleBytes / 1024)
        .Text(" KB.");
    (void)stream_.SendText(line.View());
  }
  if (passed) {
    (void)stream_.SendText("import check: passed.");
  } else if (books_ != 0) {
    line.Clear();
    line.Text("import check: FAILED: ")
        .Number(failedBooks_)
        .Text(" of ")
        .Count(books_, " book", " books")
        .Text(failedBooks_ == 1 ? " failed: the check could not import it" : " failed: the check could not import each")
        .Text(", or could not read its bundle back as written.");
    (void)stream_.SendText(line.View());
  }
  line.Clear();
  line.Text("import check: the longest step: ").Number(longestStepUs_).Text(" us, ").Text(LongestStepName()).Text(".");
  (void)stream_.SendText(line.View());

  importCheck.Set(passed ? 1 : 0);
  importChapterUs.Set(reader::Clamped(Each(totals_.import.us, imported)));
  importLongestStepUs.Set(reader::Clamped(totals_.longestStepUs));
  BN_TRACE_TOP_SPAN_SINCE(reader::kSpanImportCheck, beganTrace_, passed ? 1 : 0);
  state_ = passed ? State::kPassed : State::kFailed;
  step_ = Step::kNone;
}

const ImportCheck* CheckImport(reader::App& app, std::string_view folder) noexcept {
  const reader::Services& device = app.Device();
  auto* check = new (std::nothrow) ImportCheck(device.storage, device.clock, app.Stream(), folder,
                                               epub::BudgetForPsram(device.heapPsramBytes), &device.fonts);
  // The check does not run without the memory it allocates beside itself.
  if (check != nullptr && !check->HasMemory()) {
    delete check;
    return nullptr;
  }
  return Added(app, check);
}

}  // namespace bn::checks

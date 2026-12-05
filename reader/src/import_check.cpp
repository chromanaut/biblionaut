#include "reader/import_check.h"

#include <algorithm>
#include <memory>
#include <new>
#include <span>
#include <utility>

#include "core/checksum.h"
#include "core/metrics.h"
#include "core/trace.h"
#include "log_line.h"
#include "reader/trace_ids.h"

namespace bn::reader {

namespace {

using core::StorageStatus;
using epub::BookBundleStatus;
using epub::BundleChapter;
using epub::BundleStatus;
using epub::ChapterState;
using epub::ImportStatus;
using epub::PackageStatus;
using epub::ZipStatus;

// 1 if the last import check passed, 0 if it failed.
core::Gauge importCheck{"import_check"};
// What a chapter that was imported took in the last check, over every
// book, in microseconds; and the longest step of the importer.
core::Gauge importChapterUs{"import_chapter_us"};
core::Gauge importLongestStepUs{"import_longest_step_us"};

constexpr std::string_view kBooksDirectory = "/books";
constexpr std::string_view kTopDirectory = "/";
constexpr std::string_view kBookEnding = ".epub";
constexpr std::string_view kBundleEnding = ".bundle";

// The lines said of a book once its bundle is made, and once it is read
// back.
constexpr std::size_t kLinesOfMaking = 4;

constexpr std::size_t kWhole = std::to_underlying(ChapterState::kWhole);
constexpr std::size_t kCutShort = std::to_underlying(ChapterState::kCutShort);
constexpr std::size_t kNotDocument = std::to_underlying(ChapterState::kNotDocument);
constexpr std::size_t kRefused = std::to_underlying(ChapterState::kRefused);

constexpr std::array<epub::BundleTable, epub::kBundleTables> kTables = {
    epub::BundleTable::kStrings, epub::BundleTable::kSpine, epub::BundleTable::kPictures, epub::BundleTable::kContents};

bool IsBookName(std::string_view name) noexcept {
  if (name.size() <= kBookEnding.size() || name.front() == '.') {
    return false;
  }
  const std::size_t start = name.size() - kBookEnding.size();
  for (std::size_t i = 0; i < kBookEnding.size(); ++i) {
    char ch = name[start + i];
    if (ch >= 'A' && ch <= 'Z') {
      ch = static_cast<char>(ch - 'A' + 'a');
    }
    if (ch != kBookEnding[i]) {
      return false;
    }
  }
  return true;
}

std::uint64_t Each(std::uint64_t total, std::uint64_t count) noexcept { return count == 0 ? 0 : total / count; }

// Adds to `cost` a piece of work that took `us`, with the card's counts
// before it and after.
void AddWork(ImportCheck::Cost& cost, std::uint64_t us, const StorageMeter::Counts& before,
             const StorageMeter::Counts& after) noexcept {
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
void AddCard(LogLine& line, const ImportCheck::Cost& cost) noexcept {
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

// What became of a chapter, as `bn-bundle figures` says it: "whole", "cut
// short (not XML)", "refused (no file)", "no document".
void AddState(LogLine& line, const BundleChapter& record) noexcept {
  line.Text(epub::ChapterStateName(record.state));
  if (record.state == ChapterState::kCutShort || record.state == ChapterState::kRefused) {
    line.Text(" (").Text(epub::ImportReasonName(static_cast<epub::ImportReason>(record.reason))).Text(")");
  }
}

// How many chapters became what, as `bn-bundle figures` says it: "15 whole,
// 0 cut short, 0 refused, 0 no document".
void AddStates(LogLine& line, std::span<const std::uint32_t, 5> states) noexcept {
  const char* between = "";
  for (const std::size_t state : {kWhole, kCutShort, kRefused, kNotDocument}) {
    line.Text(between).Number(states[state]).Text(" ").Text(epub::ChapterStateName(static_cast<ChapterState>(state)));
    between = ", ";
  }
}

}  // namespace

std::span<std::uint8_t> ImportCheck::TakeBytes(std::unique_ptr<std::uint64_t[]>& words, std::size_t bytes) noexcept {
  const std::size_t count = (bytes + sizeof(std::uint64_t) - 1) / sizeof(std::uint64_t);
  words.reset(new (std::nothrow) std::uint64_t[count]());
  if (!words) {
    return {};
  }
  return {reinterpret_cast<std::uint8_t*>(words.get()), bytes};
}

ImportCheck::ImportCheck(core::Storage& storage, core::Clock& clock, core::TraceStream& stream, std::string_view folder,
                         const epub::MemoryBudget& budget) noexcept
    : meter_(storage, clock),
      clock_(clock),
      stream_(stream),
      budget_(budget),
      window_(Take<core::Inflater::kWindowBytes>()),
      xmlMemory_(TakeBytes(xmlWords_, budget.xmlBytes)),
      packageMemory_(TakeBytes(packageWords_, budget.packageBytes)),
      rulesMemory_(TakeBytes(rulesWords_, budget.rulesBytes)),
      work_(Take<epub::ChapterImporter::kWorkBytes>()),
      directoryFile_(directoryBuffer_),
      entriesFile_(entriesBuffer_),
      entryReader_(BytesOf(window_)),
      files_(archive_, entriesFile_, entryReader_),
      xml_(xmlMemory_),
      package_(packageMemory_),
      chapters_(package_),
      pictures_(package_, bundle_, files_),
      sizer_(new (std::nothrow) draw::PictureSizes()),
      bundler_(page_, records_),
      bundleFile_(bundleBuffer_),
      bundle_(page_),
      rules_(rulesMemory_),
      sheets_(files_, xml_, css_, rules_, names_, style_),
      importer_(rules_, BytesOf(work_)),
      document_(files_) {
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
  beganTrace_ = BN_TRACE_NOW();
  MoveTo(Step::kMakeFolder);
}

const char* ImportCheck::LongestStepName() const noexcept {
  switch (longestStep_) {
    case Step::kNone:
      return "none";
    case Step::kMakeFolder:
      return "making the folder";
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
      return "making a bundle's file";
    case Step::kMakeBundle:
      return "making a bundle";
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
    case Step::kSayMade:
    case Step::kSayChapter:
    case Step::kSayBook:
      return "saying what was found";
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
    const StorageMeter::Counts before = meter_.Now();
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
  LogLine line;
  line.Text("import check: every EPUB under ")
      .Text(kBooksDirectory)
      .Text(" made a bundle in ")
      .Text(Folder())
      .Text(", every chapter imported; the parser has ")
      .Number(budget_.xmlBytes)
      .Text(" bytes, the table of rules ")
      .Number(budget_.rulesBytes)
      .Text(", the package reader ")
      .Number(budget_.packageBytes)
      .Text(".");
  (void)stream_.SendText(line.View());
  core::FileInfo info;
  StorageStatus status = meter_.Stat(Folder(), info);
  if (status == StorageStatus::kNotFound) {
    status = meter_.MakeDirectory(Folder());
  } else if (status == StorageStatus::kOk && !info.isDirectory) {
    Fail("there is a file where the bundles' folder should be", core::StorageStatusName(StorageStatus::kExists));
    return;
  }
  if (status != StorageStatus::kOk) {
    Fail("the bundles' folder cannot be made", core::StorageStatusName(status));
    return;
  }
  MoveTo(Step::kOpenDirectory);
}

void ImportCheck::OpenDirectory() noexcept {
  const std::string_view directory = inTopDirectory_ ? kTopDirectory : kBooksDirectory;
  const StorageStatus status = meter_.OpenDirectory(directory, listings_[0]);
  if (status == StorageStatus::kNotFound && !inTopDirectory_) {
    (void)stream_.SendText("import check: there is no /books. Looking in the top directory.");
    listings_[0] = core::kNoDirectory;
    inTopDirectory_ = true;
    return;
  }
  if (status != StorageStatus::kOk) {
    listings_[0] = core::kNoDirectory;
    Fail("a directory cannot be listed", core::StorageStatusName(status));
    return;
  }
  // The path of whatever is found there starts with the directory's.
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
  // Its path is in place already, with the '/' after it.
  const std::string_view folder(path_.data(), prefixLengths_[1] - 1);
  const StorageStatus status = meter_.OpenDirectory(folder, listings_[1]);
  if (status != StorageStatus::kOk) {
    listings_[1] = core::kNoDirectory;
    Fail("a folder cannot be listed", core::StorageStatusName(status));
    return;
  }
  depth_ = 1;
  MoveTo(Step::kNextBook);
}

void ImportCheck::NextBook() noexcept {
  // The name goes where the path wants it. Storage leaves out whatever
  // would not fit there, which is whatever would make too long a path.
  const std::size_t prefixLength = prefixLengths_[depth_];
  const std::span<char> name = std::span(path_).subspan(prefixLength);
  std::size_t length = 0;
  core::FileInfo info;
  const StorageStatus status = meter_.NextInDirectory(listings_[depth_], name, length, info);
  if (status != StorageStatus::kOk) {
    Fail("the listing stopped", core::StorageStatusName(status));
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
    // A folder is looked in, unless its name begins with a dot; it is
    // itself inside a folder; or its name leaves no room in a path for the
    // shortest name a book could have.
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
  if (!IsBookName(found)) {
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
  LogLine line;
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
    LogLine passedOver;
    passedOver.Text("import check: ")
        .Count(foldersPassedOver_, " folder", " folders")
        .Text(" inside a folder not looked in: only one level down is.");
    (void)stream_.SendText(passedOver.View());
  }
  if (books_ == 0) {
    Fail("no book found", "put a file ending in .epub in /books");
    return;
  }
  Finish();
}

// ---- A book: its package, and its bundle made ----

void ImportCheck::OpenBook() noexcept {
  StorageStatus status = directoryFile_.Open(meter_, Path(), core::OpenMode::kRead);
  if (status == StorageStatus::kOk) {
    status = entriesFile_.Open(meter_, Path(), core::OpenMode::kRead);
  }
  if (status != StorageStatus::kOk) {
    FailBook("it cannot be opened", core::StorageStatusName(status));
    return;
  }
  if (const ZipStatus zip = archive_.Open(directoryFile_); zip != ZipStatus::kOk) {
    FailBook("it is not a ZIP file that can be read", epub::ZipStatusName(zip));
    return;
  }
  if (const PackageStatus began = package_.Begin(archive_, entriesFile_, entryReader_, xml_);
      began != PackageStatus::kOk) {
    FailBook("its package cannot be read", epub::PackageStatusName(began));
    return;
  }
  MoveTo(Step::kReadPackage);
}

void ImportCheck::ReadPackage() noexcept {
  if (package_.Step()) {
    return;
  }
  if (package_.Status() != PackageStatus::kOk) {
    FailBook("its package cannot be read", epub::PackageStatusName(package_.Status()));
    return;
  }
  book_.packageBytes = static_cast<std::uint32_t>(package_.MemoryUsed());
  MoveTo(Step::kBeginBundle);
}

bool ImportCheck::NameBundle() noexcept {
  // Where the book is under the directory books were looked for in, less
  // its ending.
  const std::string_view book = Path().substr(prefixLengths_[0]);
  const std::string_view stem = book.substr(0, book.size() - kBookEnding.size());
  if (folderLength_ + 1 + stem.size() + kBundleEnding.size() > bundlePath_.size()) {
    return false;
  }
  std::size_t length = 0;
  for (const char ch : Folder()) {
    bundlePath_[length++] = ch;
  }
  bundlePath_[length++] = '/';
  for (const char ch : stem) {
    bundlePath_[length++] = ch == '/' ? '-' : ch;
  }
  for (const char ch : kBundleEnding) {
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
  if (const StorageStatus status = bundleFile_.Open(meter_, BundlePath(), core::OpenMode::kCreate);
      status != StorageStatus::kOk) {
    FailBook("its bundle's file cannot be made", core::StorageStatusName(status));
    return;
  }
  bundleMade_ = true;
  epub::BundleBook about;
  about.textRules = epub::kImportTextRules;
  about.importer = epub::kImportVersion;
  about.epubModified = bookModified_;
  std::copy(kMadeBy.begin(), kMadeBy.end(), about.madeBy.begin());
  if (const BookBundleStatus began =
          bundler_.Begin(package_, archive_, entriesFile_, entryReader_, xml_, bundleFile_, about);
      began != BookBundleStatus::kOk) {
    FailBook("its bundle cannot be made", epub::BookBundleStatusName(began));
    return;
  }
  MoveTo(Step::kMakeBundle);
}

void ImportCheck::MakeBundle() noexcept {
  if (bundler_.Step()) {
    return;
  }
  if (bundler_.Status() != BookBundleStatus::kOk) {
    FailBook("its bundle cannot be made", epub::BookBundleStatusName(bundler_.Status()));
    return;
  }
  const epub::BundleBook& made = bundler_.Book();
  book_.documents = made.documents;
  book_.pictures = made.pictures;
  book_.contents = made.contents;
  book_.amiss = made.amiss;
  book_.packageChecksum = made.packageChecksum;
  book_.directoryChecksum = made.epubDirectoryChecksum;
  picturesPresent_ = bundler_.PicturesPresent();
  passes_ = bundler_.Passes();
  // Making and adding to are two openings of the file, as they are for
  // `bn-bundle make` and `bn-bundle import`.
  bundleFile_.Close();
  MoveTo(Step::kSayMade);
}

void ImportCheck::SayMade() noexcept {
  LogLine line;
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
          .Text(" KB; the package took ")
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

// ---- Its chapters imported ----

void ImportCheck::OpenBundle() noexcept {
  if (count_ == 0) {
    if (const StorageStatus status = bundleFile_.Open(meter_, BundlePath(), core::OpenMode::kUpdate);
        status != StorageStatus::kOk) {
      FailBook("its bundle cannot be opened to be added to", core::StorageStatusName(status));
      return;
    }
    if (const BundleStatus status = bundle_.BeginOpen(bundleFile_); status != BundleStatus::kOk) {
      FailBook("its bundle cannot be opened to be added to", epub::BundleStatusName(status));
      return;
    }
    count_ = 1;
    return;
  }
  if (bundle_.Step()) {
    return;
  }
  if (bundle_.Status() != BundleStatus::kOk) {
    FailBook("its bundle cannot be opened to be added to", epub::BundleStatusName(bundle_.Status()));
    return;
  }
  sheets_.BeginBook();
  chapter_ = 0;
  MoveTo(Step::kNextChapter);
}

void ImportCheck::NextChapter() noexcept {
  if (chapter_ >= book_.documents) {
    book_.rulesBytes = static_cast<std::uint32_t>(rules_.Bytes());
    book_.rulesLeftOut = rules_.LeftOutForRoom() + rules_.LeftOutForNodes();
    book_.namesBytes = static_cast<std::uint32_t>(sheets_.NamesBytes());
    bundle_.Close();
    bundleFile_.Close();
    MoveTo(Step::kReopen);
    return;
  }
  chapterCost_ = {};
  chapterSteps_ = 0;
  chapterDropped_ = 0;
  chapterPictures_ = 0;
  chapterPicturesUnknown_ = 0;
  chapterPicturesAlone_ = 0;
  chapterPicturesSized_ = 0;
  epub::BundleFile spine;
  if (const BundleStatus status = bundle_.ReadSpine(chapter_, spine); status != BundleStatus::kOk) {
    FailBook("a document's record cannot be read", epub::BundleStatusName(status));
    return;
  }
  if (epub::ChapterWithoutDocument(spine, record_)) {
    BeginCommit();
    return;
  }
  document_.Set(spine.entry);
  if (const ImportStatus began = importer_.Begin(document_, sheets_, xml_, bundleFile_, bundle_.DataEnd(),
                                                 package_.Language(), &pictures_, sizer_.get(), &chapters_);
      began != ImportStatus::kOk) {
    FailBook("a chapter could not be imported", epub::ImportStatusName(began));
    return;
  }
  MoveTo(Step::kImport);
}

void ImportCheck::Import() noexcept {
  if (importer_.Step()) {
    ++chapterSteps_;
    return;
  }
  if (importer_.Status() != ImportStatus::kOk) {
    FailBook("a chapter could not be imported", epub::ImportStatusName(importer_.Status()));
    return;
  }
  record_ = importer_.Chapter();
  if (record_.state == ChapterState::kWhole || record_.state == ChapterState::kCutShort) {
    chapterDropped_ = importer_.Dropped();
    chapterPictures_ = importer_.PicturesWritten();
    chapterPicturesUnknown_ = importer_.PicturesUnknown();
    chapterPicturesAlone_ = importer_.PicturesAlone();
    chapterPicturesSized_ = importer_.PicturesSized();
  }
  book_.parserBytes = std::max(book_.parserBytes, static_cast<std::uint32_t>(xml_.Memory().HighWaterSinceReset()));
  BeginCommit();
}

void ImportCheck::BeginCommit() noexcept {
  if (const BundleStatus status = bundle_.BeginCommit(chapter_, record_); status != BundleStatus::kOk) {
    FailBook("a chapter could not be committed", epub::BundleStatusName(status));
    return;
  }
  MoveTo(Step::kCommit);
}

void ImportCheck::Commit() noexcept {
  if (bundle_.Step()) {
    return;
  }
  if (bundle_.Status() != BundleStatus::kOk) {
    FailBook("a chapter could not be committed", epub::BundleStatusName(bundle_.Status()));
    return;
  }
  ++book_.states[std::to_underlying(record_.state)];
  book_.blocks += record_.blocks;
  book_.characters += record_.characters;
  book_.leftOut += record_.leftOut;
  book_.segmentBytes += record_.segmentBytes;
  book_.dropped += chapterDropped_;
  book_.steps += chapterSteps_;
  book_.picturesWritten += chapterPictures_;
  book_.picturesUnknown += chapterPicturesUnknown_;
  book_.picturesAlone += chapterPicturesAlone_;
  book_.picturesSized += chapterPicturesSized_;
  std::array<std::uint8_t, epub::kBundleChapterBytes> stored{};
  epub::StoreBundleChapter(record_, stored);
  committedChecksum_ = core::Crc32(stored, committedChecksum_);
  MoveTo(Step::kSayChapter);
}

void ImportCheck::SayChapter() noexcept {
  if (chapterCost_.us > book_.longestChapterUs) {
    book_.longestChapterUs = chapterCost_.us;
    book_.longestChapter = chapter_;
  }
  LogLine line;
  line.Text("book ").Number(books_).Text(": chapter ").Number(chapter_).Text(": ");
  AddState(line, record_);
  if (record_.state == ChapterState::kWhole || record_.state == ChapterState::kCutShort) {
    line.Text(", ")
        .Count(record_.blocks, " block, ", " blocks, ")
        .Count(record_.characters, " character, ", " characters, ")
        .Number(record_.segmentBytes)
        .Text(" bytes, ")
        .Number(record_.leftOut)
        .Text(" left out, directory ")
        .Hex8(record_.directoryChecksum);
  }
  line.Text("; ")
      .Number(chapterDropped_)
      .Text(" dropped, ")
      .Count(chapterSteps_, " step, ", " steps, ")
      .Number(chapterCost_.us / 1000)
      .Text(" ms, the card ")
      .Number((chapterCost_.readUs + chapterCost_.writeUs + chapterCost_.syncUs) / 1000)
      .Text(" ms of it.");
  (void)stream_.SendText(line.View());
  yield_ = true;
  ++chapter_;
  MoveTo(Step::kNextChapter);
}

// ---- Its bundle read back ----

void ImportCheck::Reopen() noexcept {
  if (count_ == 0) {
    if (const StorageStatus status = bundleFile_.Open(meter_, BundlePath(), core::OpenMode::kRead);
        status != StorageStatus::kOk) {
      FailBook("its bundle cannot be opened again", core::StorageStatusName(status));
      return;
    }
    if (const BundleStatus status = bundle_.BeginOpen(bundleFile_); status != BundleStatus::kOk) {
      FailBook("its bundle cannot be opened again", epub::BundleStatusName(status));
      return;
    }
    count_ = 1;
    return;
  }
  if (bundle_.Step()) {
    return;
  }
  if (bundle_.Status() != BundleStatus::kOk) {
    FailBook("its bundle cannot be opened again", epub::BundleStatusName(bundle_.Status()));
    return;
  }
  book_.bundleBytes = bundleFile_.Size();
  table_ = 0;
  MoveTo(Step::kCheckTables);
}

void ImportCheck::CheckTables() noexcept {
  if (count_ == 0) {
    if (const BundleStatus status = bundle_.BeginCheck(kTables[table_]); status != BundleStatus::kOk) {
      FailBook("a table of its bundle cannot be read back", epub::BundleStatusName(status));
      return;
    }
    count_ = 1;
    return;
  }
  if (bundle_.Step()) {
    return;
  }
  if (bundle_.Status() != BundleStatus::kOk) {
    FailBook("a table of its bundle is not what was written", epub::BundleStatusName(bundle_.Status()));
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
    if (const BundleStatus status = bundle_.ReadChapter(chapter_, record); status != BundleStatus::kOk) {
      FailBook("a chapter's record cannot be read back", epub::BundleStatusName(status));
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
    FailBook("its chapters' records are not what was committed", epub::BundleStatusName(BundleStatus::kDamaged));
    return;
  }
  readBackAt_ = static_cast<std::uint32_t>(epub::kBundlePageBytes);
  book_.bundleChecksum = 0;
  MoveTo(Step::kReadBack);
}

void ImportCheck::ReadBack() noexcept {
  const std::uint32_t size = bundleFile_.Size();
  if (readBackAt_ < size) {
    const std::size_t wanted = std::min<std::size_t>(kReadBackBytes, size - readBackAt_);
    const std::span<std::uint8_t> piece = std::span(records_).first(wanted);
    if (!bundleFile_.ReadAt(readBackAt_, piece)) {
      FailBook("its bundle cannot be read back", core::StorageStatusName(bundleFile_.LastStatus()));
      return;
    }
    book_.bundleChecksum = core::Crc32(piece, book_.bundleChecksum);
    readBackAt_ += static_cast<std::uint32_t>(wanted);
    return;
  }
  bundle_.Close();
  bundleFile_.Close();
  MoveTo(Step::kSayBook);
}

bool ImportCheck::BookLine(std::size_t index, LogLine& line) const noexcept {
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
          .Text(" with a dropped capital; the importer took ")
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
      line.Text("the longest chapter, ")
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
    default:
      return false;
  }
}

void ImportCheck::SayBook() noexcept {
  LogLine line;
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
  BN_TRACE_TOP_SPAN_SINCE(kSpanImportCheckBook, bookBeganTrace_, 1);
  MoveTo(Step::kNextBook);
}

void ImportCheck::CloseBook() noexcept {
  bundle_.Close();
  bundleFile_.Close();
  archive_.Close();
  directoryFile_.Close();
  entriesFile_.Close();
}

void ImportCheck::CloseListings() noexcept {
  for (core::DirectoryHandle& listing : listings_) {
    if (listing != core::kNoDirectory) {
      meter_.CloseDirectory(listing);
      listing = core::kNoDirectory;
    }
  }
}

void ImportCheck::FailBook(std::string_view why, std::string_view status) noexcept {
  LogLine line;
  line.Text("book ").Number(books_).Text(": FAILED. ");
  if (step_ == Step::kNextChapter || step_ == Step::kImport || step_ == Step::kCommit) {
    line.Text("Chapter ").Number(chapter_).Text(": ");
  }
  line.Text(why).Text(": ").Text(status).Text(".");
  (void)stream_.SendText(line.View());
  ++failedBooks_;
  CloseBook();
  // What there is of its bundle is not one to be read: it goes.
  if (bundleMade_) {
    (void)meter_.Remove(BundlePath());
    bundleMade_ = false;
  }
  BN_TRACE_TOP_SPAN_SINCE(kSpanImportCheckBook, bookBeganTrace_, 0);
  yield_ = true;
  MoveTo(Step::kNextBook);
}

void ImportCheck::Fail(std::string_view why, std::string_view status) noexcept {
  LogLine line;
  line.Text("import check: FAILED. ").Text(why).Text(": ").Text(status).Text(".");
  (void)stream_.SendText(line.View());
  ++failedBooks_;
  Finish();
}

void ImportCheck::Finish() noexcept {
  CloseListings();
  CloseBook();
  // With no book at all the run was failed before it came here.
  const bool passed = failedBooks_ == 0;
  const std::uint64_t imported = std::uint64_t{totals_.states[kWhole]} + totals_.states[kCutShort];
  LogLine line;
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
        .Text(" us a chapter imported, the longest ")
        .Number(totals_.longestChapterUs / 1000)
        .Text(" ms; read back in ")
        .Number(totals_.readBack.us / 1000)
        .Text(" ms.");
    (void)stream_.SendText(line.View());
    line.Clear();
    line.Text("import check: importing, the card: ");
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
        .Text(" could not be imported, or its bundle read back as it was written.");
    (void)stream_.SendText(line.View());
  }
  line.Clear();
  line.Text("import check: the longest step: ").Number(longestStepUs_).Text(" us, ").Text(LongestStepName()).Text(".");
  (void)stream_.SendText(line.View());

  importCheck.Set(passed ? 1 : 0);
  importChapterUs.Set(Clamped(Each(totals_.import.us, imported)));
  importLongestStepUs.Set(Clamped(totals_.longestStepUs));
  BN_TRACE_TOP_SPAN_SINCE(kSpanImportCheck, beganTrace_, passed ? 1 : 0);
  state_ = passed ? State::kPassed : State::kFailed;
  step_ = Step::kNone;
}

}  // namespace bn::reader

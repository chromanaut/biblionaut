#include "books/book_shelf.h"

#include <algorithm>
#include <expected>
#include <iterator>
#include <optional>

#include "books/card_paths.h"
#include "books/listed_book.h"
#include "books/stats_store.h"
#include "books/trace_ids.h"
#include "core/log_line.h"
#include "core/text.h"
#include "core/trace.h"  // IWYU pragma: keep (default BN_TRACE_LEVEL)
#include "core/work_slice.h"
#include "epub/chapter_import.h"
#include "epub/zip.h"

namespace bn::reader {

namespace {

// The most bytes in the name of a book that the shelf lists.
constexpr std::size_t kLongestName = 255;

// The values by which a listing orders the books.
struct Key {
  std::uint32_t read;  // The book's number in the listing's ReadingOrder, or 0.
  std::string_view name;
};
Key KeyOf(const ListedBook& book) noexcept { return {.read = book.read, .name = book.name}; }

// Returns whether name `a` comes before name `b`. Ignores the case of ASCII
// letters, except between names that differ only in case, so that every two
// names have an order. Compares unsigned bytes, so that characters beyond ASCII
// come last on every device.
bool NameComesBefore(std::string_view a, std::string_view b) noexcept {
  if (core::SameButForCase(a, b)) {
    return a < b;
  }
  const auto small = [](char ch) noexcept { return static_cast<unsigned char>(core::AsciiLower(ch)); };
  return std::ranges::lexicographical_compare(a, b, {}, small, small);
}

// Returns whether book `a` comes before book `b` in a listing: by number,
// highest first, and then by name.
bool ComesBefore(const Key& a, const Key& b) noexcept {
  return a.read == b.read ? NameComesBefore(a.name, b.name) : a.read > b.read;
}

// Inserts a book into `kept`, in the listing's order.
void Keep(std::vector<ListedBook>& kept, const Key& book, const EpubStamp& epub) {
  const auto after = std::ranges::upper_bound(kept, book, ComesBefore, KeyOf);
  kept.insert(after, ListedBook{.name = std::string(book.name), .epub = epub, .read = book.read});
}

// Adds a book to `kept`, the first `most` books found so far, unless it comes
// after all of them. Removes the last book if there are too many. Copies the
// name only if it keeps the book.
void KeepFirst(std::vector<ListedBook>& kept, const Key& book, const EpubStamp& epub, std::size_t most) {
  if (kept.size() == most && (most == 0 || ComesBefore(KeyOf(kept.back()), book))) {
    return;
  }
  if (kept.size() == most) {
    kept.pop_back();
  }
  Keep(kept, book, epub);
}

// Adds a book to `kept`, the last `most` books found so far, unless it comes
// before all of them. Removes the first book if there are too many.
void KeepLast(std::vector<ListedBook>& kept, const Key& book, const EpubStamp& epub, std::size_t most) {
  if (kept.size() == most && (most == 0 || ComesBefore(book, KeyOf(kept.front())))) {
    return;
  }
  if (kept.size() == most) {
    kept.erase(kept.begin());
  }
  Keep(kept, book, epub);
}

// Empties `books` and frees its memory.
void Free(std::vector<ListedBook>& books) noexcept { std::vector<ListedBook>().swap(books); }

// Returns whether the caller has to make a bundle with this status again.
bool IsUnusable(epub::BundleStatus status) noexcept {
  return status == epub::BundleStatus::kNotBundle || status == epub::BundleStatus::kOtherVersion ||
         status == epub::BundleStatus::kDamaged;
}

// The order in which the shelf checks a bundle's tables.
constexpr std::array<epub::BundleTable, epub::kBundleTables> kTables = {
    epub::BundleTable::kStrings, epub::BundleTable::kSpine, epub::BundleTable::kPictures, epub::BundleTable::kContents,
    epub::BundleTable::kPaths};

}  // namespace

struct BookShelf::EpubCheck {
  alignas(4) std::array<std::uint8_t, 4096> block{};
  alignas(4) std::array<std::uint8_t, 4096> page{};
  core::BlockFile file{block};
  epub::ZipArchive archive;
  epub::ZipDirectorySum sum;
};

std::size_t BookShelf::CheckBytes() noexcept { return sizeof(EpubCheck) + alignof(EpubCheck) - 1; }

BookShelf::BookShelf(core::Storage& storage, core::Clock& clock, core::TraceStream& stream,
                     ReaderWorkspace* workspace) noexcept
    : storage_(storage), clock_(clock), stream_(stream), workspace_(workspace) {
  from_.reserve(kLongestName);
  name_.reserve(kLongestName);
}

BookShelf::~BookShelf() { CancelList(); }

void BookShelf::CancelList() noexcept {
  if (directory_ != core::kNoDirectory) {
    storage_.CloseDirectory(directory_);
    directory_ = core::kNoDirectory;
  }
  Free(before_);
  Free(after_);
}

void BookShelf::ForgetListed() noexcept { Free(listed_); }

void BookShelf::BeginList(const Window& window, const ReadingOrder* order) noexcept {
  // Copy the name first, because it may point into the previous listing, which
  // this function discards.
  from_ = window.name;
  CancelList();
  Free(listed_);
  listedFirst_ = 0;
  books_ = 0;
  firstRead_ = 0;
  order_ = order;
  window_ = window;
  window_.name = from_;
  window_.before = std::min(window.before, kMostListed);
  window_.after = std::min(window.after, kMostListed - window_.before);
  found_ = 0;
  foundBefore_ = 0;
}

std::optional<core::StorageStatus> BookShelf::ListTurn(const core::Deadline& deadline) noexcept {
  constexpr std::size_t kEntries = 16;
  BN_TRACE_PROFILE_SCOPE(kSpanShelfList);
  return core::RunSlice<kEntries>(deadline, std::optional<core::StorageStatus>{}, [this] { return ListStep(); });
}

std::optional<core::StorageStatus> BookShelf::ListStep() noexcept {
  if (directory_ == core::kNoDirectory) {
    const std::expected<core::DirectoryHandle, core::StorageStatus> opened = storage_.OpenDirectory(kFolder);
    if (!opened) {
      CancelList();
      return opened.error();
    }
    directory_ = *opened;
  }
  std::array<char, kLongestName + 1> name{};
  std::size_t length = 0;
  core::FileInfo info;
  const core::StorageStatus status = storage_.NextInDirectory(directory_, name, length, info);
  if (status != core::StorageStatus::kOk) {
    CancelList();
    return status;
  }
  if (length == 0) {
    storage_.CloseDirectory(directory_);
    directory_ = core::kNoDirectory;
    listedFirst_ = foundBefore_ - before_.size();
    listed_.swap(before_);
    listed_.insert(listed_.end(), std::make_move_iterator(after_.begin()), std::make_move_iterator(after_.end()));
    Free(before_);
    Free(after_);
    books_ = found_;
    return core::StorageStatus::kOk;
  }

  // The card can list the books in any order, so insert each at its place.
  const std::string_view found(name.data(), std::min(length, name.size()));
  if (info.isDirectory || !IsBookName(found)) {
    return std::nullopt;
  }
  ++found_;
  const Key book{.read = order_ == nullptr ? 0 : order_->ReadOf(found, info.size), .name = found};
  firstRead_ = std::max(firstRead_, book.read);
  const Key start{.read = window_.read, .name = window_.name};
  bool before = false;
  switch (window_.from) {
    case Window::From::kStart:
      break;
    case Window::From::kName:
      before = ComesBefore(book, start);
      break;
    case Window::From::kPastName:
      before = !ComesBefore(start, book);
      break;
    case Window::From::kEnd:
      before = true;
      break;
  }
  const EpubStamp epub{.bytes = info.size, .modified = info.modified};
  if (before) {
    ++foundBefore_;
    KeepLast(before_, book, epub, window_.before);
  } else {
    KeepFirst(after_, book, epub, window_.after);
  }
  return std::nullopt;
}

std::optional<std::string_view> BookShelf::FindBook(std::string_view path) noexcept {
  if (!path.starts_with(kFolder)) {
    return std::nullopt;
  }
  std::string_view name = path;
  name.remove_prefix(kFolder.size());
  if (!name.starts_with('/')) {
    return std::nullopt;
  }
  name.remove_prefix(1);
  if (name.find('/') != std::string_view::npos || !IsBookName(name)) {
    return std::nullopt;
  }
  if (const std::expected<core::FileInfo, core::StorageStatus> info = storage_.Stat(path); !info || info->isDirectory) {
    return std::nullopt;
  }
  return name;
}

std::string BookShelf::EpubPath() const { return BookPath(name_); }

std::string BookShelf::BundlePath() const { return BundlePathOf(EpubPath()); }

bool BookShelf::NameTooLong() const { return EpubPath().size() > core::Storage::kMaxPath; }

std::string_view BookShelf::BeginOpen(std::string_view name) noexcept {
  if (name != name_) {
    ++book_;
    name_ = name;
  }
  hasSaved_ = false;
  unread_ = false;
  kept_ = false;
  checked_ = false;
  tablesChecked_ = false;
  chapters_ = 0;
  return BeginReopen();
}

void BookShelf::ForgetCard() noexcept {
  CloseBundle();
  name_.clear();
  chapters_ = 0;
  language_ = {};
  kept_ = false;
  hasSaved_ = false;
  unread_ = false;
  placesMade_ = false;
}

void BookShelf::CloseBundle() noexcept {
  check_.reset();
  opening_ = false;
  table_ = kTables.size();
  bundle_.Close();
  file_.Close();
}

core::StorageStatus BookShelf::OpenFileAgain(core::OpenMode mode) noexcept {
  // The bundle refers to file_, which stays the same object. The data that the
  // bundle has read from it stays valid, because only the shelf's objects write
  // to an open bundle.
  const core::StorageStatus opened = file_.Open(storage_, BundlePath(), mode);
  if (opened != core::StorageStatus::kOk) {
    CloseBundle();
  }
  return opened;
}

void BookShelf::MendFile() noexcept {
  if (bundle_.IsOpen() && file_.Failed()) {
    // If this fails, the file stays failed, and the next call tries again.
    static_cast<void>(file_.Reopen(storage_, BundlePath()));
  }
}

std::string_view BookShelf::BeginReopen() noexcept {
  CloseBundle();
  remake_ = Remake::kNo;
  unusable_ = epub::BundleStatus::kOk;
  if (NameTooLong()) {
    return core::StorageStatusName(core::StorageStatus::kBadPath);
  }
  const core::StorageStatus opened = file_.Open(storage_, BundlePath(), core::OpenMode::kRead);
  if (opened != core::StorageStatus::kOk) {
    if (opened == core::StorageStatus::kNotFound) {
      remake_ = Remake::kNoBundle;
    }
    return core::StorageStatusName(opened);
  }
  if (const epub::BundleStatus begun = bundle_.BeginOpen(file_); begun != epub::BundleStatus::kOk) {
    if (IsUnusable(begun)) {
      unusable_ = begun;
      ToMakeAgain(Remake::kUnusable);
    }
    return epub::BundleStatusName(begun);
  }
  opening_ = true;
  return {};
}

bool BookShelf::OpenStep() noexcept {
  if (!opening_) {
    return false;
  }
  if (check_) {
    return CheckStep();
  }
  if (bundle_.Step()) {
    return true;
  }
  const epub::BundleStatus status = bundle_.Status();
  if (table_ < kTables.size()) {
    if (!TableChecked(status)) {
      return false;
    }
  } else if (status != epub::BundleStatus::kOk) {
    opening_ = false;
    if (IsUnusable(status)) {
      unusable_ = status;
      ToMakeAgain(Remake::kUnusable);
    }
    return false;
  } else if (!tablesChecked_) {
    // The bundle is open. Check its tables next.
    table_ = 0;
  }
  if (table_ < kTables.size()) {
    static_cast<void>(bundle_.BeginCheck(kTables[table_]));
    return true;
  }
  if (BeginCheck()) {
    return true;
  }
  opening_ = false;
  return false;
}

bool BookShelf::TableChecked(epub::BundleStatus status) noexcept {
  const epub::BundleTable table = kTables[table_];
  if (status == epub::BundleStatus::kOk) {
    ++table_;
    tablesChecked_ = table_ == kTables.size();
    return true;
  }
  table_ = kTables.size();
  core::LogLine line;
  if (status == epub::BundleStatus::kDamaged) {
    line.Text("book: the ")
        .Text(epub::BundleTableName(table))
        .Text(" table of its bundle does not match its checksum; the bundle must be made again");
    stream_.SendText(line.View());
    unusable_ = status;
    ToMakeAgain(Remake::kUnusable);
    return false;
  }
  // Accept the bundle, because the next read may succeed, and making the bundle
  // again would lose every chapter imported into it.
  line.Text("book: the card failed to read the ")
      .Text(epub::BundleTableName(table))
      .Text(" table of its bundle (")
      .Text(epub::BundleStatusName(status))
      .Text("); the shelf uses the bundle as it is");
  stream_.SendText(line.View());
  MendFile();
  return true;
}

void BookShelf::ToMakeAgain(Remake why) noexcept {
  remake_ = why;
  CloseBundle();
}

bool BookShelf::HasCurrentRules() const noexcept {
  const epub::BundleBook& book = bundle_.Book();
  return book.textRules == epub::kImportTextRules && book.importer == epub::kImportVersion;
}

bool BookShelf::BeginCheck() noexcept {
  if (checked_) {
    return false;
  }
  const std::string path = EpubPath();
  // The card may no longer have the EPUB. The book is still readable from its
  // bundle.
  const std::expected<core::FileInfo, core::StorageStatus> info = storage_.Stat(path);
  if (!info || info->isDirectory) {
    return false;
  }
  if (info->size != bundle_.Book().epubBytes) {
    ToMakeAgain(Remake::kOtherEpub);
    return false;
  }
  if (!HasCurrentRules()) {
    const epub::BundleBook& book = bundle_.Book();
    // Reject the bundle, so that it never holds chapters imported under
    // different rules.
    core::LogLine line;
    line.Text("book: its bundle was made under text rules ")
        .Number(book.textRules)
        .Text(" and import version ")
        .Number(book.importer)
        .Text(", and the importer's are ")
        .Number(epub::kImportTextRules)
        .Text(" and ")
        .Number(epub::kImportVersion)
        .Text("; the bundle must be made again");
    stream_.SendText(line.View());
    ToMakeAgain(Remake::kOtherRules);
    return false;
  }
  check_ = MakeIn<EpubCheck>(workspace_ && workspace_->Reserved() ? &workspace_->Check() : nullptr);
  if (!check_) {
    stream_.SendText("book: no memory to check the EPUB of its bundle; the shelf uses the bundle as it is");
    return false;
  }
  if (const core::StorageStatus opened = check_->file.Open(storage_, path, core::OpenMode::kRead);
      opened != core::StorageStatus::kOk) {
    check_.reset();
    core::LogLine line;
    line.Text("book: the shelf cannot open the EPUB of its bundle (")
        .Text(core::StorageStatusName(opened))
        .Text("); it uses the bundle as it is");
    stream_.SendText(line.View());
    return false;
  }
  return true;
}

bool BookShelf::CheckStep() noexcept {
  if (!check_->archive.IsOpen()) {
    const auto opened = check_->archive.OpenStep(check_->file);
    if (opened == epub::ZipStatus::kMore) {
      return true;
    }
    if (opened != epub::ZipStatus::kOk) {
      check_.reset();
      opening_ = false;
      if (opened == epub::ZipStatus::kStorageFailed) {
        CannotCheck();
      } else {
        ToMakeAgain(Remake::kOtherEpub);
      }
      return false;
    }
    check_->sum.Begin(check_->archive, check_->file, check_->page);
    return true;
  }
  if (check_->sum.Step()) {
    return true;
  }
  const epub::ZipStatus status = check_->sum.Status();
  const bool same = status == epub::ZipStatus::kOk && check_->sum.Checksum() == bundle_.Book().epubDirectoryChecksum;
  check_.reset();
  opening_ = false;
  if (status == epub::ZipStatus::kStorageFailed) {
    CannotCheck();
    return false;
  }
  if (!same) {
    ToMakeAgain(Remake::kOtherEpub);
    return false;
  }
  checked_ = true;
#if BN_TRACE_LEVEL >= 3
  stream_.SendText("book: verified EPUB directory");
#endif
  return false;
}

void BookShelf::CannotCheck() noexcept {
  // Accept the bundle, because it probably matches the EPUB, and making it
  // again would lose every chapter imported into it.
  stream_.SendText("book: the card failed to read the EPUB of its bundle; the shelf uses the bundle as it is");
}

bool BookShelf::Opened() noexcept {
  // If the card failed, the bundle may be open although the shelf did not check
  // all of its tables.
  if (remake_ != Remake::kNo || !bundle_.IsOpen()) {
    return false;
  }
  chapters_ = bundle_.Book().documents;
  language_ = bundle_.ReadString(epub::BundleString::kLanguage, languageRoom_).value_or(std::string_view{});
  MendFile();
  return true;
}

// ---- Saved places ----

std::string BookShelf::PlacePath() const {
  std::string path(kPlaces);
  path += '/';
  path += BundleName(EpubPath());
  return path;
}

bool BookShelf::SetGoal(ReadingStats& stats, std::uint8_t minutes) noexcept {
  return records_.emplace<StatsStore>(storage_).SetGoal(stats, minutes);
}

bool BookShelf::ResetStats(ReadingStats& stats, ReadingStats::Scope scope) noexcept {
  return records_.emplace<StatsStore>(storage_).Reset(stats, name_, scope, clock_.NowUs());
}

bool BookShelf::ReadStats(ReadingStats& stats) noexcept {
  if (!records_.emplace<StatsStore>(storage_).Load(stats, name_)) {
    stream_.SendText("book: could not read the reading statistics");
    return false;
  }
  return true;
}

void BookShelf::SaveStats(ReadingStats& stats, bool force) noexcept {
  if (!force && !stats.CheckpointDue() && !stats.GoalChanged()) {
    return;
  }
  if (!records_.emplace<StatsStore>(storage_).Save(stats, name_, force, clock_.NowUs())) {
    stream_.SendText("book: could not save the reading statistics");
  }
}

bool BookShelf::ReadPlace() noexcept {
  auto& places = records_.emplace<epub::PlaceFile>(storage_);
  const std::string path = PlacePath();
  std::expected<epub::SavedPlace, epub::PlaceStatus> read = places.Read(path);
  if (!read && read.error() == epub::PlaceStatus::kStoreFailed) {
    // The next read may succeed.
    read = places.Read(path);
  }
  if (!read && read.error() == epub::PlaceStatus::kNone) {
    return false;
  }
  core::LogLine line;
  if (!read) {
    // The file may hold a place, so KeepPlace() must not replace it with the
    // page at which the book opens.
    unread_ = true;
    line.Text("book: the shelf could not read where it was left (")
        .Text(epub::PlaceStatusName(read.error()))
        .Text(", ")
        .Text(core::StorageStatusName(places.StoreStatus()))
        .Text("); the viewer opens it from its start");
    stream_.SendText(line.View());
    return false;
  }
  const epub::SavedPlace& place = *read;
  const epub::BundleBook& book = bundle_.Book();
  if (!epub::PlaceIsOf(place, book) || place.chapter >= chapters_) {
    line.Text("book: the saved place is not in this bundle's EPUB; the viewer opens it from its start");
    stream_.SendText(line.View());
    return false;
  }
  // SavePlace() writes nothing until the viewer shows another page.
  hasSaved_ = true;
  saved_ = place;
  left_ = place;
  line.Text("book: where it was left: chapter ")
      .Number(place.chapter + 1)
      .Text(" at ")
      .Number(place.block)
      .Text("+")
      .Number(place.into);
  if (place.textRules != book.textRules) {
    line.Text(", imported under other text rules, so the finder finds it by where it began in the source (")
        .Number(place.source)
        .Text(")");
  }
  stream_.SendText(line.View());
  return true;
}

void BookShelf::KeepPlace(std::size_t chapter, layout::ChapterPlace first, std::uint32_t source) noexcept {
  epub::PlaceTheBook(bundle_.Book(), pending_);
  pending_.chapter = static_cast<std::uint32_t>(chapter);
  pending_.block = first.block;
  pending_.into = first.into;
  pending_.source = source;
  if (unread_) {
    // This is the page at which the book opened because the card failed to read
    // the place. Treat it as saved, so that SavePlace() writes nothing until
    // the reader turns to another page.
    unread_ = false;
    hasSaved_ = true;
    saved_ = pending_;
  }
  kept_ = true;
  placeTries_ = 0;
}

void BookShelf::SavePlace() noexcept {
  if (!kept_) {
    return;
  }
  const epub::SavedPlace& place = pending_;
  if (hasSaved_ && place == saved_) {
    kept_ = false;
    return;
  }
  const std::string path = PlacePath();
  const std::uint64_t began = clock_.NowUs();
  if (!placesMade_) {
    const core::StorageStatus made = core::MakeDirectories(storage_, kPlaces);
    placesMade_ = made == core::StorageStatus::kOk || made == core::StorageStatus::kExists;
  }
  auto& places = records_.emplace<epub::PlaceFile>(storage_);
  const epub::PlaceStatus status = places.Write(path, place);
  core::LogLine line;
  if (status != epub::PlaceStatus::kOk) {
    // Keep the place, so that the next SavePlace() tries again.
    placesMade_ = false;
    kept_ = ++placeTries_ < kMostPlaceTries;
    line.Text("book: the shelf could not save its place (")
        .Text(epub::PlaceStatusName(status))
        .Text(", ")
        .Text(core::StorageStatusName(places.StoreStatus()))
        .Text(")");
    stream_.SendText(line.View());
    return;
  }
  kept_ = false;
  hasSaved_ = true;
  saved_ = place;
  ++placesSaved_;
  line.Text("book: its place is saved, chapter ")
      .Number(place.chapter + 1)
      .Text(" at ")
      .Number(place.block)
      .Text("+")
      .Number(place.into)
      .Text(", in ")
      .Number((clock_.NowUs() - began) / 1000)
      .Text(" ms");
  stream_.SendText(line.View());
}

}  // namespace bn::reader

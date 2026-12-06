#include "reader/book_shelf.h"

#include <algorithm>
#include <expected>

#include "log_line.h"

namespace bn::reader {

namespace {

// The longest name of a book that is listed.
constexpr std::size_t kLongestName = 255;

// Whether a file's name ends in ".epub", in any case.
bool IsEpubName(std::string_view name) noexcept {
  constexpr std::string_view kEnding = ".epub";
  if (name.size() < kEnding.size()) {
    return false;
  }
  const std::string_view end = name.substr(name.size() - kEnding.size());
  return std::equal(end.begin(), end.end(), kEnding.begin(),
                    [](char a, char b) { return (a >= 'A' && a <= 'Z' ? static_cast<char>(a - 'A' + 'a') : a) == b; });
}

}  // namespace

BookShelf::BookShelf(core::Storage& storage, core::Clock& clock, core::TraceStream& stream) noexcept
    : storage_(storage), clock_(clock), stream_(stream) {}

BookShelf::~BookShelf() = default;

void BookShelf::List() noexcept {
  // Every file of the folder, in the order of their names.
  core::DirectoryHandle directory = core::kNoDirectory;
  if (storage_.OpenDirectory(kFolder, directory) != core::StorageStatus::kOk) {
    return;
  }
  std::array<char, kLongestName + 1> name{};
  std::size_t length = 0;
  core::FileInfo info;
  while (names_.size() < kMostBooks &&
         storage_.NextInDirectory(directory, name, length, info) == core::StorageStatus::kOk && length > 0) {
    const std::string_view found(name.data(), std::min(length, name.size()));
    // A name that begins with a dot is hidden, as the `._` files a Mac
    // writes beside each file it copies to a card are; and an EPUB is a
    // book's, beside its bundle for its pictures.
    if (!info.isDirectory && !found.starts_with('.') && !IsEpubName(found)) {
      names_.emplace_back(found);
    }
  }
  storage_.CloseDirectory(directory);
  std::sort(names_.begin(), names_.end());
}

std::string BookShelf::BundlePath() const {
  std::string path(kFolder);
  path += '/';
  path += names_[book_];
  return path;
}

std::string_view BookShelf::BeginOpen(std::size_t index) noexcept {
  book_ = index;
  hasSaved_ = false;
  kept_ = false;
  return BeginReopen();
}

void BookShelf::CloseBundle() noexcept {
  bundle_.Close();
  file_.Close();
}

std::string_view BookShelf::BeginReopen() noexcept {
  CloseBundle();
  chapters_ = 0;
  const core::StorageStatus opened = file_.Open(storage_, BundlePath(), core::OpenMode::kRead);
  if (opened != core::StorageStatus::kOk) {
    return core::StorageStatusName(opened);
  }
  if (const epub::BundleStatus begun = bundle_.BeginOpen(file_); begun != epub::BundleStatus::kOk) {
    return epub::BundleStatusName(begun);
  }
  return {};
}

bool BookShelf::Opened() noexcept {
  if (bundle_.Status() != epub::BundleStatus::kOk) {
    return false;
  }
  chapters_ = bundle_.Book().documents;
  // A language that cannot be read is taken as none named.
  static_cast<void>(bundle_.ReadString(epub::BundleString::kLanguage, languageRoom_, language_));
  return true;
}

// ---- Where a book was left ----

std::string BookShelf::PlacePath() const {
  std::string path(kPlaces);
  path += '/';
  path += names_[book_];
  return core::IsStoragePath(path) ? path : std::string();
}

bool BookShelf::ReadPlace() noexcept {
  const std::string path = PlacePath();
  if (path.empty()) {
    stream_.SendText("book: its name is too long for its place to be saved");
    return false;
  }
  const std::expected<epub::SavedPlace, epub::PlaceStatus> read = places_.Read(path);
  if (!read && read.error() == epub::PlaceStatus::kNone) {
    return false;
  }
  LogLine line;
  if (!read) {
    line.Text("book: where it was left could not be read (")
        .Text(epub::PlaceStatusName(read.error()))
        .Text(", ")
        .Text(core::StorageStatusName(places_.StoreStatus()))
        .Text("); from its start");
    stream_.SendText(line.View());
    return false;
  }
  const epub::SavedPlace& place = *read;
  const epub::BundleBook& book = bundle_.Book();
  if (!epub::PlaceIsOf(place, book) || place.chapter >= chapters_) {
    line.Text("book: the place saved is not one in this bundle's EPUB; from its start");
    stream_.SendText(line.View());
    return false;
  }
  // It stays saved as it was, until a page is shown elsewhere.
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
    line.Text(", imported under other text rules, found again by where in the source it began (")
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
  kept_ = true;
}

void BookShelf::SavePlace() noexcept {
  if (!kept_) {
    return;
  }
  kept_ = false;
  const epub::SavedPlace& place = pending_;
  if (hasSaved_ && place == saved_) {
    return;
  }
  const std::string path = PlacePath();
  if (path.empty()) {
    return;
  }
  const std::uint64_t began = clock_.NowUs();
  if (!placesMade_) {
    const core::StorageStatus made = storage_.MakeDirectory(kPlaces);
    placesMade_ = made == core::StorageStatus::kOk || made == core::StorageStatus::kExists;
  }
  const epub::PlaceStatus status = places_.Write(path, place);
  LogLine line;
  if (status != epub::PlaceStatus::kOk) {
    // Tried again for the next page shown.
    placesMade_ = false;
    line.Text("book: its place could not be saved (")
        .Text(epub::PlaceStatusName(status))
        .Text(", ")
        .Text(core::StorageStatusName(places_.StoreStatus()))
        .Text(")");
    stream_.SendText(line.View());
    return;
  }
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

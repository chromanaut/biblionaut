#include "reader/book_shelf.h"

#include <algorithm>
#include <expected>
#include <new>
#include <utility>

#include "core/checksum.h"
#include "epub/zip.h"
#include "log_line.h"

namespace bn::reader {

namespace {

// The longest book name that the shelf lists.
constexpr std::size_t kLongestName = 255;
constexpr std::string_view kBundleEnding = ".bundle";
constexpr std::string_view kEpubEnding = ".epub";

char Folded(char ch) noexcept { return ch >= 'A' && ch <= 'Z' ? static_cast<char>(ch - 'A' + 'a') : ch; }

// Whether two names are the same, ignoring case, as a card compares them.
bool SameFolded(std::string_view a, std::string_view b) noexcept {
  return std::equal(a.begin(), a.end(), b.begin(), b.end(), [](char x, char y) { return Folded(x) == Folded(y); });
}

// Whether a file's name ends in ".epub", in any case.
bool IsEpubName(std::string_view name) noexcept {
  return name.size() >= kEpubEnding.size() && SameFolded(name.substr(name.size() - kEpubEnding.size()), kEpubEnding);
}

// The name of the book that a file belongs to: a bundle's name without
// .bundle, which is how its EPUB is named (reader/book_epub.h), and an
// EPUB's name without .epub.
std::string_view BundleStem(std::string_view name) noexcept {
  return name.ends_with(kBundleEnding) ? name.substr(0, name.size() - kBundleEnding.size()) : name;
}
std::string_view EpubStem(std::string_view name) noexcept { return name.substr(0, name.size() - kEpubEnding.size()); }

// The name that the shelf lists an EPUB under: its bundle's name.
std::string ListedName(std::string_view epub) { return std::string(EpubStem(epub)).append(kBundleEnding); }

// Whether the shelf lists one name before another: a bundle by its own name,
// an EPUB by its bundle's. An EPUB's own name does not always sort where its
// bundle's does ("a.c.epub" comes before "a.epub", but "a.bundle" before
// "a.c.bundle").
bool ListedBefore(std::string_view a, std::string_view b) {
  if (IsEpubName(a) && IsEpubName(b)) {
    return ListedName(a) < ListedName(b);
  }
  return a < b;
}

// Adds `name` to `kept`, which holds the first names in the order that the
// shelf lists them (ListedBefore()) that it has found so far, `most` at
// most: a name that comes after `most` others is left out, or pushes the
// last one out. So the names kept are the first in order whatever order the
// folder lists its files in, and the memory they take has a bound. All the
// names in `kept` are of one kind. Returns false if a name was left out or
// pushed out.
bool KeepAmongTheFirst(std::vector<std::string>& kept, std::string_view name, std::size_t most) {
  const auto place = std::upper_bound(kept.begin(), kept.end(), name, ListedBefore);
  if (kept.size() < most) {
    kept.emplace(place, name);
    return true;
  }
  if (place != kept.end()) {
    kept.pop_back();
    kept.emplace(place, name);
  }
  return false;
}

// The name of the file that keeps the place of the book named `name`: the
// name itself where the file's path is one that storage accepts. A longer
// name becomes its beginning, a tilde, and the CRC-32 of the whole name in
// eight hexadecimal digits, so that two long names that begin alike keep
// their places in different files.
std::string PlaceName(std::string_view name) {
  const std::size_t most = core::Storage::kMaxPath - BookShelf::kPlaces.size() - 1;
  if (name.size() <= most) {
    return std::string(name);
  }
  constexpr std::size_t kMark = 9;  // The tilde and the digits.
  std::size_t kept = most - kMark;
  // The beginning ends between two characters, not inside one: a byte of
  // the form 10xxxxxx continues a character of UTF-8.
  while (kept > 0 && (static_cast<unsigned char>(name[kept]) & 0xC0U) == 0x80U) {
    --kept;
  }
  const std::vector<std::uint8_t> bytes(name.begin(), name.end());
  const std::uint32_t sum = core::Crc32(bytes);
  std::string shortened(name.substr(0, kept));
  shortened += '~';
  constexpr std::string_view kHex = "0123456789abcdef";
  for (unsigned shift = 32; shift != 0; shift -= 4) {
    shortened += kHex[(sum >> (shift - 4)) & 0xFU];
  }
  return shortened;
}

// The statuses of a bundle that must be rebuilt from its EPUB.
bool IsUnusable(epub::BundleStatus status) noexcept {
  return status == epub::BundleStatus::kNotBundle || status == epub::BundleStatus::kOtherVersion ||
         status == epub::BundleStatus::kDamaged;
}

}  // namespace

struct BookShelf::EpubCheck {
  alignas(4) std::array<std::uint8_t, 4096> block{};
  alignas(4) std::array<std::uint8_t, 4096> page{};
  core::BlockFile file{block};
  epub::ZipArchive archive;
  epub::ZipDirectorySum sum;
};

BookShelf::BookShelf(core::Storage& storage, core::Clock& clock, core::TraceStream& stream) noexcept
    : storage_(storage), clock_(clock), stream_(stream) {}

BookShelf::~BookShelf() = default;

void BookShelf::List() noexcept {
  names_.clear();
  epubs_.clear();
  // Every file in the folder, each a bundle or an EPUB.
  core::DirectoryHandle directory = core::kNoDirectory;
  if (storage_.OpenDirectory(kFolder, directory) != core::StorageStatus::kOk) {
    return;
  }
  std::vector<std::string> bundles;
  std::vector<std::string> epubs;
  bool more = false;  // The folder holds more files of a kind than the shelf keeps.
  std::array<char, kLongestName + 1> name{};
  std::size_t length = 0;
  core::FileInfo info;
  while (storage_.NextInDirectory(directory, name, length, info) == core::StorageStatus::kOk && length > 0) {
    const std::string_view found(name.data(), std::min(length, name.size()));
    // A name that begins with a dot is hidden, as are the `._` files a Mac
    // writes beside each file it copies to a card.
    if (info.isDirectory || found.starts_with('.')) {
      continue;
    }
    // The first of each kind by name, not the first that the folder lists:
    // a card lists its files in no order that means anything to a reader.
    // EPUBs are kept in the order of their bundles' names, so that the EPUBs
    // kept are those of the books listed.
    if (!KeepAmongTheFirst(IsEpubName(found) ? epubs : bundles, found, kMostBooks)) {
      more = true;
    }
  }
  storage_.CloseDirectory(directory);

  // Lists each bundle, and each EPUB that has no bundle beside it as the
  // bundle it is to have, in the order of their names.
  const auto besideEpub = [](std::string_view bundle, std::string_view epub) {
    return SameFolded(BundleStem(bundle), EpubStem(epub));
  };
  names_ = std::move(bundles);
  const std::size_t listed = names_.size();
  for (const std::string& epub : epubs) {
    if (std::none_of(names_.begin(), names_.begin() + static_cast<std::ptrdiff_t>(listed),
                     [&](const std::string& bundle) { return besideEpub(bundle, epub); })) {
      names_.push_back(ListedName(epub));
    }
  }
  std::sort(names_.begin(), names_.end());
  if (more || names_.size() > kMostBooks) {
    stream_.SendText("book: the folder holds more books than the shelf lists; it lists the first by name");
  }
  names_.resize(std::min(names_.size(), kMostBooks));
  // And the EPUB beside each, if there is one.
  for (const std::string& bundle : names_) {
    const auto epub = std::find_if(epubs.begin(), epubs.end(),
                                   [&](const std::string& candidate) { return besideEpub(bundle, candidate); });
    epubs_.push_back(epub == epubs.end() ? std::string() : *epub);
  }
}

std::string BookShelf::BundlePath() const {
  std::string path(kFolder);
  path += '/';
  path += names_[book_];
  return path;
}

bool BookShelf::NameTooLong() const { return BundlePath().size() > core::Storage::kMaxPath; }

std::string BookShelf::EpubBesidePath() const {
  if (epubs_[book_].empty()) {
    return {};
  }
  std::string path(kFolder);
  path += '/';
  path += epubs_[book_];
  return path;
}

std::string_view BookShelf::BeginOpen(std::size_t index) noexcept {
  book_ = index;
  hasSaved_ = false;
  unread_ = false;
  kept_ = false;
  checked_ = false;
  return BeginReopen();
}

void BookShelf::CloseBundle() noexcept {
  check_.reset();
  opening_ = false;
  bundle_.Close();
  file_.Close();
}

std::string_view BookShelf::BeginReopen() noexcept {
  CloseBundle();
  remake_ = Remake::kNo;
  unusable_ = epub::BundleStatus::kOk;
  chapters_ = 0;
  const core::StorageStatus opened = file_.Open(storage_, BundlePath(), core::OpenMode::kRead);
  if (opened != core::StorageStatus::kOk) {
    if (opened == core::StorageStatus::kNotFound && !epubs_[book_].empty()) {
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
  if (const epub::BundleStatus status = bundle_.Status(); status != epub::BundleStatus::kOk) {
    opening_ = false;
    if (IsUnusable(status)) {
      unusable_ = status;
      ToMakeAgain(Remake::kUnusable);
    }
    return false;
  }
  if (BeginCheck()) {
    return true;
  }
  opening_ = false;
  return false;
}

void BookShelf::ToMakeAgain(Remake why) noexcept {
  remake_ = why;
  CloseBundle();
}

bool BookShelf::BeginCheck() noexcept {
  const std::string path = EpubBesidePath();
  if (path.empty() || checked_) {
    return false;
  }
  // The shelf does not check an EPUB removed since it listed the books.
  core::FileInfo info;
  if (storage_.Stat(path, info) != core::StorageStatus::kOk || info.isDirectory) {
    return false;
  }
  if (info.size != bundle_.Book().epubBytes) {
    ToMakeAgain(Remake::kOtherEpub);
    return false;
  }
  check_.reset(new (std::nothrow) EpubCheck());
  if (!check_) {
    stream_.SendText("book: no memory to check the EPUB beside its bundle; the shelf uses the bundle as it is");
    return false;
  }
  if (const core::StorageStatus opened = check_->file.Open(storage_, path, core::OpenMode::kRead);
      opened != core::StorageStatus::kOk) {
    check_.reset();
    LogLine line;
    line.Text("book: the shelf cannot open the EPUB beside its bundle (")
        .Text(core::StorageStatusName(opened))
        .Text("); it uses the bundle as it is");
    stream_.SendText(line.View());
    return false;
  }
  // An EPUB that is not a ZIP file cannot be one a bundle was built from.
  if (check_->archive.Open(check_->file) != epub::ZipStatus::kOk) {
    ToMakeAgain(Remake::kOtherEpub);
    return false;
  }
  check_->sum.Begin(check_->archive, check_->file, check_->page);
  return true;
}

bool BookShelf::CheckStep() noexcept {
  if (check_->sum.Step()) {
    return true;
  }
  const bool same =
      check_->sum.Status() == epub::ZipStatus::kOk && check_->sum.Checksum() == bundle_.Book().epubDirectoryChecksum;
  check_.reset();
  opening_ = false;
  if (!same) {
    ToMakeAgain(Remake::kOtherEpub);
    return false;
  }
  checked_ = true;
  return false;
}

bool BookShelf::Opened() noexcept {
  if (remake_ != Remake::kNo || bundle_.Status() != epub::BundleStatus::kOk) {
    return false;
  }
  chapters_ = bundle_.Book().documents;
  // Treats a language that cannot be read as none named.
  static_cast<void>(bundle_.ReadString(epub::BundleString::kLanguage, languageRoom_, language_));
  return true;
}

// ---- Where a book was left ----

std::string BookShelf::PlacePath() const {
  std::string path(kPlaces);
  path += '/';
  path += PlaceName(names_[book_]);
  return core::IsStoragePath(path) ? path : std::string();
}

bool BookShelf::ReadPlace() noexcept {
  const std::string path = PlacePath();
  if (path.empty()) {
    stream_.SendText("book: the shelf cannot save its place under its name");
    return false;
  }
  std::expected<epub::SavedPlace, epub::PlaceStatus> read = places_.Read(path);
  if (!read && read.error() == epub::PlaceStatus::kStoreFailed) {
    // A card can fail one read and succeed at the next.
    read = places_.Read(path);
  }
  if (!read && read.error() == epub::PlaceStatus::kNone) {
    return false;
  }
  LogLine line;
  if (!read) {
    // The file may hold a place, so the shelf does not save the book's first
    // page over it (KeepPlace()).
    unread_ = true;
    line.Text("book: the shelf could not read where it was left (")
        .Text(epub::PlaceStatusName(read.error()))
        .Text(", ")
        .Text(core::StorageStatusName(places_.StoreStatus()))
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
  // The saved place stays as it is until the viewer shows a page elsewhere.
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
    // The card failed to read the saved place, and this is the page that the
    // book opened at instead. The shelf treats its place as the one saved, so
    // SavePlace() saves a place only once the reader turns to another page.
    unread_ = false;
    hasSaved_ = true;
    saved_ = pending_;
  }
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
    // The shelf tries again for the next page shown.
    placesMade_ = false;
    line.Text("book: the shelf could not save its place (")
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

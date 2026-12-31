#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "core/block_file.h"
#include "core/clock.h"
#include "core/storage.h"
#include "core/trace_stream.h"
#include "epub/bundle.h"
#include "epub/place_file.h"
#include "epub/segment.h"
#include "layout/chapter_lines.h"
#include "reader/card_paths.h"
#include "reader/listed_book.h"
#include "reader/reading_order.h"
#include "reader/reading_stats.h"
#include "reader/stats_store.h"
#include "reader/workspace.h"

namespace bn::reader {

// The book viewer's books (reader/book_viewer.h): the EPUBs at the top of
// the card's books folder (reader/card_paths.h), each with a bundle in the
// reader's folder that is made from it (epub/bundle.h); the book that is
// open, and where each book was left.
//
// The books are the EPUBs in the folder (names that end in .epub, in any
// case), in the order of their names, however many the folder holds. That
// order takes a capital letter of ASCII as the small one, and orders names
// that differ in nothing else by their bytes. The library lists the books read
// last before the others (ReadingOrder). The
// shelf keeps none of their names but those of the book that is open and of
// the books that the last listing kept: a listing reads the whole folder,
// and keeps at most kMostListed names, those of a window of the books in
// that order (Window), whatever order the card lists its files in. So the
// library reads the folder again for each page of books that it shows. The
// shelf skips a name that begins with a dot, such as the `._` files a Mac
// writes beside each file it copies to a card, and the folders in the folder.
// A book's bundle is in the reader's bundle folder, under the name that
// BundleName() gives the EPUB's path. The shelf opens a book a step at a time
// (OpenStep()); once the book is open, the shelf reads its chapter count and
// its own language from its bundle.
//
// A book whose bundle cannot be used must be rebuilt from its EPUB
// (ToBeMade()), which the viewer does with the book importer. That applies
// to a book that has no bundle yet; to one whose bundle is of another
// version of the format, is damaged, or is not a bundle at all; to one whose
// bundle was not built from its EPUB as it is now; and to one whose bundle was
// built under other import rules than this code's (epub::kImportTextRules,
// epub::kImportVersion), older or newer, so that every chapter of a book is
// imported under the rules of the code that shows it.
//
// Each time the book is chosen, once the bundle is open, the shelf reads the
// bundle's tables, at most one read of storage at a step, and compares each
// with the checksum the bundle records. A bundle with a table that does not
// match is damaged. Where the card fails to read a table, the shelf accepts
// the bundle as it is. The shelf then checks the EPUB: the EPUB must have the
// length the bundle records, and its ZIP directory the checksum the bundle
// records (epub::ZipDirectorySum). The shelf computes that checksum a step at
// a time, in about 8 KB of workspace or heap storage that it releases
// afterward. It does not compare when the EPUB was last
// written, since a bundle built on a computer records the computer's time,
// and one built on a device the card's. Without the memory, or where the card
// fails to read the EPUB, the shelf accepts the bundle as it is. The shelf
// compares the import rules once it has found the EPUB and before it computes
// the checksum: the importer reads the EPUB anyway to make the bundle again.
// It leaves a bundle whose EPUB it does not find as it is, whatever its rules.
//
// The shelf keeps where each book was left in a separate file, with the
// bundle's name, in the reader's folder of places (epub/place_file.h). The
// shelf reads the place as it opens the book. A place from the same book's
// EPUB, in a chapter that the bundle has, is where the book is to open
// (Left()), and the shelf logs where, or why it does not use the place. The
// shelf keeps the place of the page shown, and saves it when the viewer
// requests it, but only if it differs from the place already saved. It logs
// that it saved the place and how long saving took, or why it could not save
// it. A place that it could not save stays kept, so that the next request
// writes it again, at most kMostPlaceTries times in all.
class BookShelf final {
 public:
  // The folder of the books' EPUBs, of their bundles, and of where each book
  // was left (reader/card_paths.h).
  static constexpr std::string_view kFolder = kBooksFolder;
  static constexpr std::string_view kBundles = kBundleFolder;
  static constexpr std::string_view kPlaces = kPlaceFolder;
  // The most names of books that a listing keeps.
  static constexpr std::size_t kMostListed = 48;
  // How often the shelf tries to save a place that it keeps. A card can fail
  // one write and succeed at the next, but a card that fails every write is
  // not worth a write each time the viewer has something to save.
  static constexpr std::uint8_t kMostPlaceTries = 3;

  // Why the book being opened must be rebuilt from its EPUB, if it must.
  enum class Remake : std::uint8_t {
    kNo,
    kNoBundle,    // It has no bundle yet.
    kUnusable,    // Its bundle is of another version of the format, damaged, or no bundle.
    kOtherEpub,   // Its EPUB is not the one the bundle was built from: the EPUB has changed.
    kOtherRules,  // Its bundle was built under other import rules than this code's.
  };

  // `storage`, `clock` and `stream` have to outlast the shelf.
  BookShelf(core::Storage& storage, core::Clock& clock, core::TraceStream& stream,
            ReaderWorkspace* workspace = nullptr) noexcept;
  ReaderWorkspace* Workspace() const noexcept { return workspace_; }
  static std::size_t CheckBytes() noexcept;
  ~BookShelf();
  BookShelf(const BookShelf&) = delete;
  BookShelf& operator=(const BookShelf&) = delete;

  // Which books a listing keeps, in the listing's order: the last `before` of
  // the books that come before `from`, and the first `after` of the others.
  // Together they are kMostListed at most.
  struct Window {
    enum class From : std::uint8_t {
      kStart,     // Every book comes after it.
      kName,      // The book named `name` and the books after it come after it.
      kPastName,  // Only the books after the one named `name` come after it.
      kEnd,       // Every book comes before it.
    };
    From from = From::kStart;
    std::string_view name = "";  // The shelf copies it.
    std::uint32_t read = 0;      // The number that the order gives that book (ListedBook::read).
    std::size_t before = 0;
    std::size_t after = 0;
  };
  // BeginList() discards what the last listing kept and begins listing the
  // books for `window`: in the order of their names or, given `order`, those
  // with higher numbers in it first, and books of the same number in the order of
  // their names. `order` must outlast the listing. ListStep() opens the folder on the first call and
  // reads at most one entry per call. It returns nothing while the listing
  // continues. At the end it closes the folder and returns kOk or the
  // storage error. Only a listing that returns kOk keeps names.
  // CancelList() closes the folder and discards the work.
  void BeginList(const Window& window, const ReadingOrder* order = nullptr) noexcept;
  [[nodiscard]] std::optional<core::StorageStatus> ListStep() noexcept;
  // One turn counts skipped entries too and checks the deadline between
  // reads. As with ListStep(), no status means the listing continues.
  [[nodiscard]] std::optional<core::StorageStatus> ListTurn() noexcept;
  void CancelList() noexcept;
  // What the last listing found, once it has returned kOk: the names of the
  // books it kept, each with its file's size and time, in the listing's order;
  // the place of the first of them among all the books in that order, from 0; and
  // how many books the folder holds.
  const std::vector<ListedBook>& Listed() const noexcept { return listed_; }
  std::size_t ListedFirst() const noexcept { return listedFirst_; }
  std::size_t Books() const noexcept { return books_; }
  // Frees the names that the last listing kept, so that they leave no small
  // blocks in the heap where an import needs large ones.
  void ForgetListed() noexcept;
  // The name of the book whose EPUB is at `path`, if `path` names one at the
  // top of the books folder and the card holds a file there. Reads the card.
  // An empty path names no book.
  std::optional<std::string_view> FindBook(std::string_view path) noexcept;
  // The book that is open, or was last chosen: a number that changes only
  // when another book is chosen, its EPUB's name (empty before the first is
  // chosen), the path of its EPUB, and the path of its bundle.
  std::size_t Book() const noexcept { return book_; }
  const std::string& Name() const noexcept { return name_; }
  std::string EpubPath() const;
  std::string BundlePath() const;
  // Whether the open book's name makes its EPUB's path longer than storage
  // accepts, so that the EPUB can be neither read nor made a bundle of.
  bool NameTooLong() const;

  // Closes whatever book was open, forgets the place the shelf kept or read,
  // and begins opening the book named `name`. Returns nothing if the book is being
  // opened, and why not if it cannot be.
  std::string_view BeginOpen(std::string_view name) noexcept;
  // Does a step of opening the book, of checking its bundle's tables, or of
  // checking its EPUB.
  // Returns false once the book is open, or could not be opened.
  bool OpenStep() noexcept;
  // CloseBundle() closes the open book's bundle so that something else can
  // write to it. Once that is done, BeginReopen() begins opening it again,
  // and leaves the place kept or read, and the chapter count, as they are. Then
  // call OpenStep() and Opened() as for BeginOpen().
  void CloseBundle() noexcept;
  // Before restarting storage, discard the open book and its place on the old card.
  void ForgetCard() noexcept;
  std::string_view BeginReopen() noexcept;
  // Once the steps are done: whether the book is open. If it is, reads its
  // chapter count and its own language, and treats a language that cannot
  // be read as none named.
  bool Opened() noexcept;
  // Whether the book must be rebuilt from its EPUB instead, and why; and,
  // where its bundle cannot be used, why not. The shelf has then closed the
  // bundle's file.
  Remake ToBeMade() const noexcept { return remake_; }
  epub::BundleStatus Unusable() const noexcept { return unusable_; }
  std::size_t Chapters() const noexcept { return chapters_; }
  std::string_view Language() const noexcept { return language_; }
  // The open book's bundle, and the file through which the shelf reads it.
  epub::Bundle& Bundle() noexcept { return bundle_; }
  const epub::Bundle& Bundle() const noexcept { return bundle_; }
  core::BlockFile& File() noexcept { return file_; }
  // Whether the open bundle was made under the current import rules. Where
  // the shelf could not find the EPUB, a bundle under other rules stays
  // readable, but the importer must not add chapters to it.
  bool HasCurrentRules() const noexcept;
  // Opens the bundle's file again in `mode`, and keeps what the shelf has
  // read of the bundle, which stays open: kUpdate so that something else can
  // add chapters to the bundle through the shelf's objects
  // (BookImporter::BeginAddingTo()), and kRead afterward. Returns kOk, or
  // why the file could not be opened, and then the shelf has closed the
  // bundle.
  [[nodiscard]] core::StorageStatus OpenFileAgain(core::OpenMode mode) noexcept;
  // Where the card has failed a call on the open bundle's file, opens the file
  // again for what it was open for, as it has to be after a failed write
  // (core/storage.h). Whoever tries again after such a failure calls it first;
  // it costs nothing where the card has not failed. If the card fails again,
  // the bundle stays open and its reads go on failing until a later call. Not
  // for while the importer commits a chapter (ShelfImporter::Committing()): the
  // commit must fail, because what it wrote before the failure may be lost.
  void MendFile() noexcept;
  // Whether the shelf has computed the checksum of the open book's EPUB's
  // directory since the book was last chosen (BeginOpen()), and found it to
  // be the one the bundle records.
  bool EpubChecked() const noexcept { return checked_; }

  // Reads where the open book was left. True if the book is to open there,
  // at Left(). If the card fails to read the place, the shelf reads it once
  // more. If that read fails too, the book opens at its start, and the shelf
  // saves no place for the first page kept after that, so that the file keeps
  // the place it holds until the reader turns to another page.
  bool ReadPlace() noexcept;
  bool SetGoal(ReadingStats& stats, std::uint8_t minutes) noexcept;
  bool ResetStats(ReadingStats& stats, ReadingStats::Scope scope) noexcept;
  bool ReadStats(ReadingStats& stats) noexcept;
  void SaveStats(ReadingStats& stats, bool force) noexcept;
  const epub::SavedPlace& Left() const noexcept { return left_; }
  // KeepPlace() keeps the place of a page shown: in `chapter`, beginning at
  // `first`, with its first block beginning at `source` in the chapter's
  // source document. PlaceKept() returns whether a place is kept and not yet
  // saved. SavePlace() saves it, if it differs from the place saved already;
  // if the card fails to store it, the place stays kept for the next
  // SavePlace(), until the shelf has tried kMostPlaceTries times.
  void KeepPlace(std::size_t chapter, layout::ChapterPlace first, std::uint32_t source) noexcept;
  bool PlaceKept() const noexcept { return kept_; }
  void SavePlace() noexcept;
  // How many places have been saved.
  std::size_t PlacesSaved() const noexcept { return placesSaved_; }

 private:
  // The code that computes the checksum of the ZIP directory of a bundle's
  // EPUB. The shelf holds it only for the duration of the check.
  struct EpubCheck;

  // The path where the shelf saves the open book's place.
  std::string PlacePath() const;
  // Records that the bundle being opened must be rebuilt, for `why`, and
  // closes its file.
  void ToMakeAgain(Remake why) noexcept;
  // Handles the end of the check of table `table_`, which ended in `status`:
  // moves on to the next table, or, where the card failed to read the table,
  // stops checking tables, logs it, and keeps the bundle. Returns false if
  // the table does not match its checksum, after logging it and recording
  // that the bundle must be rebuilt.
  bool TableChecked(epub::BundleStatus status) noexcept;
  // BeginCheck() begins checking the EPUB of the bundle just opened, and
  // CheckStep() does a step of the check. Each returns true while there is
  // more to do.
  bool BeginCheck() noexcept;
  bool CheckStep() noexcept;
  // Logs that the card failed to read the EPUB during the check, so that the
  // shelf uses the bundle as it is.
  void CannotCheck() noexcept;

  core::Storage& storage_;
  core::Clock& clock_;
  core::TraceStream& stream_;

  // The listing under way: the window it is for, with its own copy of the name,
  // which has room for the longest name from the start; its order, if it has one
  // besides that of the names; the names it keeps so far, of the books before the
  // window's start and of those from it on, each in order; and how many books it
  // has found, in all and before the window's start.
  core::DirectoryHandle directory_ = core::kNoDirectory;
  Window window_;
  std::string from_;
  const ReadingOrder* order_ = nullptr;
  std::vector<ListedBook> before_;
  std::vector<ListedBook> after_;
  std::size_t found_ = 0;
  std::size_t foundBefore_ = 0;
  // What the last listing found (Listed()).
  std::vector<ListedBook> listed_;
  std::size_t listedFirst_ = 0;
  std::size_t books_ = 0;
  // The book that is open, or was last chosen. Its name has room for the
  // longest name from the start, so that the shelf allocates it only once.
  std::size_t book_ = 0;
  std::string name_;
  // Whether the book is being opened; why it must be rebuilt, if it must;
  // and its EPUB: the check under way, or whether, since the book
  // was last chosen, the check has found the EPUB to be the bundle's own.
  // The shelf does not check such an EPUB again when it opens the book
  // again.
  bool opening_ = false;
  Remake remake_ = Remake::kNo;
  epub::BundleStatus unusable_ = epub::BundleStatus::kOk;
  ReaderWorkspace* workspace_;
  WorkspacePtr<EpubCheck> check_;
  bool checked_ = false;
  // The bundle's tables: whether, since the book was last chosen, the shelf
  // has found each of them to match its checksum, and which one it is
  // checking (epub::kBundleTables while it checks none). Nothing writes to
  // the tables once the bundle is made, so once the shelf has found all four
  // to match, it does not check them again when it opens the bundle again.
  bool tablesChecked_ = false;
  std::size_t table_ = epub::kBundleTables;
  std::array<std::uint8_t, 4096> fileBuffer_{};
  core::BlockFile file_{fileBuffer_};
  alignas(4) std::array<std::uint8_t, epub::kBundlePageBytes> bundlePage_{};
  epub::Bundle bundle_{bundlePage_};
  // The book's own language, as its bundle records it, and its chapter count.
  std::array<std::uint8_t, epub::kSegmentMostLanguage> languageRoom_{};
  std::string_view language_;
  std::size_t chapters_ = 0;

  // Where the book was left, and the place of the page shown.
  std::variant<std::monostate, epub::PlaceFile, StatsStore> records_;
  epub::SavedPlace left_;     // Where it was left, as read.
  bool hasSaved_ = false;     // A place of the book is saved:
  epub::SavedPlace saved_;    // this one.
  bool unread_ = false;       // The card failed to read the place saved, so the file may hold one.
  bool kept_ = false;         // The place of the page last shown is to be saved:
  epub::SavedPlace pending_;  // this.
  // How often the shelf has failed to save it.
  std::uint8_t placeTries_ = 0;
  bool placesMade_ = false;  // The folder of places exists.
  std::size_t placesSaved_ = 0;
};

}  // namespace bn::reader

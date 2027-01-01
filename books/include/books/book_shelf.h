#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "books/card_paths.h"
#include "books/listed_book.h"
#include "books/reading_order.h"
#include "books/reading_stats.h"
#include "books/stats_store.h"
#include "books/workspace.h"
#include "core/block_file.h"
#include "core/clock.h"
#include "core/storage.h"
#include "core/trace_stream.h"
#include "core/work_slice.h"
#include "epub/bundle.h"
#include "epub/place_file.h"
#include "epub/segment.h"
#include "layout/chapter_lines.h"

namespace bn::reader {

// The books on the card: lists the EPUBs in /books, opens the bundle of one of
// them, and saves the place at which the reader left each book.
// docs/book-shelf.md explains the order of the books, the checks of a bundle,
// and the saving of places.
//
// To list books, call BeginList(), and then ListStep() or ListTurn() until it
// returns a status.
//
// To open a book, call BeginOpen(). If it returns an empty text, call
// OpenStep() until it returns false, and then Opened(). If BeginOpen() or
// Opened() fails, ToBeMade() returns whether the caller has to make the book's
// bundle again from its EPUB. An open book stays readable even if the card no
// longer has its EPUB.
//
// If the card fails to read a bundle's tables, the EPUB, or a place, the shelf
// logs the failure and continues without the check or the place.
//
// Used by one task.
class BookShelf final {
 public:
  // The folders of the EPUBs, of their bundles, and of the saved places
  // (books/card_paths.h).
  static constexpr std::string_view kFolder = kBooksFolder;
  static constexpr std::string_view kBundles = kBundleFolder;
  static constexpr std::string_view kPlaces = kPlaceFolder;
  // The most books that a listing keeps.
  static constexpr std::size_t kMostListed = 48;
  // How many times the shelf tries to save a place. A card can fail one write
  // and succeed at the next, but the limit keeps the shelf from trying forever.
  static constexpr std::uint8_t kMostPlaceTries = 3;

  // Whether the caller has to make the book's bundle again, and why.
  enum class Remake : std::uint8_t {
    kNo,
    kNoBundle,    // The book has no bundle yet.
    kUnusable,    // The bundle has another version of the format, is damaged, or is not a bundle.
    kOtherEpub,   // The EPUB has changed since the importer made the bundle.
    kOtherRules,  // The importer made the bundle under rules that this firmware does not use.
  };

  // `storage`, `clock`, `stream`, and `workspace` must outlast the shelf.
  // The check of an EPUB allocates its memory in `workspace` if that is
  // reserved, and otherwise on the heap.
  BookShelf(core::Storage& storage, core::Clock& clock, core::TraceStream& stream,
            ReaderWorkspace* workspace = nullptr) noexcept;
  ReaderWorkspace* Workspace() const noexcept { return workspace_; }
  // Returns the size of the region that the workspace needs for the check of an
  // EPUB.
  static std::size_t CheckBytes() noexcept;
  ~BookShelf();
  BookShelf(const BookShelf&) = delete;
  BookShelf& operator=(const BookShelf&) = delete;

  // The books that a listing keeps: the last `before` books that come before
  // the position `from`, and the first `after` books that come after it. If the
  // sum is more than kMostListed, the shelf reduces `after`.
  struct Window {
    enum class From : std::uint8_t {
      kStart,     // Before the first book.
      kName,      // Just before the book named `name`.
      kPastName,  // Just after the book named `name`.
      kEnd,       // After the last book.
    };
    From from = From::kStart;
    std::string_view name = "";  // The shelf copies it.
    std::uint32_t read = 0;      // The number of that book in the listing's ReadingOrder.
    std::size_t before = 0;
    std::size_t after = 0;
  };
  // BeginList() discards the previous listing and begins another. The books are
  // in the order of their names, or, with `order`, in the order of its numbers,
  // highest first, and then of their names. `order` must outlast the listing.
  //
  // ListStep() reads at most one entry of the folder. It returns nothing while
  // the listing continues, and otherwise kOk or the storage error. After an
  // error, the shelf keeps no books. CancelList() stops a listing.
  void BeginList(const Window& window, const ReadingOrder* order = nullptr) noexcept;
  [[nodiscard]] std::optional<core::StorageStatus> ListStep() noexcept;
  // Reads up to 16 entries, including skipped names. Yields on input or
  // timeout. Returns no status while entries remain.
  [[nodiscard]] std::optional<core::StorageStatus> ListTurn(const core::Deadline& deadline) noexcept;
  void CancelList() noexcept;
  // The result of the last listing: the books in the window, the position of
  // the first of them among all the books, from 0, and the number of all the
  // books.
  const std::vector<ListedBook>& Listed() const noexcept { return listed_; }
  std::size_t ListedFirst() const noexcept { return listedFirst_; }
  std::size_t Books() const noexcept { return books_; }
  // Returns the order number (ListedBook::read) of the first of all the books,
  // even if the window does not contain that book.
  std::uint32_t FirstRead() const noexcept { return firstRead_; }
  // Frees the names of the last listing. Call this before an import, which
  // needs large blocks of the heap.
  void ForgetListed() noexcept;
  // Returns the name of the book whose EPUB is at `path`. The result
  // points into `path`. Returns nothing if `path` is not an EPUB at the top of
  // the books folder, or if the card has no such file. Reads the card.
  std::optional<std::string_view> FindBook(std::string_view path) noexcept;
  // A number for the book last passed to BeginOpen(). It changes when
  // BeginOpen() gets the name of a different book.
  std::size_t Book() const noexcept { return book_; }
  // The name of that book's EPUB, or an empty text if there is no such book.
  const std::string& Name() const noexcept { return name_; }
  // The paths of that book's EPUB and of its bundle.
  std::string EpubPath() const;
  std::string BundlePath() const;
  // Returns whether the path of the book's EPUB is too long for storage, which
  // then can neither read the EPUB nor create its bundle.
  bool NameTooLong() const;

  // Closes the open book, discards its place, and begins opening the book named
  // `name`. Returns an empty text, or the reason if the book cannot be opened.
  std::string_view BeginOpen(std::string_view name) noexcept;
  // Does one step of opening the book and checking its bundle and its EPUB.
  // Returns false once the book is open or cannot be opened.
  bool OpenStep() noexcept;
  // Closes the open book's bundle. The shelf keeps the place and the number of
  // chapters. After a failed or abandoned commit, call this, and then
  // BeginReopen().
  void CloseBundle() noexcept;
  // Closes the book and discards its place. Call this before storage starts
  // again, because the card may be another one.
  void ForgetCard() noexcept;
  // Begins opening the bundle of the same book again, and returns what
  // BeginOpen() returns. Then call OpenStep() and Opened() as after
  // BeginOpen(). The shelf does not repeat a check that has succeeded.
  std::string_view BeginReopen() noexcept;
  // Call this after the last OpenStep(). Returns whether the book is open, and
  // if it is, reads its number of chapters and its language. A language that the
  // card fails to read counts as none.
  bool Opened() noexcept;
  // ToBeMade() returns whether the caller has to make the bundle again, and
  // why. For kUnusable, Unusable() returns the bundle's status. If the bundle
  // has to be made again, the shelf has closed its file.
  Remake ToBeMade() const noexcept { return remake_; }
  epub::BundleStatus Unusable() const noexcept { return unusable_; }
  std::size_t Chapters() const noexcept { return chapters_; }
  std::string_view Language() const noexcept { return language_; }
  // The open book's bundle, and the file through which the shelf reads it.
  epub::Bundle& Bundle() noexcept { return bundle_; }
  const epub::Bundle& Bundle() const noexcept { return bundle_; }
  core::BlockFile& File() noexcept { return file_; }
  // Returns whether the importer made the open bundle under this firmware's
  // import rules. The shelf opens a bundle made under other rules only if it
  // does not find the EPUB. The importer must not add chapters to such a
  // bundle.
  bool HasCurrentRules() const noexcept;
  // Opens the bundle's file again in `mode`, and keeps the bundle open. Use
  // kUpdate before the importer adds chapters through the shelf's objects
  // (BookImporter::BeginAddingTo()), and kRead afterward. If the file does not
  // open, the shelf closes the bundle and returns the reason.
  [[nodiscard]] core::StorageStatus OpenFileAgain(core::OpenMode mode) noexcept;
  // Opens the bundle's file again if the card has failed a call on it, and
  // otherwise does nothing. Call this before reading the bundle again after a
  // failure. If the file does not open, the bundle stays open, but its reads
  // fail until a later call succeeds.
  //
  // Never call this while the importer commits a chapter
  // (ShelfImporter::Committing()). The commit must fail, because the card may
  // have lost what it wrote before the failure.
  void MendFile() noexcept;
  // Returns whether the shelf has compared the checksum of the EPUB's ZIP
  // directory with the bundle's, and found them equal, since BeginOpen().
  bool EpubChecked() const noexcept { return checked_; }

  // Reads the place at which the reader left the book. Returns true if the book
  // should open there, at Left(). If the card fails twice to read the place,
  // the shelf does not save the place that the next KeepPlace() records,
  // because the file may still hold the reader's place.
  bool ReadPlace() noexcept;
  bool SetGoal(ReadingStats& stats, std::uint8_t minutes) noexcept;
  bool ResetStats(ReadingStats& stats, ReadingStats::Scope scope) noexcept;
  bool ReadStats(ReadingStats& stats) noexcept;
  void SaveStats(ReadingStats& stats, bool force) noexcept;
  const epub::SavedPlace& Left() const noexcept { return left_; }
  // KeepPlace() records the place of a page: its chapter, the place `first` at
  // which the page begins, and the offset `source` at which the page's first
  // block begins in the chapter's document.
  //
  // SavePlace() writes the recorded place to the card if it differs from the
  // saved place. If the card fails, the next SavePlace() tries again, until
  // kMostPlaceTries attempts have failed. PlaceKept() returns whether a
  // recorded place is pending for SavePlace().
  void KeepPlace(std::size_t chapter, layout::ChapterPlace first, std::uint32_t source) noexcept;
  bool PlaceKept() const noexcept { return kept_; }
  void SavePlace() noexcept;
  // Returns how many places the shelf has saved.
  std::size_t PlacesSaved() const noexcept { return placesSaved_; }

 private:
  // The memory for computing the checksum of an EPUB's directory. The shelf
  // allocates it only for that check.
  struct EpubCheck;

  // Returns the path of the file with the book's place.
  std::string PlacePath() const;
  // Closes the bundle, and records why the caller has to make it again.
  void ToMakeAgain(Remake why) noexcept;
  // Handles the result of the check of table `table_`. Continues with the next
  // table if the check succeeded, and skips the other tables if the card
  // failed. Returns false if the table is damaged.
  bool TableChecked(epub::BundleStatus status) noexcept;
  // BeginCheck() compares the EPUB's length and the import rules, and begins
  // computing the checksum. CheckStep() does one step of that. Each returns
  // true while there is more to do.
  bool BeginCheck() noexcept;
  bool CheckStep() noexcept;
  // Logs that the card failed to read the EPUB, and that the shelf accepts the
  // bundle.
  void CannotCheck() noexcept;

  core::Storage& storage_;
  core::Clock& clock_;
  core::TraceStream& stream_;

  // The current listing: its folder, and its window.
  core::DirectoryHandle directory_ = core::kNoDirectory;
  Window window_;
  // The name in window_. The constructor reserves room for the longest name, so
  // that the shelf allocates it only once.
  std::string from_;
  const ReadingOrder* order_ = nullptr;
  // The books that the listing keeps before and after the window's position.
  std::vector<ListedBook> before_;
  std::vector<ListedBook> after_;
  // How many books the listing has found, and how many of them come before the
  // window's position.
  std::size_t found_ = 0;
  std::size_t foundBefore_ = 0;
  // The result of the last listing (Listed()).
  std::vector<ListedBook> listed_;
  std::size_t listedFirst_ = 0;
  std::size_t books_ = 0;
  std::uint32_t firstRead_ = 0;
  // The book last passed to BeginOpen() (Book(), Name()). The constructor
  // reserves room for the longest name, as for from_.
  std::size_t book_ = 0;
  std::string name_;
  // Whether the shelf is opening the book.
  bool opening_ = false;
  // The results that ToBeMade() and Unusable() return.
  Remake remake_ = Remake::kNo;
  epub::BundleStatus unusable_ = epub::BundleStatus::kOk;
  ReaderWorkspace* workspace_;
  // The current check of the EPUB, and whether that check has succeeded since
  // BeginOpen().
  WorkspacePtr<EpubCheck> check_;
  bool checked_ = false;
  // Whether all the bundle's tables have matched their checksums since
  // BeginOpen(). Nothing writes to the tables of a finished bundle, so one
  // check is enough.
  bool tablesChecked_ = false;
  // The table that the shelf is checking, or epub::kBundleTables if none.
  std::size_t table_ = epub::kBundleTables;
  std::array<std::uint8_t, 4096> fileBuffer_{};
  core::BlockFile file_{fileBuffer_};
  alignas(4) std::array<std::uint8_t, epub::kBundlePageBytes> bundlePage_{};
  epub::Bundle bundle_{bundlePage_};
  // The book's language and number of chapters, from its bundle.
  std::array<std::uint8_t, epub::kSegmentMostLanguage> languageRoom_{};
  std::string_view language_;
  std::size_t chapters_ = 0;

  // The object that reads and writes the places, or the one for the statistics.
  // They share this memory.
  std::variant<std::monostate, epub::PlaceFile, StatsStore> records_;
  epub::SavedPlace left_;     // The place that ReadPlace() read.
  bool hasSaved_ = false;     // Whether saved_ holds a place.
  epub::SavedPlace saved_;    // The place that SavePlace() does not write again.
  bool unread_ = false;       // Whether the card failed to read the place, so that the file may hold one.
  bool kept_ = false;         // Whether pending_ holds a place for the next SavePlace().
  epub::SavedPlace pending_;  // The place of the page shown last.
  // How many times the shelf has failed to save pending_.
  std::uint8_t placeTries_ = 0;
  bool placesMade_ = false;  // Whether the folder of places exists.
  std::size_t placesSaved_ = 0;
};

}  // namespace bn::reader

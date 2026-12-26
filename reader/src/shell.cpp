#include "reader/shell.h"

#include <array>
#include <cstdint>
#include <optional>
#include <string_view>

#include "core/utf8.h"
#include "epub/bundle.h"
#include "reader/library_index.h"

namespace bn::reader {

namespace {

// A caller that supplies a larger import budget needs separate allocations.
bool FitsWorkspace(const epub::MemoryBudget& budget) noexcept {
  constexpr auto kSmall = epub::kBudgetWithoutPsram;
  return budget.xmlBytes <= kSmall.xmlBytes && budget.rulesBytes <= kSmall.rulesBytes &&
         budget.packageBytes <= kSmall.packageBytes;
}

}  // namespace

Shell::Shell(core::Display& display, core::Clock& clock, core::Storage& storage, core::TraceStream& stream,
             core::ByteMap& fonts, std::string_view defaultLanguage, std::uint16_t margin,
             const epub::MemoryBudget& budget)
    : desk_(display, clock, fonts),
      shelf_(storage, clock, stream, FitsWorkspace(budget) ? &workspace_ : nullptr),
      settings_(storage, clock, stream),
      book_(desk_, shelf_, settings_, clock, storage, stream, defaultLanguage, margin, budget),
      library_(desk_, shelf_, storage, clock, stream) {}

Shell::~Shell() = default;

void Shell::Start() noexcept {
  if (book_.CurrentState() != BookViewer::State::kNotStarted) {
    return;
  }
  book_.Start();
  if (book_.CurrentState() == BookViewer::State::kReady) {
    if (WarningDue()) {
      ShowCardWarning();
      return;
    }
    Begin();
  }
}

void Shell::Begin() noexcept {
  view_ = View::kBook;
  if (const std::optional<std::string_view> saved = shelf_.FindBook(settings_.SavedBook())) {
    book_.BeginReading(*saved);
    return;
  }
  if (book_.Touring() || openFirst_) {
    BeginListing(false);
    return;
  }
  book_.ReleaseDesk();
  EnterLibrary();
}

void Shell::BeginListing(bool next) noexcept {
  using From = BookShelf::Window::From;
  listingNext_ = next;
  if (next) {
    shelf_.BeginList({.from = From::kPastName, .name = shelf_.Name(), .after = 1});
  } else {
    shelf_.BeginList({.from = From::kStart, .after = 1});
  }
  view_ = View::kListing;
  ListBooks();
}

void Shell::ListBooks() noexcept {
  const auto status = shelf_.ListTurn();
  if (!status) {
    return;
  }
  view_ = View::kBook;
  if (*status == core::StorageStatus::kOk && !shelf_.Listed().empty()) {
    book_.BeginReading(shelf_.Listed().front().name);
    shelf_.ForgetListed();
    return;
  }
  if (book_.Touring()) {
    book_.EndTour(*status);
  }
  if (!listingNext_) {
    book_.ReleaseDesk();
    EnterLibrary();
  }
}

void Shell::EnterLibrary() noexcept {
  view_ = View::kLibrary;
  TellLibraryOpenBook();
  library_.Enter(!shelf_.Name().empty(), book_.MenuMargin(), book_.Touched(), book_.ButtonRow());
  while (const auto event = book_.NextInput()) {
    library_.OnInput(*event);
  }
}

void Shell::TellLibraryOpenBook() noexcept {
  LibraryIndex& index = library_.Index();
  index.ForgetOpen();
  library_.Covers().Use(book_.Pictures(), book_.OwnPictureBytes());
  epub::Bundle& bundle = shelf_.Bundle();
  if (shelf_.Name().empty() || !bundle.IsOpen()) {
    return;
  }
  // The index needs the title and the author from the bundle, whatever the card
  // failed before.
  shelf_.MendFile();
  // Room for one more character than a record holds, so that the index cuts a
  // longer text and not this room.
  std::array<std::uint8_t, kLibraryTitleBytes + core::kMostCharacterBytes> titleRoom{};
  std::array<std::uint8_t, kLibraryAuthorBytes + core::kMostCharacterBytes> authorRoom{};
  std::string_view title;
  std::string_view author;
  if (bundle.ReadString(epub::BundleString::kTitle, titleRoom, title) != epub::BundleStatus::kOk ||
      bundle.ReadString(epub::BundleString::kAuthor, authorRoom, author) != epub::BundleStatus::kOk) {
    return;
  }
  const epub::BundleBook& book = bundle.Book();
  index.SetOpen({.name = shelf_.Name(),
                 .epub = {.bytes = book.epubBytes, .modified = book.epubModified},
                 .row = {.known = true, .title = title, .author = author, .share = book_.ShownShare()}},
                book_.ShownPart());
  library_.Covers().UseOpen(bundle, shelf_.EpubPath());
}

void Shell::OnInput(const core::InputEvent& event) noexcept {
  if (view_ == View::kLibrary) {
    library_.OnInput(event);
  } else {
    book_.OnInput(event);
  }
}

void Shell::Sleep() noexcept {
  if (view_ == View::kLibrary) {
    // The viewer saves nothing while the library shows.
    settings_.SavePending();
    library_.Sleep();
  } else {
    if (view_ == View::kListing) {
      shelf_.CancelList();
      view_ = View::kBook;
    }
    book_.Sleep();
  }
}

void Shell::ShowCardWarning() noexcept {
  const bool sleeping = view_ == View::kLibrary ? library_.Sleeping() : book_.SleepPending();
  shelf_.CancelList();
  book_.StopForCard();
  view_ = View::kLibrary;
  library_.ShowCardWarning(book_.MenuMargin());
  if (sleeping) {
    library_.Sleep();
  }
}

void Shell::Tick() noexcept {
  if (WarningDue()) {
    ShowCardWarning();
  }
  if (view_ == View::kListing) {
    ListBooks();
    return;
  }
  if (view_ == View::kLibrary) {
    // Give the library its presses and drawing first. Finish the old
    // book's save before the library puts the panel to sleep.
    if (LibrarySaveDue()) {
      book_.SaveCountStep();
      return;
    }
    library_.Tick();
    if (library_.Done()) {
      view_ = View::kBook;
      const bool again = library_.Empty();
      if (again) {
        book_.RetryCard();
      } else {
        book_.Resume(library_.Chosen(), library_.LastInput());
      }
      while (const auto event = library_.NextInput()) {
        book_.OnInput(*event);
      }
      // The card may have been put back, with other settings.
      if (again && book_.CurrentState() == BookViewer::State::kReady) {
        Begin();
      }
    }
    return;
  }
  book_.Tick();
  if (book_.NextBookAsked()) {
    BeginListing(true);
  } else if (book_.LeaveForLibrary()) {
    EnterLibrary();
  }
}

}  // namespace bn::reader

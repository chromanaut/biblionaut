#include "app/screen_switcher.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <new>
#include <optional>
#include <span>
#include <string_view>

#include "books/library_index.h"
#include "books/reading_stats.h"
#include "books/work_policy.h"
#include "core/input.h"
#include "core/utf8.h"
#include "epub/bundle.h"
#include "library/library_stats.h"
#include "library/library_tabs.h"
#include "library/settings_screen.h"
#include "settings/reader_settings.h"
#include "ui/screen_input.h"

namespace bn::reader {

namespace {

// Returns whether an import with `budget` fits in the workspace. If not, the
// viewer allocates each piece of memory separately.
bool FitsWorkspace(const epub::MemoryBudget& budget) noexcept {
  constexpr auto kSmall = epub::kBudgetWithoutPsram;
  return budget.xmlBytes <= kSmall.xmlBytes && budget.rulesBytes <= kSmall.rulesBytes &&
         budget.packageBytes <= kSmall.packageBytes;
}

// The settings must hold as much of a part's title as a row of the library, so
// that the last book's row looks the same after a sleep.
static_assert(ReaderSettings::kMostPartBytes == kLibraryPartBytes);

}  // namespace

ScreenSwitcher::ScreenSwitcher(core::Display& display, core::Clock& clock, core::Storage& storage,
                               core::TraceStream& stream, core::ByteMap& fonts, std::string_view defaultLanguage,
                               std::uint16_t margin, const epub::MemoryBudget& budget)
    : clock_(clock),
      stream_(stream),
      desk_(display, clock, fonts),
      shelf_(storage, clock, stream, FitsWorkspace(budget) ? &workspace_ : nullptr),
      settings_(storage, clock, stream),
      book_(desk_, shelf_, settings_, clock, storage, stream, defaultLanguage, margin, budget),
      library_(desk_, shelf_, storage, clock, stream) {}

ScreenSwitcher::~ScreenSwitcher() = default;

void ScreenSwitcher::Start() noexcept {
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

void ScreenSwitcher::Begin() noexcept {
  view_ = View::kBook;
  lastBook_ = {};
  if (const std::optional<std::string_view> saved = shelf_.FindBook(settings_.SavedBook())) {
    if (!settings_.SleptInLibrary() || openFirst_) {
      book_.BeginReading(*saved);
      return;
    }
    stream_.SendText("library: the device slept here, and starts here");
    lastBook_ = {.name = *saved, .part = settings_.SavedPart()};
  } else if (book_.Touring() || openFirst_) {
    BeginListing(false);
    return;
  }
  book_.ReleaseDesk();
  EnterLibrary(settings_.SavedLibraryPlace());
}

void ScreenSwitcher::BeginListing(bool next) noexcept {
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

void ScreenSwitcher::ListBooks() noexcept {
  const auto status = shelf_.ListTurn({clock_, WorkPolicy::Foreground(clock_.NowUs()), pendingInput_});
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

void ScreenSwitcher::EnterLibrary(const LibraryPlace& place) noexcept {
  view_ = View::kLibrary;
  TellLibraryOpenBook();
  library_.Enter(!shelf_.Name().empty(), book_.MenuMargin(), book_.ButtonRow(), lastBook_, place);
  while (const auto event = book_.NextInput()) {
    library_.OnInput(*event);
  }
}

void ScreenSwitcher::EnterTab(LibraryTab tab) noexcept {
  if (tab == LibraryTab::kLibrary) {
    EnterLibrary(library_.Place());
    return;
  }
  device_.bodySizes = book_.BodySizes();
  settingsScreen_.reset(new (std::nothrow) SettingsScreen(desk_, settings_, device_, clock_, stream_));
  if (!settingsScreen_) {
    stream_.SendText("settings: cannot allocate memory for the screen");
    EnterLibrary(library_.Place());
    return;
  }
  view_ = View::kSettings;
  const auto stats = tab == LibraryTab::kStats ? LoadLibraryStats() : LibraryStats{};
  settingsScreen_->Enter(book_.MenuMargin(), book_.ButtonRow(), tab, stats);
}

LibraryStats ScreenSwitcher::LoadLibraryStats() noexcept {
  ReadingStats* const stats = book_.SharedStatistics();
  if (stats == nullptr) {
    return {};
  }
  if (!shelf_.ReadStats(*stats)) {
    return LibraryStats::ReadFailed();
  }
  return {*stats, clock_.NowUs(), &shelf_};
}

void ScreenSwitcher::TellLibraryOpenBook() noexcept {
  LibraryIndex& index = library_.Index();
  index.ForgetOpen();
  library_.Covers().Use(book_.Pictures(), book_.BitmapBytes());
  epub::Bundle& bundle = shelf_.Bundle();
  if (shelf_.Name().empty() || !bundle.IsOpen()) {
    return;
  }
  // Clears an earlier failure of the card, after which the bundle would not
  // return the title and the author.
  shelf_.MendFile();
  // Each buffer holds one character more than a record of the index, so that the
  // index shortens a long text, and not the buffer.
  std::array<std::uint8_t, kLibraryTitleBytes + core::kMostCharacterBytes> titleRoom{};
  std::array<std::uint8_t, kLibraryAuthorBytes + core::kMostCharacterBytes> authorRoom{};
  const std::expected<std::string_view, epub::BundleStatus> title =
      bundle.ReadString(epub::BundleString::kTitle, titleRoom);
  if (!title) {
    return;
  }
  const std::expected<std::string_view, epub::BundleStatus> author =
      bundle.ReadString(epub::BundleString::kAuthor, authorRoom);
  if (!author) {
    return;
  }
  const epub::BundleBook& book = bundle.Book();
  index.SetOpen({.name = shelf_.Name(),
                 .epub = {.bytes = book.epubBytes, .modified = book.epubModified},
                 .row = {.known = true, .title = *title, .author = *author, .share = book_.ShownShare()}},
                book_.ShownPart());
  library_.Covers().UseOpen(bundle, shelf_.EpubPath());
}

void ScreenSwitcher::OnInput(const core::InputEvent& event) noexcept {
  if (view_ == View::kLibrary) {
    library_.OnInput(event);
  } else if (view_ == View::kSettings) {
    settingsScreen_->OnInput(event);
  } else {
    book_.OnInput(event);
  }
}

bool ScreenSwitcher::Resting() const noexcept {
  if (view_ == View::kLibrary) {
    return library_.Resting() && !book_.SavingCount();
  }
  if (view_ == View::kSettings) {
    return settingsScreen_->Resting() && !book_.SavingCount();
  }
  return book_.Resting();
}

bool ScreenSwitcher::WorkWaiting() const noexcept {
  if (WarningDue() || view_ == View::kListing) {
    return true;
  }
  if (view_ == View::kLibrary) {
    return library_.WorkWaiting() || CountSaveDue();
  }
  if (view_ == View::kSettings) {
    return settingsScreen_->WorkWaiting() || CountSaveDue();
  }
  return book_.WorkWaiting();
}

bool ScreenSwitcher::Idle() const noexcept {
  if (WarningDue() || view_ == View::kListing) {
    return false;
  }
  if (view_ == View::kLibrary) {
    return library_.Idle() && !book_.SavingCount();
  }
  if (view_ == View::kSettings) {
    return settingsScreen_->Idle() && !book_.SavingCount();
  }
  return book_.Idle();
}

bool ScreenSwitcher::CountSaveDue() const noexcept {
  if (!book_.SavingCount()) {
    return false;
  }
  return view_ == View::kSettings ? settingsScreen_->Idle() || settingsScreen_->Sleeping()
                                  : library_.Idle() || library_.Sleeping();
}

void ScreenSwitcher::Sleep() noexcept {
  if (view_ == View::kLibrary) {
    // The viewer saves no settings while the library has the panel. If the
    // library shows its warning about the card, the firmware cannot use the
    // card until the device restarts.
    if (!library_.CardWarning()) {
      SaveAsleepInLibrary();
    }
    library_.Sleep();
  } else if (view_ == View::kSettings) {
    SaveAsleepInLibrary();
    settingsScreen_->Sleep();
  } else {
    if (view_ == View::kListing) {
      shelf_.CancelList();
      view_ = View::kBook;
    }
    book_.Sleep();
  }
}

void ScreenSwitcher::SleepOnEmptyBattery() noexcept {
  desk_.batteryEmpty = true;
  Sleep();
}

void ScreenSwitcher::SaveAsleepInLibrary() noexcept {
  if (shelf_.Name().empty()) {
    // No book has opened since the start, so the saved part is still right.
    settings_.SaveAsleepInLibrary(settings_.SavedPart(), library_.Place());
  } else {
    settings_.SaveAsleepInLibrary(book_.ShownPart(), library_.Place());
  }
}

void ScreenSwitcher::ShowCardWarning() noexcept {
  const bool sleeping = view_ == View::kLibrary    ? library_.Sleeping()
                        : view_ == View::kSettings ? settingsScreen_->Sleeping()
                                                   : book_.SleepPending();
  settingsScreen_.reset();
  shelf_.CancelList();
  book_.StopForCard();
  view_ = View::kLibrary;
  library_.ShowCardWarning(book_.MenuMargin());
  if (sleeping) {
    library_.Sleep();
  }
}

void ScreenSwitcher::Tick() noexcept {
  if (WarningDue()) {
    ShowCardWarning();
  }
  if (view_ == View::kListing) {
    ListBooks();
    return;
  }
  if (view_ == View::kLibrary || view_ == View::kSettings) {
    // CountSaveDue() waits until the screen is idle, so the save delays no press.
    // The save must finish before the screen puts the panel to sleep.
    if (CountSaveDue()) {
      book_.SaveCountStep();
    } else if (view_ == View::kLibrary) {
      LibraryTurn();
    } else {
      SettingsTurn();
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

void ScreenSwitcher::LibraryTurn() noexcept {
  library_.Tick();
  if (!library_.Done()) {
    return;
  }
  if (library_.TabAsked() != LibraryTab::kLibrary) {
    EnterTab(library_.TabAsked());
    while (const auto event = library_.NextInput()) {
      OnInput(*event);
    }
    return;
  }
  view_ = View::kBook;
  const bool again = library_.Empty();
  if (again) {
    book_.RetryCard();
  } else {
    std::optional<std::string_view> chosen = library_.Chosen();
    if (!chosen && !lastBook_.name.empty()) {
      chosen = lastBook_.name;  // Back returns to the last book, which is not open yet.
    }
    lastBook_ = {};
    book_.Resume(chosen, library_.LastInput());
  }
  while (const auto event = library_.NextInput()) {
    book_.OnInput(*event);
  }
  // The card can have other settings, so choose the first screen again, as at a
  // start.
  if (again && book_.CurrentState() == BookViewer::State::kReady) {
    Begin();
  }
}

void ScreenSwitcher::SettingsTurn() noexcept {
  settingsScreen_->Tick();
  if (!settingsScreen_->Done()) {
    return;
  }
  // Frees the screen before the library allocates its memory, so that the screen
  // leaves no gap in the heap. The waiting presses must outlive the screen.
  const auto tab = settingsScreen_->TabAsked();
  std::array<core::InputEvent, ui::ScreenInput::kCapacity> presses{};
  std::size_t count = 0;
  while (const auto event = count < presses.size() ? settingsScreen_->NextInput() : std::nullopt) {
    presses[count++] = *event;
  }
  settingsScreen_.reset();
  EnterTab(tab);
  for (const core::InputEvent& event : std::span(presses).first(count)) {
    OnInput(event);
  }
}

}  // namespace bn::reader

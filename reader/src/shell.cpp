#include "reader/shell.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

namespace bn::reader {

Shell::Shell(core::Display& display, core::Clock& clock, core::Storage& storage, core::TraceStream& stream,
             core::ByteMap& fonts, std::string_view defaultLanguage, std::uint16_t margin,
             const epub::MemoryBudget& budget)
    : clock_(clock),
      desk_(display, clock, fonts),
      shelf_(storage, clock, stream),
      keeper_(storage, clock, stream),
      book_(desk_, shelf_, keeper_, clock, storage, stream, defaultLanguage, margin, budget),
      library_(desk_, shelf_, clock, stream) {}

Shell::~Shell() = default;

void Shell::Start() noexcept {
  if (book_.CurrentState() != BookViewer::State::kNotStarted) {
    return;
  }
  book_.Start();
  if (book_.CurrentState() == BookViewer::State::kReady) {
    Begin();
  }
}

void Shell::Begin() noexcept {
  view_ = View::kBook;
  if (const std::optional<std::string_view> saved = shelf_.FindBook(keeper_.SavedBook())) {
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
  // Count even the entries the shelf skips. A slow read can end the turn
  // before the entry limit.
  constexpr std::size_t kListEntries = 16;
  const std::uint64_t until = clock_.NowUs() + BookViewer::kSliceUs;
  for (std::size_t entry = 0; entry < kListEntries; ++entry) {
    if (const auto status = shelf_.ListStep()) {
      view_ = View::kBook;
      if (*status == core::StorageStatus::kOk && !shelf_.Listed().empty()) {
        book_.BeginReading(shelf_.Listed().front());
        shelf_.ForgetListed();
      } else {
        if (book_.Touring()) {
          book_.EndTour(*status);
        }
        if (!listingNext_) {
          book_.ReleaseDesk();
          EnterLibrary();
        }
      }
      return;
    }
    if (clock_.NowUs() >= until) {
      return;
    }
  }
}

void Shell::EnterLibrary() noexcept {
  view_ = View::kLibrary;
  library_.Enter(!shelf_.Name().empty(), book_.Margin(), book_.Touched(), book_.ButtonRow());
  while (const auto event = book_.NextInput()) {
    library_.OnInput(*event);
  }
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
    library_.Sleep();
  } else {
    if (view_ == View::kListing) {
      shelf_.CancelList();
      view_ = View::kBook;
    }
    book_.Sleep();
  }
}

void Shell::Tick() noexcept {
  if (view_ == View::kListing) {
    ListBooks();
    return;
  }
  if (view_ == View::kLibrary) {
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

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
      library_(desk_, clock, stream) {}

Shell::~Shell() = default;

void Shell::Start() noexcept {
  if (book_.CurrentState() != BookViewer::State::kNotStarted) {
    return;
  }
  book_.Start();
  if (book_.CurrentState() == BookViewer::State::kReady) {
    view_ = View::kListing;
    ListBooks();
  }
}

void Shell::ListBooks() noexcept {
  // Count even the entries the shelf skips. A slow read can end the turn
  // before the entry limit.
  constexpr std::size_t kListEntries = 16;
  const std::uint64_t until = clock_.NowUs() + BookViewer::kSliceUs;
  for (std::size_t entry = 0; entry < kListEntries; ++entry) {
    if (const auto status = shelf_.ListStep()) {
      view_ = View::kBook;
      if (!shelf_.Names().empty()) {
        if (const auto book = shelf_.FindBook(keeper_.SavedBook())) {
          book_.BeginReading(*book);
          return;
        }
        if (book_.Touring() || openFirst_) {
          book_.BeginReading(0);
          return;
        }
      }
      book_.ReleaseDesk();
      EnterLibrary(std::nullopt, *status);
      return;
    }
    if (clock_.NowUs() >= until) {
      return;
    }
  }
}

void Shell::EnterLibrary(std::optional<std::size_t> current, core::StorageStatus status) noexcept {
  view_ = View::kLibrary;
  library_.Enter(shelf_.Names(), current, book_.Margin(), book_.Touched(), book_.ButtonRow(), status);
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
      if (shelf_.Names().empty()) {
        book_.RetryCard();
        if (book_.CurrentState() == BookViewer::State::kReady) {
          view_ = View::kListing;
        }
      } else {
        book_.Resume(library_.Chosen(), library_.LastInput());
      }
      while (const auto event = library_.NextInput()) {
        book_.OnInput(*event);
      }
    }
    return;
  }
  book_.Tick();
  if (book_.LeaveForLibrary()) {
    EnterLibrary(shelf_.Book(), core::StorageStatus::kOk);
  }
}

}  // namespace bn::reader

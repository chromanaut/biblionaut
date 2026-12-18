#include "reader/shell.h"

#include <cstdint>
#include <string_view>

namespace bn::reader {

Shell::Shell(core::Display& display, core::Clock& clock, core::Storage& storage, core::TraceStream& stream,
             core::ByteMap& fonts, std::string_view defaultLanguage, std::uint16_t margin,
             const epub::MemoryBudget& budget)
    : desk_(display, clock, fonts),
      shelf_(storage, clock, stream),
      keeper_(storage, clock, stream),
      book_(desk_, shelf_, keeper_, clock, storage, stream, defaultLanguage, margin, budget),
      library_(desk_, clock, stream) {}

Shell::~Shell() = default;

void Shell::OnInput(const core::InputEvent& event) noexcept {
  if (inLibrary_) {
    library_.OnInput(event);
  } else {
    book_.OnInput(event);
  }
}

void Shell::Sleep() noexcept {
  if (inLibrary_) {
    library_.Sleep();
  } else {
    book_.Sleep();
  }
}

void Shell::Tick() noexcept {
  if (inLibrary_) {
    library_.Tick();
    if (library_.Done()) {
      inLibrary_ = false;
      book_.Resume(library_.Chosen(), library_.LastInput());
      while (const auto event = library_.NextInput()) {
        book_.OnInput(*event);
      }
    }
    return;
  }
  book_.Tick();
  if (book_.LeaveForLibrary()) {
    inLibrary_ = true;
    library_.Enter(shelf_.Names(), shelf_.Book(), book_.Margin(), book_.Touched(), book_.ButtonRow());
    while (const auto event = book_.NextInput()) {
      library_.OnInput(*event);
    }
  }
}

}  // namespace bn::reader

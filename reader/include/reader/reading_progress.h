#pragma once

#include <cstdint>
#include <optional>

#include "core/clock.h"
#include "layout/face_setting.h"
#include "layout/reading_choices.h"
#include "reader/book_shelf.h"
#include "reader/displayed_page.h"
#include "reader/page_drawer.h"
#include "reader/settings_session.h"

namespace bn::reader {

// One deadline for the place of the last readable page and the settings
// that went with it. The shelf and keeper own the files and avoid writing
// unchanged records. See docs/reading-progress.md.
class ReadingProgress final {
 public:
  ReadingProgress(BookShelf& shelf, SettingsSession& settings, core::Clock& clock) noexcept
      : shelf_(shelf), settings_(settings), clock_(clock) {}

  static constexpr std::uint64_t kSaveAfterUs = 500'000;

  // A note or a page with no known source leaves the deadline alone.
  void Keep(const DisplayedPage& displayed, const PageDrawer& drawer) noexcept;
  bool Pending() const noexcept { return saveAtUs_.has_value(); }
  bool Due(std::uint64_t now) const noexcept { return saveAtUs_ && now >= *saveAtUs_; }
  // Also called before leaving the book or sleeping, even if only a
  // setting changed and there is no new page to save.
  void Save(const layout::FaceSetting& setting, const layout::ReadingChoices& choices) noexcept;
  void ForgetCard() noexcept { saveAtUs_.reset(); }

 private:
  BookShelf& shelf_;
  SettingsSession& settings_;
  core::Clock& clock_;
  std::optional<std::uint64_t> saveAtUs_;
};

}  // namespace bn::reader

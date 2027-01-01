#pragma once

#include <cstdint>
#include <optional>

#include "books/book_shelf.h"
#include "books/displayed_page.h"
#include "core/clock.h"
#include "layout/face_setting.h"
#include "layout/reading_choices.h"
#include "reader/page_drawer.h"
#include "settings/settings_session.h"

namespace bn::reader {

// Decides when to save the reading position and the reader's settings.
// docs/reading-progress.md explains the design.
//
// Call Keep() when the panel has shown a page. When Due() is true, and the
// panel and the importer do not prevent a write to the card, call Save().
// BookShelf writes the position, and SettingsSession writes the settings. Each
// writes only if something has changed. Used by one task.
class ReadingProgress final {
 public:
  ReadingProgress(BookShelf& shelf, SettingsSession& settings, core::Clock& clock) noexcept
      : shelf_(shelf), settings_(settings), clock_(clock) {}

  // The time from Keep() until Due().
  static constexpr std::uint64_t kSaveAfterUs = 500'000;

  // Remembers the page shown as the reading position, and sets the time to save
  // it. Does nothing for a note, or for a page whose position in the source
  // document the drawer could not read. `drawer` must have drawn this page
  // last.
  void Keep(const DisplayedPage& displayed, const PageDrawer& drawer) noexcept;
  bool Pending() const noexcept { return saveAtUs_.has_value(); }
  bool Due(std::uint64_t now) const noexcept { return saveAtUs_ && now >= *saveAtUs_; }
  // Saves the position, and the settings with `choices`. Also call it before
  // the viewer leaves the book or sleeps, because the settings may have changed
  // without a new position.
  void Save(const layout::FaceSetting& setting, const layout::ReadingChoices& choices) noexcept;
  // Cancels the save. Call it before the viewer looks for a replacement card.
  void ForgetCard() noexcept { saveAtUs_.reset(); }

 private:
  BookShelf& shelf_;
  SettingsSession& settings_;
  core::Clock& clock_;
  std::optional<std::uint64_t> saveAtUs_;
};

}  // namespace bn::reader

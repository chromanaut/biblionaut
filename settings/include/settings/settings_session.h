#pragma once

#include <cstdint>
#include <optional>
#include <string_view>

#include "books/library_place.h"
#include "core/clock.h"
#include "core/storage.h"
#include "core/trace_stream.h"
#include "layout/reading_choices.h"
#include "settings/device_settings.h"
#include "settings/reader_settings.h"
#include "settings/settings_keeper.h"

namespace bn::reader {

// Combines the open book, the text choices, and the device's settings into the
// record on the card (docs/settings.md). The book viewer and the library use
// the same session.
//
// The session keeps the reader's choices separate from the values that the
// viewer uses. A missing font, a smaller panel, or an option of the application
// can change the values in use, but must not change the record.
class SettingsSession {
 public:
  SettingsSession(core::Storage& storage, core::Clock& clock, core::TraceStream& stream) noexcept
      : keeper_(storage, clock, stream), device_(stream) {}

  DeviceSettings& Device() noexcept { return device_; }
  const DeviceSettings& Device() const noexcept { return device_; }
  // Reads the settings, and applies those of the device. Returns false if the
  // card has none or failed.
  bool Read() noexcept;
  void ForgetCard() noexcept;
  // Returns whether a save may replace the settings on the card.
  bool Known() const noexcept { return keeper_.Known() || device_.Chosen(); }
  // Returns the path of the book that the settings name, or nothing.
  std::string_view SavedBook() const noexcept {
    const auto& latest = keeper_.Latest();
    return latest ? latest->Book() : std::string_view{};
  }
  // Returns whether the device went to sleep in the library.
  bool SleptInLibrary() const noexcept {
    const auto& latest = keeper_.Latest();
    return latest && latest->inLibrary;
  }
  // Returns the title of the part of the book that SaveAsleepInLibrary() saved,
  // or nothing. It stays valid until the next save or ForgetCard().
  std::string_view SavedPart() const noexcept {
    const auto& latest = keeper_.Latest();
    return latest ? latest->Part() : std::string_view{};
  }
  // Returns the page that the library must show at this start: the first page,
  // unless the device went to sleep in the library.
  LibraryPlace SavedLibraryPlace() const noexcept {
    const auto& latest = keeper_.Latest();
    return latest ? latest->libraryPlace : LibraryPlace{};
  }

  std::string_view SavedFamily() const noexcept {
    const auto& latest = keeper_.Latest();
    return latest ? latest->Family() : std::string_view{};
  }

  // Sets the density of the panel. Call this before Read().
  void UseSizeDensity(std::uint16_t pixelsPerInch) noexcept { density_ = pixelsPerInch; }
  // Sets `choices` as the settings and the application require, except for the
  // family. Limits the margin to `mostMargin`.
  void ApplyText(layout::ReadingChoices& choices, std::uint16_t mostMargin) const noexcept;
  // Call these when the application sets the alignment or the margin. The value
  // applies until the reader chooses another, and the session does not save it.
  void GiveJustification(layout::Justification alignment) noexcept { alignment_ = alignment; }
  void UseGivenMargin() noexcept { marginGiven_ = true; }

  // Call one of these when the reader makes a choice. The next save may then
  // replace settings that the session could not read.
  void Chosen() noexcept { keeper_.Chosen(); }
  void ChooseJustification() noexcept {
    alignment_.reset();
    Chosen();
  }
  void ChooseFamily() noexcept {
    familyChosen_ = true;
    Chosen();
  }
  void ChooseSize(std::uint16_t pixels) noexcept {
    preferred_ = {pixels, density_};
    Chosen();
  }
  void ChooseMargin(std::uint16_t margin) noexcept {
    marginGiven_ = false;
    margin_ = margin;
    Chosen();
  }

  // Saves the open book at `path` with `choices`, and clears SleptInLibrary(),
  // SavedPart(), and SavedLibraryPlace(). Saves the typeface, which is the role
  // in `choices` and `family`, only after ChooseFamily(). Otherwise the saved
  // typeface stays.
  void SaveBook(std::string_view path, const layout::ReadingChoices& choices, std::string_view family = {}) noexcept;
  // Saves the device's settings, and keeps the rest of the record. Call this
  // while no book is on the panel. If the card has no settings, saves nothing
  // until the reader has made a choice, and then a record without a book.
  void SavePending() noexcept;
  // Does the same as SavePending(), before the device sleeps in the library. If
  // the record names a book, also sets SleptInLibrary(), and saves `part`, the
  // title of the part of the book that the reader is in, and `place`, the
  // library's page.
  void SaveAsleepInLibrary(std::string_view part, const LibraryPlace& place) noexcept;

 private:
  void Save(ReaderSettings& now) noexcept;

  SettingsKeeper keeper_;
  DeviceSettings device_;
  // The size that the reader chose.
  BodySize preferred_;
  // The density of the panel. It is the X4's until UseSizeDensity().
  std::uint16_t density_ = 217;
  // The margin that the reader chose.
  std::optional<std::uint16_t> margin_;
  // The alignment that the application set.
  std::optional<layout::Justification> alignment_;
  // Whether the reader chose a typeface since the last save.
  bool familyChosen_ = false;
  // Whether the application set the margin.
  bool marginGiven_ = false;
};

}  // namespace bn::reader

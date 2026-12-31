#pragma once

#include <cstdint>
#include <optional>
#include <string_view>

#include "core/clock.h"
#include "core/storage.h"
#include "core/trace_stream.h"
#include "layout/reading_choices.h"
#include "settings/device_settings.h"
#include "settings/reader_settings.h"
#include "settings/settings_keeper.h"

namespace bn::reader {

// One session follows the card across books and the library. It distinguishes
// a saved choice from what the current fonts, panel and startup options allow.
class SettingsSession {
 public:
  SettingsSession(core::Storage& storage, core::Clock& clock, core::TraceStream& stream) noexcept
      : keeper_(storage, clock, stream), device_(stream) {}

  DeviceSettings& Device() noexcept { return device_; }
  const DeviceSettings& Device() const noexcept { return device_; }
  // Reads this card and restores its device choices. Returns whether a record was found.
  bool Read() noexcept;
  void ForgetCard() noexcept;
  bool Known() const noexcept { return keeper_.Known() || device_.Chosen(); }
  std::string_view SavedBook() const noexcept {
    const auto& latest = keeper_.Latest();
    return latest ? latest->Book() : std::string_view{};
  }
  // Whether the device went to sleep in the library, and not in that book.
  bool SleptInLibrary() const noexcept {
    const auto& latest = keeper_.Latest();
    return latest && latest->inLibrary;
  }
  // The title of the part of that book that the reader was in then, or nothing.
  // It stays the same until SaveBook() or a card change.
  std::string_view SavedPart() const noexcept {
    const auto& latest = keeper_.Latest();
    return latest ? latest->Part() : std::string_view{};
  }

  std::string_view SavedFamily() const noexcept {
    const auto& latest = keeper_.Latest();
    return latest ? latest->Family() : std::string_view{};
  }

  // Set before reading the card. The selected size persists independently
  // of the size a particular family or panel can display.
  void UseSizeDensity(std::uint16_t pixelsPerInch) noexcept { density_ = pixelsPerInch; }
  void ApplyText(layout::ReadingChoices& choices, std::uint16_t mostMargin) const noexcept;
  void GiveJustification(layout::Justification alignment) noexcept { alignment_ = alignment; }
  void UseGivenMargin() noexcept { marginGiven_ = true; }

  // An explicit choice may replace settings the reader could not load.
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

  // Saves the role of `choices` and `family` as the reader's typeface only
  // after ChooseFamily(); until then the saved ones stay.
  void SaveBook(std::string_view path, const layout::ReadingChoices& choices, std::string_view family = {}) noexcept;
  // Saves the device's settings as they are, and everything else as the card has
  // it. The library and its settings call it, where no book is on the panel. On a
  // card without settings it saves nothing until the reader makes a choice, and
  // then a record without a book.
  void SavePending() noexcept;
  // The same, as the device goes to sleep there. Where the record names a book, it
  // also saves that the next start is to show the library (SleptInLibrary()), and
  // `part`, the title of the part of that book that the reader is in
  // (SavedPart()). The next SaveBook() clears both.
  void SaveAsleepInLibrary(std::string_view part) noexcept;

 private:
  void Save(ReaderSettings& now) noexcept;

  SettingsKeeper keeper_;
  DeviceSettings device_;
  BodySize preferred_;
  std::uint16_t density_ = 217;  // Default simulated panel until the application supplies its density.
  std::optional<std::uint16_t> margin_;
  std::optional<layout::Justification> alignment_;
  bool familyChosen_ = false;
  bool marginGiven_ = false;
};

}  // namespace bn::reader
